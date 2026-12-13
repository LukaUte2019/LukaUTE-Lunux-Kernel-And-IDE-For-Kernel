# LukaUTE framebuffer boot log console

The kernel's shared `serial_print()` function now mirrors messages to both COM1
and the Limine framebuffer.

## Implementation

- `kernel/serial.c`: unified serial output and framebuffer log mirroring.
- `kernel/framebuffer.c`: circular 18-line console buffer and on-screen renderer.
- `include/framebuffer.h`: console API declarations.
- `kernel/main.c`: uses the shared serial driver instead of a private COM1 copy.
- `gui/desktop.c`: redraws the console overlay after desktop repaint so diagnostics
  remain visible during mouse movement and other desktop redraws.

Early messages are buffered before the framebuffer is initialized, then drawn
when `framebuffer_init()` receives the Limine framebuffer. The on-screen panel
shows the latest 18 log lines. COM1 remains available for QEMU serial output or
an external UART adapter.

## Build

```bash
sudo apt update
sudo apt install build-essential xorriso
make clean
make
make iso
```

This build was checked with `make clean && make -j2`; ISO creation requires
`xorriso` on the build machine.
