> **Current build instructions:** this document contains historical GNU Make commands. The Linux Makefile has been removed. Use `README-WINDOWS.md` and run ` .\build.ps1 ` to build the ISO, ` .\test.ps1 ` for host tests, or ` .\clean.ps1 ` to clean outputs.

LukaUTE NTFS support
====================

This revision adds a read-only NTFS 3.x filesystem backend and GPT partition
scanning. It uses the existing USB MSC -> block device -> VFS path, so no
separate file-manager or terminal command is required.

What is implemented
-------------------
- NTFS boot-sector identification (`NTFS    ` OEM ID), 512-byte logical
  sectors and power-of-two cluster sizes.
- NTFS volume geometry: total sectors, MFT LCN, file-record size and index
  buffer size.
- `$MFT` bootstrap from MFT record 0 and non-resident runlist decoding.
- Multi-run non-resident streams, sparse runs (read as zeroes), initialized
  size handling, and bounds checking against the volume geometry.
- Multi-sector cache for NTFS metadata and file data reads.
- FILE and INDX record update-sequence-array fixups.
- MFT record traversal and resident `$I30` directory-index parsing.
- `$I30` index-allocation stream scanning for directories whose index does
  not fit in the resident index root, including `$BITMAP:$I30` allocated-block
  filtering to avoid showing stale index records.
- Resident and non-resident unnamed `$DATA` reads, including ranged reads.
- NTFS path lookup, directory listing and file-size lookup through VFS.
- MBR type 0x07 and GPT Microsoft Basic Data partition detection.
- NTFS superfloppy detection when the NTFS boot sector occupies LBA 0.
- Read-only auto-mount at `/mnt/usb`; FAT32 continues to use the same mount
  path when an NTFS volume is not detected.

Safety
------
NTFS is deliberately read-only. The block write API is not used by the NTFS
backend. LukaUTE does not implement NTFS journal replay (`$LogFile`), so it
checks the `$Volume` dirty flag and refuses to mount a volume marked dirty.
If this message appears, connect the disk to Windows and run CHKDSK, then use
Windows' Safely Remove option before retrying. Do not disable the safety check
or force a mount of a dirty/hibernated Windows volume.

Current limitations
-------------------
- No NTFS writes, create, rename, delete, formatting or metadata updates.
- No `$LogFile` journal replay or recovery.
- Compressed and encrypted files are not readable.
- `$ATTRIBUTE_LIST` continuation records for fragmented `$MFT` metadata are
  not implemented. The `$MFT` data runlist must be represented in its base
  record.
- Alternate data streams, EFS, reparse-point traversal, quotas, security
  descriptors and USN journal APIs are not implemented.
- Directory name conversion is ASCII-only; non-ASCII UTF-16 characters are
  represented as `?`, and such names cannot be addressed reliably by path.
- Index-allocation scans are bounded and are not a complete NTFS B-tree
  implementation; very large or unusual directory indexes may fail.
- 4Kn logical-sector disks and USB transports other than the current SCSI
  Transparent / Bulk-Only Transport implementation are not supported.
- GPT support is limited to the Microsoft Basic Data partition GUID and the
  primary GPT header/entry array. Backup-GPT recovery is not implemented.

Build and tests
---------------
  make clean
  make -j2
  make test-gpt
  make test-ntfs
  make test-all

`test-ntfs` creates a synthetic NTFS volume and checks boot-sector geometry,
$MFT runlists, update-sequence fixups, a resident `$I30` index, resident and
non-resident file data, ranged reads, and rejection of a dirty volume.
`test-gpt` checks the protective MBR, GPT header and entry-array CRCs, and a
Microsoft Basic Data partition.

Runtime test
------------
Format a disposable USB disk as NTFS on Windows (or prepare an NTFS image on
Linux), safely eject it, and attach it to QEMU as USB storage. For example:

  USB_IMG="$HOME/Downloads/ntfs-test.img"
  qemu-system-x86_64 -machine q35 -m 2G -cdrom LukaUTE.iso -boot d \
    -device qemu-xhci,id=xhci \
    -drive "if=none,id=usbdisk,format=raw,file=$USB_IMG" \
    -device usb-storage,drive=usbdisk,bus=xhci.0 \
    -serial stdio -no-reboot -no-shutdown

After boot, use:

  $ ls /mnt/usb
  $ cd /mnt/usb

To launch a supported executable from the NTFS disk, use `run <filename>`.
The host tests verify parser behavior, not a physical USB/QEMU runtime mount.
