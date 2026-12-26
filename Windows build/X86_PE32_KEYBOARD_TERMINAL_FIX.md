> **Current build instructions:** this document contains historical GNU Make commands. The Linux Makefile has been removed. Use `README-WINDOWS.md` and run ` .\build.ps1 ` to build the ISO, ` .\test.ps1 ` for host tests, or ` .\clean.ps1 ` to clean outputs.

# LukaUTE PE32 diagnostics, PS/2 + USB keyboard, and terminal.lnx

## PE32 x86 crash work

The repeated exception (`#PF`, error `0x14`, `CS=0x2B`, `RIP=CR2=0`) is a user-mode instruction fetch from address zero in 32-bit compatibility mode. The earlier return-thunk change only covers the case where the PE entry point executes `RET`; it does **not** explain every possible null indirect call.

This build keeps the return thunk and adds more useful runtime evidence:

- Full saved general-purpose registers are printed for user exceptions.
- For PE32 page faults, eight DWORDs at the faulting ESP are printed.
- Every PE32 import is logged after the IAT cell is written and read back. Example:
  `PE32 IAT: KERNEL32.dll!GetStdHandle @ 0x00403060 -> 0x7FFE0000`
- The import resolver rejects IAT write/readback mismatches instead of entering user mode with a bad cell.

This should reveal whether a zero EIP comes from an unpatched import, an indirect function pointer, or the return path. A real QEMU run is still required to verify the particular x86 application; this environment does not have QEMU or xorriso installed. The kernel should not map address zero to hide the exception.

## PS/2 keyboard

- Polls the i8042 controller at ports `0x64` and `0x60` (no IRQ dependency).
- Enables the keyboard port and Set-2-to-Set-1 controller translation.
- Sends keyboard command `0xF4` and checks the ACK before declaring the keyboard ready.
- Decodes make/break codes, E0 extended keys, Pause, modifiers, arrows, Enter, Backspace, and common punctuation.
- Mouse auxiliary bytes are left for the PS/2 mouse driver.

## USB keyboard

The existing xHCI HID boot-keyboard path sends 8-byte boot reports to `input_keyboard_boot_report()`. That path now uses the same normalized keycode and character queue as PS/2. The terminal does not need to know which keyboard transport supplied the key.

## terminal.lnx

`programs/terminal.lnx` is assembled from `programs/terminal.lna`, embedded in `include/terminal_lnx.h`, and registered in the VFS as `/bin/terminal.lnx`. The Applications window has a TERMINAL launcher button.

The first terminal supports character input/echo, Enter, Backspace, Shift/Caps Lock and a `$ ` prompt. It is **not yet a shell**: commands such as `ls`, `cd`, `rufus`, or `help` are not interpreted yet. The LNX VM polls xHCI and PS/2 input while blocked in `READCHAR`.

## Build and host tests

```bash
make clean
make -j2
make test-all
make iso
```

`make test-all` covers FAT32, shared keyboard input, binary-format dispatch, ELF loader, PE32/PE32+ loader, PS/2 mouse, PS/2 keyboard scan-code decoding, and the terminal LNX program format.

## QEMU test

Use `run-qemu-mixed-input.sh`. It attaches a virtual xHCI controller, USB keyboard, USB mouse, and USB storage image. QEMU's PC-compatible machine also supplies the PS/2 keyboard and mouse emulation used by the i8042 polling drivers.
