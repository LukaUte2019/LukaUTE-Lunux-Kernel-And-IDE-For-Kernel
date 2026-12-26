> **Current build instructions:** this document contains historical GNU Make commands. The Linux Makefile has been removed. Use `README-WINDOWS.md` and run ` .\build.ps1 ` to build the ISO, ` .\test.ps1 ` for host tests, or ` .\clean.ps1 ` to clean outputs.

LukaUTE xHCI USB enumeration
============================

Implemented in the current C source:
- PCI xHCI discovery, firmware ownership handoff and controller initialization.
- Command Ring, Event Ring and per-device EP0 transfer rings.
- Enable Slot, Address Device, device descriptor requests and slot cleanup.
- Root-port scan/reset and USB device VID/PID/class diagnostics.
- HID Boot Keyboard and Boot Mouse configuration with separate interrupt-IN rings.
- USB Mass Storage SCSI/Bulk-Only discovery and bulk endpoint configuration.
- Block device registration, MBR partition scanning and FAT32 read-only mount.

Current limitations:
- Only directly attached xHCI root-port devices are enumerated. USB hubs and
  their downstream devices are not yet enumerated by the current C source.
- HID supports Boot Keyboard and Boot Mouse protocols on direct root-port devices; it does not yet parse arbitrary HID report descriptors. See USB_HID_INPUT_SUPPORT.md.
- USB storage currently supports SCSI Transparent / Bulk-Only Transport,
  LUN 0, READ(10), 512-byte sectors and FAT32 read-only access.
- GPT, exFAT, NTFS, filesystem writes, hot-plug and disconnect cleanup are not
  implemented. See USB_STORAGE_SUPPORT.md for the storage details.

Build:
  make clean
  make
  make test-fat32
  make test-input

ISO creation additionally requires xorriso:
  sudo apt install xorriso
  make iso

This is experimental kernel code. Compilation and host-side FAT32 tests do not
replace QEMU or physical-controller runtime testing.
