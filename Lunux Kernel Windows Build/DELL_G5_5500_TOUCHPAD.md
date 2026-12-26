# Dell G5 15 5500 internal touchpad support

This change adds a hardware path for the Dell G5 15 5500 internal touchpad.
It is not a PS/2 or USB HID device: the supplied DSDT identifies it as a HID-over-I2C
client on Intel LPSS I2C controller 1.

## Hardware facts recovered from the supplied ACPI table

The `dsdt.dsl` shipped in this source archive describes:

- ACPI path: `\\_SB.PCI0.I2C1.TPDA`
- Hardware ID: `DELL09E2`
- Compatible ID: `PNP0C50` (HID over I2C)
- I2C controller: `I2C1`, PCI device `8086:06E9`
- I2C address: `0x2C`
- HID descriptor register: `0x20` (ACPI `HID2` / `BADR`)
- Bus rate: 400 kHz

The PCI scan was already able to find `8086:06E9`, but the previous kernel only
printed BAR diagnostics. It did not initialize the controller, read the HID
Descriptor, send HID-over-I2C power/reset commands, or poll input reports.

## New implementation

- Intel LPSS DesignWare I2C MMIO initialization through PCI BAR0/BAR1.
- 400 kHz Fast-mode configuration for the Comet Lake-H 216 MHz LPSS clock.
- Polled DesignWare I2C transfers using TX/RX FIFO handling, repeated START,
  STOP, timeout and TX-abort detection.
- HID-over-I2C descriptor read at register `0x20`.
- SET_POWER(ON), host RESET, and report descriptor retrieval.
- Polled input report reads with the HID-over-I2C 16-bit length prefix removed.
- DELL09E2 Report ID `0x04` reports are passed to the existing touch-contact
  decoder and then into LukaUTE's normalized pointer event path.
- Touchpad movement has its own 1:1 pointer sensitivity, independent of USB mice.

## Important limitations

- This kernel still does not implement an ACPI interpreter or GPIO interrupt
  controller handler for the touchpad's ACPI `GpioInt` resource. To avoid
  depending on that missing interrupt path, the first version polls the I2C
  device at approximately 250 Hz using TSC pacing.
- The existing DELL09E2 report decoder expects the 12-byte Report ID `0x04`
  packet layout already encoded in `kernel/dell_touchpad.c`. The driver reads
  the live report descriptor and logs whether Report ID `0x04` is present, but
  does not yet parse arbitrary HID multitouch report layouts.
- The controller clock and touchpad descriptor values are based on the supplied
  Dell G5 15 5500 DSDT and Comet Lake-H LPSS configuration. A runtime test on
  the actual laptop is still required. If the PCI BAR or `COMP_TYPE` differs,
  the driver fails safely and leaves PS/2/USB pointer devices available.
- QEMU's usual `-machine q35` does not emulate the Dell internal I2C controller
  or this touchpad. Test the driver on the Dell G5 15 5500 hardware, not in a
  generic QEMU machine.

## Serial output to look for

Successful initialization should look similar to:

```text
LPSS I2C: 8086:06E9 BAR0 MMIO=... COMP_TYPE=44570140
LPSS I2C: DesignWare controller ready; polling mode, FIFO=...
Dell touchpad: HID-over-I2C descriptor found; VID=... PID=...
Dell touchpad: report descriptor bytes=...
Dell touchpad: maximum input bytes=...
Dell touchpad: HID Report ID 0x04 confirmed.
Dell touchpad: HID-over-I2C initialized; polled input enabled.
```

A failed touchpad probe does not stop the kernel from starting; the built-in
PS/2 mouse and USB HID devices remain available.

## LPSS PCI initialization update

The current PCI-bound `8086:06E9` path follows the Intel LPSS core sequence
rather than touching the DesignWare registers immediately:

1. Select ACPI I2C1 at PCI `00:15.1` when present.
2. Apply the Dell DSDT `_PS0` action by writing zero to config byte `0x84`.
3. Wait 10 ms after the transition to D0.
4. Read the LPSS private capability register at BAR0 + `0x2FC` and confirm
   that the controller type is I2C.
5. Assert then deassert the function/APB reset bits at BAR0 + `0x204`.
6. Program the BAR0 remap address at BAR0 + `0x240`.
7. Configure the DesignWare I2C block for the DSDT's 400 kHz bus and 230 ns
   SDA hold requirement before enabling transfers.

The private block offsets and reset sequence follow Intel's upstream LPSS PCI
core implementation. Hardware operation must still be verified on the physical
Dell because host tests cannot exercise privileged PCI configuration I/O or the
laptop's LPSS controller.

## Keyboard navigation

- `Ctrl + Up/Down/Left/Right`: move the desktop pointer by 16 pixels per key
  step. PS/2 typematic and USB HID held-key repeats are supported.
- `Ctrl + Enter`: dispatch a click at the current pointer position, selecting
  the button or window control underneath it. It is one-shot per key press and
  does not type a newline into the terminal.
- Arrow keys without Ctrl remain ordinary application/terminal keys.
