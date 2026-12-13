#include <assert.h>
#include <stdio.h>
#include "input.h"

static input_event_t next_event(void)
{
    input_event_t event;
    assert(input_read_event(&event));
    return event;
}

int main(void)
{
    input_init();

    /* Press A: Linux KEY_A (30), followed by SYN_REPORT. */
    const uint8_t a_down[8] = {0, 0, 0x04, 0, 0, 0, 0, 0};
    input_keyboard_boot_report(a_down, sizeof(a_down));
    input_event_t event = next_event();
    assert(event.type == INPUT_EV_KEY && event.code == 30 && event.value == 1);
    event = next_event();
    assert(event.type == INPUT_EV_SYN && event.code == INPUT_SYN_REPORT);
    assert(input_key_down(30));
    assert(input_keyboard_getchar() == 'a');

    /* Release A. */
    const uint8_t all_up[8] = {0};
    input_keyboard_boot_report(all_up, sizeof(all_up));
    event = next_event();
    assert(event.type == INPUT_EV_KEY && event.code == 30 && event.value == 0);
    event = next_event();
    assert(event.type == INPUT_EV_SYN);
    assert(!input_key_down(30));

    /* Left Shift + A produces uppercase A and a Shift key event. */
    const uint8_t shift_a[8] = {0x02, 0, 0x04, 0, 0, 0, 0, 0};
    input_keyboard_boot_report(shift_a, sizeof(shift_a));
    event = next_event();
    assert(event.type == INPUT_EV_KEY && event.code == 42 && event.value == 1);
    event = next_event();
    assert(event.type == INPUT_EV_KEY && event.code == 30 && event.value == 1);
    event = next_event();
    assert(event.type == INPUT_EV_SYN);
    assert(input_keyboard_getchar() == 'A');

    /* Releasing all keys releases both Shift and A. */
    input_keyboard_boot_report(all_up, sizeof(all_up));
    event = next_event();
    assert(event.type == INPUT_EV_KEY && event.code == 42 && event.value == 0);
    event = next_event();
    assert(event.type == INPUT_EV_KEY && event.code == 30 && event.value == 0);
    event = next_event();
    assert(event.type == INPUT_EV_SYN);

    /* Caps Lock toggles case; Arrow Up is published as Linux KEY_UP (103). */
    const uint8_t caps_down[8] = {0, 0, 0x39, 0, 0, 0, 0, 0};
    input_keyboard_boot_report(caps_down, sizeof(caps_down));
    event = next_event();
    assert(event.type == INPUT_EV_KEY && event.code == 58 && event.value == 1);
    event = next_event();
    assert(event.type == INPUT_EV_SYN);
    input_keyboard_boot_report(all_up, sizeof(all_up));
    event = next_event();
    assert(event.type == INPUT_EV_KEY && event.code == 58 && event.value == 0);
    event = next_event();
    assert(event.type == INPUT_EV_SYN);

    const uint8_t caps_a[8] = {0, 0, 0x04, 0, 0, 0, 0, 0};
    input_keyboard_boot_report(caps_a, sizeof(caps_a));
    event = next_event();
    assert(event.type == INPUT_EV_KEY && event.code == 30 && event.value == 1);
    event = next_event();
    assert(event.type == INPUT_EV_SYN);
    assert(input_keyboard_getchar() == 'A');
    input_keyboard_boot_report(all_up, sizeof(all_up));
    (void)next_event();
    (void)next_event();

    const uint8_t arrow_up[8] = {0, 0, 0x52, 0, 0, 0, 0, 0};
    input_keyboard_boot_report(arrow_up, sizeof(arrow_up));
    event = next_event();
    assert(event.type == INPUT_EV_KEY && event.code == 103 && event.value == 1);
    event = next_event();
    assert(event.type == INPUT_EV_SYN);

    /* HID ErrorRollOver must not turn the error usage into a key press. */
    input_init();
    const uint8_t rollover[8] = {0, 0, 1, 1, 1, 1, 1, 1};
    input_keyboard_boot_report(rollover, sizeof(rollover));
    event = next_event();
    assert(event.type == INPUT_EV_SYN);

    puts("input_host_test: PASS");
    return 0;
}
