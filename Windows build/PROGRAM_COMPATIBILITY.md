> **Current build instructions:** this document contains historical GNU Make commands. The Linux Makefile has been removed. Use `README-WINDOWS.md` and run ` .\build.ps1 ` to build the ISO, ` .\test.ps1 ` for host tests, or ` .\clean.ps1 ` to clean outputs.

# LukaUTE Linux and Windows program compatibility

## Implemented in this build

The kernel now has a first protected user-process path shared by x86-64 Linux
ELF and Windows PE32+ (x86-64) / PE32 (x86) console and limited GUI programs:

- x86-64 GDT, 64-bit TSS, IDT exception stubs, and Ring 3 entry using
  `iretq`. Native 64-bit calls use the `SYSCALL` entry; PE32 calls use a
  DPL3 `INT 0x80` gate that enters the 64-bit kernel from compatibility mode.
- Separate user page-table roots. The kernel/HHDM upper half is shared and each
  process starts with an empty lower user half.
- User mappings carry U/S, writable, and NX permissions. NX support is enabled
  through `IA32_EFER.NXE`.
- A synchronous, single-process execution model: the kernel switches to the
  process page table, enters Ring 3, and returns to the launcher after the
  program exits. This is not a scheduler or a multi-process OS yet.
- Existing LukaUTE `.lnx` bytecode applications remain supported.

## Linux x86-64 support

`kernel/elf.c` loads static x86-64 ELF64 `ET_EXEC` files. It maps `PT_LOAD`
segments, zero-initializes BSS, checks that the entry point is inside an
executable segment, creates a minimal initial stack, and enters Ring 3.

The Linux syscall ABI currently supports:

- `write(1, buffer, length)` and `write(2, buffer, length)` for console output.
- `exit(status)` and `exit_group(status)`.

`programs/linux-hello.elf` is a static no-libc test executable that calls only
`write` and `exit`. It is a real ELF64 file, not LukaUTE bytecode.

### Linux limitations

This is not general Linux userspace compatibility. It rejects `ET_DYN`/PIE and
any ELF with `PT_INTERP`; there is no relocation loader or dynamic linker. The
syscall table does not yet include `read`, `openat`, `close`, `brk`, `mmap`,
`munmap`, `fstat`, `arch_prctl`, `ioctl`, signal handling, or thread/process
creation. There is no glibc or musl runtime, TLS, scheduler, robust process
teardown, or full Linux initial stack/auxiliary vector. Only the included
no-libc demonstration is known to match the implemented ABI.

## Windows PE32+ x86-64 support

`kernel/pe.c` loads PE32+ AMD64 console and Windows GUI subsystem EXEs at their preferred `ImageBase`.
It maps headers and sections, checks that the entry point belongs to an
executable section, resolves supported named imports to built-in user-mode
API stubs, creates minimal PEB64/TEB64 pages, points `GS.base` at the TEB, and
enters the process in 64-bit Ring 3.

## Windows PE32 x86 support

PE32 (`IMAGE_FILE_MACHINE_I386` + `PE32` optional-header magic) executables run
in IA-32e 32-bit compatibility mode; they do not require switching the kernel
out of long mode. The kernel now has a 32-bit user code descriptor and a
compatibility-mode `iretq` entry path. System calls from a PE32 API bridge enter
the same 64-bit kernel dispatcher through the DPL3 `INT 0x80` interrupt gate.
The CPU saves the original 32-bit ESP in the interrupt frame, and the kernel
copies the declared `stdcall` arguments from the PE32 user stack before
calling the common API dispatcher. The interrupt returns with `iretq` to the
32-bit compatibility code segment.

The PE32 loader maps 32-bit RVAs and 4-byte import thunks below 4 GiB, creates
basic PEB32/TEB32 pages, sets `FS.base` to the TEB, and uses 32-bit `stdcall`
API stubs. The built-in API set is shared with PE32+:

| Module | Imported API subset |
|---|---|
| `KERNEL32.DLL` / `KERNELBASE.DLL` | `GetStdHandle`, `WriteFile`, `ExitProcess`, `GetLastError`, `SetLastError`, `GetModuleHandleA/W` (NULL module only), `GetProcessHeap`, `HeapAlloc`, `HeapFree`, `VirtualAlloc` (reserve+commit, read/write only) |
| `NTDLL.DLL` | `RtlGetCurrentPeb`, `RtlExitUserProcess`, `NtTerminateProcess`, `RtlAllocateHeap`, `RtlFreeHeap` |

The 64-bit API bridge maps the Win64 register calling convention to the kernel
dispatch ABI. The 32-bit bridge uses only valid x86 instructions (`mov eax`,
`int 0x80`, and `ret imm16`); the kernel reads the x86 stack arguments, maps
them to the same internal ABI, and the stub performs `stdcall` stack cleanup. `WriteFile`
supports the fake console handles returned by `GetStdHandle`. `ExitProcess`
returns control to LukaUTE. The small heap is a bump allocator; freeing memory
does not reclaim pages before process exit.

`programs/windows-hello.exe` is a generated PE32+ console demonstration;
`programs/windows-hello-x86.exe` is a generated PE32 console demonstration.
Both import `GetStdHandle`, `WriteFile`, and `ExitProcess` from `KERNEL32.dll`.
The host PE loader test runs both images through their respective mapping,
import-resolution, PEB/TEB, API-dispatch, and simulated process-exit paths.

## Windows GUI support (PE32 and PE32+)

The PE loader accepts both Windows subsystem values used here:

- `IMAGE_SUBSYSTEM_WINDOWS_GUI` (2)
- `IMAGE_SUBSYSTEM_WINDOWS_CUI` (3)

`kernel/win32_gui.c` implements a small built-in `USER32.DLL` / `GDI32.DLL`
compatibility bridge. Imported APIs are resolved to kernel-provided user-mode
stubs and forwarded to LukaUTE's existing desktop and window/canvas code.

| Module | Implemented API subset |
|---|---|
| `USER32.DLL` | `RegisterClassA/W` (acceptance stub), `CreateWindowExA/W`, `ShowWindow`, `UpdateWindow`, `GetDC`, `ReleaseDC`, `InvalidateRect`, `GetClientRect`, `GetWindowRect`, `DestroyWindow`, `SetWindowTextA/W`, `DefWindowProcA/W` (default-result stub), `MessageBoxA/W`, `BeginPaint`, `EndPaint`, `GetSystemMetrics`, `FillRect` |
| `GDI32.DLL` | `TextOutA/W`, `Rectangle`, `MoveToEx`, `LineTo`, `SetTextColor`, `SetBkColor`, `SetBkMode`, `CreateSolidBrush`, `CreatePen`, `SelectObject`, `DeleteObject` |

The bridge maps guest `HWND`, `HDC`, brush, and pen handles to native LukaUTE
window-manager objects. `CreateWindowExA/W` creates a desktop window;
`ShowWindow` / `UpdateWindow` refresh visibility and drawing; basic GDI calls
render text, lines, and rectangles into the native window canvas. `MessageBoxA/W`
creates a simple native message window. `FillRect` is provided through the
USER32 import table. ANSI strings are copied into bounded kernel buffers; the
current wide-string conversion supports ASCII characters and substitutes `?`
for non-ASCII UTF-16 code points.

Two no-CRT test images are included:

- `programs/windows-gui-x86.exe`: PE32 GUI application importing
  `KERNEL32!ExitProcess`, `USER32!CreateWindowExA`, `USER32!GetDC`,
  `USER32!ReleaseDC`, and `GDI32!TextOutA`.
- `programs/windows-gui-x64.exe`: the same scenario using PE32+ AMD64.

The host test loads both GUI subsystem images, verifies the USER32/GDI32 import
address tables, and host-simulates window creation, GDI text drawing, device
context release, and process exit for both calling conventions.

### GUI limitations

This is an initial GUI API subset, not a complete Win32 desktop environment.
`RegisterClassA/W` currently accepts registration but does not store or invoke a
real guest `WNDPROC`; `DefWindowProcA/W` is only a placeholder. There is no
`GetMessage` / `PeekMessage` / `DispatchMessage` message loop, no keyboard or
mouse message delivery into guest windows, and no Ring 3 callback mechanism for
window procedures. `RegisterClassEx`, common controls, menus, dialogs/resources,
clipboard, fonts/bitmaps, extensive GDI, Direct2D, Direct3D, and COM are not
implemented. Consequently, simple PE GUI programs that create a window and draw
through the supported direct APIs are the current target; most conventional
interactive Windows desktop applications still will not run correctly.

### Windows limitations

This is not full Win32 or NT compatibility. Both loaders require a page-aligned
preferred image base and section RVAs and do not apply base relocations. Imports
must be by name from the listed built-in module subsets; ordinal imports and
other DLLs are rejected. The kernel does not map real `kernel32.dll`,
`kernelbase.dll`, `ntdll.dll`, `user32.dll`, or `gdi32.dll` images, and it does
not build the normal PEB loader lists or process-parameters structures.

There is no MSVCRT/UCRT, C/C++ runtime startup, `GetProcAddress`, real Windows
file handles, full heap manager, thread-local storage, threads, synchronization,
exceptions/SEH, registry, networking, services, or full Win32 GUI message and
callback system. The PEB/TEB objects are only minimal structures. The included
hand-written, no-CRT console and GUI demos are matched to the implemented API
surface; arbitrary off-the-shelf Windows applications are not yet supported.

## Build and test

On a Linux build host with GCC/binutils and Python 3:

```sh
make clean
make -j2 all
make linux-demo windows-demo
make test-fat32 test-input test-binfmt test-elf-loader test-pe-loader
```

The host tests validate parsing/mapping and simulate the Ring 3 entry and
syscall/API dispatch, including PE32 argument extraction from a 32-bit user
stack and PE32/PE32+ USER32/GDI32 GUI calls. They do not execute the guest
machine-code instructions and are not a
substitute for a hardware or QEMU boot test. The ISO target also requires the Limine binary tooling and `xorriso`:

```sh
make iso
```

For a device test, copy `programs/linux-hello.elf`, the Windows console demos,
and/or `programs/windows-gui-x86.exe` / `programs/windows-gui-x64.exe` to the
FAT32 USB drive, boot LukaUTE, open the File
Manager, browse to `/mnt/usb`, and launch the executable. User-mode output is
sent to the serial log and mirrored to the framebuffer after the process exits.

## Next compatibility milestones

1. Recover cleanly from user page faults and invalid syscalls; reclaim all
   process pages and reset per-process state.
2. Add Linux file descriptors and the basic file/memory syscalls, followed by
   `ET_DYN` relocation and an ELF interpreter/dynamic linker.
3. Add a real GUI message queue and safe Ring 3 WNDPROC callback delivery;
   implement `GetMessage`, `TranslateMessage`, `DispatchMessage`, and
   `RegisterClassEx` before expanding interactive GUI app support.
4. Add PE base relocations, proper loader data/process parameters, real DLL
   images, CRT startup, and a broader tested Win32/NT API set for PE32/PE32+.
5. Add interrupt delivery, scheduling, threads, TLS, synchronization and
   device-backed file I/O before attempting general-purpose applications.
