#include "dell_touchpad.h"


/*
 * Read a 16-bit little-endian integer.
 */
static uint16_t read_le16(const uint8_t *data)
{
    return (uint16_t)data[0] |
           ((uint16_t)data[1] << 8);
}


/*
 * Decode Dell DELL09E2 HID Report ID 0x04.
 *
 * Expected report:
 *
 * Byte 0:     Report ID
 * Byte 1:     Confidence, Tip Switch, reserved, Contact ID
 * Bytes 2-3:  X coordinate
 * Bytes 4-5:  Y coordinate
 * Bytes 6-7:  Scan Time
 * Byte 8:     Contact Count field
 * Byte 9:     Button state and padding
 * Bytes 10-11: Reserved
 */
bool dell_touchpad_decode_report(
    const uint8_t *data,
    size_t length,
    dell_touchpad_report_t *report
)
{
    if (data == NULL || report == NULL)
        return false;

    if (length < DELL_TP_REPORT_SIZE)
        return false;

    if (data[0] != DELL_TP_REPORT_ID)
        return false;

    uint8_t flags = data[1];

    report->confidence = flags & 0x01;
    report->tip_switch = (flags >> 1) & 0x01;
    report->contact_id = (flags >> 4) & 0x0F;

    report->x = read_le16(&data[2]);
    report->y = read_le16(&data[4]);

    report->scan_time = read_le16(&data[6]);

    report->contact_count = data[8];

    report->button = data[9] & 0x01;

    report->reserved[0] = data[10];
    report->reserved[1] = data[11];

    return true;
}


/*
 * Initialize all touchpad contacts.
 */
void dell_touchpad_init(dell_touchpad_state_t *state)
{
    if (state == NULL)
        return;

    for (uint8_t i = 0; i < DELL_TP_MAX_CONTACTS; i++) {
        state->contacts[i].active = false;
        state->contacts[i].confidence = false;
        state->contacts[i].tip_switch = false;

        state->contacts[i].id = i;

        state->contacts[i].x = 0;
        state->contacts[i].y = 0;
        state->contacts[i].scan_time = 0;

        state->contacts[i].contact_count = 0;
        state->contacts[i].last_report_sequence = 0;
    }

    state->button_down = false;
    state->has_report = false;

    state->reported_contact_count = 0;
    state->last_scan_time = 0;

    state->reports_received = 0;
}


/*
 * Update the state of one contact.
 *
 * Each HID report describes one contact.
 * A report with Tip Switch = 0 releases that contact.
 */
void dell_touchpad_update(
    dell_touchpad_state_t *state,
    const dell_touchpad_report_t *report
)
{
    if (state == NULL || report == NULL)
        return;

    if (report->contact_id >= DELL_TP_MAX_CONTACTS)
        return;

    dell_touchpad_contact_t *contact =
        &state->contacts[report->contact_id];

    contact->id = report->contact_id;

    contact->confidence = report->confidence != 0;
    contact->tip_switch = report->tip_switch != 0;

    /*
     * Tip Switch determines whether the finger is touching.
     * Confidence is retained separately for palm/reliability handling.
     */
    contact->active = contact->tip_switch;

    contact->x = report->x;
    contact->y = report->y;
    contact->scan_time = report->scan_time;

    contact->contact_count = report->contact_count;

    state->reports_received++;

    contact->last_report_sequence = state->reports_received;

    state->button_down = report->button != 0;

    state->reported_contact_count = report->contact_count;
    state->last_scan_time = report->scan_time;

    state->has_report = true;
}


/*
 * Decode and update in one operation.
 *
 * The supplied buffer must contain the HID report itself,
 * starting with Report ID 0x04.
 */
bool dell_touchpad_process_report(
    dell_touchpad_state_t *state,
    const uint8_t *data,
    size_t length
)
{
    if (state == NULL)
        return false;

    dell_touchpad_report_t report;

    if (!dell_touchpad_decode_report(data, length, &report))
        return false;

    dell_touchpad_update(state, &report);

    return true;
}


/*
 * Get a contact using its HID Contact ID.
 */
const dell_touchpad_contact_t *dell_touchpad_get_contact(
    const dell_touchpad_state_t *state,
    uint8_t contact_id
)
{
    if (state == NULL)
        return NULL;

    if (contact_id >= DELL_TP_MAX_CONTACTS)
        return NULL;

    return &state->contacts[contact_id];
}


/*
 * Count active fingers.
 *
 * Do not use the raw Contact Count field for this.
 * Your captured reports showed that this field can be zero
 * while another contact is still active.
 */
uint8_t dell_touchpad_active_contacts(
    const dell_touchpad_state_t *state
)
{
    if (state == NULL)
        return 0;

    uint8_t count = 0;

    for (uint8_t i = 0; i < DELL_TP_MAX_CONTACTS; i++) {
        if (state->contacts[i].active)
            count++;
    }

    return count;
}
