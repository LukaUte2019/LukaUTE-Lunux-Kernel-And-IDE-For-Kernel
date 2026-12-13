LukaUTE USB storage, block devices and FAT32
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
- MBR partition scanning and FAT32 superfloppy detection.
- FAT32 directory listing, long filename decoding, file-size queries and
  read-only file contents.
- Automatic mount of the first supported FAT32 partition at /mnt/usb.
- The existing VFS and File Manager route /mnt/usb paths to the mounted FAT32
  volume, so files on the USB drive can be browsed and read there.

Limitations in this stage
-------------------------
- FAT32 is read-only; writes, create, rename and delete are not implemented.
- GPT, exFAT, NTFS and ext filesystems are not implemented.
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

The host-side FAT32 test builds a small synthetic MBR/FAT32 disk and checks
partition discovery, /dev/sda path resolution, mounting, directory listing,
file reading and file-size lookup.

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
