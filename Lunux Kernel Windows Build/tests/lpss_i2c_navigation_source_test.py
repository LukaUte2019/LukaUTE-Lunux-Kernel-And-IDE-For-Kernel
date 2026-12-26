#!/usr/bin/env python3
from pathlib import Path

root = Path(__file__).resolve().parents[1]
pci = (root / "kernel/pci.c").read_text()
i2c = (root / "kernel/intel_lpss_i2c.c").read_text()
input_c = (root / "kernel/input.c").read_text()
cursor = (root / "gui/cursor.c").read_text()

# Dell DSDT says I2C1 is PCI 00:15.1, Intel 8086:06E9.
assert "pci_read_device(0x00U, 0x15U, 0x01U" in pci
assert "candidate.device_id == 0x06E9U" in pci

# The DSDT _PS0 action clears PMEC byte 0x84; this must happen before MMIO.
power = i2c.index("pci_lpss_i2c_power_on(&device)")
map_mmio = i2c.index("memory_map_mmio(")
assert power < map_mmio
assert "pci_write8(device->bus, device->device, device->function,\n               0x84U, 0x00U)" in pci

# Intel LPSS PCI core setup: inspect caps, reset function/APB, remap BAR0.
assert "#define LPSS_PRIV_RESETS       0x204U" in i2c
assert "#define LPSS_PRIV_REMAP_ADDR   0x240U" in i2c
assert "#define LPSS_PRIV_CAPS         0x2FCU" in i2c
assert "reg_write(LPSS_PRIV_RESETS, 0U)" in i2c
assert "LPSS_RESET_FUNC | LPSS_RESET_APB" in i2c
assert "reg_write(LPSS_PRIV_REMAP_ADDR" in i2c
assert "delay_ms(10U)" in i2c

# The touchpad's bus speed and CML-H SDA hold timing are explicitly applied.
assert "reg_write(DW_IC_FS_SCL_HCNT, 216U)" in i2c
assert "reg_write(DW_IC_FS_SCL_LCNT, 324U)" in i2c
assert "reg_write(DW_IC_SDA_HOLD, 50U)" in i2c

# Ctrl navigation is shared by both transports; Ctrl+Enter dispatches a click.
assert "input_key_down(29U) || input_key_down(97U)" in input_c
assert "keyboard_pointer_click_pending = true" in input_c
assert "input_keyboard_take_pointer_click()" in cursor
assert "window_mouse_click(mouse_x, mouse_y)" in cursor

print("LPSS I2C initialization and Ctrl navigation source checks: PASS")
