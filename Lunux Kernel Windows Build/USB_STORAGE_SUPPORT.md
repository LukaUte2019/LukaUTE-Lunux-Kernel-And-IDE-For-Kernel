> **Current build instructions:** this document contains historical GNU Make commands. The Linux Makefile has been removed. Use `README-WINDOWS.md` and run ` .\build.ps1 ` to build the ISO, ` .\test.ps1 ` for host tests, or ` .\clean.ps1 ` to clean outputs.

LukaUTE USB storage, block devices, FAT32 and NTFS
============================================

This source revision adds a first USB mass-storage path on top of the existing
xHCI device enumeration code.

Implemented
-----------
- USB Mass Storage Class interface discovery (SCSI Transparent / Bulk-Only
  Transport, interface class 08h, subclass 06h, protocol 50h).
- xHCI Bulk IN and Bulk OUT endpoint context/ring setup.
- Bulk-Only Transport CBW/data/CSW transactions.
- SCSI INQUIRY and READ CAPACITY(10) during disk discovery.
- SCSI READ(10) sector reads through the block-device layer.
- Linux-style block-device names such as /dev/sda, with primary MBR
  partitions named /dev/sda1 through /dev/sda4. The block API resolves these
  paths for sector reads, and the File Manager lists them under /dev.
- MBR partition scanning, GPT primary-header/entry-array CRC validation,
  Microsoft Basic Data GUID recognition, FAT32 and NTFS superfloppy detection.
- FAT32 directory listing, long filename decoding, file-size queries and
  read-only file contents.
- NTFS 3.x read-only metadata parsing, `$MFT` and `$I30` directory lookup,
  resident/non-resident file data reads, runlist mapping, `$I30` index-allocation
  bitmap filtering and update-sequence fixups. Dirty volumes are refused because
  NTFS journal replay is absent.
- Automatic mounting of the first supported FAT32 or NTFS partition at
  /mnt/usb.
- The VFS, terminal and File Manager route /mnt/usb paths to the detected
  filesystem backend.

Limitations in this stage
-------------------------
- FAT32 and NTFS are read-only; writes, create, rename and delete are not
  implemented. NTFS compression, encryption, journal replay, attribute-list
  continuation and full Unicode path handling are not implemented; see
  `NTFS_READ_ONLY_SUPPORT.md`.
- GPT support is limited to primary GPT and Microsoft Basic Data partitions;
  backup-header recovery, exFAT and ext filesystems are not implemented.
- Only USB MSC SCSI Transparent / Bulk-Only Transport and LUN 0 are supported.
- USB devices behind external hubs are not reached by the current root-port
  enumerator. Direct xHCI root-port devices are the supported test topology.
- Hot-plug, disconnect cleanup, BOT reset recovery and multiple-LUN handling
  are not implemented.
- The first disk name is /dev/sda. These are block-device paths, not regular
  byte-stream files; raw sector access uses block_read_path().

Build
-----
  make clean
  make
  make test-fat32
  make test-gpt
  make test-ntfs

The host-side FAT32 and NTFS tests build synthetic disk images and check
partition discovery, filesystem metadata, directory listing and file reads.
The GPT test validates CRCs and Microsoft Basic Data partition discovery.

Optional ISO build (requires xorriso):
  make iso

QEMU test
---------
Create a FAT32 disk image with an MBR partition on a Linux host, then attach it
as a USB storage device:

  qemu-img create -f raw usb-fat32.img 128M
  parted usb-fat32.img --script mklabel msdos mkpart primary fat32 1MiB 100%
  LOOP=$(sudo losetup --find --show --partscan usb-fat32.img)
  sudo mkfs.fat -F 32 "${LOOP}p1"
  sudo losetup -d "$LOOP"

Boot LukaUTE with:

  qemu-system-x86_64 -machine q35 -m 2G -cdrom LukaUTE.iso -boot d \
    -device qemu-xhci,id=xhci \
    -drive id=usbstick,file=usb-fat32.img,format=raw,if=none \
    -device usb-storage,drive=usbstick,bus=xhci.0 \
    -serial stdio -no-reboot -no-shutdown

Expected serial messages include:
  USB MSC: SCSI transparent / Bulk-Only interface found.
  BLOCK: Registered /dev/sda (... sectors).
  BLOCK: Partition /dev/sda1 ...
  FAT32: Mounted /dev/sda1 at /mnt/usb ...

A successful build verifies compilation and linking only. Test on QEMU and
physical hardware before relying on this experimental storage stack.

Drive performance note
----------------------
FAT32 and NTFS use multi-sector LRU read-ahead caches. The FAT32 cache
contains four 8-sector windows; NTFS has a similar sector cache for metadata
and file data. This reduces small sequential reads to fewer BOT transactions.
Routine
xHCI transfer-wait serial traces are disabled unless built with
`make XHCI_TRACE=1`; transfer errors and timeouts are still printed. See
`DRIVE_ACCESS_PERFORMANCE_FIX.md` for details and the host read-count test.
