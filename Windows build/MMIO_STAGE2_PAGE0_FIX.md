> **Current build instructions:** this document contains historical GNU Make commands. The Linux Makefile has been removed. Use `README-WINDOWS.md` and run ` .\build.ps1 ` to build the ISO, ` .\test.ps1 ` for host tests, or ` .\clean.ps1 ` to clean outputs.

# LukaUTE MMIO mapping stage=2 / page=0 fix

The diagnostic `MMIO page mapping failed; stage=2 page=0` means the first 4 KiB page in the MMIO range could not be mapped because `map_page()` could not allocate the PDPT page referenced by the selected PML4 slot.

In this allocator, physical address 0 is also used as the allocation-failure sentinel. If Limine reports a usable memory region starting at physical address 0, the old `physical_alloc_page()` returned 0 for a valid page; `allocate_table()` then incorrectly treated that as failure.

The fix reserves physical page zero in `memory_init()` and also makes `physical_alloc_page()` defensively skip it. Physical page zero is not returned as an allocation.

`page=0` in the MMIO diagnostic is the index of the first page in the MMIO range, not proof that the xHCI BAR itself is at physical address zero.

## Build

```bash
make clean
make -j2
make iso
```

The source and ELF were built successfully with the project's GCC/LD flags. ISO creation requires `xorriso`.
