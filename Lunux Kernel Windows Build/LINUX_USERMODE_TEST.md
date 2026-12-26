> **Current build instructions:** this document contains historical GNU Make commands. The Linux Makefile has been removed. Use `README-WINDOWS.md` and run ` .\build.ps1 ` to build the ISO, ` .\test.ps1 ` for host tests, or ` .\clean.ps1 ` to clean outputs.

# Linux x86-64 user-mode test

`programs/linux-hello.elf` is built without libc. Its entry point uses only:

- `write(1, message, length)`
- `exit(0)`

Build and inspect it:

```sh
make linux-demo
readelf -h programs/linux-hello.elf
readelf -l programs/linux-hello.elf
```

The ELF is static `ET_EXEC` and has no `PT_INTERP`. Copy it to a FAT32 USB
drive and launch it from `/mnt/usb` in LukaUTE's File Manager. This does not
test glibc, dynamic linking, or arbitrary Linux programs.
