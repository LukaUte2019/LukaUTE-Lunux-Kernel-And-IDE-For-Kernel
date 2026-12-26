> **Current build instructions:** this document contains historical GNU Make commands. The Linux Makefile has been removed. Use `README-WINDOWS.md` and run ` .\build.ps1 ` to build the ISO, ` .\test.ps1 ` for host tests, or ` .\clean.ps1 ` to clean outputs.

# LukaUTE framebuffer boot log console

The kernel's shared `serial_print()` function now mirrors messages to both COM1
and the Limine framebuffer.

## Implementation

- `kernel/serial.c`: unified serial output and framebuffer log mirroring.
- `kernel/framebuffer.c`: circular log buffer and right-side panel renderer.
- `include/framebuffer.h`: console API declarations.
- `kernel/main.c`: uses the shared serial driver instead of a private COM1 copy.
- `gui/desktop.c`: redraws the log sidebar after desktop repaint so diagnostics
  remain visible during mouse movement and other desktop redraws.

Early messages are buffered before the framebuffer is initialized, then drawn
when `framebuffer_init()` receives the Limine framebuffer. The on-screen log is
a full-height panel on the right. Long messages wrap to the panel width, and the
newest messages that fit vertically are shown. The main desktop remains on the
left. `kernel/main.c` re-enables the log after the startup LNX program hides it,
so xHCI diagnostics are visible during USB initialization. COM1 remains
available for QEMU serial output or an external UART adapter.

## Build

```bash
sudo apt update
sudo apt install build-essential xorriso
make clean
make
make iso
```

The kernel build and both host tests (`make test-input` and
`make test-fat32`) were checked after the right-sidebar change. ISO creation
requires `xorriso` on the build machine.
