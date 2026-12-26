> **Current build instructions:** this document contains historical GNU Make commands. The Linux Makefile has been removed. Use `README-WINDOWS.md` and run ` .\build.ps1 ` to build the ISO, ` .\test.ps1 ` for host tests, or ` .\clean.ps1 ` to clean outputs.

LukaUTE USB storage bring-up fix
================================

Root cause
----------
The kernel initialized the block layer and USB class-driver state, then printed
"Initializing USB xHCI..." without calling either xhci_init() or
xhci_scan_ports(). The controller therefore never started, no root ports were
reset/enumerated, and usb_msc_probe() was never reached. This was why a QEMU
USB storage image could be attached correctly but never appeared as /dev/sda
or /mnt/usb.

Changes in this revision
------------------------
- kernel/main.c now calls xhci_init() after block_init(), usb_msc_init(), and
  usb_hid_init().
- After successful controller initialization it calls xhci_scan_ports(),
  which performs root-port power stabilization, reset and device enumeration.
- xHCI enumeration now reports when a mass-storage-capable device slot cannot
  be claimed by the MSC driver.
- The MSC probe reports the stage of several setup failures (configuration
  descriptor, interface selection, SET_CONFIGURATION, bulk endpoint setup,
  DMA allocation and block-device registration).
- Existing USB BOT/SCSI, block-device, MBR and FAT32 paths are preserved.

Expected boot sequence
----------------------
Serial output should now include:
  Initializing USB xHCI...
  xHCI: Initialization successful.
  USB: xHCI controller initialized.
  USB: powering/resetting ports and enumerating devices...

For a supported USB MSC BOT device, later output should include:
  USB MSC: SCSI transparent / Bulk-Only interface found.
  USB MSC: Bulk IN/OUT endpoints configured.
  BLOCK: Registered /dev/sda (... sectors).
  BLOCK: Partition /dev/sda1 ...
  FAT32: Mounted /dev/sda1 at /mnt/usb ...

If the xHCI controller does not initialize, check for the PCI controller
selection and xHCI BAR/MMIO messages. If the device enumerates but MSC setup
fails, use the new USB MSC diagnostic line to identify the stage.

QEMU USB storage test
---------------------
Place usb.img at ~/Downloads/usb.img and build LukaUTE.iso with make iso.
Then run:

  USB_IMG="$HOME/Downloads/usb.img"
  qemu-system-x86_64 \
    -machine q35 \
    -m 512M \
    -cdrom LukaUTE.iso \
    -boot order=d \
    -device qemu-xhci,id=xhci \
    -drive "if=none,id=usbdisk,format=raw,file=$USB_IMG" \
    -device usb-storage,drive=usbdisk,bus=xhci.0 \
    -serial stdio \
    -no-reboot \
    -no-shutdown

The q35 machine retains its emulated PS/2 input devices. The USB image is
attached to the xHCI controller as mass storage. Add usb-kbd and usb-mouse
explicitly only when testing USB HID devices as well.

Verification and limitations
----------------------------
- Kernel compilation succeeds.
- The FAT32, input, binary-format, ELF-loader and PE-loader host test groups
  pass.
- These host tests do not execute the xHCI controller or USB BOT transport.
- QEMU and xorriso are not installed in the build environment used for this
  revision, so no ISO boot or runtime USB enumeration test was performed.
- The USB MSC driver remains read-only and supports SCSI Transparent / BOT,
  LUN 0, 512-byte sectors and MBR/FAT32. GPT, exFAT, NTFS and hot-plug cleanup
  are not implemented.
