> **Current build instructions:** this document contains historical GNU Make commands. The Linux Makefile has been removed. Use `README-WINDOWS.md` and run ` .\build.ps1 ` to build the ISO, ` .\test.ps1 ` for host tests, or ` .\clean.ps1 ` to clean outputs.

LukaUTE PE32 GUI IAT fix
========================

This update fixes the bundled 32-bit Windows GUI demonstration executable.
Its code was using 8-byte spacing for PE32 IAT entries even though PE32
thunks are 4 bytes. The GetDC and ReleaseDC call sites therefore pointed at
the wrong IAT cells; the ReleaseDC call reached a null pointer at EIP=0.

Files changed:
- tools/make_win32_gui_demo.py: correct GetDC and ReleaseDC IAT offsets
- programs/windows-gui-x86.exe: regenerated fixed PE32 GUI test app
- tests/win32_pe32_gui_iat_test.py: regression test for call targets + IAT
- PE32_GUI_NULL_CALL_FIX.md: technical explanation

Build:
  make clean
  make -j2
  make test-all
  make iso

The Limine binary source archive is included at build/limine-binary.tar.gz,
so the Makefile's Limine prerequisite is present. You still need the usual
host packages (build-essential, xorriso, qemu-system-x86) to build an ISO
and boot it under QEMU.

The updated USB image is supplied separately as usb-pe32-fixed.img. It has
the corrected WIN32X86.EXE in the existing FAT32 file chain.

This fixes the bundled PE32 GUI sample, not arbitrary 32-bit Windows programs.
