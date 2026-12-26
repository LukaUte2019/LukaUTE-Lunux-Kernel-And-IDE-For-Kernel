from pathlib import Path

p = Path("kernel/xhci.c")
s = p.read_text()

def patch(old, new, label):
    global s
    if old not in s:
        print("SKIPPED (not found or already patched):", label)
        return
    s = s.replace(old, new, 1)
    print("Added:", label)

patch(
'''{
    for (uint32_t wait = 0; wait < 30000000U; wait++) {
        xhci_trb_t event;''',
'''{
    serial_print("xHCI DEBUG: Waiting for event type ");
    serial_print_number(wanted_type);
    serial_print(" slot ");
    serial_print_number(wanted_slot);
    serial_print(" endpoint ");
    serial_print_number(wanted_endpoint);
    serial_print(".\\\\r\\\\n");

    for (uint32_t wait = 0; wait < 30000000U; wait++) {
        xhci_trb_t event;''',
"event wait start"
)

patch(
'''        if (type == wanted_type &&
            (wanted_slot == 0xFFU || slot == wanted_slot) &&''',
'''        serial_print("xHCI DEBUG: Event type ");
        serial_print_number(type);
        serial_print(" slot ");
        serial_print_number(slot);
        serial_print(" endpoint ");
        serial_print_number(endpoint);
        serial_print(" completion ");
        serial_print_number((uint8_t)(event.status >> 24));
        serial_print(".\\\\r\\\\n");

        if (type == wanted_type &&
            (wanted_slot == 0xFFU || slot == wanted_slot) &&''',
"event details"
)

patch(
'''    /* Doorbell 0 rings the command ring. */
    mmio_write32(doorbell_offset, 0);
    return xhci_wait_event(TRB_TYPE_COMMAND_COMPLETION,''',
'''    serial_print("xHCI DEBUG: Command TRB queued at index ");
    serial_print_number(index);
    serial_print(".\\\\r\\\\n");

    serial_print("xHCI DEBUG: Ringing command doorbell.\\\\r\\\\n");
    mmio_write32(doorbell_offset, 0);
    serial_print("xHCI DEBUG: Command doorbell rung.\\\\r\\\\n");

    return xhci_wait_event(TRB_TYPE_COMMAND_COMPLETION,''',
"command submission"
)

patch(
'''    xhci_trb_t event;

    if (!xhci_ring_command(0, 0,
            (TRB_TYPE_ENABLE_SLOT << 10), &event))
        return false;''',
'''    xhci_trb_t event;

    serial_print("xHCI DEBUG: Enable Slot starting.\\\\r\\\\n");

    if (!xhci_ring_command(0, 0,
            (TRB_TYPE_ENABLE_SLOT << 10), &event)) {
        serial_print("xHCI DEBUG: Enable Slot command did not complete.\\\\r\\\\n");
        return false;
    }

    serial_print("xHCI DEBUG: Enable Slot completion received.\\\\r\\\\n");''',
"Enable Slot"
)

patch(
'''    if (!input || !device || !ep0)
        return false;''',
'''    serial_print("xHCI DEBUG: Allocating Address Device contexts.\\\\r\\\\n");

    if (!input || !device || !ep0) {
        serial_print("xHCI ERROR: Context allocation failed.\\\\r\\\\n");
        return false;
    }

    serial_print("xHCI DEBUG: Context allocation successful.\\\\r\\\\n");''',
"Address Device allocation"
)

patch(
'''    if (!xhci_ring_command(input_physical, 0, control, &event)) {
        serial_print("xHCI ERROR: Address Device command timed out.\\\\r\\\\n");''',
'''    serial_print("xHCI DEBUG: Submitting Address Device command.\\\\r\\\\n");

    if (!xhci_ring_command(input_physical, 0, control, &event)) {
        serial_print("xHCI ERROR: Address Device command timed out.\\\\r\\\\n");''',
"Address Device submission"
)

patch(
'''        uint8_t slot = 0;
        if (!xhci_enable_slot(&slot)) {''',
'''        uint8_t slot = 0;

        serial_print("xHCI DEBUG: Calling Enable Slot for port ");
        serial_print_number(port);
        serial_print(".\\\\r\\\\n");

        if (!xhci_enable_slot(&slot)) {''',
"root-port Enable Slot"
)

patch(
'''        if (!xhci_address_device(slot, (uint8_t)port, speed)) {''',
'''        serial_print("xHCI DEBUG: Starting Address Device.\\\\r\\\\n");

        if (!xhci_address_device(slot, (uint8_t)port, speed)) {''',
"root-port Address Device"
)

patch(
'''        if (!xhci_control_get_device_descriptor(
                slot, device_descriptor[slot], 18U)) {''',
'''        serial_print("xHCI DEBUG: Requesting USB device descriptor.\\\\r\\\\n");

        if (!xhci_control_get_device_descriptor(
                slot, device_descriptor[slot], 18U)) {''',
"device descriptor request"
)

p.write_text(s)
print("\\nFinished patching:", p)
