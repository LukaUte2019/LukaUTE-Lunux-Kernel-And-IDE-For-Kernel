> **Current build instructions:** this document contains historical GNU Make commands. The Linux Makefile has been removed. Use `README-WINDOWS.md` and run ` .\build.ps1 ` to build the ISO, ` .\test.ps1 ` for host tests, or ` .\clean.ps1 ` to clean outputs.

# LukaUTE terminal shell

The built-in `/bin/terminal.lnx` program now invokes the native terminal shell
through the LNX `SHELL` opcode. The shell reads translated character input from
the shared keyboard queue, so both PS/2 and USB HID keyboards use the same
command-line path.

## Commands

- `help` — list commands.
- `ls [path]` or `dir [path]` — list files and directories.
- `cd [path]` — change the working directory; no argument returns to `/`.
- `pwd` — print the current directory.
- `run <path>` or `exec <path>` — dispatch an executable based on its file format.
- `apps` — list `/bin`.
- `clear` or `cls` — clear terminal output.
- `exit` or `quit` — end the shell session while leaving the terminal window visible.

Relative paths are resolved against the current directory. For example:

```text
$ cd /mnt/usb
$ ls
$ run WIN32X86.EXE
$ run WIN32X64.EXE
$ run linux-hello.elf
```

## Executable formats dispatched by `run`

- LukaUTE `.lnx` bytecode programs.
- Static x86-64 Linux `ET_EXEC` ELF programs using the implemented Linux syscall subset.
- Windows PE32 x86 programs.
- Windows PE32+ x86-64 programs.

This does **not** imply general Linux or Windows compatibility. Dynamic Linux ELF files needing `PT_INTERP`, 32-bit Linux ELF, and Windows applications needing unimplemented DLL imports/APIs will be rejected or exit with an unsupported-operation status. The existing Win32 GUI API subset is available to compatible test applications, but this is not a complete Win32 desktop runtime.

Console output from the supported synchronous Linux and Windows program paths is routed back into the terminal window.

## Build and test

```bash
make clean
make -j2
make test-all
make iso
```

The `make iso` step requires `xorriso`; the host-side tests do not.
