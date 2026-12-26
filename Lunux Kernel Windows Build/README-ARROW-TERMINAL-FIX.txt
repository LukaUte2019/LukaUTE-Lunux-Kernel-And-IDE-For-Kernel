> **Current build instructions:** this document contains historical GNU Make commands. The Linux Makefile has been removed. Use `README-WINDOWS.md` and run ` .\build.ps1 ` to build the ISO, ` .\test.ps1 ` for host tests, or ` .\clean.ps1 ` to clean outputs.

LukaUTE - Arrow Cursor + Terminal Fix
====================================

Changes
-------
* Arrow keys move the on-screen cursor in 16-pixel steps.
* PS/2 and USB keyboards use the same normalized arrow-key path.
* PS/2 typematic repeat is honored; USB arrow repeat is synthesized.
* Terminal window now displays multiline scrollback rather than a one-line
  status strip.
* Terminal title is "LukaUTE Terminal".
* Terminal output is redrawn immediately, before READCHAR waits for input.
* Backspace updates the visible terminal buffer.

Build
-----
  sudo apt install build-essential xorriso qemu-system-x86
  make clean
  make -j2
  make test-all
  make iso

Run with USB storage and USB HID keyboard/mouse:
  USB_IMG="$HOME/Downloads/usb.img" ./run-qemu-mixed-input.sh

The QEMU script also uses a PC-compatible machine with legacy PS/2 devices.

Terminal status
---------------
The built-in terminal is an interactive echo terminal with Enter, Backspace
and a $ prompt. It is not yet a full shell.

Verification
------------
Kernel compilation succeeded. All host test groups passed, including the new
arrow-key input and terminal-renderer tests. The ISO and interactive QEMU test
were not run in this environment because xorriso and QEMU are unavailable.
