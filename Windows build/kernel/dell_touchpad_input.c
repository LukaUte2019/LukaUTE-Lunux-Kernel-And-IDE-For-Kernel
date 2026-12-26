#include <stdint.h>
#include <stdbool.h>

#include "dell_touchpad.h"
#include "usb_hid.h"

static dell_touchpad_state_t *touchpad_state;

static bool previous_button;
static bool previous_primary;
static uint8_t previous_primary_id;

static uint16_t previous_x;
static uint16_t previous_y;

void dell_touchpad_input_init(dell_touchpad_state_t *state)
{
    touchpad_state = state;

    previous_button = false;
    previous_primary = false;
    previous_primary_id = 0;

    previous_x = 0;
    previous_y = 0;
}

void dell_touchpad_input_update(void)
{
    if (touchpad_state == 0 || !touchpad_state->has_report)
        return;

    const dell_touchpad_contact_t *primary = 0;

    /*
     * Select the active contact with the lowest contact ID.
     * Only this finger controls the pointer.
     */
    for (uint8_t i = 0; i < DELL_TP_MAX_CONTACTS; i++) {
        const dell_touchpad_contact_t *contact =
            &touchpad_state->contacts[i];

        if (!contact->active)
            continue;

        if (primary == 0 ||
            contact->id < primary->id) {
            primary = contact;
        }
    }

    int32_t dx = 0;
    int32_t dy = 0;

    if (primary != 0) {
        if (previous_primary &&
            previous_primary_id == primary->id) {

            dx = ((int32_t)primary->x - previous_x) / 4;
            dy = ((int32_t)primary->y - previous_y) / 4;
        }

        previous_x = primary->x;
        previous_y = primary->y;
        previous_primary_id = primary->id;
        previous_primary = true;

    } else {
        previous_primary = false;
    }

    bool button = touchpad_state->button_down;

    bool movement = dx != 0 || dy != 0;
    bool button_changed = button != previous_button;

    if (movement || button_changed) {
        usb_hid_pointer_event(
            POINTER_SOURCE_TOUCHPAD,
            button ? 1U : 0U,
            dx,
            dy,
            0,
            false
        );
    }

    previous_button = button;
}
