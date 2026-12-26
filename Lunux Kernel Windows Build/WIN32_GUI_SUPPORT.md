> **Current build instructions:** this document contains historical GNU Make commands. The Linux Makefile has been removed. Use `README-WINDOWS.md` and run ` .\build.ps1 ` to build the ISO, ` .\test.ps1 ` for host tests, or ` .\clean.ps1 ` to clean outputs.

# LukaUTE Win32 GUI compatibility subset

LukaUTE accepts Windows PE32 (i386) and PE32+ (AMD64) GUI subsystem images
(`Subsystem = 2`) as well as console images (`Subsystem = 3`). GUI API imports
are resolved to built-in per-process stubs and dispatched to the native
LukaUTE desktop/window manager.

## Supported USER32 imports

`RegisterClassA/W` (registration placeholder), `CreateWindowExA/W`,
`ShowWindow`, `UpdateWindow`, `GetDC`, `ReleaseDC`, `InvalidateRect`,
`GetClientRect`, `GetWindowRect`, `DestroyWindow`, `SetWindowTextA/W`,
`DefWindowProcA/W` (placeholder return), `MessageBoxA/W`, `BeginPaint`,
`EndPaint`, `GetSystemMetrics`, and `FillRect`.

## Supported GDI32 imports

`TextOutA/W`, `Rectangle`, `MoveToEx`, `LineTo`, `SetTextColor`, `SetBkColor`,
`SetBkMode`, `CreateSolidBrush`, `CreatePen`, `SelectObject`, and `DeleteObject`.

The bridge translates guest handles to native LukaUTE windows and device
contexts. Text and simple shapes are drawn through the native canvas. The
current UTF-16 conversion only preserves ASCII and substitutes `?` for other
characters.

## Demo binaries

Build with:

```sh
make windows-demo
make test-pe-loader
```

The generated demos are `programs/windows-gui-x86.exe` (PE32) and
`programs/windows-gui-x64.exe` (PE32+). Each imports `CreateWindowExA`, `GetDC`,
`ReleaseDC`, `TextOutA`, and `ExitProcess`; the host tests verify their import
tables and simulate the corresponding window/drawing API sequence. The ISO
target copies both samples into `/boot/`.

## Not yet implemented

This is not a general Windows desktop environment. There is no `WNDPROC` callback
into Ring 3, no `GetMessage`/`PeekMessage`/`DispatchMessage` queue, no keyboard or
mouse event delivery to guest apps, no `RegisterClassEx`, common controls,
menus, dialog/resource loader, full GDI/DirectX/COM stack, or standard MSVCRT/
UCRT startup. `RegisterClassA/W` and `DefWindowProcA/W` are placeholder
implementations. Conventional interactive Windows GUI applications will not
work until user-mode callback delivery and the message loop are implemented.

The host tests do not execute the sample machine code and are not a substitute
for a QEMU or hardware boot test.

## Expanded API bridge

The kernel's import tables and current USER32/KERNEL32/SHELL32 implementation
status are documented in [WIN32_API_IMPORT_SUPPORT.md](WIN32_API_IMPORT_SUPPORT.md).
That document distinguishes names that resolve at PE load time from functions
whose behavior is implemented. This remains a partial compatibility runtime;
it is not full Win32 or Rufus compatibility.
