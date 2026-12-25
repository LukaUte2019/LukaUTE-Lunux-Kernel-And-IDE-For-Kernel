#include <stdio.h>
#include <stdint.h>
#include <limits.h>
#include <stddef.h>
#include <stdbool.h>
#include <string.h>

#include "arch.h"
#include "linux_abi.h"
#include "memory.h"
#include "serial.h"
#include "vfs.h"
#include "win32.h"
#include "win32_gui.h"
#include "window.h"

static const char *test_path = "programs/windows-hello.exe";
static bool test_gui_executable;
#define TEST_KERNEL_CR3 0xA00000ULL
#define TEST_PROCESS_CR3 0xB00000ULL
#define TEST_PHYS_BASE 0x100000ULL
#define TEST_MAX_PAGES 64
#define TEST_MAX_MAPPINGS 64
#define WIN64_IMAGE_BASE 0x140000000ULL
#define WIN64_STUB_BASE  0x00007FFEFFFC0000ULL
#define WIN64_PEB_BASE   0x00007FFEFFFD0000ULL
#define WIN64_TEB_BASE   0x00007FFEFFFE0000ULL
#define WIN64_STACK_TOP  0x00007FFFFFF00000ULL
#define WIN32_IMAGE_BASE 0x00400000ULL
#define WIN32_STUB_BASE  0x7FFE0000ULL
#define WIN32_PEB_BASE   0x7FFDF000ULL
#define WIN32_TEB_BASE   0x7FFDE000ULL
#define WIN32_STACK_TOP  0x7FFDD000ULL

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
static uint64_t recorded_kernel_stack;
static uint64_t recorded_user_gs;
static uint64_t recorded_user_fs;
static uint16_t recorded_user_cs;
static uint16_t recorded_user_ss;
static char serial_output[512];
static size_t serial_output_length;
static int failures;
static int gui_native_window_count;
static int gui_draw_text_count;
static char gui_last_window_title[96];
static char gui_last_draw_text[96];
static int gui_last_window_x, gui_last_window_y;
static int gui_last_window_w, gui_last_window_h;

static void check(int condition, const char *message)
{
    if (!condition) {
        fprintf(stderr, "FAIL: %s\n", message);
        failures++;
    }
}

static FILE *open_test_file(void)
{
    return fopen(test_path, "rb");
}

int vfs_get_file_size(const char *path, uint64_t *size)
{
    if (!path || strcmp(path, test_path) != 0 || !size)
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
    if (!path || strcmp(path, test_path) != 0 || (!buffer && length))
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
    if (root_physical != TEST_PROCESS_CR3 ||
        mapping_count >= TEST_MAX_MAPPINGS ||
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

static mapping_t *lookup_mapping(uint64_t virtual_address)
{
    uint64_t page = virtual_address & ~(PAGE_SIZE - 1);
    for (size_t i = 0; i < mapping_count; i++) {
        if (mappings[i].virtual_address == page)
            return &mappings[i];
    }
    return NULL;
}

bool memory_read_address_space(uint64_t root_physical, uint64_t virtual_address,
                               void *destination, size_t length)
{
    if (root_physical != TEST_PROCESS_CR3 || (!destination && length))
        return false;
    uint8_t *out = destination;
    while (length) {
        mapping_t *mapping = lookup_mapping(virtual_address);
        if (!mapping)
            return false;
        size_t offset = (size_t)(virtual_address & (PAGE_SIZE - 1));
        size_t chunk = PAGE_SIZE - offset;
        if (chunk > length)
            chunk = length;
        uint8_t *page = memory_physical_to_virtual(mapping->physical_address);
        if (!page)
            return false;
        memcpy(out, page + offset, chunk);
        out += chunk;
        virtual_address += chunk;
        length -= chunk;
    }
    return true;
}

bool memory_write_address_space(uint64_t root_physical, uint64_t virtual_address,
                                const void *source, size_t length)
{
    if (root_physical != TEST_PROCESS_CR3 || (!source && length))
        return false;
    const uint8_t *in = source;
    while (length) {
        mapping_t *mapping = lookup_mapping(virtual_address);
        if (!mapping)
            return false;
        size_t offset = (size_t)(virtual_address & (PAGE_SIZE - 1));
        size_t chunk = PAGE_SIZE - offset;
        if (chunk > length)
            chunk = length;
        uint8_t *page = memory_physical_to_virtual(mapping->physical_address);
        if (!page)
            return false;
        memcpy(page + offset, in, chunk);
        in += chunk;
        virtual_address += chunk;
        length -= chunk;
    }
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

bool memory_validate_user_write_range(const void *address, size_t length)
{
    (void)address;
    return length <= 65536;
}

void arch_set_kernel_stack(uint64_t stack_top)
{
    recorded_kernel_stack = stack_top;
}

void arch_set_user_gs_base(uint64_t user_gs_base)
{
    recorded_user_gs = user_gs_base;
}

void arch_set_user_fs_base(uint64_t user_fs_base)
{
    recorded_user_fs = user_fs_base;
}

void arch_set_user_mode(uint16_t code_selector, uint16_t data_selector)
{
    recorded_user_cs = code_selector;
    recorded_user_ss = data_selector;
}

/* Minimal host-side desktop/window-manager stubs for Win32 GUI API tests. */
void desktop_draw(void) {}
uint32_t framebuffer_width(void) { return 1280; }
uint32_t framebuffer_height(void) { return 800; }
int window_create(const char *title, int x, int y, int width, int height)
{
    snprintf(gui_last_window_title, sizeof(gui_last_window_title), "%s", title ? title : "");
    gui_last_window_x = x; gui_last_window_y = y;
    gui_last_window_w = width; gui_last_window_h = height;
    return gui_native_window_count++;
}
void window_canvas_text(int id, int x, int y, uint32_t color, const char *text)
{
    (void)id; (void)x; (void)y; (void)color;
    snprintf(gui_last_draw_text, sizeof(gui_last_draw_text), "%s", text ? text : "");
    gui_draw_text_count++;
}
void window_canvas_rect(int id, int x, int y, int w, int h, uint32_t color)
{ (void)id; (void)x; (void)y; (void)w; (void)h; (void)color; }
void window_canvas_line(int id, int x1, int y1, int x2, int y2, uint32_t color)
{ (void)id; (void)x1; (void)y1; (void)x2; (void)y2; (void)color; }
void window_show(int id) { (void)id; }
void window_hide(int id) { (void)id; }
void window_minimize(int id) { (void)id; }
void window_close(int id) { (void)id; }
int window_set_title(int id, const char *title)
{ (void)id; snprintf(gui_last_window_title, sizeof(gui_last_window_title), "%s", title); return 0; }
int window_get_rect(int id, int *x, int *y, int *w, int *h)
{ (void)id; if (x) *x=gui_last_window_x; if (y) *y=gui_last_window_y; if (w) *w=gui_last_window_w; if (h) *h=gui_last_window_h; return 0; }
int window_get_client_rect(int id, int *w, int *h)
{ (void)id; if (w) *w=gui_last_window_w-16; if (h) *h=gui_last_window_h-76; return 0; }

static void simulate_pe64_gui_executable(uint64_t user_stack)
{
    uint64_t kernel_iat[2] = {0}, user_iat[4] = {0}, gdi_iat[2] = {0};
    check(memory_read_address_space(TEST_PROCESS_CR3, WIN64_IMAGE_BASE + 0x30B0,
                                    kernel_iat, sizeof(kernel_iat)) &&
          kernel_iat[0] == WIN64_STUB_BASE + 2U * 32U,
          "PE32+ GUI KERNEL32.ExitProcess import resolves");
    check(memory_read_address_space(TEST_PROCESS_CR3, WIN64_IMAGE_BASE + 0x30E0,
                                    user_iat, sizeof(user_iat)) &&
          user_iat[0] == WIN64_STUB_BASE + 13U * 32U &&
          user_iat[1] == WIN64_STUB_BASE + 17U * 32U &&
          user_iat[2] == WIN64_STUB_BASE + 18U * 32U && user_iat[3] == 0,
          "PE32+ GUI USER32 imports resolve into the IAT");
    check(memory_read_address_space(TEST_PROCESS_CR3, WIN64_IMAGE_BASE + 0x3110,
                                    gdi_iat, sizeof(gdi_iat)) &&
          gdi_iat[0] == WIN64_STUB_BASE + 33U * 32U && gdi_iat[1] == 0,
          "PE32+ GUI GDI32.TextOutA import resolves into the IAT");

    static const char class_name[] = "STATIC";
    static const char title[] = "LukaUTE Win32 GUI (64-bit)";
    static const char message[] = "Hello from a PE32+ GUI application!";
    const uint64_t guest_class = WIN64_IMAGE_BASE + 0x2000;
    const uint64_t guest_title = WIN64_IMAGE_BASE + 0x2020;
    const uint64_t guest_text = WIN64_IMAGE_BASE + 0x2060;
    check(memory_write_address_space(TEST_PROCESS_CR3, guest_class,
                                     class_name, sizeof(class_name)) &&
          memory_write_address_space(TEST_PROCESS_CR3, guest_title,
                                     title, sizeof(title)) &&
          memory_write_address_space(TEST_PROCESS_CR3, guest_text,
                                     message, sizeof(message)),
          "PE32+ GUI demo strings are accessible in the guest image");

    uint64_t gui_rsp = user_stack - 0x300U;
    uint64_t create_stack_args[8] = {100, 90, 480, 300, 0, 0, 0, 0};
    check(memory_write_address_space(TEST_PROCESS_CR3, gui_rsp + 56U,
                                     create_stack_args, sizeof(create_stack_args)),
          "PE32+ GUI CreateWindowExA parameters are on its Win64 stack");
    linux_syscall_frame_t frame = {0};
    frame.rax = WIN32_SC_CREATEWINDOWEXA;
    frame.rdi = 0;
    frame.rsi = guest_class;
    frame.rdx = guest_title;
    frame.r10 = 0x10CF0000U;
    check(win32_syscall_dispatch_user(&frame, gui_rsp) == 0 && frame.rax != 0 &&
          gui_native_window_count == 1 && strcmp(gui_last_window_title, title) == 0 &&
          gui_last_window_w == 480 && gui_last_window_h == 300,
          "PE32+ GUI demo creates its native LukaUTE window");
    uint64_t hwnd = frame.rax;

    memset(&frame, 0, sizeof(frame));
    frame.rax = WIN32_SC_GETDC;
    frame.rdi = hwnd;
    check(win32_syscall_dispatch_user(&frame, gui_rsp) == 0 && frame.rax != 0,
          "PE32+ GUI demo obtains a GDI device context");
    uint64_t hdc = frame.rax;

    uint64_t text_count = sizeof(message) - 1U;
    check(memory_write_address_space(TEST_PROCESS_CR3, gui_rsp + 56U,
                                     &text_count, sizeof(text_count)),
          "PE32+ GUI TextOutA fifth argument is stored on the Win64 stack");
    memset(&frame, 0, sizeof(frame));
    frame.rax = WIN32_SC_TEXTOUTA;
    frame.rdi = hdc;
    frame.rsi = 18;
    frame.rdx = 26;
    frame.r10 = guest_text;
    check(win32_syscall_dispatch_user(&frame, gui_rsp) == 0 && frame.rax == 1 &&
          gui_draw_text_count > 0 && strcmp(gui_last_draw_text, message) == 0,
          "PE32+ GUI demo renders text through GDI32.TextOutA");

    memset(&frame, 0, sizeof(frame));
    frame.rax = WIN32_SC_RELEASEDC;
    frame.rdi = hwnd;
    frame.rsi = hdc;
    (void)win32_syscall_dispatch_user(&frame, gui_rsp);
    check(frame.rax == 1, "PE32+ GUI demo releases its device context");

    memset(&frame, 0, sizeof(frame));
    frame.rax = 0x7003U;
    frame.rdi = 0;
    check(win32_syscall_dispatch(&frame) == 1 && active_cr3 == TEST_KERNEL_CR3,
          "PE32+ GUI demo ExitProcess returns control to the kernel");
}

static void simulate_pe32_gui_executable(uint32_t user_stack)
{
    uint32_t kernel_iat[2] = {0}, user_iat[4] = {0}, gdi_iat[2] = {0};
    check(memory_read_address_space(TEST_PROCESS_CR3, WIN32_IMAGE_BASE + 0x30B0,
                                    kernel_iat, sizeof(kernel_iat)) &&
          kernel_iat[0] == WIN32_STUB_BASE + 2U * 32U,
          "PE32 GUI KERNEL32.ExitProcess import resolves");
    check(memory_read_address_space(TEST_PROCESS_CR3, WIN32_IMAGE_BASE + 0x30E0,
                                    user_iat, sizeof(user_iat)) &&
          user_iat[0] == WIN32_STUB_BASE + 13U * 32U &&
          user_iat[1] == WIN32_STUB_BASE + 17U * 32U &&
          user_iat[2] == WIN32_STUB_BASE + 18U * 32U && user_iat[3] == 0,
          "PE32 GUI USER32 imports resolve into the IAT");
    check(memory_read_address_space(TEST_PROCESS_CR3, WIN32_IMAGE_BASE + 0x3110,
                                    gdi_iat, sizeof(gdi_iat)) &&
          gdi_iat[0] == WIN32_STUB_BASE + 33U * 32U && gdi_iat[1] == 0,
          "PE32 GUI GDI32.TextOutA import resolves into the IAT");

    static const char class_name[] = "STATIC";
    static const char title[] = "LukaUTE Win32 GUI (32-bit)";
    static const char message[] = "Hello from a PE32 GUI application!";
    const uint32_t guest_class = (uint32_t)(WIN32_IMAGE_BASE + 0x2000);
    const uint32_t guest_title = (uint32_t)(WIN32_IMAGE_BASE + 0x2020);
    const uint32_t guest_text = (uint32_t)(WIN32_IMAGE_BASE + 0x2060);
    check(memory_write_address_space(TEST_PROCESS_CR3, guest_class,
                                     class_name, sizeof(class_name)) &&
          memory_write_address_space(TEST_PROCESS_CR3, guest_title,
                                     title, sizeof(title)) &&
          memory_write_address_space(TEST_PROCESS_CR3, guest_text,
                                     message, sizeof(message)),
          "PE32 GUI demo strings are accessible in the guest image");

    uint32_t gui_esp = user_stack - 0x300U;
    uint32_t create_args[13] = {
        0x12345678U, 0, guest_class, guest_title, 0x10CF0000U,
        100, 90, 480, 300, 0, 0, 0, 0
    };
    check(memory_write_address_space(TEST_PROCESS_CR3, gui_esp,
                                     create_args, sizeof(create_args)),
          "PE32 GUI CreateWindowExA parameters are on its stdcall stack");
    linux_syscall_frame_t frame = {0};
    frame.rax = WIN32_SC_CREATEWINDOWEXA;
    check(win32_syscall_dispatch_user(&frame, gui_esp) == 0 && frame.rax != 0 &&
          gui_native_window_count == 1 && strcmp(gui_last_window_title, title) == 0 &&
          gui_last_window_w == 480 && gui_last_window_h == 300,
          "PE32 GUI demo creates its native LukaUTE window");
    uint32_t hwnd = (uint32_t)frame.rax;

    uint32_t getdc_args[2] = {0x12345678U, hwnd};
    check(memory_write_address_space(TEST_PROCESS_CR3, gui_esp,
                                     getdc_args, sizeof(getdc_args)),
          "PE32 GUI GetDC parameters are on its stdcall stack");
    memset(&frame, 0, sizeof(frame));
    frame.rax = WIN32_SC_GETDC;
    check(win32_syscall_dispatch_user(&frame, gui_esp) == 0 && frame.rax != 0,
          "PE32 GUI demo obtains a GDI device context");
    uint32_t hdc = (uint32_t)frame.rax;

    uint32_t text_args[6] = {
        0x12345678U, hdc, 18, 26, guest_text,
        (uint32_t)(sizeof(message) - 1U)
    };
    check(memory_write_address_space(TEST_PROCESS_CR3, gui_esp,
                                     text_args, sizeof(text_args)),
          "PE32 GUI TextOutA parameters are on its stdcall stack");
    memset(&frame, 0, sizeof(frame));
    frame.rax = WIN32_SC_TEXTOUTA;
    check(win32_syscall_dispatch_user(&frame, gui_esp) == 0 && frame.rax == 1 &&
          gui_draw_text_count > 0 && strcmp(gui_last_draw_text, message) == 0,
          "PE32 GUI demo renders text through GDI32.TextOutA");

    uint32_t release_args[3] = {0x12345678U, hwnd, hdc};
    check(memory_write_address_space(TEST_PROCESS_CR3, gui_esp,
                                     release_args, sizeof(release_args)),
          "PE32 GUI ReleaseDC parameters are on its stdcall stack");
    memset(&frame, 0, sizeof(frame));
    frame.rax = WIN32_SC_RELEASEDC;
    check(win32_syscall_dispatch_user(&frame, gui_esp) == 0 && frame.rax == 1,
          "PE32 GUI demo releases its device context");

    memset(&frame, 0, sizeof(frame));
    frame.rax = 0x7003U;
    frame.rdi = 0;
    check(win32_syscall_dispatch(&frame) == 1 && active_cr3 == TEST_KERNEL_CR3,
          "PE32 GUI demo ExitProcess returns control to the kernel");
}

void arch_enter_user(uint64_t entry, uint64_t user_stack)
{
    check(entry == WIN64_IMAGE_BASE + 0x1000,
          "PE entry point is image base plus AddressOfEntryPoint");
    check((user_stack & 15U) == 8,
          "initial user stack follows the Win64 entry alignment rule");
    check(active_cr3 == TEST_PROCESS_CR3,
          "process address space is active before entering Ring 3");
    check(recorded_user_gs == WIN64_TEB_BASE,
          "GS base points to the process TEB");
    check(recorded_kernel_stack != 0,
          "a separate kernel syscall stack is installed");

    uint64_t value = 0;
    check(memory_read_address_space(TEST_PROCESS_CR3, WIN64_PEB_BASE + 0x10,
                                    &value, sizeof(value)) &&
          value == WIN64_IMAGE_BASE,
          "PEB.ImageBaseAddress is initialized");
    check(memory_read_address_space(TEST_PROCESS_CR3, WIN64_TEB_BASE + 0x30,
                                    &value, sizeof(value)) &&
          value == WIN64_TEB_BASE,
          "TEB self pointer is initialized");
    check(memory_read_address_space(TEST_PROCESS_CR3, WIN64_TEB_BASE + 0x60,
                                    &value, sizeof(value)) &&
          value == WIN64_PEB_BASE,
          "TEB.ProcessEnvironmentBlock points to PEB");

    if (test_gui_executable) {
        simulate_pe64_gui_executable(user_stack);
        return;
    }

    linux_syscall_frame_t frame = {0};
    frame.rax = 0x7005; /* SetLastError(123) */
    frame.rdi = 123;
    (void)win32_syscall_dispatch(&frame);
    value = 0;
    check(memory_read_address_space(TEST_PROCESS_CR3, WIN64_TEB_BASE + 0x68,
                                    &value, sizeof(uint32_t)) && value == 123,
          "SetLastError updates TEB.LastErrorValue");
    memset(&frame, 0, sizeof(frame));
    frame.rax = 0x7004;
    (void)win32_syscall_dispatch(&frame);
    check(frame.rax == 123, "GetLastError returns the thread last-error value");
    memset(&frame, 0, sizeof(frame));
    frame.rax = 0x7010; /* RtlGetCurrentPeb */
    (void)win32_syscall_dispatch(&frame);
    check(frame.rax == WIN64_PEB_BASE, "RtlGetCurrentPeb returns the PEB address");

    uint64_t iat[3] = {0};
    check(memory_read_address_space(TEST_PROCESS_CR3,
                                    WIN64_IMAGE_BASE + 0x3060,
                                    iat, sizeof(iat)),
          "PE import address table is readable");
    check(iat[0] == WIN64_STUB_BASE &&
          iat[1] == WIN64_STUB_BASE + 32 &&
          iat[2] == WIN64_STUB_BASE + 64,
          "GetStdHandle, WriteFile, ExitProcess resolve to API stubs");

    mapping_t *text_map = lookup_mapping(WIN64_IMAGE_BASE + 0x1000);
    mapping_t *data_map = lookup_mapping(WIN64_IMAGE_BASE + 0x2000);
    mapping_t *stub_map = lookup_mapping(WIN64_STUB_BASE);
    mapping_t *stack_map = lookup_mapping(WIN64_STACK_TOP - PAGE_SIZE);
    check(text_map && text_map->executable && !text_map->writable,
          "PE .text section is executable and read-only");
    check(data_map && !data_map->executable,
          "PE .rdata section is non-executable");
    check(stub_map && stub_map->executable && !stub_map->writable,
          "built-in Win32 API stubs are executable and read-only");
    check(stack_map && !stack_map->executable && stack_map->writable,
          "Windows user stack is writable and non-executable");

    uint8_t stub[32] = {0};
    bool stub_read = memory_read_address_space(TEST_PROCESS_CR3, WIN64_STUB_BASE,
                                               stub, sizeof(stub));
    check(stub_read && stub[0] == 0x57 && stub[1] == 0x56 &&
          stub[19] == 0x0F && stub[20] == 0x05,
          "Win64 API bridge preserves RSI/RDI and issues SYSCALL");

    memset(&frame, 0, sizeof(frame));
    frame.rax = 0x7001;
    frame.rdi = (uint64_t)(int64_t)-11;
    (void)win32_syscall_dispatch(&frame);
    check(frame.rax == 1, "GetStdHandle returns the console output handle");

    static const char message[] = "host-simulated Win32 WriteFile\n";
    uint32_t written = 0;
    memset(&frame, 0, sizeof(frame));
    frame.rax = 0x7002;
    frame.rdi = 1;
    frame.rsi = (uint64_t)(uintptr_t)message;
    frame.rdx = sizeof(message) - 1;
    frame.r10 = (uint64_t)(uintptr_t)&written;
    (void)win32_syscall_dispatch(&frame);
    check(frame.rax == 1 && written == sizeof(message) - 1,
          "WriteFile writes console bytes and reports the byte count");

    /* Exercise user32 CreateWindowExA and gdi32 TextOutA through the same
       API thunk dispatcher used by a real PE32+ process. */
    static const char gui_class[] = "STATIC";
    static const char gui_title[] = "LukaUTE Win32 GUI test";
    static const char gui_text[] = "Hello from TextOutA";
    const uint64_t guest_class = WIN64_IMAGE_BASE + 0x2080;
    const uint64_t guest_title = WIN64_IMAGE_BASE + 0x20A0;
    const uint64_t guest_text = WIN64_IMAGE_BASE + 0x20C0;
    check(memory_write_address_space(TEST_PROCESS_CR3, guest_class,
                                     gui_class, sizeof(gui_class)),
          "host test writes a GUI class name into guest image memory");
    check(memory_write_address_space(TEST_PROCESS_CR3, guest_title,
                                     gui_title, sizeof(gui_title)),
          "host test writes a GUI title into guest image memory");
    check(memory_write_address_space(TEST_PROCESS_CR3, guest_text,
                                     gui_text, sizeof(gui_text)),
          "host test writes GDI text into guest image memory");

    uint64_t gui_user_rsp = WIN64_STACK_TOP - 0x200U;
    uint64_t create_stack_args[8] = { 120, 90, 460, 280, 0, 0, 0, 0 };
    check(memory_write_address_space(TEST_PROCESS_CR3, gui_user_rsp + 56U,
                                     create_stack_args, sizeof(create_stack_args)),
          "host test stores Win64 CreateWindowExA stack parameters");
    memset(&frame, 0, sizeof(frame));
    frame.rax = WIN32_SC_CREATEWINDOWEXA;
    frame.rdi = 0; frame.rsi = guest_class;
    frame.rdx = guest_title; frame.r10 = 0x10CF0000U;
    check(win32_syscall_dispatch_user(&frame, gui_user_rsp) == 0 &&
          frame.rax != 0 && gui_native_window_count == 1 &&
          strcmp(gui_last_window_title, gui_title) == 0 &&
          gui_last_window_w == 460 && gui_last_window_h == 280,
          "Win64 CreateWindowExA creates a native LukaUTE desktop window");
    uint64_t hwnd = frame.rax;

    memset(&frame, 0, sizeof(frame));
    frame.rax = 0x7026U; frame.rdi = hwnd;
    check(win32_syscall_dispatch_user(&frame, gui_user_rsp) == 0 &&
          frame.rax != 0,
          "Win64 GetDC returns a GUI device-context handle");
    uint64_t hdc = frame.rax;

    uint64_t text_count = sizeof(gui_text) - 1U;
    check(memory_write_address_space(TEST_PROCESS_CR3, gui_user_rsp + 56U,
                                     &text_count, sizeof(text_count)),
          "host test stores the fifth Win64 TextOutA argument");
    memset(&frame, 0, sizeof(frame));
    frame.rax = WIN32_SC_TEXTOUTA;
    frame.rdi = hdc; frame.rsi = 18; frame.rdx = 24;
    frame.r10 = guest_text;
    check(win32_syscall_dispatch_user(&frame, gui_user_rsp) == 0 &&
          frame.rax == 1 && gui_draw_text_count > 0 &&
          strcmp(gui_last_draw_text, gui_text) == 0,
          "Win64 GDI32 TextOutA draws text through the native window canvas");

    memset(&frame, 0, sizeof(frame));
    frame.rax = 0x7003;
    frame.rdi = 0;
    check(win32_syscall_dispatch(&frame) == 1,
          "ExitProcess restores the kernel address space");
    check(active_cr3 == TEST_KERNEL_CR3,
          "kernel CR3 is restored after Windows process exit");
}

void arch_enter_user32(uint32_t entry, uint32_t user_stack)
{
    check(entry == (uint32_t)(WIN32_IMAGE_BASE + 0x1000),
          "PE32 entry point is image base plus AddressOfEntryPoint");
    check(user_stack != 0,
          "PE32 initial stack pointer is initialized as a 32-bit value");
    check(active_cr3 == TEST_PROCESS_CR3,
          "PE32 process address space is active before compatibility-mode entry");
    check(recorded_user_fs == WIN32_TEB_BASE && recorded_user_gs == 0,
          "FS base points to the 32-bit TEB");
    check(recorded_user_cs == 0x2B && recorded_user_ss == 0x1B,
          "PE32 enters with the 32-bit user code and data selectors");
    check(recorded_kernel_stack != 0,
          "PE32 has a separate kernel syscall stack");

    uint32_t value32 = 0;
    check(memory_read_address_space(TEST_PROCESS_CR3, WIN32_PEB_BASE + 0x08,
                                    &value32, sizeof(value32)) &&
          value32 == (uint32_t)WIN32_IMAGE_BASE,
          "PEB32.ImageBaseAddress is initialized");
    check(memory_read_address_space(TEST_PROCESS_CR3, WIN32_TEB_BASE + 0x18,
                                    &value32, sizeof(value32)) &&
          value32 == (uint32_t)WIN32_TEB_BASE,
          "TEB32 self pointer is initialized");
    check(memory_read_address_space(TEST_PROCESS_CR3, WIN32_TEB_BASE + 0x30,
                                    &value32, sizeof(value32)) &&
          value32 == (uint32_t)WIN32_PEB_BASE,
          "TEB32.ProcessEnvironmentBlock points to the PEB");

    if (test_gui_executable) {
        simulate_pe32_gui_executable(user_stack);
        return;
    }

    linux_syscall_frame_t frame = {0};
    frame.rax = 0x7005;
    frame.rdi = 321;
    (void)win32_syscall_dispatch(&frame);
    value32 = 0;
    check(memory_read_address_space(TEST_PROCESS_CR3, WIN32_TEB_BASE + 0x34,
                                    &value32, sizeof(value32)) && value32 == 321,
          "SetLastError updates TEB32.LastErrorValue");
    memset(&frame, 0, sizeof(frame));
    frame.rax = 0x7004;
    (void)win32_syscall_dispatch(&frame);
    check(frame.rax == 321, "GetLastError returns the 32-bit thread error value");
    memset(&frame, 0, sizeof(frame));
    frame.rax = 0x7010;
    (void)win32_syscall_dispatch(&frame);
    check(frame.rax == WIN32_PEB_BASE, "RtlGetCurrentPeb returns the 32-bit PEB address");

    uint32_t iat[3] = {0};
    check(memory_read_address_space(TEST_PROCESS_CR3,
                                    WIN32_IMAGE_BASE + 0x3060,
                                    iat, sizeof(iat)),
          "PE32 import address table is readable");
    check(iat[0] == WIN32_STUB_BASE &&
          iat[1] == WIN32_STUB_BASE + 32 &&
          iat[2] == WIN32_STUB_BASE + 64,
          "PE32 GetStdHandle, WriteFile and ExitProcess resolve to x86 API stubs");

    mapping_t *text_map = lookup_mapping(WIN32_IMAGE_BASE + 0x1000);
    mapping_t *data_map = lookup_mapping(WIN32_IMAGE_BASE + 0x2000);
    mapping_t *stub_map = lookup_mapping(WIN32_STUB_BASE);
    mapping_t *stack_map = lookup_mapping(WIN32_STACK_TOP - PAGE_SIZE);
    check(text_map && text_map->executable && !text_map->writable,
          "PE32 .text is executable and read-only");
    check(data_map && data_map->writable && !data_map->executable,
          "PE32 .data is writable and non-executable");
    check(stub_map && stub_map->executable && !stub_map->writable,
          "PE32 API bridge page is executable and read-only");
    check(stack_map && stack_map->writable && !stack_map->executable,
          "PE32 stack is writable and non-executable");

    uint8_t stub[32] = {0};
    bool stub_ok = memory_read_address_space(TEST_PROCESS_CR3, WIN32_STUB_BASE,
                                             stub, sizeof(stub));
    check(stub_ok && stub[0] == 0xB8 && stub[5] == 0xCD &&
          stub[6] == 0x80 && stub[7] == 0xC2,
          "PE32 stdcall bridge uses only 32-bit instructions and INT 0x80");

    /* Simulate a PE32 API call: [ESP] is return address, then stdcall args. */
    uint32_t api_stack[2] = {0x12345678U, (uint32_t)-11};
    uint32_t api_esp = user_stack - 0x100;
    check(memory_write_address_space(TEST_PROCESS_CR3, api_esp,
                                     api_stack, sizeof(api_stack)),
          "PE32 test stack stores an x86 stdcall argument");
    memset(&frame, 0, sizeof(frame));
    frame.rax = 0x7001;
    check(win32_syscall_dispatch_user(&frame, api_esp) == 0 && frame.rax == 1,
          "PE32 GetStdHandle obtains its argument from the original x86 stack");

    memset(&frame, 0, sizeof(frame));
    frame.rax = 0x7001;
    frame.rdi = (uint32_t)-11;
    (void)win32_syscall_dispatch(&frame);
    check(frame.rax == 1, "PE32 GetStdHandle returns the console output handle");

    static const char message[] = "host-simulated PE32 WriteFile\n";
    uint32_t written = 0;
    memset(&frame, 0, sizeof(frame));
    frame.rax = 0x7002;
    frame.rdi = 1;
    frame.rsi = (uint64_t)(uintptr_t)message;
    frame.rdx = sizeof(message) - 1;
    frame.r10 = (uint64_t)(uintptr_t)&written;
    (void)win32_syscall_dispatch(&frame);
    check(frame.rax == 1 && written == sizeof(message) - 1,
          "PE32 WriteFile dispatch writes text and reports bytes written");

    /* The same user32/gdi32 APIs must also marshal x86 stdcall stack args. */
    static const char gui_class32[] = "STATIC";
    static const char gui_title32[] = "LukaUTE PE32 GUI test";
    static const char gui_text32[] = "TextOutA from x86";
    const uint32_t guest_class32 = (uint32_t)(WIN32_IMAGE_BASE + 0x2080);
    const uint32_t guest_title32 = (uint32_t)(WIN32_IMAGE_BASE + 0x20A0);
    const uint32_t guest_text32 = (uint32_t)(WIN32_IMAGE_BASE + 0x20C0);
    check(memory_write_address_space(TEST_PROCESS_CR3, guest_class32,
                                     gui_class32, sizeof(gui_class32)),
          "PE32 test writes GUI class name into guest memory");
    check(memory_write_address_space(TEST_PROCESS_CR3, guest_title32,
                                     gui_title32, sizeof(gui_title32)),
          "PE32 test writes GUI title into guest memory");
    check(memory_write_address_space(TEST_PROCESS_CR3, guest_text32,
                                     gui_text32, sizeof(gui_text32)),
          "PE32 test writes GDI text into guest memory");

    uint32_t gui_esp = (uint32_t)(WIN32_STACK_TOP - 0x200U);
    uint32_t create_args32[13] = {
        0x12345678U, 0, guest_class32, guest_title32, 0x10CF0000U,
        120, 90, 460, 280, 0, 0, 0, 0
    };
    check(memory_write_address_space(TEST_PROCESS_CR3, gui_esp,
                                     create_args32, sizeof(create_args32)),
          "PE32 test stores twelve CreateWindowExA stdcall parameters");
    memset(&frame, 0, sizeof(frame));
    frame.rax = WIN32_SC_CREATEWINDOWEXA;
    check(win32_syscall_dispatch_user(&frame, gui_esp) == 0 &&
          frame.rax != 0 && gui_native_window_count == 1 &&
          strcmp(gui_last_window_title, gui_title32) == 0,
          "PE32 CreateWindowExA creates a native LukaUTE desktop window");
    uint32_t hwnd32 = (uint32_t)frame.rax;

    uint32_t getdc_args32[2] = { 0x12345678U, hwnd32 };
    check(memory_write_address_space(TEST_PROCESS_CR3, gui_esp,
                                     getdc_args32, sizeof(getdc_args32)),
          "PE32 test stores GetDC stdcall parameters");
    memset(&frame, 0, sizeof(frame));
    frame.rax = 0x7026U;
    check(win32_syscall_dispatch_user(&frame, gui_esp) == 0 && frame.rax != 0,
          "PE32 GetDC returns a GUI device-context handle");
    uint32_t hdc32 = (uint32_t)frame.rax;

    uint32_t text_args32[6] = {
        0x12345678U, hdc32, 18, 24, guest_text32,
        (uint32_t)(sizeof(gui_text32) - 1U)
    };
    check(memory_write_address_space(TEST_PROCESS_CR3, gui_esp,
                                     text_args32, sizeof(text_args32)),
          "PE32 test stores TextOutA stdcall parameters");
    memset(&frame, 0, sizeof(frame));
    frame.rax = WIN32_SC_TEXTOUTA;
    check(win32_syscall_dispatch_user(&frame, gui_esp) == 0 &&
          frame.rax == 1 && gui_draw_text_count > 0 &&
          strcmp(gui_last_draw_text, gui_text32) == 0,
          "PE32 GDI32 TextOutA draws text through the native window canvas");

    memset(&frame, 0, sizeof(frame));
    frame.rax = 0x7003;
    frame.rdi = 0;
    check(win32_syscall_dispatch(&frame) == 1,
          "PE32 ExitProcess restores the kernel address space");
    check(active_cr3 == TEST_KERNEL_CR3,
          "kernel CR3 is restored after PE32 process exit");
}

void serial_print(const char *text)
{
    (void)text;
}

void serial_write(const char *data, size_t length)
{
    for (size_t i = 0; i < length &&
         serial_output_length + 1 < sizeof(serial_output); i++)
        serial_output[serial_output_length++] = data[i];
    serial_output[serial_output_length] = '\0';
}

void framebuffer_console_write(const char *text)
{
    (void)text;
}

static void reset_mock_state(void)
{
    memset(physical_pages, 0, sizeof(physical_pages));
    memset(mappings, 0, sizeof(mappings));
    mapping_count = 0;
    next_physical = TEST_PHYS_BASE;
    active_cr3 = TEST_KERNEL_CR3;
    recorded_kernel_stack = 0;
    recorded_user_gs = 0;
    recorded_user_fs = 0;
    recorded_user_cs = 0;
    recorded_user_ss = 0;
    serial_output_length = 0;
    serial_output[0] = '\0';
    gui_native_window_count = 0;
    gui_draw_text_count = 0;
    gui_last_window_title[0] = '\0';
    gui_last_draw_text[0] = '\0';
    win32_gui_reset();
}

int main(void)
{
    test_path = "programs/windows-hello.exe";
    int result = exec_pe64_launch(test_path);
    check(result == 0, "PE32+ console demo exits successfully");
    check(mapping_count >= 15, "PE32+ image, stubs, PEB, TEB and stack are mapped");
    check(active_cr3 == TEST_KERNEL_CR3,
          "kernel address space remains active after PE32+ process exit");
    check(strstr(serial_output, "host-simulated Win32 WriteFile") != NULL,
          "PE32+ output reaches the serial write backend");
    check(recorded_kernel_stack != 0, "PE32+ kernel stack was set before Ring 3 entry");

    reset_mock_state();
    test_path = "programs/windows-hello-x86.exe";
    result = exec_pe32_launch(test_path);
    check(result == 0, "PE32 x86 console demo exits successfully");
    check(mapping_count >= 15, "PE32 image, stubs, PEB, TEB and stack are mapped");
    check(active_cr3 == TEST_KERNEL_CR3,
          "kernel address space remains active after PE32 process exit");
    check(strstr(serial_output, "host-simulated PE32 WriteFile") != NULL,
          "PE32 output reaches the serial write backend");
    check(recorded_kernel_stack != 0, "PE32 kernel stack was set before Ring 3 entry");

    reset_mock_state();
    test_gui_executable = true;
    test_path = "programs/windows-gui-x64.exe";
    result = exec_pe64_launch(test_path);
    check(result == 0, "PE32+ Windows GUI demo loads and exits successfully");
    check(active_cr3 == TEST_KERNEL_CR3,
          "PE32+ GUI process returns to the kernel address space");

    reset_mock_state();
    test_gui_executable = true;
    test_path = "programs/windows-gui-x86.exe";
    result = exec_pe32_launch(test_path);
    check(result == 0, "PE32 Windows GUI demo loads and exits successfully");
    check(active_cr3 == TEST_KERNEL_CR3,
          "PE32 GUI process returns to the kernel address space");
    test_gui_executable = false;

    if (failures) {
        fprintf(stderr, "%d PE loader test(s) failed\n", failures);
        return 1;
    }
    puts("PE32/PE32+ console and GUI loader host tests passed");
    return 0;
}
