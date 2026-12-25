#ifndef LUKAUTE_DELL_TOUCHPAD_H
#define LUKAUTE_DELL_TOUCHPAD_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#define DELL_TP_REPORT_ID          0x04
#define DELL_TP_REPORT_SIZE        12

#define DELL_TP_MAX_CONTACTS       16

#define DELL_TP_MAX_X              3211
#define DELL_TP_MAX_Y              2431

typedef struct {
    uint8_t confidence;
    uint8_t tip_switch;
    uint8_t contact_id;

    uint16_t x;
    uint16_t y;

    uint16_t scan_time;

    uint8_t contact_count;
    uint8_t button;

    uint8_t reserved[2];
} dell_touchpad_report_t;


typedef struct {
    bool active;
    bool confidence;
    bool tip_switch;

    uint8_t id;

    uint16_t x;
    uint16_t y;
    uint16_t scan_time;

    uint8_t contact_count;

    uint32_t last_report_sequence;
} dell_touchpad_contact_t;


typedef struct {
    dell_touchpad_contact_t contacts[DELL_TP_MAX_CONTACTS];

    bool button_down;
    bool has_report;

    uint8_t reported_contact_count;
    uint16_t last_scan_time;

    uint32_t reports_received;
} dell_touchpad_state_t;


/* Decode one HID Report ID 0x04 report. */
bool dell_touchpad_decode_report(
    const uint8_t *data,
    size_t length,
    dell_touchpad_report_t *report
);

/* Initialize the touchpad state. */
void dell_touchpad_init(dell_touchpad_state_t *state);

/* Update the contact state using a decoded report. */
void dell_touchpad_update(
    dell_touchpad_state_t *state,
    const dell_touchpad_report_t *report
);

/* Decode a report and update the touchpad state. */
bool dell_touchpad_process_report(
    dell_touchpad_state_t *state,
    const uint8_t *data,
    size_t length
);

/* Get one contact by its Contact ID. */
const dell_touchpad_contact_t *dell_touchpad_get_contact(
    const dell_touchpad_state_t *state,
    uint8_t contact_id
);

/* Count currently active contacts. */
uint8_t dell_touchpad_active_contacts(
    const dell_touchpad_state_t *state
);

void dell_touchpad_input_init(dell_touchpad_state_t *state);
void dell_touchpad_input_update(void);

#endif
