# LukaUTE — Windows-only build instructions

This repository now uses a **native Windows PowerShell build**. The Linux GNU Makefile and Linux `.sh` build/run helpers have been removed. You do not need Linux, WSL, Bash, or GNU Make to compile LukaUTE or create the ISO.

The kernel is still a freestanding x86-64 ELF image (that is the boot format Limine loads). Windows Clang cross-compiles that ELF image. `programs/linux-hello.elf` is only a guest test program built by the Windows toolchain; it is not a Linux-host build dependency.

## Required Windows tools

Use Windows 10/11 x64 and install LLVM, Python and MSYS2. From an elevated or normal PowerShell window, the following winget commands are convenient (or use the linked installers):

```powershell
winget install --id LLVM.LLVM -e
winget install --id Python.Python.3.13 -e
winget install --id MSYS2.MSYS2 -e
```

1. **LLVM/Clang + LLD** — the Windows LLVM distribution provides `clang.exe` and `ld.lld.exe`; add `C:\Program Files\LLVM\bin` to PATH.
2. **Python 3** — add `python.exe` to PATH.
3. **MSYS2** — install from <https://www.msys2.org/>. In the MSYS2 UCRT64 terminal, update packages and install the host-test compiler and ISO tool:

   ```bash
   pacman -Syu
   pacman -S --needed mingw-w64-ucrt-x86_64-gcc xorriso
   ```

   Add these directories to the Windows PATH (adjust if MSYS2 is installed elsewhere):

   ```text
   C:\msys64\ucrt64\bin
   C:\msys64\usr\bin
   ```

4. `tar.exe` — included with supported Windows 10/11 installations.
5. QEMU for Windows is optional and only needed to run `run-qemu.ps1`.

The Limine archive is already bundled in `build\limine-binary.tar.gz`; it contains `limine.exe`, so no Linux build of the Limine utility is needed.

## Build the bootable ISO

Open a **new PowerShell** window in the project directory:

```powershell
.\build.ps1
```

Or double-click/run the command wrapper:

```powershell
.\build.cmd
```

The script:

- builds the `.lnx` built-in programs and generated VFS headers with Python;
- creates the Linux ELF and Windows PE32/PE32+ guest test applications with Windows-hosted tools;
- compiles all kernel C and assembly sources with `clang --target=x86_64-unknown-elf`;
- links `LukaUTE.elf` with LLD;
- extracts the bundled Limine archive using Windows `tar.exe`;
- creates the hybrid BIOS/UEFI ISO with MSYS2 `xorriso.exe`;
- installs the BIOS stage with the bundled Windows `limine.exe`.

Output: `LukaUTE.iso` and `LukaUTE.elf` in the project root.

To compile only the kernel and skip ISO creation:

```powershell
.\build.ps1 -SkipISO
```

## Run the host tests on Windows

The native host tests are compiled as Windows `.exe` files using MSYS2 UCRT64 GCC:

```powershell
.\test.ps1
```

To build and then run all tests in one step:

```powershell
.\build.ps1 -RunTests
```

## Run LukaUTE in QEMU for Windows

Attach the optional FAT32/NTFS test disk image (default `Downloads\usb.img`):

```powershell
.\run-qemu.ps1
```

Specify a different image:

```powershell
.\run-qemu.ps1 -UsbImage 'D:\VM\usb.img'
```

Run without a USB disk:

```powershell
.\run-qemu.ps1 -NoUsbStorage
```

## Clean generated files

```powershell
.\clean.ps1
```

## Troubleshooting

- **`clang.exe` not found:** install LLVM and add its `bin` directory to PATH, then reopen PowerShell.
- **`ld.lld.exe` not found:** ensure the LLVM `bin` directory is on PATH; LLD ships with LLVM.
- **`xorriso.exe` not found:** install the `xorriso` MSYS2 package and add `C:\msys64\usr\bin` to PATH.
- **`gcc.exe` not found when running tests:** add `C:\msys64\ucrt64\bin` to PATH.
- **`limine.exe` not found:** ensure the archive `build\limine-binary.tar.gz` is present; `build.ps1` extracts it automatically.
- **Paths containing spaces:** supported by the PowerShell scripts; xorriso paths are converted to MSYS2 `/c/...` form.

The Windows build scripts have not been executed on a Windows host in this environment. The freestanding Clang/LLD target and generated build commands were checked here, but the final Windows ISO creation still needs to be run on your PC.
