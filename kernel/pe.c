#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#include "arch.h"
#include "block.h"
#include "framebuffer.h"
#include "linux_abi.h"
#include "memory.h"
#include "serial.h"
#include "vfs.h"
#include "win32.h"
#include "win32_gui.h"
#include "exec.h"
#include "input.h"
#include "keyboard_ps2.h"
#include "xhci.h"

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
#define PE_MAX_IMPORTS 384U
#define PE_MAX_IMPORT_NAME 128U
#define PE_API_STUB_SIZE 32U
#define PE_WIN32_STARTUP_SLOT (PE_MAX_IMPORTS - 1U)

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
#define WIN32_SC_GETMODULEW    0x7013U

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
    uint32_t console_input_mode;
    uint32_t console_output_mode;
} win32_process_t;

static win32_process_t win32_process;
static uint8_t win32_kernel_stack[WIN32_KERNEL_STACK_SIZE]
    __attribute__((aligned(16)));
static uint8_t io_buffer[PE_IO_CHUNK];

#define WIN32_FILE_HANDLE_COUNT 16U
#define WIN32_FILE_HANDLE_BASE  0xA0000000U
#define WIN32_MAX_IO_BYTES      (1024U * 1024U)
#define WIN32_ERROR_FILE_NOT_FOUND 2U
#define WIN32_ERROR_ACCESS_DENIED 5U
#define WIN32_ERROR_INVALID_DRIVE 15U
#define WIN32_ERROR_INSUFFICIENT_BUFFER 122U
#define WIN32_ERROR_ALREADY_EXISTS 183U
#define WIN32_ERROR_INVALID_FLAGS 1004U
#define WIN32_ERROR_NOT_ENOUGH_MEMORY 8U
#define WIN32_CP_ACP 0U
#define WIN32_CP_UTF8 65001U
#define WIN32_FILE_TYPE_DISK 1U
#define WIN32_FILE_TYPE_CHAR 2U
#define WIN32_FILE_BEGIN 0U
#define WIN32_FILE_CURRENT 1U
#define WIN32_FILE_END 2U
#define WIN32_GENERIC_READ 0x80000000U
#define WIN32_GENERIC_WRITE 0x40000000U
#define WIN32_FILE_SHARE_WRITE 0x00000002U
#define WIN32_FILE_SHARE_READ 0x00000001U
#define WIN32_FILE_SHARE_DELETE 0x00000004U
#define WIN32_OPEN_EXISTING 3U
#define WIN32_DRIVE_REMOVABLE 2U
#define WIN32_IOCTL_DISK_GET_DRIVE_GEOMETRY 0x00070000U
#define WIN32_IOCTL_DISK_IS_WRITABLE 0x00070024U
#define WIN32_IOCTL_DISK_GET_LENGTH_INFO 0x0007405CU
#define WIN32_IOCTL_STORAGE_GET_DEVICE_NUMBER 0x002D1080U
#define WIN32_IOCTL_STORAGE_QUERY_PROPERTY 0x002D1400U
#define WIN32_IOCTL_STORAGE_GET_HOTPLUG_INFO 0x002D0C14U

static uint8_t win32_raw_sector[BLOCK_SECTOR_SIZE];

typedef struct {
    bool used;
    uint32_t handle;
    block_device_t *device;
    uint64_t offset;
    bool writable;
} win32_file_handle_t;

static win32_file_handle_t win32_file_handles[WIN32_FILE_HANDLE_COUNT];
#define WIN32_TLS_SLOTS 64U
static uint64_t win32_tls_allocated;
static uint64_t win32_tls_values[WIN32_TLS_SLOTS];

static void set_last_error(uint32_t value);

static const win32_api_t kernel32_apis[] = {
    { WIN32_SC_GETSTDHANDLE, "GetStdHandle", 4 },
    { WIN32_SC_WRITEFILE, "WriteFile", 20 },
    { WIN32_SC_EXITPROCESS, "ExitProcess", 4 },
    { WIN32_SC_GETLASTERROR, "GetLastError", 0 },
    { WIN32_SC_SETLASTERROR, "SetLastError", 4 },
    { WIN32_SC_GETMODULE, "GetModuleHandleA", 4 },
    { WIN32_SC_GETMODULEW, "GetModuleHandleW", 4 },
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

/*
 * Expanded import surfaces are appended after the original tables so that
 * existing demo IAT slot addresses remain stable.  These are kernel-provided
 * ABI thunks, not PE DLL images loaded into user space.
 */
static const win32_api_t kernel32_ext_apis[] = {
    { 0x7100U, "GetCurrentProcess", 0 },
    { 0x7101U, "GetCurrentThread", 0 },
    { 0x7102U, "GetCurrentProcessId", 0 },
    { 0x7103U, "GetCurrentThreadId", 0 },
    { 0x7104U, "GetModuleFileNameA", 12 },
    { 0x7105U, "GetModuleFileNameW", 12 },
    { 0x7106U, "GetCommandLineA", 0 },
    { 0x7107U, "GetCommandLineW", 0 },
    { 0x7108U, "GetStartupInfoA", 4 },
    { 0x7109U, "GetStartupInfoW", 4 },
    { 0x710AU, "GetSystemInfo", 4 },
    { 0x710BU, "GetNativeSystemInfo", 4 },
    { 0x710CU, "GlobalMemoryStatusEx", 4 },
    { 0x710DU, "GetTickCount", 0 },
    { 0x710EU, "GetTickCount64", 0 },
    { 0x710FU, "QueryPerformanceCounter", 4 },
    { 0x7110U, "QueryPerformanceFrequency", 4 },
    { 0x7111U, "Sleep", 4 },
    { 0x7112U, "CreateFileA", 28 },
    { 0x7113U, "CreateFileW", 28 },
    { 0x7114U, "ReadFile", 20 },
    { 0x7115U, "CloseHandle", 4 },
    { 0x7116U, "GetFileType", 4 },
    { 0x7117U, "GetFileSize", 8 },
    { 0x7118U, "GetFileSizeEx", 8 },
    { 0x7119U, "SetFilePointer", 16 },
    { 0x711AU, "SetFilePointerEx", 20 },
    { 0x711BU, "FlushFileBuffers", 4 },
    { 0x711CU, "DeviceIoControl", 32 },
    { 0x711DU, "GetDriveTypeA", 4 },
    { 0x711EU, "GetDriveTypeW", 4 },
    { 0x711FU, "GetLogicalDrives", 0 },
    { 0x7120U, "GetTempPathA", 8 },
    { 0x7121U, "GetTempPathW", 8 },
    { 0x7122U, "GetWindowsDirectoryA", 8 },
    { 0x7123U, "GetWindowsDirectoryW", 8 },
    { 0x7124U, "GetSystemDirectoryA", 8 },
    { 0x7125U, "GetSystemDirectoryW", 8 },
    { 0x7126U, "GetVersion", 0 },
    { 0x7127U, "IsDebuggerPresent", 0 },
    { 0x7128U, "HeapReAlloc", 16 },
    { 0x7129U, "HeapSize", 12 },
    { 0x712AU, "VirtualFree", 12 },
    { 0x712BU, "VirtualProtect", 16 },
    { 0x712CU, "GlobalAlloc", 8 },
    { 0x712DU, "GlobalFree", 4 },
    { 0x712EU, "LocalAlloc", 8 },
    { 0x712FU, "LocalFree", 4 },
    { 0x7130U, "GetProcAddress", 8 },
    { 0x7131U, "LoadLibraryA", 4 },
    { 0x7132U, "LoadLibraryW", 4 },
    { 0x7133U, "FreeLibrary", 4 },
    { 0x7134U, "GetFileAttributesA", 4 },
    { 0x7135U, "GetFileAttributesW", 4 },
    { 0x7136U, "CreateDirectoryA", 8 },
    { 0x7137U, "CreateDirectoryW", 8 },
    { 0x7138U, "DeleteFileA", 4 },
    { 0x7139U, "DeleteFileW", 4 },
    { 0x713AU, "MoveFileA", 8 },
    { 0x713BU, "MoveFileW", 8 },
    { 0x713CU, "SetEndOfFile", 4 },
    { 0x713DU, "GetConsoleMode", 8 },
    { 0x713EU, "SetConsoleMode", 8 },
    { 0x713FU, "GetDiskFreeSpaceA", 20 },
    { 0x7140U, "GetDiskFreeSpaceW", 20 },
    { 0x7141U, "GetDiskFreeSpaceExA", 16 },
    { 0x7142U, "GetDiskFreeSpaceExW", 16 },
    { 0x7143U, "GetVolumeInformationA", 32 },
    { 0x7144U, "GetVolumeInformationW", 32 },
    { 0x7145U, "GetEnvironmentVariableA", 12 },
    { 0x7146U, "GetEnvironmentVariableW", 12 },
    { 0x7147U, "SetEnvironmentVariableA", 8 },
    { 0x7148U, "SetEnvironmentVariableW", 8 },
    { 0x7149U, "GetCurrentDirectoryA", 8 },
    { 0x714AU, "GetCurrentDirectoryW", 8 },
    { 0x714BU, "SetCurrentDirectoryA", 4 },
    { 0x714CU, "SetCurrentDirectoryW", 4 },
    { 0x714DU, "GetFileAttributesExA", 12 },
    { 0x714EU, "GetFileAttributesExW", 12 },
    { 0x714FU, "GetFullPathNameA", 16 },
    { 0x7150U, "GetFullPathNameW", 16 },
    { 0x7151U, "GetSystemTimeAsFileTime", 4 },
    { 0x7152U, "GetSystemTime", 4 },
    { 0x7153U, "GetLocalTime", 4 },
    { 0x7154U, "GetExitCodeProcess", 8 },
    { 0x7155U, "GetExitCodeThread", 8 },
    { 0x7156U, "GetProcessId", 4 },
    { 0x7157U, "GetThreadId", 4 },
    { 0x7158U, "GetModuleHandleExA", 12 },
    { 0x7159U, "GetModuleHandleExW", 12 },
    { 0x715AU, "MultiByteToWideChar", 24 },
    { 0x715BU, "WideCharToMultiByte", 32 },
    { 0x715CU, "GetACP", 0 },
    { 0x715DU, "GetOEMCP", 0 },
    { 0x715EU, "lstrlenA", 4 },
    { 0x715FU, "lstrlenW", 4 },
    { 0x7160U, "lstrcmpA", 8 },
    { 0x7161U, "lstrcmpW", 8 },
    { 0x7162U, "lstrcmpiA", 8 },
    { 0x7163U, "lstrcmpiW", 8 },
    { 0x7164U, "InitializeCriticalSection", 4 },
    { 0x7165U, "InitializeCriticalSectionAndSpinCount", 8 },
    { 0x7166U, "EnterCriticalSection", 4 },
    { 0x7167U, "TryEnterCriticalSection", 4 },
    { 0x7168U, "LeaveCriticalSection", 4 },
    { 0x7169U, "DeleteCriticalSection", 4 },
    { 0x716AU, "InterlockedIncrement", 4 },
    { 0x716BU, "InterlockedDecrement", 4 },
    { 0x716CU, "InterlockedExchange", 8 },
    { 0x716DU, "InterlockedCompareExchange", 12 },
    { 0x716EU, "TlsAlloc", 0 },
    { 0x716FU, "TlsFree", 4 },
    { 0x7170U, "TlsGetValue", 4 },
    { 0x7171U, "TlsSetValue", 8 },
    { 0x7172U, "CreateEventA", 16 },
    { 0x7173U, "CreateEventW", 16 },
    { 0x7174U, "SetEvent", 4 },
    { 0x7175U, "ResetEvent", 4 },
    { 0x7176U, "WaitForSingleObject", 8 },
    { 0x7177U, "FindFirstFileA", 8 },
    { 0x7178U, "FindFirstFileW", 8 },
    { 0x7179U, "FindNextFileA", 8 },
    { 0x717AU, "FindNextFileW", 8 },
    { 0x717BU, "FindClose", 4 },
    { 0x717CU, "SetErrorMode", 4 },
    { 0x717DU, "OutputDebugStringA", 4 },
    { 0x717EU, "OutputDebugStringW", 4 },
    { 0x717FU, "FormatMessageA", 28 },
    { 0x7180U, "FormatMessageW", 28 },
    { 0x7181U, "GetComputerNameA", 8 },
    { 0x7182U, "GetComputerNameW", 8 },
    { 0x7183U, "GetConsoleCP", 0 },
    { 0x7184U, "GetConsoleOutputCP", 0 },
    { 0x7185U, "SetConsoleCP", 4 },
    { 0x7186U, "SetConsoleOutputCP", 4 },
    { 0x7187U, "ReadConsoleA", 20 },
    { 0x7188U, "ReadConsoleW", 20 }
};

static const win32_api_t user32_ext_apis[] = {
    { WIN32_SC_REGISTERCLASSEXA, "RegisterClassExA", 4 },
    { WIN32_SC_REGISTERCLASSEXW, "RegisterClassExW", 4 },
    { WIN32_SC_UNREGISTERCLASSA, "UnregisterClassA", 8 },
    { WIN32_SC_UNREGISTERCLASSW, "UnregisterClassW", 8 },
    { WIN32_SC_GETMESSAGEA, "GetMessageA", 16 },
    { WIN32_SC_GETMESSAGEW, "GetMessageW", 16 },
    { WIN32_SC_PEEKMESSAGEA, "PeekMessageA", 20 },
    { WIN32_SC_PEEKMESSAGEW, "PeekMessageW", 20 },
    { WIN32_SC_TRANSLATEMESSAGE, "TranslateMessage", 4 },
    { WIN32_SC_DISPATCHMESSAGEA, "DispatchMessageA", 4 },
    { WIN32_SC_DISPATCHMESSAGEW, "DispatchMessageW", 4 },
    { WIN32_SC_POSTQUITMESSAGE, "PostQuitMessage", 4 },
    { WIN32_SC_POSTMESSAGEA, "PostMessageA", 16 },
    { WIN32_SC_POSTMESSAGEW, "PostMessageW", 16 },
    { WIN32_SC_SENDMESSAGEA, "SendMessageA", 16 },
    { WIN32_SC_SENDMESSAGEW, "SendMessageW", 16 },
    { WIN32_SC_GETWINDOWTEXTA, "GetWindowTextA", 12 },
    { WIN32_SC_GETWINDOWTEXTW, "GetWindowTextW", 12 },
    { WIN32_SC_GETWINDOWTEXTLENA, "GetWindowTextLengthA", 4 },
    { WIN32_SC_GETWINDOWTEXTLENW, "GetWindowTextLengthW", 4 },
    { WIN32_SC_ISWINDOW, "IsWindow", 4 },
    { WIN32_SC_ISWINDOWVISIBLE, "IsWindowVisible", 4 },
    { WIN32_SC_ENABLEWINDOW, "EnableWindow", 8 },
    { WIN32_SC_SETFOREGROUNDWINDOW, "SetForegroundWindow", 4 },
    { WIN32_SC_GETFOREGROUNDWINDOW, "GetForegroundWindow", 0 },
    { WIN32_SC_GETACTIVEWINDOW, "GetActiveWindow", 0 },
    { WIN32_SC_GETDESKTOPWINDOW, "GetDesktopWindow", 0 },
    { WIN32_SC_SETFOCUS, "SetFocus", 4 },
    { WIN32_SC_GETFOCUS, "GetFocus", 0 },
    { WIN32_SC_GETCURSORPOS, "GetCursorPos", 4 },
    { WIN32_SC_SETCURSORPOS, "SetCursorPos", 8 },
    { WIN32_SC_SHOWCURSOR, "ShowCursor", 4 },
    { WIN32_SC_GETKEYSTATE, "GetKeyState", 4 },
    { WIN32_SC_GETASYNCKEYSTATE, "GetAsyncKeyState", 4 },
    { WIN32_SC_LOADCURSORA, "LoadCursorA", 8 },
    { WIN32_SC_LOADCURSORW, "LoadCursorW", 8 },
    { WIN32_SC_LOADICONA, "LoadIconA", 8 },
    { WIN32_SC_LOADICONW, "LoadIconW", 8 },
    { WIN32_SC_SETTIMER, "SetTimer", 16 },
    { WIN32_SC_KILLTIMER, "KillTimer", 8 },
    { WIN32_SC_GETWINDOWLONGPTRA, "GetWindowLongPtrA", 8 },
    { WIN32_SC_GETWINDOWLONGPTRW, "GetWindowLongPtrW", 8 },
    { WIN32_SC_SETWINDOWLONGPTRA, "SetWindowLongPtrA", 12 },
    { WIN32_SC_SETWINDOWLONGPTRW, "SetWindowLongPtrW", 12 },
    { WIN32_SC_GETDLGITEM, "GetDlgItem", 8 },
    { 0x7080U, "GetWindowThreadProcessId", 8 },
    { 0x7081U, "GetClassNameA", 12 },
    { 0x7082U, "GetClassNameW", 12 },
    { 0x7083U, "SetWindowPos", 28 },
    { 0x7084U, "GetParent", 4 },
    { 0x7085U, "SetParent", 8 },
    { 0x7086U, "FindWindowA", 8 },
    { 0x7087U, "FindWindowW", 8 },
    { 0x7088U, "FindWindowExA", 16 },
    { 0x7089U, "FindWindowExW", 16 },
    { 0x708AU, "GetWindow", 8 },
    { 0x708BU, "IsChild", 8 },
    { 0x708CU, "GetTopWindow", 4 },
    { 0x708DU, "EnumWindows", 8 },
    { 0x708EU, "EnumChildWindows", 12 },
    { 0x708FU, "GetSystemMenu", 8 },
    { 0x7090U, "DrawMenuBar", 4 },
    { 0x7091U, "GetMenu", 4 },
    { 0x7092U, "EnableMenuItem", 12 },
    { 0x7093U, "CheckMenuItem", 12 },
    { 0x7094U, "LoadMenuA", 8 },
    { 0x7095U, "LoadMenuW", 8 },
    { 0x7096U, "CreateMenu", 0 },
    { 0x7097U, "DestroyMenu", 4 },
    { 0x7098U, "TrackPopupMenu", 28 },
    { 0x7099U, "SetMenu", 8 },
    { 0x709AU, "GetDlgItemTextA", 16 },
    { 0x709BU, "GetDlgItemTextW", 16 },
    { 0x709CU, "SetDlgItemTextA", 12 },
    { 0x709DU, "SetDlgItemTextW", 12 },
    { 0x709EU, "SendDlgItemMessageA", 20 },
    { 0x709FU, "SendDlgItemMessageW", 20 },
    { 0x70A0U, "MessageBeep", 4 },
    { 0x70A1U, "RegisterWindowMessageA", 4 },
    { 0x70A2U, "RegisterWindowMessageW", 4 },
    { 0x70A3U, "MapVirtualKeyA", 8 },
    { 0x70A4U, "MapVirtualKeyW", 8 },
    { 0x70A5U, "GetKeyboardState", 4 },
    { 0x70A6U, "ToUnicode", 24 },
    { 0x70A7U, "GetKeyNameTextA", 12 },
    { 0x70A8U, "GetKeyNameTextW", 12 },
    { 0x70A9U, "AdjustWindowRect", 12 },
    { 0x70AAU, "AdjustWindowRectEx", 16 },
    { 0x70ABU, "GetWindowPlacement", 8 },
    { 0x70ACU, "SetWindowPlacement", 8 },
    { 0x70ADU, "GetLastActivePopup", 4 },
    { 0x70AEU, "BringWindowToTop", 4 },
    { 0x70AFU, "GetAncestor", 8 }
};

static const win32_api_t shell32_apis[] = {
    { 0x7200U, "SHGetFolderPathA", 20 },
    { 0x7201U, "SHGetFolderPathW", 20 },
    { 0x7202U, "SHGetSpecialFolderPathA", 16 },
    { 0x7203U, "SHGetSpecialFolderPathW", 16 },
    { 0x7204U, "SHGetKnownFolderPath", 16 },
    { 0x7205U, "ShellExecuteA", 24 },
    { 0x7206U, "ShellExecuteW", 24 },
    { 0x7207U, "ShellExecuteExA", 4 },
    { 0x7208U, "ShellExecuteExW", 4 },
    { 0x7209U, "Shell_NotifyIconA", 8 },
    { 0x720AU, "Shell_NotifyIconW", 8 },
    { 0x720BU, "SHChangeNotify", 16 },
    { 0x720CU, "CommandLineToArgvW", 8 },
    { 0x720DU, "SHGetFileInfoA", 20 },
    { 0x720EU, "SHGetFileInfoW", 20 },
    { 0x720FU, "SHGetPathFromIDListA", 8 },
    { 0x7210U, "SHGetPathFromIDListW", 8 },
    { 0x7211U, "SHCreateDirectoryExA", 12 },
    { 0x7212U, "SHCreateDirectoryExW", 12 },
    { 0x7213U, "SHGetFolderLocation", 20 },
    { 0x7214U, "SHGetSpecialFolderLocation", 12 },
    { 0x7215U, "SHGetDesktopFolder", 4 },
    { 0x7216U, "SHParseDisplayName", 24 },
    { 0x7217U, "SHGetPathFromIDListEx", 12 },
    { 0x7218U, "SHFileOperationA", 4 },
    { 0x7219U, "SHFileOperationW", 4 },
    { 0x721AU, "SHOpenFolderAndSelectItems", 16 },
    { 0x721BU, "SHQueryRecycleBinA", 8 },
    { 0x721CU, "SHQueryRecycleBinW", 8 },
    { 0x721DU, "SHEmptyRecycleBinA", 12 },
    { 0x721EU, "SHEmptyRecycleBinW", 12 },
    { 0x721FU, "SHGetSettings", 8 },
    { 0x7220U, "SHCreateItemFromParsingName", 20 },
    { 0x7221U, "SHGetKnownFolderIDList", 16 },
    { 0x7222U, "SHGetStockIconInfo", 12 },
    { 0x7223U, "SHGetMalloc", 4 }
};

/* Appended after the older import tables to keep existing IAT slot indexes stable. */
static const win32_api_t console_apis[] = {
    { 0x7189U, "WriteConsoleA", 20 },
    { 0x718AU, "WriteConsoleW", 20 },
    { 0x718BU, "FlushConsoleInputBuffer", 4 }
};

static const win32_api_t unsupported_import_api = {
    0x7FFFU, "UnsupportedImportedWin32Api", 0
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

static bool guest_read_current(uint64_t address, void *buffer, size_t length)
{
    return win32_process.process_cr3 &&
           memory_read_address_space(win32_process.process_cr3,
                                     address, buffer, length);
}

static bool guest_write_current(uint64_t address, const void *buffer,
                                size_t length)
{
    return win32_process.process_cr3 &&
           memory_write_address_space(win32_process.process_cr3,
                                      address, buffer, length);
}

static bool guest_string_current(uint64_t address, bool wide,
                                 char *output, size_t capacity)
{
    if (!address || !output || capacity < 2U)
        return false;
    for (size_t i = 0; i + 1U < capacity; ++i) {
        if (wide) {
            uint16_t ch;
            if (!guest_read_current(address + i * 2U, &ch, sizeof(ch)))
                return false;
            if (!ch) {
                output[i] = '\0';
                return true;
            }
            output[i] = ch < 0x80U ? (char)ch : '?';
        } else {
            char ch;
            if (!guest_read_current(address + i, &ch, 1U))
                return false;
            if (!ch) {
                output[i] = '\0';
                return true;
            }
            output[i] = ch;
        }
    }
    output[capacity - 1U] = '\0';
    return false;
}

static bool guest_write_string(uint64_t address, bool wide,
                               const char *text, uint32_t capacity,
                               uint32_t *characters_written)
{
    if (characters_written)
        *characters_written = 0;
    if (!address || !text || capacity == 0)
        return false;
    uint32_t length = 0;
    while (text[length] && length + 1U < capacity)
        ++length;
    if (wide) {
        for (uint32_t i = 0; i <= length; ++i) {
            uint16_t ch = (uint8_t)text[i];
            if (!guest_write_current(address + (uint64_t)i * 2U,
                                     &ch, sizeof(ch)))
                return false;
        }
    } else if (!guest_write_current(address, text, length + 1U)) {
        return false;
    }
    if (characters_written)
        *characters_written = length;
    return true;
}

static uint64_t module_handle_for_name(const char *name)
{
    if (!name || !*name)
        return 0;
    if (string_equal_ci(name, "KERNEL32.DLL") ||
        string_equal_ci(name, "KERNELBASE.DLL")) return 0x60010000ULL;
    if (string_equal_ci(name, "USER32.DLL")) return 0x60020000ULL;
    if (string_equal_ci(name, "GDI32.DLL")) return 0x60030000ULL;
    if (string_equal_ci(name, "NTDLL.DLL")) return 0x60040000ULL;
    if (string_equal_ci(name, "SHELL32.DLL")) return 0x60050000ULL;
    return 0;
}

static const char *module_name_for_handle(uint64_t handle)
{
    switch ((uint32_t)handle) {
        case 0x60010000U: return "KERNEL32.DLL";
        case 0x60020000U: return "USER32.DLL";
        case 0x60030000U: return "GDI32.DLL";
        case 0x60040000U: return "NTDLL.DLL";
        case 0x60050000U: return "SHELL32.DLL";
        default: return NULL;
    }
}

static win32_file_handle_t *file_handle_from_value(uint64_t value)
{
    for (unsigned i = 0; i < WIN32_FILE_HANDLE_COUNT; ++i) {
        if (win32_file_handles[i].used &&
            win32_file_handles[i].handle == (uint32_t)value)
            return &win32_file_handles[i];
    }
    return NULL;
}

static bool parse_physical_drive_name(const char *path, unsigned *index)
{
    static const char prefix[] = "\\\\.\\PHYSICALDRIVE";
    size_t i = 0;
    if (!path || !index)
        return false;
    while (prefix[i]) {
        if (!path[i] || ascii_upper(path[i]) != prefix[i])
            return false;
        ++i;
    }
    if (path[i] < '0' || path[i] > '9')
        return false;
    unsigned value = 0;
    for (; path[i] >= '0' && path[i] <= '9'; ++i) {
        unsigned digit = (unsigned)(path[i] - '0');
        if (value > (UINT32_MAX - digit) / 10U)
            return false;
        value = value * 10U + digit;
    }
    if (path[i] != '\0')
        return false;
    *index = value;
    return true;
}

static uint64_t win32_open_physical_drive(uint64_t path_pointer,
                                         uint32_t desired_access,
                                         bool wide)
{
    char path[128];
    if (!guest_string_current(path_pointer, wide, path, sizeof(path))) {
        set_last_error(WIN32_ERROR_INVALID_PARAMETER);
        return UINT32_MAX;
    }
    unsigned index = 0;
    if (!parse_physical_drive_name(path, &index)) {
        set_last_error(WIN32_ERROR_FILE_NOT_FOUND);
        return UINT32_MAX;
    }
    block_device_t *device = block_get_device(index);
    if (!device) {
        set_last_error(WIN32_ERROR_INVALID_DRIVE);
        return UINT32_MAX;
    }
    bool wants_write = (desired_access & WIN32_GENERIC_WRITE) != 0;
    if (wants_write &&
        (!(device->flags & BLOCK_DEVICE_FLAG_TEST_MEDIA) ||
         !(device->flags & BLOCK_DEVICE_FLAG_WRITABLE) || !device->write)) {
        set_last_error(WIN32_ERROR_ACCESS_DENIED);
        return UINT32_MAX;
    }
    for (unsigned i = 0; i < WIN32_FILE_HANDLE_COUNT; ++i) {
        if (!win32_file_handles[i].used) {
            win32_file_handle_t *handle = &win32_file_handles[i];
            handle->used = true;
            handle->handle = WIN32_FILE_HANDLE_BASE + i;
            handle->device = device;
            handle->offset = 0;
            handle->writable = wants_write;
            set_last_error(0);
            return handle->handle;
        }
    }
    set_last_error(WIN32_ERROR_NOT_SUPPORTED);
    return UINT32_MAX;
}

static bool win32_disk_transfer(win32_file_handle_t *handle,
                                uint64_t guest_buffer, uint32_t length,
                                uint32_t *transferred, bool write)
{
    if (transferred)
        *transferred = 0;
    if (!handle || !handle->device || length > WIN32_MAX_IO_BYTES ||
        (write && (!handle->writable || !handle->device->write))) {
        set_last_error(write ? WIN32_ERROR_ACCESS_DENIED : WIN32_ERROR_INVALID_HANDLE);
        return false;
    }
    uint64_t total_bytes = handle->device->sector_count *
                           handle->device->sector_size;
    if (handle->offset > total_bytes || length > total_bytes - handle->offset) {
        set_last_error(WIN32_ERROR_INVALID_PARAMETER);
        return false;
    }

    uint32_t done = 0;
    while (done < length) {
        uint64_t absolute = handle->offset + done;
        uint64_t lba = absolute / BLOCK_SECTOR_SIZE;
        uint32_t in_sector = (uint32_t)(absolute % BLOCK_SECTOR_SIZE);
        uint32_t chunk = BLOCK_SECTOR_SIZE - in_sector;
        if (chunk > length - done)
            chunk = length - done;

        if (write && in_sector == 0 && chunk == BLOCK_SECTOR_SIZE) {
            if (!guest_read_current(guest_buffer + done,
                                    win32_raw_sector, BLOCK_SECTOR_SIZE) ||
                block_write(handle->device, lba, 1, win32_raw_sector) != 0) {
                set_last_error(WIN32_ERROR_NOACCESS);
                return false;
            }
        } else {
            if (block_read(handle->device, lba, 1, win32_raw_sector) != 0) {
                set_last_error(WIN32_ERROR_INVALID_HANDLE);
                return false;
            }
            if (write) {
                if (!guest_read_current(guest_buffer + done,
                                        win32_raw_sector + in_sector, chunk) ||
                    block_write(handle->device, lba, 1, win32_raw_sector) != 0) {
                    set_last_error(WIN32_ERROR_NOACCESS);
                    return false;
                }
            } else if (!guest_write_current(guest_buffer + done,
                                            win32_raw_sector + in_sector,
                                            chunk)) {
                set_last_error(WIN32_ERROR_NOACCESS);
                return false;
            }
        }
        done += chunk;
    }
    handle->offset += done;
    if (transferred)
        *transferred = done;
    set_last_error(0);
    return true;
}

static const char *known_folder_path(uint32_t csidl)
{
    switch (csidl & 0x7FFFU) {
        case 0x00: return "C:\\Users\\Luka\\Desktop";
        case 0x02: return "C:\\Users\\Luka\\AppData\\Roaming\\Microsoft\\Windows\\Start Menu\\Programs";
        case 0x05: return "C:\\Users\\Luka\\Documents";
        case 0x06: return "C:\\Users\\Luka\\Favorites";
        case 0x07: return "C:\\Users\\Luka\\AppData\\Roaming\\Microsoft\\Windows\\Start Menu\\Programs\\Startup";
        case 0x1A: return "C:\\Users\\Luka\\AppData\\Roaming";
        case 0x1C: return "C:\\Users\\Luka\\AppData\\Local";
        case 0x20: return "C:\\Users\\Luka\\AppData\\Local\\Microsoft\\Windows\\INetCache";
        case 0x21: return "C:\\Users\\Luka\\AppData\\Local\\Microsoft\\Windows\\INetCookies";
        case 0x22: return "C:\\Users\\Luka\\AppData\\Local\\Microsoft\\Windows\\History";
        case 0x23: return "C:\\ProgramData";
        case 0x24: return "C:\\Windows";
        case 0x25: return "C:\\Windows\\System32";
        case 0x26: return "C:\\Program Files";
        case 0x28: return "C:\\Users\\Luka";
        case 0x2B: return "C:\\Program Files\\Common Files";
        case 0x2E: return "C:\\Users\\Public\\Documents";
        default: return "C:\\Users\\Luka";
    }
}

static bool guest_write_le(uint64_t address, uint64_t value,
                           unsigned bytes)
{
    uint8_t encoded[8];
    if (bytes > sizeof(encoded))
        return false;
    for (unsigned i = 0; i < bytes; ++i)
        encoded[i] = (uint8_t)(value >> (i * 8U));
    return guest_write_current(address, encoded, bytes);
}

static size_t local_string_length(const char *text)
{
    size_t n = 0;
    while (text && text[n]) ++n;
    return n;
}

static uint64_t read_tsc(void)
{
    uint32_t lo, hi;
    __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
    return ((uint64_t)hi << 32) | lo;
}


#define API_COUNT(a) ((uint32_t)(sizeof(a) / sizeof((a)[0])))

static bool string_starts_ci(const char *value, const char *prefix)
{
    size_t i = 0;
    if (!value || !prefix)
        return false;
    while (prefix[i]) {
        if (!value[i] || ascii_upper(value[i]) != ascii_upper(prefix[i]))
            return false;
        ++i;
    }
    return true;
}

static int find_api_in_table(const win32_api_t *table, uint32_t count,
                             uint32_t base, const char *name,
                             uint32_t *id, uint32_t *slot)
{
    for (uint32_t i = 0; i < count; ++i) {
        if (string_equal_ci(name, table[i].name)) {
            *id = table[i].id;
            *slot = base + i;
            return 0;
        }
    }
    return -1;
}

static int resolve_builtin_api(const char *module, const char *name,
                               uint32_t *id, uint32_t *slot)
{
    const uint32_t kc = API_COUNT(kernel32_apis);
    const uint32_t uc = API_COUNT(user32_apis);
    const uint32_t gc = API_COUNT(gdi32_apis);
    const uint32_t nc = API_COUNT(ntdll_apis);
    const uint32_t kx = API_COUNT(kernel32_ext_apis);
    const uint32_t ux = API_COUNT(user32_ext_apis);
    const uint32_t sx = API_COUNT(shell32_apis);

    if (string_equal_ci(module, "KERNEL32.DLL") ||
        string_equal_ci(module, "KERNELBASE.DLL") ||
        string_starts_ci(module, "API-MS-WIN-CORE-")) {
        if (find_api_in_table(kernel32_apis, kc, 0, name, id, slot) == 0)
            return 0;
        if (find_api_in_table(kernel32_ext_apis, kx,
                              kc + uc + gc + nc, name, id, slot) == 0)
            return 0;
        return find_api_in_table(console_apis, API_COUNT(console_apis),
                                 kc + uc + gc + nc + kx + ux + sx,
                                 name, id, slot);
    }
    if (string_equal_ci(module, "USER32.DLL") ||
        string_starts_ci(module, "EXT-MS-WIN-NTUSER-")) {
        if (find_api_in_table(user32_apis, uc, kc, name, id, slot) == 0)
            return 0;
        return find_api_in_table(user32_ext_apis, ux,
                                 kc + uc + gc + nc + kx, name, id, slot);
    }
    if (string_equal_ci(module, "GDI32.DLL"))
        return find_api_in_table(gdi32_apis, gc, kc + uc, name, id, slot);
    if (string_equal_ci(module, "NTDLL.DLL"))
        return find_api_in_table(ntdll_apis, nc, kc + uc + gc, name, id, slot);
    if (string_equal_ci(module, "SHELL32.DLL"))
        return find_api_in_table(shell32_apis, API_COUNT(shell32_apis),
                                 kc + uc + gc + nc + kx + ux,
                                 name, id, slot);
    return -1;
}

static const win32_api_t *api_by_index(uint32_t index)
{
    const uint32_t kc = API_COUNT(kernel32_apis);
    const uint32_t uc = API_COUNT(user32_apis);
    const uint32_t gc = API_COUNT(gdi32_apis);
    const uint32_t nc = API_COUNT(ntdll_apis);
    const uint32_t kx = API_COUNT(kernel32_ext_apis);
    const uint32_t ux = API_COUNT(user32_ext_apis);
    const uint32_t sx = API_COUNT(shell32_apis);
    const uint32_t cx = API_COUNT(console_apis);

    if (index < kc) return &kernel32_apis[index];
    index -= kc;
    if (index < uc) return &user32_apis[index];
    index -= uc;
    if (index < gc) return &gdi32_apis[index];
    index -= gc;
    if (index < nc) return &ntdll_apis[index];
    index -= nc;
    if (index < kx) return &kernel32_ext_apis[index];
    index -= kx;
    if (index < ux) return &user32_ext_apis[index];
    index -= ux;
    if (index < sx) return &shell32_apis[index];
    index -= sx;
    if (index < cx) return &console_apis[index];
    index -= cx;
    if (index == 0) return &unsupported_import_api;
    return NULL;
}

static const win32_api_t *api_by_id(uint32_t id)
{
    for (uint32_t index = 0; index < PE_MAX_IMPORTS; ++index) {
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
    /* 384 slots x 32 bytes = three pages. The bridge is RX. */
    if (!map_zero_range(root, stub_base,
                        (uint64_t)PE_MAX_IMPORTS * 32U, false, true))
        return false;

    for (uint32_t index = 0; index < PE_MAX_IMPORTS; index++) {
        /* Reserve the final PE32 slot for the process-return thunk. */
        if (is_32bit && index == PE_WIN32_STARTUP_SLOT)
            break;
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

    if (is_32bit) {
        /*
         * PE32 entry points are entered with a process-return address. If the
         * entry point returns, route it through ExitProcess(EAX). This only
         * handles the entry-point RET case; a separate null indirect call must
         * be diagnosed from the IAT trace and fault-time stack/register dump.
         *
         * This thunk uses the normal INT 0x80 stdcall marshalling convention:
         *   push eax; push 0; mov eax, ExitProcess; int 0x80; ud2
         */
        uint8_t startup[PE_API_STUB_SIZE] = {
            0x50,                         /* push eax */
            0x6A, 0x00,                   /* push synthetic return address */
            0xB8, 0, 0, 0, 0,             /* mov eax, ExitProcess ID */
            0xCD, 0x80,                   /* int 0x80 */
            0x0F, 0x0B                    /* ud2: ExitProcess must not return */
        };
        put_u32(startup + 4, WIN32_SC_EXITPROCESS);
        uint64_t startup_address = stub_base +
            (uint64_t)PE_WIN32_STARTUP_SLOT * PE_API_STUB_SIZE;
        if (!memory_write_address_space(root, startup_address,
                                        startup, sizeof(startup)))
            return false;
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
    uint32_t resolved_imports = 0;
    for (uint32_t d = 0; d < descriptor_count; d++) {
        pe_import_descriptor_t descriptor;
        if (!image_read(root, image_base,
                        import_rva + d * sizeof(descriptor),
                        &descriptor, sizeof(descriptor)))
            return false;
        if (descriptor.name_rva == 0 && descriptor.first_thunk == 0) {
            if (is_32bit) {
                serial_print("PE32: import address table verified; imports=");
                serial_print_hex(resolved_imports);
                serial_print(" stub base=");
                serial_print_hex((uint32_t)stub_base);
                serial_print("\r\n");
            }
            return true;
        }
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
                uint32_t readback = 0;
                if (!image_write(root, image_base, (uint32_t)iat_slot,
                                 &stub32, sizeof(stub32)) ||
                    !image_read(root, image_base, (uint32_t)iat_slot,
                                &readback, sizeof(readback)) ||
                    readback != stub32)
                    return false;

                /* Log PE32 imports before Ring 3 entry. This is especially
                   useful when a 32-bit indirect call faults at EIP=0: it
                   proves the exact IAT cell and callable thunk address. */
                serial_print("PE32 IAT: ");
                serial_print(module);
                serial_print("!");
                serial_print(function_name);
                serial_print(" @ ");
                serial_print_hex((uint32_t)(image_base + iat_slot));
                serial_print(" -> ");
                serial_print_hex(readback);
                serial_print("\r\n");
            } else {
                uint64_t readback = 0;
                if (!image_write(root, image_base, (uint32_t)iat_slot,
                                 &stub, sizeof(stub)) ||
                    !image_read(root, image_base, (uint32_t)iat_slot,
                                &readback, sizeof(readback)) ||
                    readback != stub)
                    return false;
            }
            resolved_imports++;
        }
    }
    return false;
}

static bool map_peb_teb_and_stack(uint64_t root, uint64_t image_base,
                                  bool is_32bit, uint64_t startup_thunk,
                                  uint64_t *user_stack)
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

    /* The PE32 initial stack has a process-return address, so a returning
       entry point exits through ExitProcess rather than jumping to NULL. */
    *user_stack = is_32bit ? (stack_top - 0x40) : (stack_top - 0x108);
    if (is_32bit) {
        if (!startup_thunk || startup_thunk > UINT32_MAX)
            return false;
        uint32_t return_address = (uint32_t)startup_thunk;
        if (!memory_write_address_space(root, *user_stack,
                                        &return_address,
                                        sizeof(return_address)))
            return false;
    }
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

/*
 * Console output is streamed to the foreground terminal as it is written.
 * Keep a bounded copy for diagnostics, but never wait for process exit to
 * display stdout/stderr (the old behavior made interactive console programs
 * appear to produce no output).
 */
static void process_append_output(const char *data, size_t length)
{
    if (!data || !length)
        return;

    size_t copy = length;
    if (copy > sizeof(win32_process.output) - 1U - win32_process.output_length)
        copy = sizeof(win32_process.output) - 1U - win32_process.output_length;
    for (size_t i = 0; i < copy; ++i)
        win32_process.output[win32_process.output_length++] = data[i];
    win32_process.output[win32_process.output_length] = '\0';

    char display[256];
    size_t offset = 0;
    while (offset < length) {
        size_t chunk = length - offset;
        if (chunk >= sizeof(display))
            chunk = sizeof(display) - 1U;
        for (size_t i = 0; i < chunk; ++i)
            display[i] = data[offset + i];
        display[chunk] = '\0';
        exec_output_write(display);
        offset += chunk;
    }
}

static int win32_console_getchar(void)
{
    for (;;) {
        int ch = input_keyboard_getchar();
        if (ch >= 0)
            return ch;
        /* Both PS/2 and xHCI HID feed the common keyboard input queue. */
        xhci_poll();
        keyboard_ps2_poll();
        __asm__ volatile("pause");
    }
}

static bool win32_console_read(uint64_t guest_buffer, uint32_t capacity,
                               uint64_t guest_count_pointer, bool wide,
                               bool line_input)
{
    if (capacity > 65536U || (capacity && !guest_buffer)) {
        set_last_error(WIN32_ERROR_INVALID_PARAMETER);
        return false;
    }

    uint32_t count = 0;
    while (count < capacity) {
        int ch = win32_console_getchar();
        if (ch == '\r')
            ch = '\n';

        /* ENABLE_LINE_INPUT cooks Backspace before the caller sees the line. */
        if (line_input && (ch == '\b' || ch == 0x7F)) {
            if (count) {
                --count;
                if (win32_process.console_input_mode & 0x0004U) {
                    static const char erase[] = "\b \b";
                    serial_write(erase, sizeof(erase) - 1U);
                    process_append_output(erase, sizeof(erase) - 1U);
                }
            }
            continue;
        }

        if (wide) {
            uint16_t value = (uint16_t)(ch & 0x7F);
            if (!guest_write_current(guest_buffer + (uint64_t)count * 2U,
                                     &value, sizeof(value))) {
                set_last_error(WIN32_ERROR_NOACCESS);
                return false;
            }
        } else {
            uint8_t value = (uint8_t)ch;
            if (!guest_write_current(guest_buffer + count, &value, 1U)) {
                set_last_error(WIN32_ERROR_NOACCESS);
                return false;
            }
        }
        ++count;

        if (win32_process.console_input_mode & 0x0004U) { /* ENABLE_ECHO_INPUT */
            char echo[2] = { ch == '\n' ? '\n' : (char)ch, '\0' };
            serial_write(echo, 1U);
            process_append_output(echo, 1U);
        }
        if (line_input && ch == '\n')
            break;
    }

    if (guest_count_pointer &&
        !guest_write_le(guest_count_pointer, count, 4U)) {
        set_last_error(WIN32_ERROR_NOACCESS);
        return false;
    }
    set_last_error(0);
    return true;
}

static bool win32_console_write(uint64_t guest_handle, uint64_t guest_buffer,
                                uint32_t count, uint64_t guest_count_pointer,
                                bool wide)
{
    if ((guest_handle != 1U && guest_handle != 2U) ||
        count > WIN32_MAX_IO_BYTES || (count && !guest_buffer)) {
        set_last_error(WIN32_ERROR_INVALID_HANDLE);
        return false;
    }

    uint32_t written = 0;
    if (!wide) {
        char chunk[256];
        while (written < count) {
            uint32_t amount = count - written;
            if (amount > sizeof(chunk) - 1U)
                amount = sizeof(chunk) - 1U;
            if (!guest_read_current(guest_buffer + written, chunk, amount)) {
                set_last_error(WIN32_ERROR_NOACCESS);
                return false;
            }
            serial_write(chunk, amount);
            chunk[amount] = '\0';
            process_append_output(chunk, amount);
            written += amount;
        }
    } else {
        char utf8[256];
        size_t used = 0;
        for (uint32_t i = 0; i < count; ++i) {
            uint16_t ch = 0;
            uint32_t consumed_units = 1U;
            if (!guest_read_current(guest_buffer + (uint64_t)i * 2U,
                                    &ch, sizeof(ch))) {
                set_last_error(WIN32_ERROR_NOACCESS);
                return false;
            }
            uint32_t cp = ch;
            if (ch >= 0xD800U && ch <= 0xDBFFU && i + 1U < count) {
                uint16_t low = 0;
                if (!guest_read_current(guest_buffer + (uint64_t)(i + 1U) * 2U,
                                        &low, sizeof(low))) {
                    set_last_error(WIN32_ERROR_NOACCESS);
                    return false;
                }
                if (low >= 0xDC00U && low <= 0xDFFFU) {
                    cp = 0x10000U + (((uint32_t)ch - 0xD800U) << 10) +
                         ((uint32_t)low - 0xDC00U);
                    ++i;
                    consumed_units = 2U;
                } else {
                    cp = '?';
                }
            } else if (ch >= 0xDC00U && ch <= 0xDFFFU) {
                cp = '?';
            }

            uint8_t encoded[4];
            size_t n;
            if (cp < 0x80U) {
                encoded[0] = (uint8_t)cp; n = 1;
            } else if (cp < 0x800U) {
                encoded[0] = (uint8_t)(0xC0U | (cp >> 6));
                encoded[1] = (uint8_t)(0x80U | (cp & 0x3FU)); n = 2;
            } else if (cp < 0x10000U) {
                encoded[0] = (uint8_t)(0xE0U | (cp >> 12));
                encoded[1] = (uint8_t)(0x80U | ((cp >> 6) & 0x3FU));
                encoded[2] = (uint8_t)(0x80U | (cp & 0x3FU)); n = 3;
            } else {
                encoded[0] = (uint8_t)(0xF0U | (cp >> 18));
                encoded[1] = (uint8_t)(0x80U | ((cp >> 12) & 0x3FU));
                encoded[2] = (uint8_t)(0x80U | ((cp >> 6) & 0x3FU));
                encoded[3] = (uint8_t)(0x80U | (cp & 0x3FU)); n = 4;
            }
            if (used + n >= sizeof(utf8)) {
                serial_write(utf8, used);
                utf8[used] = '\0';
                process_append_output(utf8, used);
                used = 0;
            }
            for (size_t j = 0; j < n; ++j)
                utf8[used++] = (char)encoded[j];
            written += consumed_units;
        }
        if (used) {
            serial_write(utf8, used);
            utf8[used] = '\0';
            process_append_output(utf8, used);
        }
    }

    if (guest_count_pointer &&
        !guest_write_le(guest_count_pointer, written, 4U)) {
        set_last_error(WIN32_ERROR_NOACCESS);
        return false;
    }
    set_last_error(0);
    return true;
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
    uint64_t startup_thunk = is_32bit ?
        stub_base + (uint64_t)PE_WIN32_STARTUP_SLOT * PE_API_STUB_SIZE : 0;
    if (!map_peb_teb_and_stack(root, image_base, is_32bit,
                               startup_thunk, &user_stack))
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
    win32_process.console_input_mode = 0x0007U;  /* processed, line, echo */
    win32_process.console_output_mode = 0x0003U; /* processed, wrap-at-EOL */
    for (unsigned i = 0; i < WIN32_FILE_HANDLE_COUNT; ++i)
        win32_file_handles[i].used = false;
    win32_tls_allocated = 0;
    for (unsigned i = 0; i < WIN32_TLS_SLOTS; ++i)
        win32_tls_values[i] = 0;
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
        serial_print("PE32: entry EIP=");
        serial_print_hex((uint32_t)win32_process.entry_point);
        serial_print(" initial ESP=");
        serial_print_hex((uint32_t)win32_process.stack_top);
        serial_print(" return thunk=");
        serial_print_hex((uint32_t)startup_thunk);
        serial_print("\r\n");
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
            if (kind == -10)
                frame->rax = 3; /* STD_INPUT_HANDLE */
            else if (kind == -11)
                frame->rax = 1; /* STD_OUTPUT_HANDLE */
            else if (kind == -12)
                frame->rax = 2; /* STD_ERROR_HANDLE */
            else {
                set_last_error(WIN32_ERROR_INVALID_PARAMETER);
                frame->rax = 0;
            }
            break;
        }
        case WIN32_SC_WRITEFILE: {
            if (frame->r8 != 0) { /* Overlapped I/O requires an async scheduler. */
                set_last_error(WIN32_ERROR_NOT_SUPPORTED);
                frame->rax = 0;
                break;
            }
            if (frame->rdi == 1U || frame->rdi == 2U) {
                frame->rax = win32_console_write(frame->rdi, frame->rsi,
                                                  (uint32_t)frame->rdx,
                                                  frame->r10, false) ? 1U : 0U;
            } else {
                win32_file_handle_t *handle = file_handle_from_value(frame->rdi);
                uint32_t transferred = 0;
                if (!win32_disk_transfer(handle, frame->rsi,
                                         (uint32_t)frame->rdx,
                                         &transferred, true)) {
                    frame->rax = 0;
                } else if (frame->r10 &&
                           !guest_write_le(frame->r10, transferred, 4U)) {
                    set_last_error(WIN32_ERROR_NOACCESS);
                    frame->rax = 0;
                } else {
                    frame->rax = 1;
                }
            }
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

static int64_t win32_copy_guest_output(uint64_t address, const char *text,
                                       uint32_t capacity, bool wide)
{
    uint32_t written = 0;
    if (!guest_write_string(address, wide, text, capacity, &written)) {
        set_last_error(WIN32_ERROR_NOACCESS);
        return 0;
    }
    set_last_error(0);
    return written;
}

static int64_t win32_ioctl(win32_file_handle_t *handle,
                           uint32_t code, uint64_t out_pointer,
                           uint32_t out_size, uint64_t bytes_pointer)
{
    uint8_t out[256];
    uint32_t bytes = 0;
    for (unsigned i = 0; i < sizeof(out); ++i)
        out[i] = 0;
    if (!handle || !handle->device) {
        set_last_error(WIN32_ERROR_INVALID_HANDLE);
        return 0;
    }

    uint64_t disk_bytes = handle->device->sector_count *
                          handle->device->sector_size;
    switch (code) {
        case WIN32_IOCTL_DISK_GET_DRIVE_GEOMETRY: {
            /* DISK_GEOMETRY: LARGE_INTEGER, MEDIA_TYPE, tracks, sectors, size. */
            if (out_size < 24U) break;
            uint64_t cylinders = handle->device->sector_count / (255ULL * 63ULL);
            put_u64(out + 0, cylinders);
            put_u32(out + 8, 11U); /* RemovableMedia */
            put_u32(out + 12, 255U);
            put_u32(out + 16, 63U);
            put_u32(out + 20, handle->device->sector_size);
            bytes = 24U;
            break;
        }
        case WIN32_IOCTL_DISK_GET_LENGTH_INFO:
            if (out_size < 8U) break;
            put_u64(out, disk_bytes);
            bytes = 8U;
            break;
        case WIN32_IOCTL_STORAGE_GET_DEVICE_NUMBER:
            if (out_size < 12U) break;
            put_u32(out + 0, 7U); /* FILE_DEVICE_DISK */
            put_u32(out + 4, (uint32_t)(handle->device - block_get_device(0)));
            put_u32(out + 8, 0xFFFFFFFFU); /* whole disk, no partition */
            bytes = 12U;
            break;
        case WIN32_IOCTL_STORAGE_GET_HOTPLUG_INFO:
            if (out_size < 20U) break;
            put_u32(out + 0, 20U);
            put_u32(out + 4, 1U); /* media removable */
            put_u32(out + 8, 1U); /* hot-pluggable */
            put_u32(out + 12, 1U);
            put_u32(out + 16, 0U);
            bytes = 20U;
            break;
        case WIN32_IOCTL_DISK_IS_WRITABLE:
            if (handle->writable &&
                (handle->device->flags & BLOCK_DEVICE_FLAG_TEST_MEDIA)) {
                set_last_error(0);
                if (bytes_pointer)
                    (void)guest_write_le(bytes_pointer, 0, 4);
                return 1;
            }
            set_last_error(WIN32_ERROR_ACCESS_DENIED);
            return 0;
        case WIN32_IOCTL_STORAGE_QUERY_PROPERTY: {
            uint32_t property_id = 0;
            if (out_size < 8U) break;
            /* STORAGE_PROPERTY_QUERY.PropertyId is the first DWORD. */
            /* Query input is supplied by DeviceIoControl; handled by caller. */
            (void)property_id;
            /* Basic STORAGE_DEVICE_DESCRIPTOR for StorageDeviceProperty. */
            put_u32(out + 0, 36U);
            put_u32(out + 4, 36U);
            out[8] = 0;  /* DeviceType (disk is represented by the handle). */
            out[9] = 0;
            out[10] = 1; /* RemovableMedia */
            out[11] = 1; /* CommandQueueing */
            put_u32(out + 12, 36U);
            put_u32(out + 16, 36U + (uint32_t)local_string_length(handle->device->vendor) + 1U);
            put_u32(out + 20, 36U + (uint32_t)local_string_length(handle->device->vendor) + 1U +
                                  (uint32_t)local_string_length(handle->device->product) + 1U);
            put_u32(out + 24, 0U);
            put_u32(out + 28, 0U);
            put_u32(out + 32, 0U);
            uint32_t cursor = 36U;
            const char *strings[3] = { handle->device->vendor,
                                       handle->device->product,
                                       handle->device->revision };
            for (unsigned si = 0; si < 3; ++si) {
                const char *v = strings[si];
                while (*v && cursor + 1U < sizeof(out)) out[cursor++] = (uint8_t)*v++;
                if (cursor < sizeof(out)) out[cursor++] = 0;
            }
            bytes = cursor;
            if (bytes > out_size) bytes = out_size;
            break;
        }
        default:
            set_last_error(WIN32_ERROR_NOT_SUPPORTED);
            return 0;
    }

    if (!bytes) {
        set_last_error(WIN32_ERROR_INSUFFICIENT_BUFFER);
        return 0;
    }
    if (!out_pointer || !guest_write_current(out_pointer, out, bytes)) {
        set_last_error(WIN32_ERROR_NOACCESS);
        return 0;
    }
    if (bytes_pointer && !guest_write_le(bytes_pointer, bytes, 4)) {
        set_last_error(WIN32_ERROR_NOACCESS);
        return 0;
    }
    set_last_error(0);
    return 1;
}

static int64_t win32_shell_dispatch(uint32_t id, const uint64_t *a)
{
    bool wide = id == 0x7201U || id == 0x7203U || id == 0x7206U ||
                id == 0x7208U || id == 0x720AU || id == 0x720EU ||
                id == 0x7210U || id == 0x7212U;
    switch (id) {
        case 0x7200U: case 0x7201U: /* SHGetFolderPathA/W */
            if (!a[4] || !guest_write_string(a[4], wide,
                    known_folder_path((uint32_t)a[1]), 260, NULL)) {
                set_last_error(WIN32_ERROR_NOACCESS);
                return 0x8007000EU;
            }
            set_last_error(0);
            return 0; /* S_OK */
        case 0x7202U: case 0x7203U: /* SHGetSpecialFolderPathA/W */
            return guest_write_string(a[1], wide,
                       known_folder_path((uint32_t)a[2]), 260, NULL) ? 1 : 0;
        case 0x7204U: { /* SHGetKnownFolderPath(GUID, ..., PWSTR*) */
            const char *path = "C:\\Users\\Luka";
            uint64_t allocated = heap_allocate(520U);
            if (!allocated || !a[3]) return 0x8007000EU;
            if (!guest_write_string(allocated, true, path, 260, NULL) ||
                !guest_write_le(a[3], allocated, win32_process.is_32bit ? 4U : 8U))
                return 0x8007000EU;
            return 0;
        }
        case 0x7205U: case 0x7206U: /* ShellExecuteA/W is deliberately non-launching. */
            set_last_error(WIN32_ERROR_NOT_SUPPORTED);
            return 31; /* SE_ERR_NOASSOC */
        case 0x7207U: case 0x7208U: /* ShellExecuteEx */
            set_last_error(WIN32_ERROR_NOT_SUPPORTED);
            return 0;
        case 0x7209U: case 0x720AU: /* Shell_NotifyIcon */
            return 1; /* accepted; no tray area is exposed yet */
        case 0x720BU: /* SHChangeNotify is a void notification */
            return 0;
        case 0x720CU: /* CommandLineToArgvW not provided yet */
            set_last_error(WIN32_ERROR_NOT_SUPPORTED);
            return 0;
        case 0x720DU: case 0x720EU: /* SHGetFileInfo */
            set_last_error(WIN32_ERROR_NOT_SUPPORTED);
            return 0;
        case 0x720FU: case 0x7210U: /* PIDL path conversion */
            set_last_error(WIN32_ERROR_NOT_SUPPORTED);
            return 0;
        case 0x7211U: case 0x7212U: /* no writable Win32 filesystem namespace */
            set_last_error(WIN32_ERROR_NOT_SUPPORTED);
            return 3; /* ERROR_PATH_NOT_FOUND */
        default:
            set_last_error(WIN32_ERROR_NOT_SUPPORTED);
            return 0;
    }
}

static size_t win32_guest_string_length(uint64_t address, bool wide)
{
    size_t length = 0;
    if (!address) return 0;
    while (length < 4096U) {
        if (wide) {
            uint16_t ch = 0;
            if (!guest_read_current(address + length * 2U, &ch, 2U) || !ch)
                break;
        } else {
            uint8_t ch = 0;
            if (!guest_read_current(address + length, &ch, 1U) || !ch)
                break;
        }
        ++length;
    }
    return length;
}

static int32_t win32_compare_guest_strings(uint64_t left, uint64_t right,
                                           bool wide, bool ignore_case)
{
    for (size_t i = 0; i < 4096U; ++i) {
        uint32_t a = 0, b = 0;
        if (wide) {
            uint16_t av = 0, bv = 0;
            if (!guest_read_current(left + i * 2U, &av, 2U) ||
                !guest_read_current(right + i * 2U, &bv, 2U))
                return 0;
            a = av; b = bv;
        } else {
            uint8_t av = 0, bv = 0;
            if (!guest_read_current(left + i, &av, 1U) ||
                !guest_read_current(right + i, &bv, 1U))
                return 0;
            a = av; b = bv;
        }
        if (ignore_case) {
            if (a >= 'a' && a <= 'z') a -= 'a' - 'A';
            if (b >= 'a' && b <= 'z') b -= 'a' - 'A';
        }
        if (a != b) return a < b ? -1 : 1;
        if (!a) return 0;
    }
    return 0;
}

static bool win32_utf8_decode_one(const uint8_t *source, size_t length,
                                  size_t *consumed, uint32_t *codepoint)
{
    if (!source || !length || !consumed || !codepoint) return false;
    uint8_t c = source[0];
    if (c < 0x80U) { *consumed = 1; *codepoint = c; return true; }
    unsigned extra = c >= 0xF0U ? 3U : c >= 0xE0U ? 2U : c >= 0xC2U ? 1U : 0U;
    if (!extra || length < extra + 1U) return false;
    uint32_t value = c & (extra == 1 ? 0x1FU : extra == 2 ? 0x0FU : 0x07U);
    for (unsigned i = 1; i <= extra; ++i) {
        if ((source[i] & 0xC0U) != 0x80U) return false;
        value = (value << 6) | (source[i] & 0x3FU);
    }
    if ((extra == 1 && value < 0x80U) ||
        (extra == 2 && value < 0x800U) ||
        (extra == 3 && value < 0x10000U) ||
        value > 0x10FFFFU || (value >= 0xD800U && value <= 0xDFFFU))
        return false;
    *consumed = extra + 1U;
    *codepoint = value;
    return true;
}

static uint32_t win32_multibyte_to_wide(const uint64_t *a)
{
    uint32_t codepage = (uint32_t)a[0];
    int32_t input_length = (int32_t)a[3];
    if (!a[2] || input_length == 0 || input_length < -1 ||
        (codepage != WIN32_CP_ACP && codepage != WIN32_CP_UTF8)) {
        set_last_error(WIN32_ERROR_INVALID_PARAMETER);
        return 0;
    }
    uint8_t source[4096];
    size_t source_length = 0;
    if (input_length == -1) {
        while (source_length < sizeof(source)) {
            if (!guest_read_current(a[2] + source_length, &source[source_length], 1))
                return 0;
            if (source[source_length++] == 0) break;
        }
        if (!source_length || source[source_length - 1] != 0) return 0;
    } else {
        source_length = (size_t)input_length;
        if (source_length > sizeof(source) ||
            !guest_read_current(a[2], source, source_length)) return 0;
    }
    uint16_t output[4096];
    size_t in = 0, out = 0;
    while (in < source_length) {
        uint32_t cp = source[in];
        size_t consumed = 1;
        if (codepage == WIN32_CP_UTF8 && cp >= 0x80U &&
            !win32_utf8_decode_one(source + in, source_length - in, &consumed, &cp)) {
            set_last_error(WIN32_ERROR_INVALID_PARAMETER);
            return 0;
        }
        in += consumed;
        if (cp <= 0xFFFFU) {
            if (out >= 4096U) return 0;
            output[out++] = (uint16_t)cp;
        } else {
            if (out + 2U > 4096U) return 0;
            cp -= 0x10000U;
            output[out++] = (uint16_t)(0xD800U + (cp >> 10));
            output[out++] = (uint16_t)(0xDC00U + (cp & 0x3FFU));
        }
    }
    if (!a[4] || !a[5]) return (uint32_t)out;
    if (a[5] < out) { set_last_error(WIN32_ERROR_INSUFFICIENT_BUFFER); return 0; }
    if (!guest_write_current(a[4], output, out * sizeof(uint16_t))) return 0;
    set_last_error(0);
    return (uint32_t)out;
}

static uint32_t win32_wide_to_multibyte(const uint64_t *a)
{
    uint32_t codepage = (uint32_t)a[0];
    int32_t input_length = (int32_t)a[3];
    if (!a[2] || input_length == 0 || input_length < -1 ||
        (codepage != WIN32_CP_ACP && codepage != WIN32_CP_UTF8)) {
        set_last_error(WIN32_ERROR_INVALID_PARAMETER);
        return 0;
    }
    uint16_t source[4096];
    size_t source_length = 0;
    if (input_length == -1) {
        while (source_length < 4096U) {
            if (!guest_read_current(a[2] + source_length * 2U,
                                    &source[source_length], 2U)) return 0;
            if (source[source_length++] == 0) break;
        }
        if (!source_length || source[source_length - 1] != 0) return 0;
    } else {
        source_length = (size_t)input_length;
        if (source_length > 4096U ||
            !guest_read_current(a[2], source, source_length * 2U)) return 0;
    }
    /* Worst case: 4096 UTF-16 code units at three UTF-8 bytes each. */
    uint8_t output[12288];
    size_t out = 0;
    bool used_default = false;
    uint8_t default_char = '?';
    if (a[6] && codepage == WIN32_CP_ACP &&
        !guest_read_current(a[6], &default_char, 1U))
        return 0;
    for (size_t i = 0; i < source_length; ++i) {
        uint32_t cp = source[i];
        if (cp >= 0xD800U && cp <= 0xDBFFU && i + 1U < source_length &&
            source[i + 1U] >= 0xDC00U && source[i + 1U] <= 0xDFFFU) {
            cp = 0x10000U + ((cp - 0xD800U) << 10) + (source[++i] - 0xDC00U);
        }
        if (codepage == WIN32_CP_UTF8) {
            if (cp >= 0xD800U && cp <= 0xDFFFU) {
                set_last_error(WIN32_ERROR_INVALID_PARAMETER);
                return 0;
            }
            if (cp < 0x80U) output[out++] = (uint8_t)cp;
            else if (cp < 0x800U) {
                output[out++] = (uint8_t)(0xC0U | (cp >> 6));
                output[out++] = (uint8_t)(0x80U | (cp & 0x3FU));
            } else if (cp < 0x10000U) {
                output[out++] = (uint8_t)(0xE0U | (cp >> 12));
                output[out++] = (uint8_t)(0x80U | ((cp >> 6) & 0x3FU));
                output[out++] = (uint8_t)(0x80U | (cp & 0x3FU));
            } else {
                output[out++] = (uint8_t)(0xF0U | (cp >> 18));
                output[out++] = (uint8_t)(0x80U | ((cp >> 12) & 0x3FU));
                output[out++] = (uint8_t)(0x80U | ((cp >> 6) & 0x3FU));
                output[out++] = (uint8_t)(0x80U | (cp & 0x3FU));
            }
        } else {
            if (cp <= 0xFFU) output[out++] = (uint8_t)cp;
            else { output[out++] = default_char; used_default = true; }
        }
    }
    if (!a[4] || !a[5]) return (uint32_t)out;
    if (a[5] < out) { set_last_error(WIN32_ERROR_INSUFFICIENT_BUFFER); return 0; }
    if (!guest_write_current(a[4], output, out)) return 0;
    if (a[7]) {
        uint32_t used_default_value = used_default ? 1U : 0U;
        (void)guest_write_le(a[7], used_default_value, 4);
    }
    set_last_error(0);
    return (uint32_t)out;
}

static int64_t win32_kernel_dispatch(uint32_t id, const uint64_t *a)
{
    bool wide;
    char path[260];
    uint32_t done = 0;
    win32_file_handle_t *handle;
    switch (id) {
        case 0x7100U: return UINT64_MAX; /* pseudo process handle */
        case 0x7101U: return UINT64_MAX - 1U; /* pseudo thread handle */
        case 0x7102U: case 0x7103U: return 1U;
        case 0x7104U: case 0x7105U: {
            wide = id == 0x7105U;
            if (a[0] && a[0] != win32_process.image_base) return 0;
            if (a[2] == 0) return 0;
            return win32_copy_guest_output(a[1], "C:\\LUKAUTE\\APP.EXE",
                                           (uint32_t)a[2], wide);
        }
        case 0x7106U: case 0x7107U: return 0; /* immutable empty command line */
        case 0x7108U: case 0x7109U: { /* GetStartupInfoA/W */
            uint8_t info[104] = {0};
            uint32_t cb = win32_process.is_32bit ? 68U : 104U;
            put_u32(info, cb);
            if (win32_process.is_32bit) {
                put_u32(info + 56, 0U);
                put_u32(info + 60, 1U);
                put_u32(info + 64, 2U);
            } else {
                put_u64(info + 80, 0U);
                put_u64(info + 88, 1U);
                put_u64(info + 96, 2U);
            }
            if (!guest_write_current(a[0], info, cb)) return 0;
            return 0;
        }
        case 0x710AU: case 0x710BU: { /* SYSTEM_INFO */
            uint8_t info[48] = {0};
            uint16_t architecture = 9U; /* PROCESSOR_ARCHITECTURE_AMD64 */
            if (win32_process.is_32bit) architecture = 0U;
            info[0] = (uint8_t)architecture;
            info[1] = (uint8_t)(architecture >> 8);
            put_u32(info + 4, PAGE_SIZE);
            put_u64(info + 8, win32_process.is_32bit ? 0x10000ULL : 0x10000ULL);
            put_u64(info + 16, win32_process.is_32bit ? 0x7FFEFFFFULL : 0x00007FFFFFFEFFFFULL);
            put_u64(info + 24, 1U);
            put_u32(info + 32, 1U);
            put_u32(info + 36, 8664U);
            put_u32(info + 40, 65536U);
            if (!guest_write_current(a[0], info, win32_process.is_32bit ? 36U : 48U)) return 0;
            return 0;
        }
        case 0x710CU: { /* MEMORYSTATUSEX */
            uint8_t status[64] = {0};
            put_u32(status, 64U);
            put_u32(status + 4, 25U);
            put_u64(status + 8, 2ULL * 1024 * 1024 * 1024);
            put_u64(status + 16, 1536ULL * 1024 * 1024);
            put_u64(status + 24, 4ULL * 1024 * 1024 * 1024);
            put_u64(status + 32, 3ULL * 1024 * 1024 * 1024);
            put_u64(status + 40, 0x7FFFFFFFULL);
            put_u64(status + 48, 0x7FFFFFFFULL);
            put_u64(status + 56, 0);
            return guest_write_current(a[0], status, sizeof(status)) ? 1 : 0;
        }
        case 0x710DU: case 0x710EU:
            return id == 0x710DU ? (uint32_t)(read_tsc() / 1000000ULL) :
                                   (read_tsc() / 1000000ULL);
        case 0x710FU: case 0x7110U: {
            uint64_t value = id == 0x710FU ? read_tsc() : 1000000000ULL;
            return guest_write_current(a[0], &value, sizeof(value)) ? 1 : 0;
        }
        case 0x7111U: /* Sleep: the kernel currently has no scheduler/timer wait. */
            __asm__ volatile("pause");
            return 0;
        case 0x7112U: case 0x7113U: /* CreateFileA/W, physical disks only */
            return win32_open_physical_drive(a[0], (uint32_t)a[1], id == 0x7113U);
        case 0x7114U: { /* ReadFile: console stdin or a disk file handle. */
            if (a[0] == 3U) {
                if (a[4]) { set_last_error(WIN32_ERROR_INVALID_PARAMETER); return 0; }
                return win32_console_read(a[1], (uint32_t)a[2], a[3], false,
                    (win32_process.console_input_mode & 0x0002U) != 0) ? 1 : 0;
            }
            handle = file_handle_from_value(a[0]);
            if (!handle || a[4]) { set_last_error(WIN32_ERROR_INVALID_HANDLE); return 0; }
            if (!win32_disk_transfer(handle, a[1], (uint32_t)a[2], &done, false)) return 0;
            if (a[3] && !guest_write_le(a[3], done, 4)) return 0;
            return 1;
        }
        case 0x7115U: /* CloseHandle */
            handle = file_handle_from_value(a[0]);
            if (!handle) { set_last_error(WIN32_ERROR_INVALID_HANDLE); return 0; }
            handle->used = false;
            return 1;
        case 0x7116U: /* GetFileType */
            if (a[0] == 1U || a[0] == 2U || a[0] == 3U)
                return WIN32_FILE_TYPE_CHAR;
            return file_handle_from_value(a[0]) ? WIN32_FILE_TYPE_DISK : 0U;
        case 0x7117U: case 0x7118U: { /* GetFileSize[Ex] */
            handle = file_handle_from_value(a[0]);
            if (!handle) return UINT32_MAX;
            uint64_t size = handle->device->sector_count * handle->device->sector_size;
            if (id == 0x7118U) return guest_write_current(a[1], &size, 8) ? 1 : 0;
            if (a[1]) (void)guest_write_le(a[1], size >> 32, 4);
            return (uint32_t)size;
        }
        case 0x7119U: { /* SetFilePointer */
            int64_t distance = (int32_t)a[1];
            if (a[2]) {
                uint32_t high = 0;
                if (!guest_read_current(a[2], &high, 4)) return UINT32_MAX;
                distance |= (int64_t)(int32_t)high << 32;
            }
            handle = file_handle_from_value(a[0]);
            if (!handle) return UINT32_MAX;
            int64_t base = a[3] == WIN32_FILE_BEGIN ? 0 :
                           a[3] == WIN32_FILE_CURRENT ? (int64_t)handle->offset :
                           a[3] == WIN32_FILE_END ? (int64_t)(handle->device->sector_count * 512ULL) : -1;
            if (base < 0 || distance < -base || (uint64_t)(base + distance) >
                handle->device->sector_count * 512ULL) return UINT32_MAX;
            handle->offset = (uint64_t)(base + distance);
            return (uint32_t)handle->offset;
        }
        case 0x711AU: { /* SetFilePointerEx; x86 LARGE_INTEGER is two stack words. */
            int64_t distance = win32_process.is_32bit ?
                ((int64_t)(uint32_t)a[2] << 32) | (uint32_t)a[1] : (int64_t)a[1];
            uint64_t newptr = 0;
            handle = file_handle_from_value(a[0]);
            if (!handle) return 0;
            int method = (int)(win32_process.is_32bit ? a[4] : a[3]);
            int64_t base = method == WIN32_FILE_BEGIN ? 0 :
                           method == WIN32_FILE_CURRENT ? (int64_t)handle->offset :
                           method == WIN32_FILE_END ? (int64_t)(handle->device->sector_count * 512ULL) : -1;
            if (base < 0 || distance < -base || (uint64_t)(base + distance) >
                handle->device->sector_count * 512ULL) return 0;
            handle->offset = (uint64_t)(base + distance);
            newptr = handle->offset;
            uint64_t outp = win32_process.is_32bit ? a[3] : a[2];
            if (outp && !guest_write_current(outp, &newptr, 8)) return 0;
            return 1;
        }
        case 0x711BU: /* FlushFileBuffers */
            return file_handle_from_value(a[0]) ? 1 : 0;
        case 0x711CU: { /* DeviceIoControl */
            handle = file_handle_from_value(a[0]);
            if (!handle || a[7]) { set_last_error(WIN32_ERROR_INVALID_HANDLE); return 0; }
            if (a[1] && a[2] == WIN32_IOCTL_STORAGE_QUERY_PROPERTY) {
                uint32_t property = 0;
                if (!guest_read_current(a[1], &property, 4)) return 0;
                if (property != 0U) { set_last_error(WIN32_ERROR_NOT_SUPPORTED); return 0; }
            }
            return win32_ioctl(handle, (uint32_t)a[2], a[4],
                               (uint32_t)a[5], a[6]);
        }
        case 0x711DU: case 0x711EU: {
            wide = id == 0x711EU;
            if (!guest_string_current(a[0], wide, path, sizeof(path))) return 0;
            return path[0] == 'D' || path[0] == 'd' ? WIN32_DRIVE_REMOVABLE : 3U;
        }
        case 0x711FU: return 0x0CU; /* C: system namespace and D: removable test disk */
        case 0x7120U: case 0x7121U:
            return win32_copy_guest_output(a[1], "C:\\TEMP\\", (uint32_t)a[0], id == 0x7121U);
        case 0x7122U: case 0x7123U:
            return win32_copy_guest_output(a[0], "C:\\WINDOWS", (uint32_t)a[1], id == 0x7123U);
        case 0x7124U: case 0x7125U:
            return win32_copy_guest_output(a[0], "C:\\WINDOWS\\SYSTEM32", (uint32_t)a[1], id == 0x7125U);
        case 0x7126U: return 0x0A00000AU;
        case 0x7127U: return 0;
        case 0x7128U: /* HeapReAlloc: allocate a fresh region; old allocation remains valid. */
            return heap_allocate(a[2]);
        case 0x7129U: return (int64_t)-1; /* allocator does not track individual block sizes */
        case 0x712AU: return 1; /* pages are reclaimed only on process exit */
        case 0x712BU: set_last_error(WIN32_ERROR_NOT_SUPPORTED); return 0;
        case 0x712CU: case 0x712EU: return heap_allocate(a[1]);
        case 0x712DU: case 0x712FU: return 0;
        case 0x7130U: { /* GetProcAddress */
            const char *module = module_name_for_handle(a[0]);
            char name[PE_MAX_IMPORT_NAME];
            uint32_t api_id, slot;
            if (!module || !guest_string_current(a[1], false, name, sizeof(name)) ||
                resolve_builtin_api(module, name, &api_id, &slot) != 0) {
                set_last_error(WIN32_ERROR_NOT_SUPPORTED); return 0;
            }
            set_last_error(0);
            return win32_process.stub_base + (uint64_t)slot * 32U;
        }
        case 0x7131U: case 0x7132U: {
            if (!guest_string_current(a[0], id == 0x7132U, path, sizeof(path))) return 0;
            uint64_t module = module_handle_for_name(path);
            if (!module) set_last_error(WIN32_ERROR_FILE_NOT_FOUND);
            return module;
        }
        case 0x7133U: return module_name_for_handle(a[0]) ? 1 : 0;
        case 0x7134U: case 0x7135U:
            if (!guest_string_current(a[0], id == 0x7135U, path, sizeof(path))) return UINT32_MAX;
            return 0x80U; /* FILE_ATTRIBUTE_NORMAL for virtual namespace */
        case 0x7136U: case 0x7137U: case 0x7138U: case 0x7139U:
        case 0x713AU: case 0x713BU:
            set_last_error(WIN32_ERROR_NOT_SUPPORTED); return 0;
        case 0x713CU: set_last_error(WIN32_ERROR_ACCESS_DENIED); return 0;
        case 0x713DU: { /* GetConsoleMode */
            uint32_t mode;
            if (a[0] == 3U) mode = win32_process.console_input_mode;
            else if (a[0] == 1U || a[0] == 2U) mode = win32_process.console_output_mode;
            else { set_last_error(WIN32_ERROR_INVALID_HANDLE); return 0; }
            return guest_write_le(a[1], mode, 4U) ? 1 : 0;
        }
        case 0x713EU: { /* SetConsoleMode */
            if (a[0] == 3U) win32_process.console_input_mode = (uint32_t)a[1];
            else if (a[0] == 1U || a[0] == 2U)
                win32_process.console_output_mode = (uint32_t)a[1];
            else { set_last_error(WIN32_ERROR_INVALID_HANDLE); return 0; }
            set_last_error(0);
            return 1;
        }
        case 0x713FU: case 0x7140U: { /* raw media allocation geometry */
            if (a[1]) (void)guest_write_le(a[1], 1U, 4);
            if (a[2]) (void)guest_write_le(a[2], BLOCK_SECTOR_SIZE, 4);
            if (a[3]) (void)guest_write_le(a[3], 63U, 4);
            if (a[4]) (void)guest_write_le(a[4], 255U, 4);
            return 1;
        }
        case 0x7141U: case 0x7142U: {
            uint64_t bytes = 0;
            if (a[0]) {
                if (!guest_string_current(a[0], id == 0x7142U, path, sizeof(path))) return 0;
            }
            handle = file_handle_from_value(0);
            (void)handle;
            bytes = 128ULL * 1024ULL * 1024ULL;
            if (a[1]) (void)guest_write_current(a[1], &bytes, 8);
            if (a[2]) (void)guest_write_current(a[2], &bytes, 8);
            if (a[3]) (void)guest_write_current(a[3], &bytes, 8);
            return 1;
        }
        case 0x7143U: case 0x7144U:
            set_last_error(WIN32_ERROR_NOT_SUPPORTED); return 0;
        case 0x7145U: case 0x7146U: {
            wide = id == 0x7146U;
            if (!guest_string_current(a[0], wide, path, sizeof(path))) return 0;
            const char *value = string_equal_ci(path, "TEMP") || string_equal_ci(path, "TMP") ?
                                "C:\\TEMP" : string_equal_ci(path, "USERPROFILE") ?
                                "C:\\Users\\Luka" : "";
            if (!*value) return 0;
            int64_t length = win32_copy_guest_output(a[1], value, (uint32_t)a[2], wide);
            return length < 0 ? 0 : length + 1;
        }
        case 0x7147U: case 0x7148U: return 1;
        case 0x7149U: case 0x714AU:
            return win32_copy_guest_output(a[1], "C:\\LukaUTE", (uint32_t)a[0], id == 0x714AU);
        case 0x714BU: case 0x714CU: return 1;
        case 0x714DU: case 0x714EU:
        case 0x714FU: case 0x7150U:
            set_last_error(WIN32_ERROR_NOT_SUPPORTED); return 0;
        case 0x7151U: case 0x7152U: case 0x7153U:
            set_last_error(WIN32_ERROR_NOT_SUPPORTED); return 0;
        case 0x7154U: case 0x7155U: { /* process/thread exit-code queries */
            if ((uint32_t)a[0] != UINT32_MAX &&
                (uint32_t)a[0] != UINT32_MAX - 1U) {
                set_last_error(WIN32_ERROR_INVALID_HANDLE);
                return 0;
            }
            uint32_t code = win32_process.active ? 259U :
                            (uint32_t)win32_process.exit_status;
            return a[1] && guest_write_le(a[1], code, 4U) ? 1 : 0;
        }
        case 0x7156U: return (uint32_t)a[0] == UINT32_MAX ? 1U : 0U;
        case 0x7157U: return (uint32_t)a[0] == UINT32_MAX - 1U ? 1U : 0U;
        case 0x7158U: case 0x7159U: { /* GetModuleHandleExA/W */
            bool is_wide = id == 0x7159U;
            char module[PE_MAX_IMPORT_NAME];
            uint64_t module_handle = 0;
            if (!a[1]) module_handle = 0x60010000ULL;
            else if (guest_string_current(a[1], is_wide, module, sizeof(module)))
                module_handle = module_handle_for_name(module);
            if (!module_handle || !a[2] ||
                !guest_write_le(a[2], module_handle,
                                win32_process.is_32bit ? 4U : 8U)) {
                set_last_error(WIN32_ERROR_INVALID_PARAMETER);
                return 0;
            }
            return 1;
        }
        case 0x715AU: return win32_multibyte_to_wide(a);
        case 0x715BU: return win32_wide_to_multibyte(a);
        case 0x715CU: case 0x715DU: return 1252U;
        case 0x715EU: case 0x715FU:
            return (int64_t)win32_guest_string_length(a[0], id == 0x715FU);
        case 0x7160U: case 0x7161U: case 0x7162U: case 0x7163U:
            return win32_compare_guest_strings(a[0], a[1],
                id == 0x7161U || id == 0x7163U,
                id == 0x7162U || id == 0x7163U);
        case 0x7164U: case 0x7165U: { /* single-thread CRITICAL_SECTION */
            uint8_t zero[40] = {0};
            uint32_t lock_count = UINT32_MAX;
            uint32_t lock_offset = win32_process.is_32bit ? 4U : 8U;
            size_t size = win32_process.is_32bit ? 24U : 40U;
            if (!guest_write_current(a[0], zero, size)) return 0;
            return guest_write_le(a[0] + lock_offset, lock_count, 4U) ? 1 : 0;
        }
        case 0x7166U: case 0x7167U: { /* Enter/TryEnterCriticalSection */
            uint32_t lock_offset = win32_process.is_32bit ? 4U : 8U;
            uint32_t recursion_offset = lock_offset + 4U;
            uint32_t owner_offset = win32_process.is_32bit ? 12U : 16U;
            (void)guest_write_le(a[0] + lock_offset, 0U, 4U);
            (void)guest_write_le(a[0] + recursion_offset, 1U, 4U);
            (void)guest_write_le(a[0] + owner_offset, 1U,
                                 win32_process.is_32bit ? 4U : 8U);
            return id == 0x7167U ? 1 : 0;
        }
        case 0x7168U: case 0x7169U: { /* Leave/DeleteCriticalSection */
            uint32_t lock_offset = win32_process.is_32bit ? 4U : 8U;
            uint32_t recursion_offset = lock_offset + 4U;
            uint32_t owner_offset = win32_process.is_32bit ? 12U : 16U;
            (void)guest_write_le(a[0] + lock_offset, UINT32_MAX, 4U);
            (void)guest_write_le(a[0] + recursion_offset, 0U, 4U);
            (void)guest_write_le(a[0] + owner_offset, 0U,
                                 win32_process.is_32bit ? 4U : 8U);
            return 0;
        }
        case 0x716AU: case 0x716BU: case 0x716CU: case 0x716DU: {
            uint32_t old = 0;
            if (!guest_read_current(a[0], &old, 4U)) return 0;
            uint32_t value = old;
            if (id == 0x716AU) value = old + 1U;
            else if (id == 0x716BU) value = old - 1U;
            else if (id == 0x716CU) value = (uint32_t)a[1];
            else if (old == (uint32_t)a[2]) value = (uint32_t)a[1];
            if ((id != 0x716DU || old == (uint32_t)a[2]) &&
                !guest_write_le(a[0], value, 4U)) return 0;
            return id == 0x716AU || id == 0x716BU || id == 0x716CU ?
                   (int32_t)value : (int32_t)old;
        }
        case 0x716EU: { /* TlsAlloc */
            for (unsigned i = 0; i < WIN32_TLS_SLOTS; ++i) {
                uint64_t bit = 1ULL << i;
                if (!(win32_tls_allocated & bit)) {
                    win32_tls_allocated |= bit;
                    win32_tls_values[i] = 0;
                    return i;
                }
            }
            set_last_error(WIN32_ERROR_NOT_ENOUGH_MEMORY);
            return UINT32_MAX;
        }
        case 0x716FU: {
            unsigned index = (unsigned)a[0];
            if (index >= WIN32_TLS_SLOTS ||
                !(win32_tls_allocated & (1ULL << index))) return 0;
            win32_tls_allocated &= ~(1ULL << index);
            win32_tls_values[index] = 0;
            return 1;
        }
        case 0x7170U: {
            unsigned index = (unsigned)a[0];
            if (index >= WIN32_TLS_SLOTS ||
                !(win32_tls_allocated & (1ULL << index))) {
                set_last_error(WIN32_ERROR_INVALID_PARAMETER);
                return 0;
            }
            set_last_error(0);
            return win32_tls_values[index];
        }
        case 0x7171U: {
            unsigned index = (unsigned)a[0];
            if (index >= WIN32_TLS_SLOTS ||
                !(win32_tls_allocated & (1ULL << index))) {
                set_last_error(WIN32_ERROR_INVALID_PARAMETER);
                return 0;
            }
            win32_tls_values[index] = a[1];
            return 1;
        }
        case 0x7183U: case 0x7184U: return 65001U;
        case 0x7185U: case 0x7186U:
            if (a[0] == 65001U || a[0] == 1252U) return 1;
            set_last_error(WIN32_ERROR_INVALID_PARAMETER);
            return 0;
        case 0x7187U: /* ReadConsoleA */
            if (a[0] != 3U || a[4]) { set_last_error(WIN32_ERROR_INVALID_HANDLE); return 0; }
            return win32_console_read(a[1], (uint32_t)a[2], a[3], false, true) ? 1 : 0;
        case 0x7188U: /* ReadConsoleW */
            if (a[0] != 3U || a[4]) { set_last_error(WIN32_ERROR_INVALID_HANDLE); return 0; }
            return win32_console_read(a[1], (uint32_t)a[2], a[3], true, true) ? 1 : 0;
        case 0x7189U: /* WriteConsoleA */
            if (a[4]) { set_last_error(WIN32_ERROR_INVALID_PARAMETER); return 0; }
            return win32_console_write(a[0], a[1], (uint32_t)a[2], a[3], false) ? 1 : 0;
        case 0x718AU: /* WriteConsoleW */
            if (a[4]) { set_last_error(WIN32_ERROR_INVALID_PARAMETER); return 0; }
            return win32_console_write(a[0], a[1], (uint32_t)a[2], a[3], true) ? 1 : 0;
        case 0x718BU: /* FlushConsoleInputBuffer: no unread cooked queue is retained. */
            if (a[0] != 3U) { set_last_error(WIN32_ERROR_INVALID_HANDLE); return 0; }
            set_last_error(0);
            return 1;
        case 0x717DU: case 0x717EU: { /* OutputDebugStringA/W */
            char debug_text[256];
            if (guest_string_current(a[0], id == 0x717EU,
                                     debug_text, sizeof(debug_text)))
                serial_print(debug_text);
            return 0;
        }
        case 0x7181U: case 0x7182U: { /* GetComputerNameA/W */
            const char *name = "LUKAUTE";
            uint32_t length = 7U;
            if (!a[0] || !a[1] ||
                !guest_read_current(a[1], &done, 4U)) return 0;
            if (done < length + 1U) {
                (void)guest_write_le(a[1], length + 1U, 4U);
                set_last_error(WIN32_ERROR_INSUFFICIENT_BUFFER);
                return 0;
            }
            if (!guest_write_string(a[0], id == 0x7182U, name, done, NULL) ||
                !guest_write_le(a[1], length, 4U)) return 0;
            return 1;
        }
        case 0x7172U: case 0x7173U: case 0x7174U: case 0x7175U:
        case 0x7176U: case 0x7177U: case 0x7178U: case 0x7179U:
        case 0x717AU: case 0x717BU: case 0x717CU:
        case 0x717FU: case 0x7180U:
            set_last_error(WIN32_ERROR_NOT_SUPPORTED);
            return 0;
        default:
            set_last_error(WIN32_ERROR_NOT_SUPPORTED);
            return 0;
    }
}

static bool win32_is_gui_api(uint32_t id)
{
    return (id >= 0x7020U && id <= 0x7035U) ||
           (id >= 0x7040U && id <= 0x704BU) ||
           (id >= 0x7050U && id <= 0x707CU) ||
           (id >= 0x7080U && id <= 0x70AFU);
}

static int64_t win32_api_dispatch(uint32_t id, const uint64_t *args)
{
    if (id >= 0x7080U && id <= 0x70AFU &&
        !(id >= 0x7080U && id <= 0x708CU) &&
        id != 0x70ADU && id != 0x70AEU && id != 0x70AFU) {
        set_last_error(WIN32_ERROR_NOT_SUPPORTED);
        return 0;
    }
    if (win32_is_gui_api(id))
        return win32_gui_dispatch(id, args, win32_process.is_32bit,
                                  win32_process.process_cr3);

    if (id >= 0x7001U && id <= 0x7013U) {
        linux_syscall_frame_t frame = {0};
        frame.rax = id;
        frame.rdi = args[0]; frame.rsi = args[1];
        frame.rdx = args[2]; frame.r10 = args[3]; frame.r8 = args[4];
        /* GetModuleHandleW shares the legacy process-handle path. */
        if (id == WIN32_SC_GETMODULE || id == WIN32_SC_GETMODULEW) {
            if (args[0]) {
                char module_name[PE_MAX_IMPORT_NAME];
                if (!guest_string_current(args[0], id == WIN32_SC_GETMODULEW,
                                           module_name, sizeof(module_name)))
                    return 0;
                return module_handle_for_name(module_name);
            }
        }
        int64_t exited = win32_syscall_dispatch(&frame);
        return exited ? exited : (int64_t)frame.rax;
    }

    if (id >= 0x7200U && id <= 0x7223U)
        return win32_shell_dispatch(id, args);
    if (id >= 0x7100U && id <= 0x718BU)
        return win32_kernel_dispatch(id, args);
    if (id >= 0x7080U && id <= 0x70AFU) {
        set_last_error(WIN32_ERROR_NOT_SUPPORTED);
        return 0;
    }

    set_last_error(WIN32_ERROR_NOT_SUPPORTED);
    return 0;
}

/*
 * All Win32 imports share this ABI marshaller. PE32 stdcall parameters are
 * copied from [ESP+4]; Win64 parameters 1-4 arrive in RCX/RDX/R8/R9 (the
 * thunk maps these to the common saved registers) and parameters 5+ are read
 * from the caller's home-space-adjusted stack at RSP+56.
 */
int64_t win32_syscall_dispatch_user(linux_syscall_frame_t *frame,
                                    uint64_t user_stack_pointer)
{
    if (!frame || !win32_process.active)
        return 0;
    const win32_api_t *api = api_by_id((uint32_t)frame->rax);
    if (!api) {
        set_last_error(WIN32_ERROR_NOT_SUPPORTED);
        frame->rax = 0;
        return 0;
    }

    uint64_t args[WIN32_GUI_MAX_ARGS] = {0};
    unsigned count = api->x86_stack_bytes / sizeof(uint32_t);
    if (!win32_process.is_32bit && api->id == 0x711AU)
        count = 4U; /* Win64 LARGE_INTEGER and pointer are each one argument. */
    if (count > WIN32_GUI_MAX_ARGS) {
        set_last_error(WIN32_ERROR_INVALID_PARAMETER);
        frame->rax = 0;
        return 0;
    }

    if (win32_process.is_32bit) {
        uint32_t stack_args[WIN32_GUI_MAX_ARGS] = {0};
        if (user_stack_pointer > UINT32_MAX - sizeof(uint32_t) ||
            (uint64_t)count * sizeof(uint32_t) >
                UINT32_MAX - (user_stack_pointer + sizeof(uint32_t)) ||
            (count && !memory_read_address_space(win32_process.process_cr3,
                user_stack_pointer + sizeof(uint32_t), stack_args,
                count * sizeof(uint32_t)))) {
            set_last_error(WIN32_ERROR_NOACCESS);
            frame->rax = 0;
            return 0;
        }
        for (unsigned i = 0; i < count; ++i)
            args[i] = stack_args[i];
    } else {
        if (count > 0) args[0] = frame->rdi;
        if (count > 1) args[1] = frame->rsi;
        if (count > 2) args[2] = frame->rdx;
        if (count > 3) args[3] = frame->r10;
        if (count > 4) {
            unsigned extra_count = count - 4U;
            uint64_t extra[WIN32_GUI_MAX_ARGS - 4U] = {0};
            uint64_t stack_args_address = user_stack_pointer + 56U;
            if (!user_stack_pointer || stack_args_address < user_stack_pointer ||
                !memory_read_address_space(win32_process.process_cr3,
                    stack_args_address, extra, extra_count * sizeof(uint64_t))) {
                set_last_error(WIN32_ERROR_NOACCESS);
                frame->rax = 0;
                return 0;
            }
            for (unsigned i = 0; i < extra_count; ++i)
                args[i + 4U] = extra[i];
        }
    }

    int64_t result = win32_api_dispatch((uint32_t)frame->rax, args);
    frame->rax = (uint64_t)result;
    return result == 1 && !win32_process.active ? 1 : 0;
}

