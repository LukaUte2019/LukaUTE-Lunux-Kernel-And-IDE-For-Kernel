#ifndef LUKAUTE_INPUT_H
#define LUKAUTE_INPUT_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

/* Linux input-event style event classes and a useful subset of key codes. */
enum {
    INPUT_EV_SYN = 0,
    INPUT_EV_KEY = 1,
    INPUT_EV_REL = 2
};

enum {
    INPUT_SYN_REPORT = 0,
    INPUT_REL_X = 0,
    INPUT_REL_Y = 1,
    INPUT_REL_WHEEL = 8,
    INPUT_BTN_LEFT = 0x110,
    INPUT_BTN_RIGHT = 0x111,
    INPUT_BTN_MIDDLE = 0x112
};

typedef struct {
    uint16_t type;
    uint16_t code;
    int32_t value; /* key: 0=up, 1=down, 2=repeat; relative: signed delta */
} input_event_t;

void input_init(void);
bool input_read_event(input_event_t *event);
bool input_key_down(uint16_t keycode);
void input_report_key(uint16_t keycode, int value);
/* Shared PS/2 and USB keyboard path; queues translated ASCII on key-down. */
void input_keyboard_keycode(uint16_t keycode, bool pressed);
void input_report_rel(uint16_t code, int32_t value);
void input_sync(void);

/* Decode an 8-byte USB HID Boot Keyboard input report. */
void input_keyboard_boot_report(const uint8_t *report, size_t length);

/* Read translated ASCII from the keyboard, or -1 when no character is ready. */
int input_keyboard_getchar(void);

/* Consume accumulated keyboard-arrow navigation in normalized screen pixels. */
void input_keyboard_take_pointer_delta(int32_t *dx, int32_t *dy);
/* Ctrl+Enter requests a desktop selection/click at the current pointer. */
bool input_keyboard_take_pointer_click(void);

#endif
