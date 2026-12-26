> **Current build instructions:** this document contains historical GNU Make commands. The Linux Makefile has been removed. Use `README-WINDOWS.md` and run ` .\build.ps1 ` to build the ISO, ` .\test.ps1 ` for host tests, or ` .\clean.ps1 ` to clean outputs.

LukaUTE xHCI root-port power-good timing fix
============================================

Change
------
When HCCPARAMS1.PPC (bit 3) indicates software-controlled root-port power,
LukaUTE now powers root ports before it scans them for connected devices.
For every port whose PORTSC.PP bit is clear, it:

1. Writes PORTSC.PP = 1 while preserving only defined software-writable
   fields. It does not echo PORTSC change bits (RW1C) back to the register.
2. Reads PORTSC back until PP reflects the requested state.
3. After the last PP write/readback, waits at least 20 ms before inspecting
   connection state or issuing a port reset.

The wait uses the xHC Runtime MFINDEX register rather than a CPU-speed-
dependent nested spin loop. MFINDEX advances once per 125 microseconds while
USBCMD.Run/Stop is set, so 160 ticks represent 20 ms. The 14-bit counter wraps;
the delay helper uses modular subtraction and limits each wait chunk to 2047 ms.
If the MFINDEX clock does not advance, the port scan aborts rather than
performing a reset without verifying the required interval.

When PPC is clear, the ports are hard-wired powered and this software PP
transition/delay path is not used. When PPC is set but PP is already 1, no new
power-on transition is issued and no additional 20 ms delay is needed.

Why this is needed
------------------
The xHCI specification states that, with PPC = 1, software must wait 20 ms
after asserting PP before attempting to change the port state. A port with PP
= 0 is powered off and is not required to report attach/detach or link-state
changes. Powering the ports before the connection scan avoids looking for
attached devices while the port is logically powered off.

Build/test status
-----------------
- `make clean`: completed
- `make -j2`: PASS (ELF linked)
- `make test-input`: PASS
- `make test-fat32`: PASS
- Physical Intel 8086:06ED hardware test: not performed
- ISO generation: not performed in this environment (xorriso unavailable)
