> **Current build instructions:** this document contains historical GNU Make commands. The Linux Makefile has been removed. Use `README-WINDOWS.md` and run ` .\build.ps1 ` to build the ISO, ` .\test.ps1 ` for host tests, or ` .\clean.ps1 ` to clean outputs.

LukaUTE xHCI root-port fallback patch

Changes:
- Adds xHCI Disable Slot command support (TRB type 10).
- When Address Device fails, attempts to disable/release that slot.
- When GET_DESCRIPTOR(Device) fails or returns an invalid descriptor, attempts
  to disable/release the failed slot.
- Continues scanning later connected/enabled root ports after each per-port
  failure.
- Keeps a slot marked as occupied if Disable Slot itself fails, avoiding
  accidental reuse of a slot the controller may still own.
- Adds attempted/enumerated/failed counters to the serial log.

Validation:
- kernel/xhci.c passed GCC -fsyntax-only with the project's freestanding flags.
- This is not a hardware runtime test. Test on the Dell and inspect serial logs.

Build:
    make clean
    make iso

The patch does not add USB hub support. It only makes root-port enumeration
continue and cleans up slots after failed enumeration attempts.
