> **Current build instructions:** this document contains historical GNU Make commands. The Linux Makefile has been removed. Use `README-WINDOWS.md` and run ` .\build.ps1 ` to build the ISO, ` .\test.ps1 ` for host tests, or ` .\clean.ps1 ` to clean outputs.

# LukaUTE PixArt 093a:2510 hardware test

## Target hardware

The supplied Linux inventory identifies the target mouse as:

- USB VID:PID: `093a:2510` (PixArt optical mouse)
- Linux USB path: `1-2`
- USB speed: Low-Speed (1.5 Mbit/s)
- Host controller: Intel Comet Lake xHCI `8086:06ed`, PCI `00:14.0`

The PCI enumerator now prefers this exact Intel controller when present, while retaining a generic xHCI fallback on other systems.

## Changes in this build

1. Root-port enumeration always performs a USB2 port reset before allocating a fresh xHCI Slot, even if firmware left `PORTSC.PED` set. It clears stale PORTSC change bits safely and waits for `PRC` with `PR` deasserted before continuing.
2. The reset result logs `CCS`, `PED`, and the post-reset speed. The device should report speed ID `2` for this Low-Speed mouse.
3. PCI diagnostics print the selected BDF, VID:DID, MMIO BAR and xHCI capability summary.
4. HID diagnostics print the selected mouse interface, endpoint address, packet size, interval and Boot/Report Protocol.
5. If `093a:2510` does not expose a Boot Mouse interface, LukaUTE searches its generic HID interface and leaves it in Report Protocol. The actual descriptor supplied from Linux declares an 8-byte report: byte 0 buttons/padding, bytes 1-2 vendor-defined data, byte 3 signed wheel, bytes 4-5 signed 16-bit relative X, and bytes 6-7 signed 16-bit relative Y.
6. The HID input path now decodes that exact 8-byte PixArt report rather than treating bytes 1 and 2 as 8-bit X/Y.
6. `make iso` now applies `chmod +x` to the bundled Limine utility before running `bios-install`, avoiding the ZIP executable-mode problem.

## Build on Linux

From the `Lunux Kernel` directory:

```bash
make clean
make -j2
make test-input
make test-fat32
```

To make the bootable ISO, install the required ISO tool first:

```bash
sudo apt install xorriso
make iso
```

## Test on the Dell G5

1. Connect the PixArt mouse directly to the same USB-A port that Linux reports as `1-2`.
2. Boot the newly built `LukaUTE.iso` (not an older ISO copy).
3. Watch the serial/framebuffer log for the following stages:

```text
xHCI: Selected PCI controller BDF 0:20.0 VID=0x8086 DID=0x06ED.
xHCI: Resetting root port 2 with USB2 Port Reset.
xHCI: Reset complete; CCS=1 PED=1 speed=2 PRC/WRC observed.
USB device found: VID=0x093A PID=0x2510
USB HID: Mouse ...
USB HID: Interrupt IN endpoint configured for mouse.
USB HID: Mouse polling started. Move the mouse!
USB HID: Mouse report bytes=8 data=00 00 00 00 00 00 00 00
```

BDF is printed as decimal in the current log, so `0:20.0` corresponds to PCI `00:14.0`.

The exact endpoint address, packet size and interval depend on the descriptor returned by the mouse.

## How to interpret failures

- No `8086:06ED`: PCI config scan or device selection problem.
- BAR/MMIO failure: PCI memory decode, BAR or page mapping problem.
- Root port 2 not connected / speed 0: wrong port mapping or physical port/controller path.
- Root port reset timeout: inspect final PORTSC value; focus on xHCI reset and port state.
- `Enable Slot` / `Address Device` failure: inspect command completion code, DMA addresses and contexts.
- Mouse VID/PID found but HID interface not found: inspect configuration/HID descriptors.
- Interrupt endpoint configured but no successful reports: inspect transfer-ring/event-ring processing and report packet.
- Mouse report bytes are printed for the first eight reports; changing X/Y bytes should appear when the mouse moves.
- Reports arrive but cursor does not move: inspect HID report parsing and GUI cursor path.

## Validation status

The kernel ELF builds and the existing `test-input` and `test-fat32` tests pass. This environment does not have `xorriso`, QEMU or the Dell's physical USB controller attached, so an ISO build and real-hardware mouse test have not been performed here. The hardware test above is still required before calling the driver verified.
