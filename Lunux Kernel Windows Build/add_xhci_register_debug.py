from pathlib import Path

p = Path("kernel/xhci.c")
s = p.read_text()

helper = r'''
static void xhci_debug_hex32(uint32_t value)
{
    static const char hex[] = "0123456789ABCDEF";
    char out[9];

    for (int i = 7; i >= 0; i--) {
        out[i] = hex[value & 0xF];
        value >>= 4;
    }
    out[8] = 0;
    serial_print("0x");
    serial_print(out);
}

static void xhci_debug_register(const char *name, uint32_t value)
{
    serial_print("xHCI DEBUG: ");
    serial_print(name);
    serial_print(" = ");
    xhci_debug_hex32(value);
    serial_print("\r\n");
}
'''

if "static void xhci_debug_hex32" not in s:
    marker = "static bool xhci_wait_event("
    if marker not in s:
        raise SystemExit("Could not find xhci_wait_event()")
    s = s.replace(marker, helper + "\n" + marker, 1)

old = '''    serial_print("xHCI ERROR: Timed out waiting for controller event.\\\\r\\\\n");
    return false;'''

new = r'''    serial_print("xHCI ERROR: Timed out waiting for controller event.\r\n");

    xhci_debug_register("USBSTS", op_read32(OP_USBSTS));
    xhci_debug_register("USBCMD", op_read32(OP_USBCMD));
    xhci_debug_register("CRCR low", op_read32(OP_CRCR));
    xhci_debug_register("CRCR high", op_read32(OP_CRCR + 4));
    xhci_debug_register("ERSTSZ", mmio_read32(runtime_offset + RUNTIME_INTR0 + ERSTSZ));
    xhci_debug_register("ERSTBA low", mmio_read32(runtime_offset + RUNTIME_INTR0 + ERSTBA));
    xhci_debug_register("ERSTBA high", mmio_read32(runtime_offset + RUNTIME_INTR0 + ERSTBA + 4));
    xhci_debug_register("ERDP low", mmio_read32(runtime_offset + RUNTIME_INTR0 + ERDP));
    xhci_debug_register("ERDP high", mmio_read32(runtime_offset + RUNTIME_INTR0 + ERDP + 4));
    xhci_debug_register("Doorbell 0", mmio_read32(doorbell_offset));

    xhci_debug_register("Command TRB control", command_ring_virtual[0].control);
    xhci_debug_register("Event TRB control", event_ring_virtual[0].control);

    return false;'''

if old not in s:
    # accommodate actual CRLF string spelling
    old = '    serial_print("xHCI ERROR: Timed out waiting for controller event.\\r\\n");\n    return false;'
    if old not in s:
        raise SystemExit("Could not find timeout block; no changes made.")
    new = new.replace(r'\r\n', r'\r\n')
    s = s.replace(old, new, 1)
else:
    s = s.replace(old, new, 1)

p.write_text(s)
print("Added xHCI timeout register diagnostics.")
