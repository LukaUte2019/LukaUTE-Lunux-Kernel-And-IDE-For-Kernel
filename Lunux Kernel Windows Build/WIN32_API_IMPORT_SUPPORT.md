# LukaUTE Win32 API import compatibility

## Scope

This change expands the kernel-generated PE import bridge. It does **not** implement the complete Windows API or load the original Windows DLL files. PE imports are resolved to 32-byte kernel ABI thunks, which call the LukaUTE implementation in Ring 0.

The resolver currently recognizes 316 named API entries across these tables:

| Import table | Names |
|---|---:|
| KERNEL32 / KERNELBASE / selected `API-MS-WIN-CORE-*` aliases | 148 |
| USER32 / selected `EXT-MS-WIN-NTUSER-*` aliases | 115 |
| GDI32 | 12 |
| NTDLL | 5 |
| SHELL32 | 36 |
| **Total table entries** | **316** |

The PE import stub region has 384 slots (three pages), so the current tables fit without changing the previously assigned base API slot numbers.

## Implemented behavior

### KERNEL32 / KERNELBASE

The following have usable, limited implementations:

- Process/thread pseudo handles and IDs, exit-code queries, module handles, module file name and startup/system information.
- `GetLastError` / `SetLastError`, `GetVersion`, debugger-present query, tick count and performance-counter queries.
- Process heap allocation/free basics, `VirtualAlloc` and limited `VirtualFree` behavior.
- `MultiByteToWideChar` and `WideCharToMultiByte` for UTF-8 and a simplified CP_ACP mapping; common `lstrlenA/W` and `lstrcmpA/W` functions.
- TLS slots, single-thread critical-section structure operations, and single-thread interlocked operations.
- Debug-string output and computer-name queries.
- Physical-disk `CreateFileA/W`, `ReadFile`, `WriteFile`, `CloseHandle`, file-size/pointer queries and a limited `DeviceIoControl` set.
- Basic drive type, logical-drive mask, console mode/code-page and directory-name responses.

Important restrictions:

- `CreateFileA/W` currently opens `\\.\PhysicalDriveN`, not ordinary files or general Win32 device paths.
- Disk writes are allowed only for block devices marked `BLOCK_DEVICE_FLAG_TEST_MEDIA`, writable, and with a write callback. QEMU virtual disks identified as QEMU/VIRTUAL media receive that test-media flag. Other disks are read-only through this Win32 path.
- The allocator does not implement Windows heap semantics in full. Some heap calls allocate fresh regions and do not track/free individual allocations.
- Critical sections, Interlocked functions, and TLS are single-process/single-thread approximations. There is no Windows thread scheduler yet.
- The ACP conversion is simplified and is not a complete Windows-1252/NLS implementation.

### USER32

In addition to the initial desktop/window/GDI bridge, these APIs now have behavior:

- `GetWindowThreadProcessId`
- `GetClassNameA/W`
- `SetWindowPos`
- `GetParent`, `SetParent`, `IsChild`, `GetAncestor`
- `FindWindowA/W`, `FindWindowExA/W`
- `GetWindow`, `GetTopWindow`
- `GetLastActivePopup`, `BringWindowToTop`

The native LukaUTE window manager backs window creation, geometry, visibility, titles, basic paint handles, simple GDI drawing and message-box display.

Window hierarchy is currently logical: parent/child handles are tracked, but there is no full Windows child-window clipping, non-client layout, owner relationship, or z-order compatibility.

### SHELL32

Usable special-folder functions:

- `SHGetFolderPathA/W`
- `SHGetSpecialFolderPathA/W`
- `SHGetKnownFolderPath`

These return LukaUTE's synthetic `C:\Users\Luka` folder namespace. This is not a complete Windows filesystem or shell namespace.

### GDI32 and NTDLL

GDI32 provides basic drawing operations such as text, rectangles, lines, color and a small set of brushes/pens. NTDLL exposes a very small subset of process/heap entry points. Neither library is a general implementation of the corresponding Windows DLL.

## Recognized import is not the same as implemented API

Many names are present so the loader can identify the import and return a defined `ERROR_NOT_SUPPORTED` result where an implementation is not available. Examples include event waits, file search, ordinary filesystem mutation, broad menu/dialog APIs, shell file operations, and several window-management calls.

Unknown imported names and unsupported import modules are rejected during PE import resolution. The kernel does not silently bind arbitrary unknown functions to a generic success stub.

## Still missing for ordinary Windows applications

A substantially broader compatibility runtime is required for general desktop programs:

- Ring-3 `WNDPROC` callback invocation and a real per-thread Win32 message queue. Current `GetMessage` behavior is a test stub; input is not yet delivered as full `WM_*` messages.
- Windows threads, scheduler integration, events, mutexes, condition waits, APCs and thread-local teardown.
- Complete `USER32`, GDI, menus, common controls, dialogs, clipboard, accessibility and DPI/window-style behavior.
- General Win32 filesystem paths, file creation/deletion/rename, directory enumeration, file sharing/locking and filesystem metadata.
- `SETUPAPI.DLL`, `ADVAPI32.DLL`, `COMCTL32.DLL`, `COMDLG32.DLL`, `OLE32.DLL`, UCRT/MSVCRT and the many additional libraries imported by real applications.
- Broad `NTDLL`/NT object-manager, registry, security-token and device-stack semantics.
- PE delay imports, forwarded exports, broad ordinal imports, dynamic linker behavior and full loader initialization/TLS callbacks.

## Rufus 4.16 status

**Rufus is not yet supported.** In particular, its device-discovery and formatting workflow depends on SetupAPI device-interface enumeration, registry/configuration APIs, common controls, filesystem support, and many storage/disk IOCTLs that LukaUTE does not yet implement. The existing disk IOCTL subset and raw-disk handle path are only a foundation for isolated test-media experiments.

Do not use real disks to test Windows disk utilities. Use a disposable QEMU `usb.img` and keep the test-media write gate enabled.

## Tests performed

The host-side PE loader tests now verify both PE32 and PE32+ GUI/console import loading, USER32 class-name/process-id/window hierarchy/position APIs, SHELL32 special-folder resolution, UTF-8 conversion output at the 12 KiB maximum bound, TLS operations, and the existing GDI text path.

The kernel was rebuilt and all six host test targets passed:

- FAT32
- Input
- Binary format dispatch
- Linux ELF loader
- PE32/PE32+ loader and API bridge
- PS/2 mouse packet decoder

These are host-side tests and simulated user-entry tests. No QEMU boot/runtime test was performed in this environment.
