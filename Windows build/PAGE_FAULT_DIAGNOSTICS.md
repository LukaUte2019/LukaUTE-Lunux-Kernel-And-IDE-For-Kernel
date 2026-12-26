> **Current build instructions:** this document contains historical GNU Make commands. The Linux Makefile has been removed. Use `README-WINDOWS.md` and run ` .\build.ps1 ` to build the ISO, ` .\test.ps1 ` for host tests, or ` .\clean.ps1 ` to clean outputs.

# LukaUTE page-fault diagnostics

This build improves the fatal exception report so a Ring 3 page fault can be
traced to the exact virtual address and instruction pointer.

## Interpreting the reported fault

The previous report was:

```
ARCH FATAL: CPU exception vector=0x000000000000000E error=0x0000000000000014
```

Vector `0x0E` is `#PF` (page fault). Error code `0x14` has these bits set:

- bit 4: instruction fetch
- bit 2: access originated in user mode
- bit 0 clear: the page was not present (this is not a protection/NX fault)

So the processor tried to fetch an instruction from an unmapped user virtual
address. The error code alone does not say which address or why it was unmapped.
It does not by itself prove the USB disk or FAT32 cache caused the fault.

## New serial fields

The updated exception handler prints:

- `RIP`: instruction pointer that triggered the exception
- `CS` and `RFLAGS`
- `user RSP` and `SS` when the fault came from Ring 3
- `CR2`: exact linear/virtual address that could not be fetched
- `CR3`: active page-table root
- decoded page-fault error bits

The assembly entry stub passes the original CPU exception frame to the C handler
before aligning the kernel stack for the function call.

## Build and reproduce

```bash
cd ~/Downloads/LukaUTE-Page-Fault-Diagnostics
make clean
make
make iso
```

Run the same QEMU command and reproduce the crash. Copy the complete block
starting at `ARCH FATAL` and including `RIP`, `CR2`, and `CR3`.

## What to inspect next

- If `CR2` is near the PE image or a section boundary, inspect PE section
  mapping, image relocations, and code-page permissions.
- If `CR2` equals an import-stub address or a value near zero, inspect import
  resolution, `LoadLibrary`/`GetProcAddress`, and whether the target DLL is
  actually loaded.
- If `CR2` is in the stack range, inspect stack initialization and ABI/callback
  return addresses.

This diagnostic build does not claim to repair the missing mapping yet. The
exact `CR2` and `RIP` values are needed to select the correct fix rather than
mapping arbitrary pages executable and hiding the underlying bug.
