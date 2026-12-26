> **Current build instructions:** this document contains historical GNU Make commands. The Linux Makefile has been removed. Use `README-WINDOWS.md` and run ` .\build.ps1 ` to build the ISO, ` .\test.ps1 ` for host tests, or ` .\clean.ps1 ` to clean outputs.

# PE32 GUI null-call fix

The crash report identified a PE32 GUI test-program IAT offset error, not a
reason to map virtual address zero. `RIP=CR2=0`, with the first stack dword
`0x0040105B` and the next dword `0x00010001`, matches the `ReleaseDC` call
site in the generated 32-bit GUI demo: the return address is after that call,
and the first stdcall argument is the HWND `0x10001`.

PE32 IAT entries are 4 bytes. The demo generator had incorrectly addressed
`GetDC` at `RVA_UIAT + 8` and `ReleaseDC` at `RVA_UIAT + 16`; those are the
third entry and the zero terminator/out-of-table area, respectively. The
correct addresses are `RVA_UIAT + 4` and `RVA_UIAT + 8`.

The generator now uses the correct 4-byte offsets. A regression test checks
the generated `FF 15 [absolute IAT]` call targets and validates the three
USER32 IAT entries and terminator.

This fixes the bundled `windows-gui-x86.exe` test program's null `ReleaseDC`
call. It does not make arbitrary PE32 applications fully compatible; their
imports, callbacks, runtime, and API semantics remain separate compatibility
work.
