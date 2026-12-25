#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#include "arch.h"
#include "binfmt.h"
#include "exec.h"
#include "framebuffer.h"
#include "linux_abi.h"
#include "memory.h"
#include "serial.h"
#include "vfs.h"
#include "win32.h"

#define ELF_ET_EXEC 2U
#define ELF_EM_X86_64 62U
#define ELF_PT_LOAD 1U
#define ELF_PT_INTERP 3U
#define ELF_PF_X 1U
#define ELF_PF_W 2U
#define ELF_MAX_PHDRS 128U
#define ELF_USER_MIN 0x0000000000010000ULL
#define ELF_USER_LIMIT 0x0000800000000000ULL
#define LINUX_USER_STACK_TOP 0x00007ffffff00000ULL
#define LINUX_USER_STACK_PAGES 8U
#define LINUX_KERNEL_STACK_SIZE (64U * 1024U)
#define LINUX_MAX_WRITE 65536U

#define LINUX_EBADF 9
#define LINUX_EFAULT 14
#define LINUX_EINVAL 22
#define LINUX_ENOSYS 38

#pragma pack(push, 1)
typedef struct {
    uint8_t ident[16];
    uint16_t type;
    uint16_t machine;
    uint32_t version;
    uint64_t entry;
    uint64_t phoff;
    uint64_t shoff;
    uint32_t flags;
    uint16_t ehsize;
    uint16_t phentsize;
    uint16_t phnum;
    uint16_t shentsize;
    uint16_t shnum;
    uint16_t shstrndx;
} elf64_header_t;

typedef struct {
    uint32_t type;
    uint32_t flags;
    uint64_t offset;
    uint64_t vaddr;
    uint64_t paddr;
    uint64_t filesz;
    uint64_t memsz;
    uint64_t align;
} elf64_phdr_t;
#pragma pack(pop)

typedef struct {
    uint64_t kernel_cr3;
    uint64_t process_cr3;
    uint64_t entry;
    uint64_t user_stack;
    int64_t exit_status;
    bool active;
} linux_process_t;

static linux_process_t current_process;
static uint8_t syscall_stack[LINUX_KERNEL_STACK_SIZE] __attribute__((aligned(16)));
static char process_output[4096];
static size_t process_output_length;

static bool add_overflow_u64(uint64_t a, uint64_t b, uint64_t *out)
{
    if (a > UINT64_MAX - b)
        return true;
    *out = a + b;
    return false;
}

static int read_exact(const char *path, uint64_t offset, void *buffer,
                      size_t length)
{
    size_t actual = 0;
    if (vfs_read_file_range(path, offset, buffer, length, &actual) != 0 ||
        actual != length)
        return -1;
    return 0;
}

static bool is_power_of_two_or_one(uint64_t value)
{
    return value <= 1 || (value & (value - 1)) == 0;
}

static int map_load_segment(const char *path, uint64_t root,
                            const elf64_phdr_t *ph, uint64_t file_size,
                            bool *entry_is_executable, uint64_t entry)
{
    uint64_t file_end, memory_end;
    if (ph->memsz == 0 || ph->filesz > ph->memsz ||
        add_overflow_u64(ph->offset, ph->filesz, &file_end) ||
        file_end > file_size ||
        add_overflow_u64(ph->vaddr, ph->memsz, &memory_end) ||
        ph->vaddr < ELF_USER_MIN || memory_end > ELF_USER_LIMIT ||
        !is_power_of_two_or_one(ph->align))
        return -1;

    if (ph->align > 1 &&
        ((ph->vaddr - ph->offset) & (ph->align - 1)) != 0)
        return -1;

    uint64_t page_start = ph->vaddr & ~(PAGE_SIZE - 1);
    uint64_t page_end = (memory_end + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);
    bool writable = (ph->flags & ELF_PF_W) != 0;

    if ((ph->flags & ELF_PF_X) && entry >= ph->vaddr && entry < memory_end)
        *entry_is_executable = true;

    for (uint64_t page = page_start; page < page_end; page += PAGE_SIZE) {
        uint64_t physical = physical_alloc_page();
        if (physical == 0)
            return -1;
        if (!memory_map_user_page_ex(root, page, physical, writable,
                                     (ph->flags & ELF_PF_X) != 0))
            return -1;

        uint64_t segment_file_end = ph->vaddr + ph->filesz;
        uint64_t copy_start = page > ph->vaddr ? page : ph->vaddr;
        uint64_t page_limit = page + PAGE_SIZE;
        uint64_t copy_end = page_limit < segment_file_end ?
                            page_limit : segment_file_end;

        if (copy_end > copy_start) {
            uint64_t source_offset = ph->offset + (copy_start - ph->vaddr);
            uint8_t *destination = (uint8_t *)memory_physical_to_virtual(physical);
            if (!destination ||
                read_exact(path, source_offset,
                           destination + (size_t)(copy_start - page),
                           (size_t)(copy_end - copy_start)) != 0)
                return -1;
        }
    }

    return 0;
}

static int create_user_stack(uint64_t root, uint64_t *stack_pointer)
{
    uint64_t stack_bottom = LINUX_USER_STACK_TOP -
                            (uint64_t)LINUX_USER_STACK_PAGES * PAGE_SIZE;
    uint64_t last_physical = 0;

    for (unsigned i = 0; i < LINUX_USER_STACK_PAGES; i++) {
        uint64_t physical = physical_alloc_page();
        if (physical == 0)
            return -1;
        uint64_t virtual_address = stack_bottom + (uint64_t)i * PAGE_SIZE;
        if (!memory_map_user_page_ex(root, virtual_address, physical, true, false))
            return -1;
        if (i == LINUX_USER_STACK_PAGES - 1)
            last_physical = physical;
    }

    /* A minimal initial stack: argc=0, argv=NULL, envp=NULL, AT_NULL. */
    uint64_t *initial = (uint64_t *)memory_physical_to_virtual(last_physical);
    if (!initial)
        return -1;
    for (unsigned i = 0; i < 6; i++)
        initial[PAGE_SIZE / sizeof(uint64_t) - 1 - i] = 0;

    /* argc=0, argv=NULL, envp=NULL, AT_NULL pair, plus 8-byte padding. */
    *stack_pointer = LINUX_USER_STACK_TOP - 6 * sizeof(uint64_t);
    return 0;
}

int exec_elf64_launch(const char *path)
{
    elf64_header_t header;
    uint64_t file_size = 0;

    if (!path || vfs_get_file_size(path, &file_size) != 0 ||
        file_size < sizeof(header) || read_exact(path, 0, &header,
                                                  sizeof(header)) != 0)
        return -1;

    if (header.ident[0] != 0x7F || header.ident[1] != 'E' ||
        header.ident[2] != 'L' || header.ident[3] != 'F' ||
        header.ident[4] != 2 || header.ident[5] != 1 ||
        header.ident[6] != 1 || header.type != ELF_ET_EXEC ||
        header.machine != ELF_EM_X86_64 || header.version != 1 ||
        header.ehsize != sizeof(header) ||
        header.phentsize < sizeof(elf64_phdr_t) ||
        header.phnum == 0 || header.phnum > ELF_MAX_PHDRS)
        return -2;

    uint64_t ph_table_size = (uint64_t)header.phentsize * header.phnum;
    uint64_t ph_table_end;
    if (add_overflow_u64(header.phoff, ph_table_size, &ph_table_end) ||
        ph_table_end > file_size || header.entry < ELF_USER_MIN ||
        header.entry >= ELF_USER_LIMIT)
        return -2;

    /* Reject dynamic programs until a Linux interpreter/relocation loader exists. */
    elf64_phdr_t phdr;
    for (uint16_t i = 0; i < header.phnum; i++) {
        uint64_t offset = header.phoff + (uint64_t)i * header.phentsize;
        if (read_exact(path, offset, &phdr, sizeof(phdr)) != 0)
            return -2;
        if (phdr.type == ELF_PT_INTERP)
            return -3;
    }

    uint64_t process_root = memory_create_address_space();
    if (process_root == 0)
        return -4;

    bool entry_is_executable = false;
    unsigned load_segments = 0;
    for (uint16_t i = 0; i < header.phnum; i++) {
        uint64_t offset = header.phoff + (uint64_t)i * header.phentsize;
        if (read_exact(path, offset, &phdr, sizeof(phdr)) != 0)
            return -2;
        if (phdr.type != ELF_PT_LOAD)
            continue;
        if (map_load_segment(path, process_root, &phdr, file_size,
                             &entry_is_executable, header.entry) != 0)
            return -4;
        load_segments++;
    }

    if (load_segments == 0 || !entry_is_executable)
        return -2;

    uint64_t user_stack = 0;
    if (create_user_stack(process_root, &user_stack) != 0)
        return -4;

    current_process.kernel_cr3 = memory_current_address_space();
    current_process.process_cr3 = process_root;
    current_process.entry = header.entry;
    current_process.user_stack = user_stack;
    current_process.exit_status = -1;
    current_process.active = true;
    process_output_length = 0;
    process_output[0] = '\0';

    uint64_t kernel_stack_top = (uint64_t)(uintptr_t)
                                (syscall_stack + sizeof(syscall_stack));
    arch_set_kernel_stack(kernel_stack_top);
    arch_set_user_mode(0x23, 0x1B);

    serial_print("ELF: Entering static x86-64 Linux ELF in ring 3.\r\n");
    memory_switch_address_space(process_root);
    arch_enter_user(current_process.entry, current_process.user_stack);

    current_process.active = false;
    if (process_output_length)
        framebuffer_console_write(process_output);
    serial_print("ELF: Linux process returned to LukaUTE. Exit status=");
    if (current_process.exit_status == 0) {
        serial_print("0\r\n");
    } else {
        serial_print("non-zero\r\n");
    }
    return current_process.exit_status == 0 ? 0 : -5;
}

int64_t linux_syscall_dispatch(linux_syscall_frame_t *frame,
                               uint64_t user_stack_pointer)
{
    if (!frame)
        return 0;
    if (!current_process.active)
        return win32_syscall_dispatch_user(frame, user_stack_pointer);

    switch (frame->rax) {
        case 1: { /* write(fd, buffer, count) */
            int64_t fd = (int64_t)frame->rdi;
            uint64_t user_buffer = frame->rsi;
            uint64_t count = frame->rdx;
            if (fd != 1 && fd != 2) {
                frame->rax = (uint64_t)-(int64_t)LINUX_EBADF;
                break;
            }
            if (count > LINUX_MAX_WRITE) {
                frame->rax = (uint64_t)-(int64_t)LINUX_EINVAL;
                break;
            }
            if (!memory_validate_user_range((const void *)(uintptr_t)user_buffer,
                                            (size_t)count)) {
                frame->rax = (uint64_t)-(int64_t)LINUX_EFAULT;
                break;
            }
            const char *text = (const char *)(uintptr_t)user_buffer;
            serial_write(text, (size_t)count);
            for (uint64_t i = 0; i < count &&
                 process_output_length + 1 < sizeof(process_output); i++) {
                process_output[process_output_length++] = text[i];
            }
            process_output[process_output_length] = '\0';
            frame->rax = count;
            break;
        }
        case 60:  /* exit(status) */
        case 231: /* exit_group(status) */
            current_process.exit_status = (int64_t)frame->rdi;
            current_process.active = false;
            memory_switch_address_space(current_process.kernel_cr3);
            return 1;
        default:
            frame->rax = (uint64_t)-(int64_t)LINUX_ENOSYS;
            break;
    }

    return 0;
}
