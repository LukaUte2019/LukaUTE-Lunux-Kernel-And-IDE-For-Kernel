# LukaUTE MMIO Mapping Fix

This update changes `kernel/memory.c`.

## What changed

- The MMIO virtual mapping no longer starts at a hard-coded address (`0xFFFFC00000000000`).
- At runtime, the memory manager scans the current PML4 and reserves an entirely unused PML4 slot for MMIO. This avoids collisions with virtual ranges already mapped by Limine, including ranges covered by large pages.
- The mapper logs the selected PML4 slot.
- If a mapping still fails, the kernel prints a mapping stage and page index to help isolate the failure.

## Mapping-stage diagnostics

- `stage=1`: CR3/PML4 root was invalid.
- `stage=2`: allocation of a PDPT page failed.
- `stage=3`: PDPT table setup/allocation failed.
- `stage=4`: encountered a 1 GiB page where a lower-level table was expected.
- `stage=5`: page-directory table setup/allocation failed.
- `stage=6`: encountered a 2 MiB page where a lower-level table was expected.
- `stage=8`: the selected virtual page was already mapped.

The source compiles with the project's `-Wall -Wextra` flags without compiler warnings. Hardware behavior still needs to be confirmed on the target Dell.
