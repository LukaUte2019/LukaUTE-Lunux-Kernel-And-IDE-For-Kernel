> **Current build instructions:** this document contains historical GNU Make commands. The Linux Makefile has been removed. Use `README-WINDOWS.md` and run ` .\build.ps1 ` to build the ISO, ` .\test.ps1 ` for host tests, or ` .\clean.ps1 ` to clean outputs.

# PE32 x86 null-RIP startup fix

## Fault addressed

The reported exception was:

```text
vector = 0x0E (page fault)
error  = 0x14 (user-mode instruction fetch, not-present page)
RIP    = 0x00000000
CR2    = 0x00000000
CS     = 0x2B (Ring 3, 32-bit compatibility code selector)
```

The PE32 loader mapped a zero-filled stack but did not put a valid return
address at the initial ESP. A PE32 process entry point that returned would
execute `RET` through `[ESP] == 0`, producing exactly the null instruction
fetch above.

## Changes

- Reserve the final PE32 API-stub slot at `WIN32_STUB_BASE + 383 * 32` for a
  process-return thunk. It is executable in the PE32 user address space.
- Initialize the first dword at the PE32 entry ESP with that thunk address.
- The thunk transfers the entry point's EAX return value to `ExitProcess` using
  the existing `INT 0x80` Win32 syscall bridge. It executes `UD2` only if the
  process-exit dispatcher unexpectedly returns.
- Keep PE32 imports and their existing API stub addresses unchanged.
- Do not map virtual address zero; the null access is fixed at the source.

## Regression coverage

The PE32 host loader test verifies:

1. The initial stack return slot points to the thunk, not zero.
2. The thunk bytes contain `push eax`, a synthetic stdcall return slot,
   `mov eax, 0x7003` (`ExitProcess`), `int 0x80`, and `ud2`.
3. The thunk's stdcall argument layout reaches `ExitProcess` with EAX as the
   exit status and restores the kernel address space.

The kernel clean build and six host test groups pass. This environment does
not have `qemu-system-x86_64` or `xorriso`, so a guest boot/runtime test has
not been performed here.

## Scope

This addresses the PE32 entry-point-return-to-NULL failure. It does not make
all 32-bit Windows programs compatible. Applications requiring DLLs, API
imports, TLS callbacks, relocations, CRT startup, SetupAPI, registry/security,
complex GUI messaging, or other unsupported Windows features may still fail.
