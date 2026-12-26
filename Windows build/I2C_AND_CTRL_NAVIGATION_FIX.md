> **Current build instructions:** this document contains historical GNU Make commands. The Linux Makefile has been removed. Use `README-WINDOWS.md` and run ` .\build.ps1 ` to build the ISO, ` .\test.ps1 ` for host tests, or ` .\clean.ps1 ` to clean outputs.

# LukaUTE I2C and Ctrl-navigation update

## I2C bring-up

The Dell G5 15 5500 DSDT supplied with this project identifies the touchpad's
parent as `\_SB.PCI0.I2C1`, at PCI `_ADR` `0x00150001` (PCI `00:15.1`), and
identifies the HID-over-I2C endpoint as `DELL09E2` at address `0x2C`, HID
Descriptor Register `0x20`, 400 kHz.

The previous I2C path enabled PCI memory decoding and mapped BAR0, then went
straight into the DesignWare registers. It omitted the LPSS parent setup used
by the upstream Intel PCI core and the Dell ACPI `_PS0` power transition.

The new sequence is:

1. Prefer PCI `00:15.1` / `8086:06E9`, with an ID-based fallback scan.
2. Write byte `0x00` to PCI config offset `0x84`, matching the DSDT's `_PS0`
   method (PMEC = 0).
3. Wait 10 ms for the D3-to-D0 transition.
4. Map BAR0 and read LPSS private CAPS at `BAR0 + 0x2FC`.
5. Assert and deassert LPSS function/APB reset at `BAR0 + 0x204`.
6. Program the LPSS BAR remap register at `BAR0 + 0x240`.
7. Disable the DesignWare block, then configure 400 kHz timing and the
   230 ns SDA hold time before enabling it.

The PCI command register is changed with 16-bit accesses, avoiding writes to
adjacent status bits that are write-one-to-clear.

## Keyboard navigation

- Ctrl+Arrow moves the desktop pointer (16 px per step), on both PS/2 and USB
  keyboards. USB held-arrow reports are repeated by the existing repeat path.
- Ctrl+Enter triggers `window_mouse_click()` at the pointer's position.
- The synthetic click is one-shot and Ctrl+Enter is not inserted into terminal
  input as a newline.
- Plain arrows remain regular key events and do not move the pointer.

## Verification

The freestanding kernel compiles and `make test-all` includes the existing
host tests plus a source-integration regression test for LPSS initialization
ordering and Ctrl navigation. These tests do not emulate real PCI config-space
I/O, the LPSS reset block, or the HID-over-I2C touchpad. Final confirmation
requires booting this build on the Dell G5 15 5500 and checking the serial log.

Expected additional serial messages include:

```text
LPSS I2C: ACPI _PS0 PMEC 0x84 ... -> 0x00000000
LPSS I2C: private CAPS=...
LPSS I2C: private reset deasserted; BAR remap programmed.
LPSS I2C: DesignWare controller ready; polling mode, FIFO=...
Dell touchpad: HID-over-I2C descriptor found; VID=... PID=...
Dell touchpad input driver ready.
```

If bring-up still fails, the PMEC, private CAPS, reset, and BAR-remap messages
will narrow down the failure stage instead of reporting only that I2C is
unavailable.
