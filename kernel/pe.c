#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#include "arch.h"
#include "framebuffer.h"
#include "linux_abi.h"
#include "memory.h"
#include "serial.h"
#include "vfs.h"
#include "win32.h"
#include "win32_gui.h"

#define PE_MACHINE_I386 0x014CU
#define PE_MACHINE_AMD64 0x8664U
#define PE_MAGIC_PE32 0x010BU
#define PE_MAGIC_PE32_PLUS 0x020BU
#define PE_FILE_DLL 0x2000U
#define PE_SUBSYSTEM_WINDOWS_GUI 2U
#define PE_SUBSYSTEM_WINDOWS_CUI 3U
#define PE_SCN_MEM_EXECUTE 0x20000000U
#define PE_SCN_MEM_READ    0x40000000U
#define PE_SCN_MEM_WRITE   0x80000000U
#define PE_DIRECTORY_IMPORT 1U

#define PE_MAX_SECTIONS 96U
#define PE_MAX_IMAGE_SIZE (128U * 1024U * 1024U)
#define PE_IO_CHUNK 1024U
#define PE_MAX_IMPORTS 64U
#define PE_MAX_IMPORT_NAME 128U

#define WIN64_STUB_BASE 0x00007FFEFFFC0000ULL
#define WIN64_PEB_BASE  0x00007FFEFFFD0000ULL
#define WIN64_TEB_BASE  0x00007FFEFFFE0000ULL
#define WIN64_STACK_TOP 0x00007FFFFFF00000ULL
#define WIN64_HEAP_BASE 0x0000001000000000ULL

/* Low, non-overlapping addresses for 32-bit Windows processes. */
#define WIN32_STUB_BASE 0x7FFE0000ULL
#define WIN32_PEB_BASE  0x7FFDF000ULL
#define WIN32_TEB_BASE  0x7FFDE000ULL
#define WIN32_STACK_TOP 0x7FFDD000ULL
#define WIN32_HEAP_BASE 0x10000000ULL
#define WIN32_STACK_PAGES 8U
#define WIN32_KERNEL_STACK_SIZE (64U * 1024U)

#define WIN32_SC_GETSTDHANDLE  0x7001U
#define WIN32_SC_WRITEFILE     0x7002U
#define WIN32_SC_EXITPROCESS   0x7003U
#define WIN32_SC_GETLASTERROR  0x7004U
#define WIN32_SC_SETLASTERROR  0x7005U
#define WIN32_SC_GETMODULE     0x7006U
#define WIN32_SC_GETPROCESSHEAP 0x7007U
#define WIN32_SC_HEAPALLOC     0x7008U
#define WIN32_SC_HEAPFREE      0x7009U
#define WIN32_SC_VIRTUALALLOC  0x700AU
#define WIN32_SC_RTLGETPEB     0x7010U
#define WIN32_SC_RTL_EXIT      0x7011U
#define WIN32_SC_NT_TERMINATE  0x7012U

#define WIN32_ERROR_INVALID_HANDLE 6U
#define WIN32_ERROR_INVALID_PARAMETER 87U
#define WIN32_ERROR_NOACCESS 998U
#define WIN32_ERROR_NOT_SUPPORTED 50U

#pragma pack(push, 1)
typedef struct {
    uint8_t name[8];
    uint32_t virtual_size;
    uint32_t virtual_address;
    uint32_t raw_size;
    uint32_t raw_pointer;
    uint32_t reloc_pointer;
    uint32_t line_pointer;
    uint16_t reloc_count;
    uint16_t line_count;
    uint32_t characteristics;
} pe_section_header_t;

typedef struct {
    uint32_t original_first_thunk;
    uint32_t time_date_stamp;
    uint32_t forwarder_chain;
    uint32_t name_rva;
    uint32_t first_thunk;
} pe_import_descriptor_t;
#pragma pack(pop)

typedef struct {
    uint32_t id;
    const char *name;
    uint16_t x86_stack_bytes;
} win32_api_t;

typedef struct {
    bool active;
    uint64_t kernel_cr3;
    uint64_t process_cr3;
    uint64_t image_base;
    uint64_t entry_point;
    uint64_t peb;
    uint64_t teb;
    uint64_t stack_top;
    uint64_t heap_next;
    uint64_t heap_mapped_end;
    uint64_t stub_base;
    uint32_t last_error_offset;
    bool is_32bit;
    int64_t exit_status;
    uint32_t last_error;
    char output[4096];
    size_t output_length;
} win32_process_t;

static win32_process_t win32_process;
static uint8_t win32_kernel_stack[WIN32_KERNEL_STACK_SIZE]
    __attribute__((aligned(16)));
static uint8_t io_buffer[PE_IO_CHUNK];

static const win32_api_t kernel32_apis[] = {
    { WIN32_SC_GETSTDHANDLE, "GetStdHandle", 4 },
    { WIN32_SC_WRITEFILE, "WriteFile", 20 },
    { WIN32_SC_EXITPROCESS, "ExitProcess", 4 },
    { WIN32_SC_GETLASTERROR, "GetLastError", 0 },
    { WIN32_SC_SETLASTERROR, "SetLastError", 4 },
    { WIN32_SC_GETMODULE, "GetModuleHandleA", 4 },
    { WIN32_SC_GETMODULE, "GetModuleHandleW", 4 },
    { WIN32_SC_GETPROCESSHEAP, "GetProcessHeap", 0 },
    { WIN32_SC_HEAPALLOC, "HeapAlloc", 12 },
    { WIN32_SC_HEAPFREE, "HeapFree", 12 },
    { WIN32_SC_VIRTUALALLOC, "VirtualAlloc", 16 }
};

static const win32_api_t user32_apis[] = {
    { WIN32_SC_REGISTERCLASSA, "RegisterClassA", 4 },
    { WIN32_SC_REGISTERCLASSW, "RegisterClassW", 4 },
    { WIN32_SC_CREATEWINDOWEXA, "CreateWindowExA", 48 },
    { WIN32_SC_CREATEWINDOWEXW, "CreateWindowExW", 48 },
    { WIN32_SC_SHOWWINDOW, "ShowWindow", 8 },
    { WIN32_SC_UPDATEWINDOW, "UpdateWindow", 4 },
    { WIN32_SC_GETDC, "GetDC", 4 },
    { WIN32_SC_RELEASEDC, "ReleaseDC", 8 },
    { WIN32_SC_INVALIDATERECT, "InvalidateRect", 12 },
    { WIN32_SC_GETCLIENTRECT, "GetClientRect", 8 },
    { WIN32_SC_GETWINDOWRECT, "GetWindowRect", 8 },
    { WIN32_SC_DESTROYWINDOW, "DestroyWindow", 4 },
    { WIN32_SC_SETWINDOWTEXTA, "SetWindowTextA", 8 },
    { WIN32_SC_SETWINDOWTEXTW, "SetWindowTextW", 8 },
    { WIN32_SC_DEFWINDOWPROCA, "DefWindowProcA", 16 },
    { WIN32_SC_DEFWINDOWPROCW, "DefWindowProcW", 16 },
    { WIN32_SC_MESSAGEBOXA, "MessageBoxA", 16 },
    { WIN32_SC_MESSAGEBOXW, "MessageBoxW", 16 },
    { WIN32_SC_BEGINPAINT, "BeginPaint", 8 },
    { WIN32_SC_ENDPAINT, "EndPaint", 8 },
    { WIN32_SC_GETSYSTEMMETRICS, "GetSystemMetrics", 4 },
    { WIN32_SC_FILLRECT, "FillRect", 12 }
};

static const win32_api_t gdi32_apis[] = {
    { WIN32_SC_TEXTOUTA, "TextOutA", 20 },
    { WIN32_SC_TEXTOUTW, "TextOutW", 20 },
    { WIN32_SC_RECTANGLE, "Rectangle", 20 },
    { WIN32_SC_MOVETOEX, "MoveToEx", 16 },
    { WIN32_SC_LINETO, "LineTo", 12 },
    { WIN32_SC_SETTEXTCOLOR, "SetTextColor", 8 },
    { WIN32_SC_SETBKCOLOR, "SetBkColor", 8 },
    { WIN32_SC_SETBKMODE, "SetBkMode", 8 },
    { WIN32_SC_CREATESOLIDBRUSH, "CreateSolidBrush", 4 },
    { WIN32_SC_DELETEOBJECT, "DeleteObject", 4 },
    { WIN32_SC_SELECTOBJECT, "SelectObject", 8 },
    { WIN32_SC_CREATEPEN, "CreatePen", 12 }
};

static const win32_api_t ntdll_apis[] = {
    { WIN32_SC_RTLGETPEB, "RtlGetCurrentPeb", 0 },
    { WIN32_SC_RTL_EXIT, "RtlExitUserProcess", 4 },
    { WIN32_SC_NT_TERMINATE, "NtTerminateProcess", 8 },
    { WIN32_SC_HEAPALLOC, "RtlAllocateHeap", 12 },
    { WIN32_SC_HEAPFREE, "RtlFreeHeap", 12 }
};

static uint16_t get_u16(const uint8_t *p)
{
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static uint32_t get_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint64_t get_u64(const uint8_t *p)
{
    return (uint64_t)get_u32(p) | ((uint64_t)get_u32(p + 4) << 32);
}

static void put_u32(uint8_t *p, uint32_t value)
{
    p[0] = (uint8_t)value;
    p[1] = (uint8_t)(value >> 8);
    p[2] = (uint8_t)(value >> 16);
    p[3] = (uint8_t)(value >> 24);
}

static void put_u64(uint8_t *p, uint64_t value)
{
    put_u32(p, (uint32_t)value);
    put_u32(p + 4, (uint32_t)(value >> 32));
}

static bool add_overflow(uint64_t a, uint64_t b, uint64_t *result)
{
    if (a > UINT64_MAX - b)
        return true;
    *result = a + b;
    return false;
}

static bool range_valid(uint64_t offset, uint64_t length, uint64_t total)
{
    return offset <= total && length <= total - offset;
}

static int read_exact(const char *path, uint64_t offset, void *buffer,
                      size_t length)
{
    size_t bytes = 0;
    if (vfs_read_file_range(path, offset, buffer, length, &bytes) != 0 ||
        bytes != length)
        return -1;
    return 0;
}

static bool map_zero_range(uint64_t root, uint64_t address, uint64_t size,
                           bool writable, bool executable)
{
    uint64_t end;
    if (!size || add_overflow(address, size, &end) ||
        end > 0x0000800000000000ULL)
        return false;

    uint64_t page = address & ~(PAGE_SIZE - 1);
    uint64_t page_end = (end + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);
    for (; page < page_end; page += PAGE_SIZE) {
        uint64_t physical = physical_alloc_page();
        if (!physical || !memory_map_user_page_ex(root, page, physical, writable, executable))
            return false;
    }
    return true;
}

static bool copy_file_to_image(const char *path, uint64_t root,
                               uint64_t destination, uint64_t source,
                               uint64_t length, uint64_t file_size)
{
    if (!range_valid(source, length, file_size))
        return false;

    while (length) {
        size_t chunk = length > sizeof(io_buffer) ?
                       sizeof(io_buffer) : (size_t)length;
        if (read_exact(path, source, io_buffer, chunk) != 0 ||
            !memory_write_address_space(root, destination, io_buffer, chunk))
            return false;
        source += chunk;
        destination += chunk;
        length -= chunk;
    }
    return true;
}

static bool image_read(uint64_t root, uint64_t base, uint32_t rva,
                       void *buffer, size_t length)
{
    uint64_t address;
    return !add_overflow(base, rva, &address) &&
           memory_read_address_space(root, address, buffer, length);
}

static bool image_write(uint64_t root, uint64_t base, uint32_t rva,
                        const void *buffer, size_t length)
{
    uint64_t address;
    return !add_overflow(base, rva, &address) &&
           memory_write_address_space(root, address, buffer, length);
}

static bool image_read_string(uint64_t root, uint64_t base, uint32_t rva,
                              char *output, size_t capacity)
{
    if (!output || capacity < 2)
        return false;
    for (size_t i = 0; i + 1 < capacity; i++) {
        uint8_t c;
        if (!image_read(root, base, rva + (uint32_t)i, &c, 1))
            return false;
        output[i] = (char)c;
        if (c == 0)
            return true;
    }
    output[capacity - 1] = '\0';
    return false;
}

static char ascii_upper(char c)
{
    if (c >= 'a' && c <= 'z')
        return (char)(c - ('a' - 'A'));
    return c;
}

static bool string_equal_ci(const char *a, const char *b)
{
    size_t i = 0;
    if (!a || !b)
        return false;
    while (a[i] && b[i]) {
        if (ascii_upper(a[i]) != ascii_upper(b[i]))
            return false;
        i++;
    }
    return a[i] == b[i];
}

static int resolve_builtin_api(const char *module, const char *name,
                               uint32_t *id, uint32_t *slot)
{
    const win32_api_t *table = NULL;
    size_t count = 0;

    if (string_equal_ci(module, "KERNEL32.DLL") ||
        string_equal_ci(module, "KERNELBASE.DLL")) {
        table = kernel32_apis;
        count = sizeof(kernel32_apis) / sizeof(kernel32_apis[0]);
    } else if (string_equal_ci(module, "USER32.DLL")) {
        table = user32_apis;
        count = sizeof(user32_apis) / sizeof(user32_apis[0]);
    } else if (string_equal_ci(module, "GDI32.DLL")) {
        table = gdi32_apis;
        count = sizeof(gdi32_apis) / sizeof(gdi32_apis[0]);
    } else if (string_equal_ci(module, "NTDLL.DLL")) {
        table = ntdll_apis;
        count = sizeof(ntdll_apis) / sizeof(ntdll_apis[0]);
    } else {
        return -1;
    }

    for (size_t i = 0; i < count; i++) {
        if (string_equal_ci(name, table[i].name)) {
            *id = table[i].id;
            *slot = (uint32_t)i;
            /* Keep ntdll slots in a separate upper range. */
            if (table == user32_apis) {
                *slot += (uint32_t)(sizeof(kernel32_apis) /
                                    sizeof(kernel32_apis[0]));
            } else if (table == gdi32_apis) {
                *slot += (uint32_t)(sizeof(kernel32_apis) /
                                    sizeof(kernel32_apis[0]) +
                                    sizeof(user32_apis) /
                                    sizeof(user32_apis[0]));
            } else if (table == ntdll_apis) {
                *slot += (uint32_t)(sizeof(kernel32_apis) /
                                    sizeof(kernel32_apis[0]) +
                                    sizeof(user32_apis) /
                                    sizeof(user32_apis[0]) +
                                    sizeof(gdi32_apis) /
                                    sizeof(gdi32_apis[0]));
            }
            return 0;
        }
    }
    return -1;
}

static const win32_api_t *api_by_index(uint32_t index)
{
    const uint32_t kernel_count =
        (uint32_t)(sizeof(kernel32_apis) / sizeof(kernel32_apis[0]));
    const uint32_t user_count =
        (uint32_t)(sizeof(user32_apis) / sizeof(user32_apis[0]));
    const uint32_t gdi_count =
        (uint32_t)(sizeof(gdi32_apis) / sizeof(gdi32_apis[0]));
    const uint32_t ntdll_count =
        (uint32_t)(sizeof(ntdll_apis) / sizeof(ntdll_apis[0]));

    if (index < kernel_count)
        return &kernel32_apis[index];
    index -= kernel_count;
    if (index < user_count)
        return &user32_apis[index];
    index -= user_count;
    if (index < gdi_count)
        return &gdi32_apis[index];
    index -= gdi_count;
    if (index < ntdll_count)
        return &ntdll_apis[index];
    return NULL;
}

static const win32_api_t *api_by_id(uint32_t id)
{
    for (uint32_t index = 0; index < PE_MAX_IMPORTS; index++) {
        const win32_api_t *api = api_by_index(index);
        if (!api)
            break;
        if (api->id == id)
            return api;
    }
    return NULL;
}

static bool build_api_stub_page(uint64_t root, bool is_32bit,
                                uint64_t stub_base)
{
    if (!map_zero_range(root, stub_base, PAGE_SIZE, false, true))
        return false;

    for (uint32_t index = 0; index < PE_MAX_IMPORTS; index++) {
        const win32_api_t *api = api_by_index(index);
        if (!api)
            break;

        if (is_32bit) {
            /* x86 stdcall bridge. 32-bit code cannot address R8-R15, so it
               passes its original ESP through the interrupt frame; the kernel
               copies stdcall parameters from the user stack before dispatch. */
            uint8_t code[32] = {
                0xB8, 0, 0, 0, 0,             /* mov eax, syscall id */
                0xCD, 0x80,                   /* int 0x80 */
                0xC2, 0, 0                    /* ret imm16 */
            };
            put_u32(code + 1, api->id);
            code[8] = (uint8_t)(api->x86_stack_bytes & 0xFFU);
            code[9] = (uint8_t)(api->x86_stack_bytes >> 8);
            if (!memory_write_address_space(root,
                    stub_base + (uint64_t)index * 32, code, sizeof(code)))
                return false;
        } else {
            /* Win64 ABI -> internal syscall ABI -> SYSCALL. */
            uint8_t code[32] = {
                0x57,                         /* push rdi (Win64 nonvolatile) */
                0x56,                         /* push rsi (Win64 nonvolatile) */
                0x48, 0x89, 0xCF,             /* mov rdi, rcx */
                0x48, 0x89, 0xD6,             /* mov rsi, rdx */
                0x4C, 0x89, 0xC2,             /* mov rdx, r8 */
                0x4D, 0x89, 0xCA,             /* mov r10, r9 */
                0xB8, 0, 0, 0, 0,             /* mov eax, syscall-id */
                0x0F, 0x05,                   /* syscall */
                0x5E,                         /* pop rsi */
                0x5F,                         /* pop rdi */
                0xC3                          /* ret */
            };
            put_u32(code + 15, api->id);
            if (!memory_write_address_space(root,
                    stub_base + (uint64_t)index * 32, code, sizeof(code)))
                return false;
        }
    }
    return true;
}

static bool resolve_imports(uint64_t root, uint64_t image_base,
                            uint32_t import_rva, uint32_t import_size,
                            bool is_32bit, uint64_t stub_base)
{
    if (import_rva == 0 && import_size == 0)
        return true;
    if (import_rva == 0 || import_size < sizeof(pe_import_descriptor_t))
        return false;

    uint32_t descriptor_count = import_size / sizeof(pe_import_descriptor_t);
    if (descriptor_count > 128)
        descriptor_count = 128;

    const uint32_t thunk_size = is_32bit ? 4U : 8U;
    for (uint32_t d = 0; d < descriptor_count; d++) {
        pe_import_descriptor_t descriptor;
        if (!image_read(root, image_base,
                        import_rva + d * sizeof(descriptor),
                        &descriptor, sizeof(descriptor)))
            return false;
        if (descriptor.name_rva == 0 && descriptor.first_thunk == 0)
            return true;
        if (!descriptor.name_rva || !descriptor.first_thunk)
            return false;

        char module[PE_MAX_IMPORT_NAME];
        if (!image_read_string(root, image_base, descriptor.name_rva,
                               module, sizeof(module)))
            return false;

        uint32_t lookup_rva = descriptor.original_first_thunk ?
                              descriptor.original_first_thunk :
                              descriptor.first_thunk;
        uint64_t original_thunks[PE_MAX_IMPORTS];
        bool terminated = false;
        for (uint32_t i = 0; i < PE_MAX_IMPORTS; i++) {
            uint64_t lookup_slot = (uint64_t)lookup_rva +
                                   (uint64_t)i * thunk_size;
            if (lookup_slot > UINT32_MAX - thunk_size + 1U)
                return false;
            original_thunks[i] = 0;
            if (!image_read(root, image_base, (uint32_t)lookup_slot,
                            &original_thunks[i], thunk_size))
                return false;
            if (original_thunks[i] == 0) {
                terminated = true;
                break;
            }
        }
        if (!terminated)
            return false;

        /* Snapshot the lookup table before modifying the IAT in-place. */
        for (uint32_t i = 0; i < PE_MAX_IMPORTS && original_thunks[i]; i++) {
            uint64_t thunk = original_thunks[i];
            uint64_t ordinal_mask = is_32bit ? 0x80000000ULL : (1ULL << 63);
            if (thunk & ordinal_mask)
                return false; /* ordinal imports are not implemented yet */

            uint64_t import_name_rva64 = thunk;
            if (import_name_rva64 > UINT32_MAX - 2)
                return false;
            char function_name[PE_MAX_IMPORT_NAME];
            if (!image_read_string(root, image_base,
                                   (uint32_t)import_name_rva64 + 2,
                                   function_name, sizeof(function_name)))
                return false;

            uint32_t api_id, api_slot;
            if (resolve_builtin_api(module, function_name,
                                    &api_id, &api_slot) != 0)
                return false;
            (void)api_id;
            uint64_t stub = stub_base + (uint64_t)api_slot * 32;
            uint64_t iat_slot = (uint64_t)descriptor.first_thunk +
                                (uint64_t)i * thunk_size;
            if (iat_slot > UINT32_MAX - thunk_size + 1U)
                return false;
            if (is_32bit) {
                if (stub > UINT32_MAX)
                    return false;
                uint32_t stub32 = (uint32_t)stub;
                if (!image_write(root, image_base, (uint32_t)iat_slot,
                                 &stub32, sizeof(stub32)))
                    return false;
            } else if (!image_write(root, image_base, (uint32_t)iat_slot,
                                    &stub, sizeof(stub))) {
                return false;
            }
        }
    }
    return false;
}

static bool map_peb_teb_and_stack(uint64_t root, uint64_t image_base,
                                  bool is_32bit, uint64_t *user_stack)
{
    uint64_t peb_address = is_32bit ? WIN32_PEB_BASE : WIN64_PEB_BASE;
    uint64_t teb_address = is_32bit ? WIN32_TEB_BASE : WIN64_TEB_BASE;
    uint64_t stack_top = is_32bit ? WIN32_STACK_TOP : WIN64_STACK_TOP;
    uint64_t stack_bottom = stack_top -
                            (uint64_t)WIN32_STACK_PAGES * PAGE_SIZE;
    if (!map_zero_range(root, stack_bottom,
                        (uint64_t)WIN32_STACK_PAGES * PAGE_SIZE, true, false) ||
        !map_zero_range(root, peb_address, PAGE_SIZE, true, false) ||
        !map_zero_range(root, teb_address, PAGE_SIZE, true, false))
        return false;

    uint8_t peb[PAGE_SIZE] = {0};
    peb[2] = 0; /* BeingDebugged = FALSE */
    if (is_32bit)
        put_u32(peb + 0x08, (uint32_t)image_base); /* PEB32.ImageBaseAddress */
    else
        put_u64(peb + 0x10, image_base); /* PEB64.ImageBaseAddress */
    if (!memory_write_address_space(root, peb_address, peb, sizeof(peb)))
        return false;

    uint8_t teb[PAGE_SIZE] = {0};
    if (is_32bit) {
        /* NT_TIB32 layout and TEB32 fields used by ordinary Win32 code. */
        put_u32(teb + 0x04, (uint32_t)stack_top);       /* StackBase */
        put_u32(teb + 0x08, (uint32_t)stack_bottom);    /* StackLimit */
        put_u32(teb + 0x18, (uint32_t)teb_address);     /* Self / FS:[0x18] */
        put_u32(teb + 0x20, 1);                        /* ClientId.Process */
        put_u32(teb + 0x24, 1);                        /* ClientId.Thread */
        put_u32(teb + 0x30, (uint32_t)peb_address);    /* ProcessEnvironmentBlock */
        put_u32(teb + 0x34, 0);                        /* LastErrorValue */
    } else {
        put_u64(teb + 0x08, stack_top);
        put_u64(teb + 0x10, stack_bottom);
        put_u64(teb + 0x30, teb_address); /* TEB self pointer (GS:0x30) */
        put_u64(teb + 0x40, 1);            /* ClientId.UniqueProcess */
        put_u64(teb + 0x48, 1);            /* ClientId.UniqueThread */
        put_u64(teb + 0x60, peb_address);  /* ProcessEnvironmentBlock */
        put_u32(teb + 0x68, 0);            /* LastErrorValue */
    }
    if (!memory_write_address_space(root, teb_address, teb, sizeof(teb)))
        return false;

    /* Entry-point startup is intentionally minimal; no RTL process parameters
       or environment block are available in this first compatibility layer. */
    *user_stack = is_32bit ? (stack_top - 0x40) : (stack_top - 0x108);
    return true;
}

static bool map_heap_pages(uint64_t address, uint64_t size)
{
    uint64_t end;
    if (!size || add_overflow(address, size, &end) ||
        end >= 0x0000800000000000ULL)
        return false;

    uint64_t start_page = address & ~(PAGE_SIZE - 1);
    uint64_t end_page = (end + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);
    for (uint64_t page = start_page; page < end_page; page += PAGE_SIZE) {
        uint64_t physical = physical_alloc_page();
        if (!physical ||
            !memory_map_user_page_ex(win32_process.process_cr3, page,
                                     physical, true, false))
            return false;
    }
    if (end_page > win32_process.heap_mapped_end)
        win32_process.heap_mapped_end = end_page;
    return true;
}

static uint64_t heap_allocate(uint64_t size)
{
    if (size == 0)
        size = 1;
    if (size > UINT64_MAX - 15)
        return 0;
    size = (size + 15) & ~15ULL;
    if (size > UINT64_MAX - win32_process.heap_next)
        return 0;

    uint64_t base = win32_process.heap_next;
    uint64_t end = base + size;
    if (win32_process.is_32bit && end > 0x100000000ULL)
        return 0;
    if (end > win32_process.heap_mapped_end) {
        uint64_t map_start = win32_process.heap_mapped_end ?
                             win32_process.heap_mapped_end :
                             (base & ~(PAGE_SIZE - 1));
        uint64_t map_end = (end + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);
        for (uint64_t page = map_start; page < map_end; page += PAGE_SIZE) {
            uint64_t physical = physical_alloc_page();
            if (!physical ||
                !memory_map_user_page_ex(win32_process.process_cr3,
                                         page, physical, true, false))
                return 0;
        }
        win32_process.heap_mapped_end = map_end;
    }
    win32_process.heap_next = end;
    return base;
}

static void set_last_error(uint32_t value)
{
    win32_process.last_error = value;
    if (win32_process.process_cr3)
        (void)memory_write_address_space(win32_process.process_cr3,
                                         win32_process.teb + win32_process.last_error_offset,
                                         &value, sizeof(value));
}

static void process_append_output(const char *data, size_t length)
{
    for (size_t i = 0; i < length &&
         win32_process.output_length + 1 < sizeof(win32_process.output); i++)
        win32_process.output[win32_process.output_length++] = data[i];
    win32_process.output[win32_process.output_length] = '\0';
}

static int exec_pe_launch(const char *path, bool is_32bit)
{
    uint8_t dos[64];
    uint8_t nt[24];
    uint8_t optional[512];
    uint64_t file_size = 0;

    if (!path || vfs_get_file_size(path, &file_size) != 0 ||
        file_size < sizeof(dos) || read_exact(path, 0, dos, sizeof(dos)) != 0 ||
        dos[0] != 'M' || dos[1] != 'Z')
        return -1;

    uint32_t pe_offset = get_u32(dos + 0x3C);
    if (!range_valid(pe_offset, sizeof(nt), file_size) ||
        read_exact(path, pe_offset, nt, sizeof(nt)) != 0 ||
        nt[0] != 'P' || nt[1] != 'E' || nt[2] != 0 || nt[3] != 0)
        return -2;

    uint16_t machine = get_u16(nt + 4);
    uint16_t section_count = get_u16(nt + 6);
    uint16_t optional_size = get_u16(nt + 20);
    uint16_t characteristics = get_u16(nt + 22);
    uint16_t expected_machine = is_32bit ? PE_MACHINE_I386 : PE_MACHINE_AMD64;
    uint16_t expected_magic = is_32bit ? PE_MAGIC_PE32 : PE_MAGIC_PE32_PLUS;
    uint16_t minimum_optional = is_32bit ? 112U : 128U;

    if (machine != expected_machine || section_count == 0 ||
        section_count > PE_MAX_SECTIONS || (characteristics & PE_FILE_DLL) ||
        optional_size < minimum_optional || optional_size > sizeof(optional))
        return -2;

    uint64_t optional_offset = (uint64_t)pe_offset + sizeof(nt);
    if (!range_valid(optional_offset, optional_size, file_size) ||
        read_exact(path, optional_offset, optional, optional_size) != 0 ||
        get_u16(optional) != expected_magic)
        return -2;

    uint32_t entry_rva = get_u32(optional + 16);
    uint64_t image_base = is_32bit ? get_u32(optional + 28) :
                                    get_u64(optional + 24);
    uint32_t section_alignment = get_u32(optional + 32);
    uint32_t size_of_image = get_u32(optional + 56);
    uint32_t size_of_headers = get_u32(optional + 60);
    uint16_t subsystem = get_u16(optional + 68);
    uint32_t directory_count_offset = is_32bit ? 92U : 108U;
    uint32_t directory_table_offset = is_32bit ? 96U : 112U;
    uint32_t directory_count = get_u32(optional + directory_count_offset);

    if ((subsystem != PE_SUBSYSTEM_WINDOWS_CUI &&
         subsystem != PE_SUBSYSTEM_WINDOWS_GUI) ||
        section_alignment < PAGE_SIZE ||
        (section_alignment & (section_alignment - 1)) != 0 ||
        (image_base & (PAGE_SIZE - 1)) != 0 ||
        size_of_image == 0 || size_of_image > PE_MAX_IMAGE_SIZE ||
        size_of_headers == 0 || size_of_headers > 1024U * 1024U ||
        !range_valid(0, size_of_headers, file_size) ||
        entry_rva >= size_of_image ||
        image_base >= 0x0000800000000000ULL ||
        (uint64_t)size_of_image > 0x0000800000000000ULL - image_base ||
        (is_32bit && (image_base >= 0x100000000ULL ||
         (uint64_t)size_of_image > 0x100000000ULL - image_base)))
        return -2;

    uint32_t import_rva = 0, import_size = 0;
    if (directory_count > PE_DIRECTORY_IMPORT &&
        optional_size >= directory_table_offset + 16U) {
        import_rva = get_u32(optional + directory_table_offset +
                             PE_DIRECTORY_IMPORT * 8U);
        import_size = get_u32(optional + directory_table_offset +
                              PE_DIRECTORY_IMPORT * 8U + 4U);
    }

    uint64_t section_table = optional_offset + optional_size;
    uint64_t section_bytes = (uint64_t)section_count *
                             sizeof(pe_section_header_t);
    if (!range_valid(section_table, section_bytes, file_size) ||
        size_of_headers < section_table + section_bytes)
        return -2;

    if ((import_rva == 0) != (import_size == 0) ||
        (import_rva &&
         (import_rva >= size_of_image || import_size > size_of_image - import_rva)))
        return -2;

    uint64_t root = memory_create_address_space();
    if (!root)
        return -3;

    /* The preferred ImageBase is used. Base relocations are not implemented. */
    if (!map_zero_range(root, image_base, size_of_headers, false, false) ||
        !copy_file_to_image(path, root, image_base, 0,
                            size_of_headers, file_size))
        return -4;

    bool entry_is_executable = false;
    for (uint16_t i = 0; i < section_count; i++) {
        pe_section_header_t section;
        uint64_t offset = section_table + (uint64_t)i * sizeof(section);
        if (read_exact(path, offset, &section, sizeof(section)) != 0)
            return -2;

        uint64_t virtual_size = section.virtual_size;
        if (virtual_size < section.raw_size)
            virtual_size = section.raw_size;
        if (virtual_size == 0)
            continue;

        uint64_t section_end;
        if (section.virtual_address < size_of_headers ||
            add_overflow(section.virtual_address, virtual_size, &section_end) ||
            section_end > size_of_image ||
            (section.virtual_address & (PAGE_SIZE - 1)) != 0 ||
            !range_valid(section.raw_pointer, section.raw_size, file_size))
            return -2;

        bool writable = (section.characteristics & PE_SCN_MEM_WRITE) != 0;
        bool executable = (section.characteristics & PE_SCN_MEM_EXECUTE) != 0;
        if (!map_zero_range(root, image_base + section.virtual_address,
                            virtual_size, writable, executable))
            return -4;

        if (section.raw_size &&
            !copy_file_to_image(path, root,
                                image_base + section.virtual_address,
                                section.raw_pointer, section.raw_size,
                                file_size))
            return -4;

        if (executable && entry_rva >= section.virtual_address &&
            entry_rva < section_end)
            entry_is_executable = true;
    }

    if (!entry_is_executable)
        return -2;

    uint64_t stub_base = is_32bit ? WIN32_STUB_BASE : WIN64_STUB_BASE;
    if (!build_api_stub_page(root, is_32bit, stub_base))
        return -4;

    if (!resolve_imports(root, image_base, import_rva, import_size,
                         is_32bit, stub_base))
        return -5;

    uint64_t user_stack = 0;
    if (!map_peb_teb_and_stack(root, image_base, is_32bit, &user_stack))
        return -4;

    win32_process.kernel_cr3 = memory_current_address_space();
    win32_process.process_cr3 = root;
    win32_process.image_base = image_base;
    win32_process.entry_point = image_base + entry_rva;
    win32_process.peb = is_32bit ? WIN32_PEB_BASE : WIN64_PEB_BASE;
    win32_process.teb = is_32bit ? WIN32_TEB_BASE : WIN64_TEB_BASE;
    win32_process.stack_top = user_stack;
    win32_process.heap_next = is_32bit ? WIN32_HEAP_BASE : WIN64_HEAP_BASE;
    win32_process.heap_mapped_end = 0;
    win32_process.stub_base = stub_base;
    win32_process.is_32bit = is_32bit;
    win32_process.last_error_offset = is_32bit ? 0x34U : 0x68U;
    win32_process.exit_status = -1;
    win32_process.last_error = 0;
    win32_process.output_length = 0;
    win32_process.output[0] = '\0';
    win32_gui_reset();
    win32_process.active = true;

    arch_set_kernel_stack((uint64_t)(uintptr_t)
                          (win32_kernel_stack + sizeof(win32_kernel_stack)));
    bool is_gui = subsystem == PE_SUBSYSTEM_WINDOWS_GUI;
    if (is_32bit) {
        arch_set_user_mode(0x2B, 0x1B);
        arch_set_user_fs_base(WIN32_TEB_BASE);
        serial_print(is_gui ?
            "PE: Entering PE32 x86 compatibility-mode GUI program.\r\n" :
            "PE: Entering PE32 x86 compatibility-mode console program.\r\n");
    } else {
        arch_set_user_mode(0x23, 0x1B);
        arch_set_user_gs_base(WIN64_TEB_BASE);
        serial_print(is_gui ?
            "PE: Entering PE32+ x64 GUI program.\r\n" :
            "PE: Entering PE32+ x64 console program.\r\n");
    }

    memory_switch_address_space(root);
    if (is_32bit)
        arch_enter_user32((uint32_t)win32_process.entry_point,
                          (uint32_t)win32_process.stack_top);
    else
        arch_enter_user(win32_process.entry_point, win32_process.stack_top);

    win32_process.active = false;
    if (win32_process.output_length)
        framebuffer_console_write(win32_process.output);
    serial_print("PE: Windows process returned to LukaUTE. Exit status=");
    serial_print(win32_process.exit_status == 0 ? "0\r\n" : "non-zero\r\n");
    return win32_process.exit_status == 0 ? 0 : -6;
}

int exec_pe32_launch(const char *path)
{
    return exec_pe_launch(path, true);
}

int exec_pe64_launch(const char *path)
{
    return exec_pe_launch(path, false);
}

int64_t win32_syscall_dispatch(linux_syscall_frame_t *frame)
{
    if (!frame || !win32_process.active)
        return 0;

    switch ((uint32_t)frame->rax) {
        case WIN32_SC_GETSTDHANDLE: {
            int32_t kind = (int32_t)frame->rdi;
            if (kind == -11)
                frame->rax = 1;
            else if (kind == -12)
                frame->rax = 2;
            else
                frame->rax = 0;
            break;
        }
        case WIN32_SC_WRITEFILE: {
            uint64_t handle = frame->rdi;
            uint64_t buffer = frame->rsi;
            uint64_t count = frame->rdx;
            uint64_t written_pointer = frame->r10;
            if ((handle != 1 && handle != 2) || count > 65536) {
                set_last_error(WIN32_ERROR_INVALID_HANDLE);
                frame->rax = 0;
                break;
            }
            if (!memory_validate_user_range((const void *)(uintptr_t)buffer,
                                            (size_t)count) ||
                (written_pointer && !memory_validate_user_write_range(
                    (const void *)(uintptr_t)written_pointer, sizeof(uint32_t)))) {
                set_last_error(WIN32_ERROR_NOACCESS);
                frame->rax = 0;
                break;
            }
            const char *text = (const char *)(uintptr_t)buffer;
            serial_write(text, (size_t)count);
            process_append_output(text, (size_t)count);
            if (written_pointer)
                *(volatile uint32_t *)(uintptr_t)written_pointer = (uint32_t)count;
            frame->rax = 1;
            break;
        }
        case WIN32_SC_EXITPROCESS:
        case WIN32_SC_RTL_EXIT:
            win32_process.exit_status = (int32_t)frame->rdi;
            win32_process.active = false;
            memory_switch_address_space(win32_process.kernel_cr3);
            return 1;

        case WIN32_SC_NT_TERMINATE:
            win32_process.exit_status = (int32_t)frame->rsi;
            win32_process.active = false;
            memory_switch_address_space(win32_process.kernel_cr3);
            return 1;

        case WIN32_SC_GETLASTERROR:
            frame->rax = win32_process.last_error;
            break;

        case WIN32_SC_SETLASTERROR:
            set_last_error((uint32_t)frame->rdi);
            frame->rax = 0;
            break;

        case WIN32_SC_GETMODULE:
            if (frame->rdi == 0) {
                frame->rax = win32_process.image_base;
            } else {
                set_last_error(WIN32_ERROR_NOT_SUPPORTED);
                frame->rax = 0;
            }
            break;

        case WIN32_SC_GETPROCESSHEAP:
            frame->rax = 0x100;
            break;

        case WIN32_SC_HEAPALLOC: {
            uint64_t address = heap_allocate(frame->rdx);
            frame->rax = address;
            if (!address)
                set_last_error(WIN32_ERROR_NOT_SUPPORTED);
            break;
        }

        case WIN32_SC_HEAPFREE:
            /* Bump allocator: freeing is accepted but pages are not reclaimed. */
            frame->rax = 1;
            break;

        case WIN32_SC_VIRTUALALLOC: {
            const uint64_t MEM_COMMIT_RESERVE = 0x3000;
            const uint64_t PAGE_READWRITE = 0x04;
            uint64_t requested = frame->rdi;
            uint64_t size = frame->rsi;
            uint64_t allocation_type = frame->rdx;
            uint64_t protection = frame->r10;
            if (size == 0 || allocation_type != MEM_COMMIT_RESERVE ||
                protection != PAGE_READWRITE) {
                set_last_error(WIN32_ERROR_NOT_SUPPORTED);
                frame->rax = 0;
                break;
            }
            uint64_t aligned_size;
            if (size > UINT64_MAX - (PAGE_SIZE - 1)) {
                frame->rax = 0;
                break;
            }
            aligned_size = (size + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);
            if (!requested) {
                frame->rax = heap_allocate(aligned_size);
            } else if ((requested & (PAGE_SIZE - 1)) != 0 ||
                       !map_heap_pages(requested, aligned_size)) {
                frame->rax = 0;
            } else {
                frame->rax = requested;
            }
            break;
        }

        case WIN32_SC_RTLGETPEB:
            frame->rax = win32_process.peb;
            break;

        default:
            set_last_error(WIN32_ERROR_NOT_SUPPORTED);
            frame->rax = 0;
            break;
    }

    return 0;
}

/*
 * INT 0x80 arrives from compatibility mode with a 32-bit ESP in the
 * hardware interrupt frame. Extract stdcall parameters from that user stack
 * and translate them into the common internal register convention.
 */
int64_t win32_syscall_dispatch_user(linux_syscall_frame_t *frame,
                                    uint64_t user_stack_pointer)
{
    if (!frame || !win32_process.active)
        return 0;
    const win32_api_t *api = api_by_id((uint32_t)frame->rax);
    unsigned gui_argument_count =
        win32_gui_api_argument_count((uint32_t)frame->rax);
    if (gui_argument_count) {
        uint64_t arguments[WIN32_GUI_MAX_ARGS] = {0};
        if (gui_argument_count > WIN32_GUI_MAX_ARGS || !api) {
            set_last_error(WIN32_ERROR_NOT_SUPPORTED);
            frame->rax = 0;
            return 0;
        }

        if (win32_process.is_32bit) {
            uint32_t stack_arguments[WIN32_GUI_MAX_ARGS] = {0};
            if (user_stack_pointer > UINT32_MAX - sizeof(uint32_t) ||
                (uint64_t)gui_argument_count * sizeof(uint32_t) >
                    UINT32_MAX - (user_stack_pointer + sizeof(uint32_t)) ||
                !memory_read_address_space(win32_process.process_cr3,
                                           user_stack_pointer + sizeof(uint32_t),
                                           stack_arguments,
                                           gui_argument_count * sizeof(uint32_t))) {
                set_last_error(WIN32_ERROR_NOACCESS);
                frame->rax = 0;
                return 0;
            }
            for (unsigned i = 0; i < gui_argument_count; ++i)
                arguments[i] = stack_arguments[i];
        } else {
            if (gui_argument_count > 0) arguments[0] = frame->rdi;
            if (gui_argument_count > 1) arguments[1] = frame->rsi;
            if (gui_argument_count > 2) arguments[2] = frame->rdx;
            if (gui_argument_count > 3) arguments[3] = frame->r10;
            if (gui_argument_count > 4) {
                uint64_t extra[WIN32_GUI_MAX_ARGS - 4U] = {0};
                uint64_t stack_args_address = user_stack_pointer + 56U;
                unsigned extra_count = gui_argument_count - 4U;
                if (!user_stack_pointer ||
                    stack_args_address < user_stack_pointer ||
                    !memory_read_address_space(win32_process.process_cr3,
                                               stack_args_address, extra,
                                               extra_count * sizeof(uint64_t))) {
                    set_last_error(WIN32_ERROR_NOACCESS);
                    frame->rax = 0;
                    return 0;
                }
                for (unsigned i = 0; i < extra_count; ++i)
                    arguments[i + 4U] = extra[i];
            }
        }

        frame->rax = (uint64_t)win32_gui_dispatch(
            (uint32_t)frame->rax, arguments,
            win32_process.is_32bit, win32_process.process_cr3);
        return 0;
    }

    if (!win32_process.is_32bit)
        return win32_syscall_dispatch(frame);

    if (!api) {
        set_last_error(WIN32_ERROR_NOT_SUPPORTED);
        frame->rax = 0;
        return 0;
    }

    uint32_t argument_count = api->x86_stack_bytes / sizeof(uint32_t);
    uint32_t arguments[5] = {0, 0, 0, 0, 0};
    if (argument_count > 5 ||
        user_stack_pointer > UINT32_MAX - sizeof(uint32_t) ||
        (uint64_t)argument_count * sizeof(uint32_t) >
            UINT32_MAX - (user_stack_pointer + sizeof(uint32_t))) {
        set_last_error(WIN32_ERROR_NOACCESS);
        frame->rax = 0;
        return 0;
    }

    if (argument_count &&
        !memory_read_address_space(win32_process.process_cr3,
                                   user_stack_pointer + sizeof(uint32_t),
                                   arguments,
                                   argument_count * sizeof(uint32_t))) {
        set_last_error(WIN32_ERROR_NOACCESS);
        frame->rax = 0;
        return 0;
    }

    linux_syscall_frame_t translated = *frame;
    translated.rdi = arguments[0];
    translated.rsi = arguments[1];
    translated.rdx = arguments[2];
    translated.r10 = arguments[3];
    translated.r8 = arguments[4];

    int64_t result = win32_syscall_dispatch(&translated);
    frame->rax = translated.rax;
    return result;
}

