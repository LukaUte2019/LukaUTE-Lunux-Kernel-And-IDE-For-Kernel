> **Current build instructions:** this document contains historical GNU Make commands. The Linux Makefile has been removed. Use `README-WINDOWS.md` and run ` .\build.ps1 ` to build the ISO, ` .\test.ps1 ` for host tests, or ` .\clean.ps1 ` to clean outputs.

# LukaUTE arrow-key cursor and terminal display fix

## Arrow-key cursor navigation

The normalized keyboard input path now accumulates pointer movement for the
four arrow keys. The same key codes are used by the PS/2 Set-1 decoder and the
USB HID boot-keyboard decoder:

- Up: key code 103, moves the cursor 16 pixels up.
- Down: key code 108, moves the cursor 16 pixels down.
- Left: key code 105, moves the cursor 16 pixels left.
- Right: key code 106, moves the cursor 16 pixels right.

PS/2 keyboard typematic make codes naturally repeat movement. USB boot reports
synthesize arrow-key repeat after 25 held reports, then every 5 reports. The
GUI cursor consumes the normalized delta and redraws the desktop. This works
while the desktop is idle and while the terminal is waiting for keyboard input.

## Terminal display fix

The previous generic window output panel drew only the final line. Since the
terminal emitted a newline before blocking for input, the renderer often saw
an empty last line and the prompt was not refreshed before `READCHAR` blocked.

The terminal now has a dedicated multi-line rendering mode:

- Terminal window title is `LukaUTE Terminal`.
- The client area renders scrollback lines and wraps long lines.
- New output immediately redraws the desktop before a blocking `READCHAR`.
- Backspace removes the last visible character from the output buffer.
- Both PS/2 and USB keyboards feed the same character queue.

The built-in `terminal.lnx` is still a basic interactive text terminal. It
echoes characters, handles Enter and Backspace, and displays a `$` prompt; it
is not yet a full shell with command parsing/execution.

## Build and test

```bash
make clean
make -j2
make test-all
make iso
```

The current host tests include input-arrow movement checks and a framebuffer-
mocked window test that verifies the terminal heading, help text and prompt are
actually passed to the renderer.

## QEMU test

With `LukaUTE.iso` built and `usb.img` in `~/Downloads`:

```bash
USB_IMG="$HOME/Downloads/usb.img" ./run-qemu-mixed-input.sh
```

The launch script attaches xHCI, USB keyboard, USB mouse and USB storage. The
PC-compatible virtual chipset also provides the legacy PS/2 input devices.

A new ISO boot and interactive cursor/terminal test were not run in the build
environment because QEMU and xorriso are not installed there.
