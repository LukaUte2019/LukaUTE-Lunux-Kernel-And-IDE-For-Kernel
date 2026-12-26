#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "dell_touchpad.h"

static void test_hid_descriptor(void)
{
    uint8_t raw[30] = {0};
    raw[0] = 30; /* wHIDDescLength */
    raw[2] = 0x11; raw[3] = 0x01;
    raw[4] = 64;  /* report descriptor length */
    raw[6] = 0x40; raw[7] = 0x00;
    raw[8] = 0x50; raw[9] = 0x00;
    raw[10] = 32; /* maximum input length */
    raw[12] = 0x60; raw[13] = 0x00;
    raw[14] = 16;
    raw[16] = 0x70; raw[17] = 0x00;
    raw[18] = 0x80; raw[19] = 0x00;
    raw[20] = 0xD4; raw[21] = 0x04;
    raw[22] = 0xE2; raw[23] = 0x09;
    raw[24] = 1;

    dell_touchpad_hid_descriptor_t desc;
    memset(&desc, 0, sizeof(desc));
    assert(dell_touchpad_parse_hid_descriptor(raw, sizeof(raw), &desc));
    assert(desc.hid_descriptor_length == 30);
    assert(desc.report_descriptor_length == 64);
    assert(desc.report_descriptor_register == 0x40);
    assert(desc.input_register == 0x50);
    assert(desc.max_input_length == 32);
    assert(desc.command_register == 0x70);
    assert(desc.data_register == 0x80);
    assert(desc.vendor_id == 0x04D4);
    assert(desc.product_id == 0x09E2);

    raw[0] = 4;
    assert(!dell_touchpad_parse_hid_descriptor(raw, sizeof(raw), &desc));
}

static void test_report_descriptor_id_parser(void)
{
    /* Usage Page (Digitizers), Report ID 0x04, one input field. */
    const uint8_t descriptor[] = {
        0x05, 0x0D,
        0x09, 0x05,
        0xA1, 0x01,
        0x85, 0x04,
        0x09, 0x22,
        0x81, 0x02,
        0xC0
    };
    assert(dell_touchpad_report_descriptor_has_id(
        descriptor, sizeof(descriptor), 0x04));
    assert(!dell_touchpad_report_descriptor_has_id(
        descriptor, sizeof(descriptor), 0x05));

    const uint8_t malformed[] = { 0xFE, 0x08, 0x01, 0xAA };
    assert(!dell_touchpad_report_descriptor_has_id(
        malformed, sizeof(malformed), 0x04));
}

static void test_dell_report_decoder(void)
{
    const uint8_t report[12] = {
        0x04, 0x13, 0x20, 0x03, 0x50, 0x02,
        0x34, 0x12, 0x01, 0x01, 0x00, 0x00
    };
    dell_touchpad_state_t state;
    dell_touchpad_init(&state);
    assert(dell_touchpad_process_report(&state, report, sizeof(report)));
    assert(state.has_report);
    assert(state.reports_received == 1);
    assert(state.button_down);
    assert(dell_touchpad_active_contacts(&state) == 1);
    const dell_touchpad_contact_t *contact =
        dell_touchpad_get_contact(&state, 1);
    assert(contact != NULL && contact->active);
    assert(contact->x == 0x0320);
    assert(contact->y == 0x0250);
    assert(contact->scan_time == 0x1234);
}

int main(void)
{
    test_hid_descriptor();
    test_report_descriptor_id_parser();
    test_dell_report_decoder();
    puts("Dell touchpad HID tests passed");
    return 0;
}
