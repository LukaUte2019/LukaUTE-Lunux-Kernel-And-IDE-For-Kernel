> **Current build instructions:** this document contains historical GNU Make commands. The Linux Makefile has been removed. Use `README-WINDOWS.md` and run ` .\build.ps1 ` to build the ISO, ` .\test.ps1 ` for host tests, or ` .\clean.ps1 ` to clean outputs.

LukaUTE xHCI USB hub support
============================

Implementation status
----------------------
`kernel/xhci.c` now contains a recursive external-hub enumeration path. It is
implemented in source and compiles, but still needs validation with QEMU and
physical hubs. A successful kernel build is not proof that a particular hub
controller follows every timing or descriptor quirk.

Implemented path
----------------
1. Detect hub-class devices (device class 09h and class-09 interfaces on
   composite devices).
2. Read the configuration descriptor and issue SET_CONFIGURATION.
3. Read the USB 2 hub descriptor (29h) or SuperSpeed hub descriptor (2Ah).
4. Configure the xHCI hub Slot Context: Hub bit, Number of Ports, and the
   USB 2 TT Think Time value.
5. Power switched downstream ports, wait for power-good, request port reset,
   poll port status, and clear connection/reset change bits.
6. Recursively enumerate connected downstream devices.
7. Build the xHCI Route String from four-bit downstream port numbers and keep
   each child's Root Hub Port Number and parent hub/port relationship.
8. For Low-/Full-Speed children below a High-Speed hub, set the parent TT Hub
   Slot ID and TT Port Number. For protocol-2 High-Speed hubs, select interface
   alternate setting 1 when present, mark the hub MTT bit, and propagate MTT
   into Low-/Full-Speed child Slot Contexts.
9. Pass discovered non-hub devices to the existing USB HID and USB MSC class
   drivers, allowing mice, keyboards and mass-storage devices to use the same
   code paths as directly attached devices.
10. Periodically poll configured hubs for newly connected devices.

Topology limits and current limitations
----------------------------------------
- Route Strings are limited to the xHCI 20-bit / five-hub-nibble depth. Deeper
  hub trees are not enumerated.
- Multi-TT selection is attempted for High-Speed hubs whose device descriptor
  protocol is 2 and which expose alternate setting 1. If SET_INTERFACE fails
  or alternate setting 1 is absent, the driver falls back to single-TT mode;
  Low-/Full-Speed devices behind a Multi-TT-only configuration may then fail.
- Hub status is currently polled using class GET_STATUS control requests. The
  hub interrupt-IN status endpoint is not yet configured or used.
- Newly attached devices on already configured hub ports are discovered by
  periodic polling. Full disconnect teardown, recursive child-slot cleanup,
  and safe reclamation of active HID/bulk transfer rings are not implemented.
- USB 3 hub descriptor and BH_PORT_RESET handling is present but experimental.
- The USB MSC driver still has its own device-count and BOT/SCSI limitations;
  a hub can expose a drive only if that drive is supported by that class driver.

Previously investigated target topology
----------------------------------------
The project notes identify this hardware chain on the Dell G5 15 5500:

  Intel Comet Lake xHCI 00:14.0
    root port 4
      Realtek 0bda:5412 (3-port High-Speed hub)
        port 2
          Realtek 0bda:5411 (4-port High-Speed hub)
            port 1 -> PixArt 093a:2510 Low-Speed Boot Mouse
            port 2 -> LiteOn 17ef:60a1 USB combo
            port 4 -> other USB device

Both Realtek hubs were previously identified in the project notes as supporting
TT-per-port operation with alternate interface setting 1 selecting Multi-TT.
The intended mouse path therefore has a route string of 0x12 (hub port 2,
then hub port 1), and its TT parent is the second Realtek hub on port 1.
The exact hardware path must still be checked on the target machine.

Build and test
--------------
From this directory:

  make
  make test-input
  make test-fat32
  make iso

`make`, `make test-input`, and `make test-fat32` were run successfully for this
revision. `make iso` could not complete in the build environment because
`xorriso` is not installed. Install it with the other build dependencies shown
in README.md, then run `make iso` to regenerate the bootable image.

No QEMU executable or physical USB hub was available in the build environment,
so enumeration, Multi-TT behavior, USB storage access, and mouse operation have
not been hardware-tested here.
