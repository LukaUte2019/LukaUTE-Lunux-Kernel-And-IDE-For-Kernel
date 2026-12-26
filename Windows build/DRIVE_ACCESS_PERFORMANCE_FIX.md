> **Current build instructions:** this document contains historical GNU Make commands. The Linux Makefile has been removed. Use `README-WINDOWS.md` and run ` .\build.ps1 ` to build the ISO, ` .\test.ps1 ` for host tests, or ` .\clean.ps1 ` to clean outputs.

LukaUTE USB drive access performance update
===========================================

This revision addresses the FAT32 USB file-access path and the large volume
of serial diagnostics generated during every xHCI transfer.

What changed
------------

1. FAT32 read-ahead cache
   - Four cache entries, each holding 8 sectors (4 KiB): 16 KiB total.
   - Sector reads are aligned to an 8-sector window and fetched with one
     multi-sector block_read() call.
   - The four-entry LRU policy keeps FAT metadata, directory contents and
     nearby file data from constantly evicting one another.
   - Cache entries are invalidated when the FAT32 volume is mounted.
   - USB MSC already supports READ(10) batches of up to 8 sectors, so each
     cache fill fits its existing 4 KiB DMA staging buffer.

2. Quiet xHCI transfer polling by default
   - Removed the unconditional "Waiting for event type ..." serial message
     from every bulk/control transfer wait.
   - Timeouts and transfer errors are still logged.
   - Verbose per-transfer tracing can be enabled with `make XHCI_TRACE=1`.

Why this is faster
------------------

A USB MSC READ(10) operation uses Bulk-Only Transport: CBW, data and CSW.
Without read-ahead, a sequential 8-sector FAT32 read could result in eight
separate SCSI commands (24 bulk transfers). With the cache, it is one 8-sector
SCSI command (3 bulk transfers). The cache also avoids repeating reads of
recent FAT and directory sectors.

Expected impact: up to 8x fewer USB MSC commands for sequential 512-byte
sector accesses that fall into the same 4 KiB window. Actual throughput still
depends on QEMU/device speed and xHCI transfer latency.

Files changed
-------------

- `kernel/fat32.c`: 4-entry, 8-sector LRU read-ahead cache.
- `kernel/xhci.c`: per-transfer wait traces are opt-in.
- `Makefile`: `XHCI_TRACE=1` option for verbose diagnostics.
- `tests/fat32_host_test.c`: verifies a directory/file workload is served by
  two 8-sector block reads (one data window and one FAT window).

Build and test
--------------

  make clean
  make
  make test-fat32
  make test-input
  make test-binfmt
  make test-elf-loader
  make test-pe-loader
  make test-ps2-mouse

To restore verbose xHCI transfer logs:

  make clean
  make XHCI_TRACE=1

QEMU test
---------

  USB_IMG="$HOME/Downloads/usb.img"
  qemu-system-x86_64 \
    -machine q35 -m 2G -cdrom LukaUTE.iso -boot d \
    -device qemu-xhci,id=xhci \
    -drive "if=none,id=usbdisk,format=raw,file=$USB_IMG" \
    -device usb-storage,drive=usbdisk,bus=xhci.0 \
    -serial stdio -no-reboot -no-shutdown

The QEMU boot and physical-drive throughput have not been measured in this
build environment. The host test verifies that the FAT32 workload performs
fewer underlying block reads; it does not simulate USB bus timing.
