#include <stdio.h>
#include <stdint.h>
#include <limits.h>
#include <stddef.h>
#include <stdbool.h>
#include <string.h>

#include "arch.h"
#include "exec.h"
#include "linux_abi.h"
#include "memory.h"
#include "serial.h"
#include "vfs.h"

#define TEST_PATH "programs/linux-hello.elf"
#define TEST_KERNEL_CR3 0xA00000ULL
#define TEST_PROCESS_CR3 0xB00000ULL
#define TEST_PHYS_BASE 0x100000ULL
#define TEST_MAX_PAGES 64
#define TEST_MAX_MAPPINGS 64

typedef struct {
    uint64_t virtual_address;
    uint64_t physical_address;
    bool writable;
    bool executable;
} mapping_t;

static uint8_t physical_pages[TEST_MAX_PAGES][PAGE_SIZE];
static mapping_t mappings[TEST_MAX_MAPPINGS];
static size_t mapping_count;
static uint64_t next_physical = TEST_PHYS_BASE;
static uint64_t active_cr3 = TEST_KERNEL_CR3;
static uint64_t entered_entry;
static uint64_t entered_stack;
static uint64_t recorded_kernel_stack;
static char serial_output[512];
static size_t serial_output_length;
static int failures;

static void check(int condition, const char *message)
{
    if (!condition) {
        fprintf(stderr, "FAIL: %s\n", message);
        failures++;
    }
}

static FILE *open_test_file(void)
{
    return fopen(TEST_PATH, "rb");
}

int vfs_get_file_size(const char *path, uint64_t *size)
{
    if (!path || strcmp(path, TEST_PATH) != 0 || !size)
        return -1;
    FILE *file = open_test_file();
    if (!file)
        return -1;
    if (fseek(file, 0, SEEK_END) != 0) {
        fclose(file);
        return -1;
    }
    long value = ftell(file);
    fclose(file);
    if (value < 0)
        return -1;
    *size = (uint64_t)value;
    return 0;
}

int vfs_read_file_range(const char *path, uint64_t offset, void *buffer,
                        size_t length, size_t *bytes_read)
{
    if (bytes_read)
        *bytes_read = 0;
    if (!path || strcmp(path, TEST_PATH) != 0 || (!buffer && length))
        return -1;
    FILE *file = open_test_file();
    if (!file)
        return -1;
    if (offset > (uint64_t)LONG_MAX || fseek(file, (long)offset, SEEK_SET) != 0) {
        fclose(file);
        return -1;
    }
    size_t count = fread(buffer, 1, length, file);
    fclose(file);
    if (count != length)
        return -1;
    if (bytes_read)
        *bytes_read = count;
    return 0;
}

uint64_t physical_alloc_page(void)
{
    if (next_physical >= TEST_PHYS_BASE + TEST_MAX_PAGES * PAGE_SIZE)
        return 0;
    uint64_t result = next_physical;
    next_physical += PAGE_SIZE;
    memset(physical_pages[(result - TEST_PHYS_BASE) / PAGE_SIZE], 0,
           PAGE_SIZE);
    return result;
}

void *memory_physical_to_virtual(uint64_t physical_address)
{
    if (physical_address < TEST_PHYS_BASE ||
        physical_address >= TEST_PHYS_BASE + TEST_MAX_PAGES * PAGE_SIZE)
        return NULL;
    return physical_pages[(physical_address - TEST_PHYS_BASE) / PAGE_SIZE];
}

uint64_t memory_current_address_space(void)
{
    return active_cr3;
}

uint64_t memory_create_address_space(void)
{
    return TEST_PROCESS_CR3;
}

bool memory_map_user_page_ex(uint64_t root_physical, uint64_t virtual_address,
                             uint64_t physical_address, bool writable,
                             bool executable)
{
    if (root_physical != TEST_PROCESS_CR3 || mapping_count >= TEST_MAX_MAPPINGS ||
        !memory_physical_to_virtual(physical_address))
        return false;
    for (size_t i = 0; i < mapping_count; i++) {
        if (mappings[i].virtual_address == virtual_address)
            return false;
    }
    mappings[mapping_count].virtual_address = virtual_address;
    mappings[mapping_count].physical_address = physical_address;
    mappings[mapping_count].writable = writable;
    mappings[mapping_count].executable = executable;
    mapping_count++;
    return true;
}

void memory_switch_address_space(uint64_t root_physical)
{
    active_cr3 = root_physical;
}

bool memory_validate_user_range(const void *address, size_t length)
{
    (void)address;
    return length <= 65536;
}

static const char *mapped_string(uint64_t virtual_address)
{
    for (size_t i = 0; i < mapping_count; i++) {
        if (mappings[i].virtual_address ==
            (virtual_address & ~(PAGE_SIZE - 1))) {
            uint8_t *page = memory_physical_to_virtual(
                mappings[i].physical_address);
            return (const char *)(page + (virtual_address & (PAGE_SIZE - 1)));
        }
    }
    return NULL;
}

void arch_set_kernel_stack(uint64_t stack_top)
{
    recorded_kernel_stack = stack_top;
}

void arch_set_user_mode(uint16_t code_selector, uint16_t data_selector)
{
    (void)code_selector;
    (void)data_selector;
}

void arch_enter_user(uint64_t entry, uint64_t user_stack)
{
    entered_entry = entry;
    entered_stack = user_stack;

    /* Verify the mapped test image contains the ELF entry and its message. */
    const uint8_t *text = (const uint8_t *)mapped_string(0x400000);
    check(text != NULL && text[0] == 0x48,
          "ELF entry segment was mapped and copied");
    const char *message = mapped_string(0x401000);
    check(message && strstr(message, "Hello from a Linux ELF") != NULL,
          "read-only data segment was mapped and copied");

    /* Simulate the test program's Linux write(1, ...) and exit(0). */
    static const char simulated_output[] = "host-simulated Linux write\n";
    linux_syscall_frame_t frame = {0};
    frame.rax = 1;
    frame.rdi = 1;
    frame.rsi = (uint64_t)(uintptr_t)simulated_output;
    frame.rdx = sizeof(simulated_output) - 1;
    (void)linux_syscall_dispatch(&frame, 0);
    check(frame.rax == sizeof(simulated_output) - 1,
          "Linux write syscall returns the byte count");

    memset(&frame, 0, sizeof(frame));
    frame.rax = 60;
    frame.rdi = 0;
    check(linux_syscall_dispatch(&frame, 0) == 1,
          "Linux exit syscall terminates the process");
}

void serial_print(const char *text)
{
    (void)text;
}

void serial_write(const char *data, size_t length)
{
    for (size_t i = 0; i < length && serial_output_length + 1 < sizeof(serial_output); i++)
        serial_output[serial_output_length++] = data[i];
    serial_output[serial_output_length] = '\0';
}

void framebuffer_console_write(const char *text)
{
    (void)text;
}

void exec_output_write(const char *text)
{
    (void)text;
}

int main(void)
{
    int result = exec_elf64_launch(TEST_PATH);
    check(result == 0, "static ELF launches and exits successfully");
    check(entered_entry == 0x400000, "ELF entry point is passed to ring-3 entry");
    check(entered_stack == 0x00007ffffff00000ULL - 6 * sizeof(uint64_t),
          "ELF receives the expected aligned user stack");
    check(active_cr3 == TEST_KERNEL_CR3,
          "kernel address space is restored after process exit");
    check(mapping_count >= 11,
          "ELF segments and the eight-page user stack are mapped");
    mapping_t *text_mapping = NULL;
    mapping_t *data_mapping = NULL;
    mapping_t *stack_mapping = NULL;
    for (size_t i = 0; i < mapping_count; i++) {
        if (mappings[i].virtual_address == 0x400000)
            text_mapping = &mappings[i];
        if (mappings[i].virtual_address == 0x401000)
            data_mapping = &mappings[i];
        if (mappings[i].virtual_address == 0x00007ffffff00000ULL - PAGE_SIZE)
            stack_mapping = &mappings[i];
    }
    check(text_mapping && text_mapping->executable,
          "ELF executable segment is mapped executable");
    check(data_mapping && !data_mapping->executable,
          "ELF read-only data segment is non-executable");
    check(stack_mapping && !stack_mapping->executable && stack_mapping->writable,
          "ELF user stack is writable and non-executable");
    check(recorded_kernel_stack != 0, "a dedicated syscall stack is installed");
    check(strstr(serial_output, "host-simulated Linux write") != NULL,
          "write output reaches the serial backend");

    if (failures) {
        fprintf(stderr, "elf_loader_host_test: %d failure(s)\n", failures);
        return 1;
    }
    puts("elf_loader_host_test: PASS (host-simulated user entry)");
    return 0;
}

/* Windows ABI dispatcher is not part of this Linux-only harness. */
int64_t win32_syscall_dispatch(linux_syscall_frame_t *frame)
{
    (void)frame;
    return 0;
}

int64_t win32_syscall_dispatch_user(linux_syscall_frame_t *frame,
                                    uint64_t user_stack_pointer)
{
    (void)frame;
    (void)user_stack_pointer;
    return 0;
}
