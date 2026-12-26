> **Current build instructions:** this document contains historical GNU Make commands. The Linux Makefile has been removed. Use `README-WINDOWS.md` and run ` .\build.ps1 ` to build the ISO, ` .\test.ps1 ` for host tests, or ` .\clean.ps1 ` to clean outputs.

# LukaUTE Win32 console executable support

This update focuses on the Windows console-program path for PE32 (x86) and PE32+ (x64).
It is a compatibility subset, not a complete Windows subsystem or a guarantee that arbitrary
Windows executables will run.

## Console handles and APIs

- `GetStdHandle`: stdin (`-10` => handle 3), stdout (`-11` => handle 1), stderr (`-12` => handle 2).
- `GetFileType` identifies the three console handles as character devices.
- `GetConsoleMode` / `SetConsoleMode` support the basic input and output mode flags used here.
- `ReadFile` and `ReadConsoleA/W` read cooked input from the shared PS/2/USB keyboard queue.
- `WriteFile` and `WriteConsoleA/W` stream output to the active LukaUTE terminal while the process is running.
- Backspace edits line input; Enter submits the line. Output is also sent to serial diagnostics.
- `FlushConsoleInputBuffer` succeeds for the console input handle; no separate unread cooked queue is retained.

PE32 imports use x86 `stdcall` argument extraction from the guest stack. PE32+ uses the Microsoft
x64 register ABI and reads the fifth and later arguments from the caller's stack frame.

## Test executables

The build creates:

- `programs/windows-console-io-x86.exe` (PE32 Windows CUI)
- `programs/windows-console-io-x64.exe` (PE32+ Windows CUI)

Each prints a startup banner, waits for one line from stdin, writes the entered line to stdout,
and exits. These are intended to demonstrate the current console API subset.

## Build and tests on Ubuntu

```bash
sudo apt update
sudo apt install build-essential xorriso qemu-system-x86 mtools
cd ~/Downloads/LukaUTE-Console-EXE-IO-Fixed
make clean
make -j2
make windows-demo
make test-all
make iso
```

The Limine source archive is included in `build/limine-binary.tar.gz`.

## Install test applications onto the FAT32 USB image

By default, the helper updates `~/Downloads/usb.img`. It assumes the FAT32 partition starts at
LBA 2048 (1 MiB), as in the LukaUTE test image:

```bash
./install-win32-console-demos.sh
```

To use another image or partition offset:

```bash
USB_IMG="$HOME/Downloads/usb.img" USB_PARTITION_OFFSET=1048576 \
  ./install-win32-console-demos.sh
```

The script uses `mtools` and updates only the named demo files in the FAT32 partition.

## Run under QEMU

```bash
USB_IMG="$HOME/Downloads/usb.img" ./run-qemu-console.sh
```

QEMU presents a USB xHCI controller, USB keyboard, USB mouse, and USB mass-storage device. The
PC-compatible Q35 platform also provides its legacy PS/2 keyboard and mouse devices.

Inside LukaUTE's terminal:

```text
$ cd /mnt/usb
$ ls
$ run WINCON32.EXE
LukaUTE Win32 x86 console
Type a line and press Enter:
hello from x86
hello from x86
$ run WINCON64.EXE
LukaUTE Win32 x64 console
Type a line and press Enter:
hello from x64
hello from x64
```

## Current limits

- No full MSVCRT/UCRT runtime or general-purpose dynamic DLL loader.
- No arbitrary multithreaded console process model, asynchronous/overlapped I/O, or full console
  screen-buffer API.
- `ReadFile`/`WriteFile` support synchronous console handles and the current constrained disk
  handle path; this is not full Windows file semantics.
- The shell can launch PE32 and PE32+ files only to the extent their imports and runtime needs are
  implemented in LukaUTE.
- Host tests exercise PE32/PE32+ import marshalling, guest-memory reads/writes, input line editing,
  output streaming, and executable probe errors. They do not substitute for running the EXEs in
  QEMU; that runtime test must be performed on the target Ubuntu setup.
