> **Current build instructions:** this document contains historical GNU Make commands. The Linux Makefile has been removed. Use `README-WINDOWS.md` and run ` .\build.ps1 ` to build the ISO, ` .\test.ps1 ` for host tests, or ` .\clean.ps1 ` to clean outputs.

LukaUTE PS/2 mouse and USB hub status
=====================================

PS/2 mouse
----------
The kernel initializes the i8042 auxiliary port during boot and polls
three-byte PS/2 mouse packets in the main kernel loop. The decoder handles the
signed 9-bit X/Y values (including the sign bits in packet byte 0), rejects
overflowed packets, and converts PS/2 +Y=up into framebuffer +Y=down. PS/2 has
its own pointer-button source and uses 1:1 motion scaling; cursor position is
read back after clamping so MouseState remains aligned with the visible cursor.
The shared pointer handler still provides cursor movement, clicks, window drag,
and normalized input events.

Initialization includes:
- i8042 controller self-test and auxiliary-port test;
- enabling the auxiliary clock;
- disabling IRQ12 because this kernel currently polls and has no IRQ12 handler;
- mouse reset (ACK + BAT + device ID);
- Set Defaults and Enable Data Reporting.

The driver handles a standard three-byte PS/2 packet. Wheel/extra buttons are
not enabled yet. A machine with no i8042 (common on some newer UEFI systems)
will log a PS/2 initialization failure and continue; USB HID is independent.

QEMU test
---------
For QEMU, use a machine model that exposes the emulated i8042 (for example
`-machine pc` or a q35 configuration with the PS/2 controller enabled). Attach
a PS/2 mouse with `-device ps2-mouse`. A typical test command is:

  qemu-system-x86_64 -machine pc -m 2G -cdrom LukaUTE.iso -boot d \
    -device ps2-mouse -serial stdio

Look for:
  PS/2: Initializing i8042 auxiliary mouse...
  PS/2: Mouse initialized; streaming enabled ...

Then move and click the mouse in the QEMU window.

USB hubs — implemented in source; hardware validation pending
---------------------------------------------------------------
The xHCI driver now recognizes USB Hub class devices, reads USB2/SuperSpeed
Hub Descriptors, configures the xHCI Hub Slot Context, powers and resets
external-hub downstream ports, and recursively enumerates their devices.

Child Slot Contexts receive the correct Route String and root-port number.
Low-/Full-Speed devices behind High-Speed hubs receive parent TT Hub Slot ID
and TT Port Number. High-Speed hubs reporting protocol 2 select alternate
interface setting 1 for Multi-TT where available; the MTT bit is propagated
into the corresponding xHCI Slot Contexts.

Hub port status is polled with class GET_STATUS requests, including periodic
polling for newly attached devices. The hub interrupt-IN status endpoint and
full disconnect/slot teardown are not implemented yet. USB3 hub reset handling
is experimental. See USB_HUB_SUPPORT.md for the supported path and limits.

Build checks for this source revision: `make`, `make test-input`, and
`make test-fat32` pass. ISO generation was not completed here because xorriso
is unavailable. No QEMU or physical-hub test was run.
