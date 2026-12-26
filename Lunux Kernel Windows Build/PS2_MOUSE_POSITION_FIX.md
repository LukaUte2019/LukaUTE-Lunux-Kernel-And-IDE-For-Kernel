> **Current build instructions:** this document contains historical GNU Make commands. The Linux Makefile has been removed. Use `README-WINDOWS.md` and run ` .\build.ps1 ` to build the ISO, ` .\test.ps1 ` for host tests, or ` .\clean.ps1 ` to clean outputs.

LukaUTE PS/2 mouse position fix
================================

Fixes included
--------------
- Decode X/Y as signed 9-bit two's-complement values using the sign bits in
  the first packet byte. The previous `(int8_t)` conversion misread movement
  values in the -255..-128 range.
- Convert PS/2 Y (positive is up) to GUI screen Y (positive is down).
- Give PS/2 its own pointer-source button state so PS/2 clicks do not interfere
  with a USB mouse or touchpad.
- Use 1:1 PS/2 pointer movement scaling; USB/touchpad sensitivity is unchanged.
- Explicitly select PS/2 1:1 scaling after Set Defaults.
- Initialize and update `MouseState.x/y` from the actual clamped GUI cursor
  position instead of a hard-coded 400x300 position and an unbounded delta sum.

Test
----
Run:
    make clean
    make
    make test-ps2-mouse
    make test-input
    make test-fat32
    make test-binfmt
    make test-elf-loader
    make test-pe-loader

QEMU
----
Use the `pc` machine model to expose the emulated i8042 controller:

    qemu-system-x86_64 -machine pc -m 2G -cdrom LukaUTE.iso -boot d \
      -device ps2-mouse -serial stdio -no-reboot -no-shutdown

Expected initialization message:
    PS/2: Mouse initialized; streaming enabled ...

Move the mouse slowly in all four directions, then test the screen edges and
left/right/middle buttons. A real QEMU runtime test is still required on the
user's host; host packet-decoder tests do not emulate the i8042 hardware.
