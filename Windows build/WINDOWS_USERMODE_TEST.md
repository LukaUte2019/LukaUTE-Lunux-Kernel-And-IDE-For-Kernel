> **Current build instructions:** this document contains historical GNU Make commands. The Linux Makefile has been removed. Use `README-WINDOWS.md` and run ` .\build.ps1 ` to build the ISO, ` .\test.ps1 ` for host tests, or ` .\clean.ps1 ` to clean outputs.

LukaUTE Linux and Windows user-mode foundation (Stage 3)

Build: PASS
  - make -j2 all
  - make linux-demo windows-demo

Host tests: PASS
  - make test-fat32
  - make test-input
  - make test-binfmt
  - make test-elf-loader
  - make test-pe-loader

Included demonstration programs:
  - programs/linux-hello.elf: static x86-64 ELF64 ET_EXEC, no libc
  - programs/windows-hello.exe: x86-64 Windows PE32+ console EXE, no CRT
  - programs/windows-hello-x86.exe: x86 Windows PE32 console EXE, no CRT

Windows loader coverage:
  - PE32 and PE32+ format recognition and mismatch validation
  - PE32 and PE32+ section mapping and image-base checks
  - 32-bit and 64-bit import thunk resolution
  - PEB32/TEB32 and PEB64/TEB64 setup
  - x86 stdcall bridge generation using DPL3 INT 0x80 (no x64-only REX instructions)
  - PE32 user ESP capture and stdcall argument marshalling in the kernel
  - Win64 register-call API bridge generation
  - GetStdHandle, WriteFile, SetLastError/GetLastError, RtlGetCurrentPeb,
    and ExitProcess host-simulated dispatch

Host tests simulate entry into user mode and API dispatch. They validate PE32
stdcall argument extraction and loader state, but do not execute the guest
machine code or verify the real CPU compatibility-mode transition.

Not verified: physical-hardware or QEMU boot, nor execution of the actual
PE32/PE32+ code in compatibility/long mode. No QEMU or xorriso boot test is
claimed in this build environment. Run `make iso` on a Linux host with Limine
and xorriso, then validate both sample executables on QEMU or hardware.

Compatibility remains intentionally limited: no Windows base relocations,
full DLL loader, MSVCRT/UCRT, Win32 GUI, threads, SEH, or broad NT API; Linux
supports only the included static ELF demo. See PROGRAM_COMPATIBILITY.md.
