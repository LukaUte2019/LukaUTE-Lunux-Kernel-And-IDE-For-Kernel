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
    int32_t nav_dx = 0, nav_dy = 0;
    input_keyboard_take_pointer_delta(&nav_dx, &nav_dy);
    assert(nav_dx == 0 && nav_dy == 0); /* Plain arrows do not steer the pointer. */
    input_keyboard_boot_report(all_up, sizeof(all_up));
    while (input_read_event(&event)) { }

    /* USB Ctrl+Up moves the pointer, including synthesized key repeat. */
    const uint8_t ctrl_up[8] = {0x01, 0, 0x52, 0, 0, 0, 0, 0};
    input_keyboard_boot_report(ctrl_up, sizeof(ctrl_up));
    while (input_read_event(&event)) { }
    input_keyboard_take_pointer_delta(&nav_dx, &nav_dy);
    assert(nav_dx == 0 && nav_dy == -16);
    for (unsigned i = 0; i < 30; ++i)
        input_keyboard_boot_report(ctrl_up, sizeof(ctrl_up));
    input_keyboard_take_pointer_delta(&nav_dx, &nav_dy);
    assert(nav_dx == 0 && nav_dy < -16);

    /* Ctrl+Enter requests a click and must not inject a newline into a shell. */
    const uint8_t ctrl_enter[8] = {0x01, 0, 0x28, 0, 0, 0, 0, 0};
    input_keyboard_boot_report(ctrl_enter, sizeof(ctrl_enter));
    while (input_read_event(&event)) { }
    assert(input_keyboard_take_pointer_click());
    assert(!input_keyboard_take_pointer_click());
    assert(input_keyboard_getchar() == -1);
    input_keyboard_boot_report(all_up, sizeof(all_up));
    while (input_read_event(&event)) { }

    /* PS/2 Set-1 and USB HID share the same Ctrl navigation behavior. */
    input_init();
    input_keyboard_keycode(29, true);  /* Left Ctrl */
    input_keyboard_keycode(106, true); /* Ctrl+Right */
    input_keyboard_take_pointer_delta(&nav_dx, &nav_dy);
    assert(nav_dx == 16 && nav_dy == 0);
    input_keyboard_keycode(106, false);
    input_keyboard_keycode(28, true);  /* Ctrl+Enter */
    assert(input_keyboard_take_pointer_click());
    assert(input_keyboard_getchar() == -1);
    input_keyboard_keycode(28, false);
    input_keyboard_keycode(29, false);

    input_keyboard_keycode(106, true); /* Plain Right is an ordinary key. */
    input_keyboard_take_pointer_delta(&nav_dx, &nav_dy);
    assert(nav_dx == 0 && nav_dy == 0);
    input_keyboard_keycode(106, false);

    /* Plain Enter still goes to terminal input. */
    input_keyboard_keycode(28, true);
    assert(input_keyboard_getchar() == '\n');
    input_keyboard_keycode(28, false);

    /* HID ErrorRollOver must not turn the error usage into a key press. */
    input_init();
    const uint8_t rollover[8] = {0, 0, 1, 1, 1, 1, 1, 1};
    input_keyboard_boot_report(rollover, sizeof(rollover));
    event = next_event();
    assert(event.type == INPUT_EV_SYN);

    puts("input_host_test: PASS");
    return 0;
}
