#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#define MOUSE_SENSITIVITY_DEFAULT 4
#define MOUSE_SENSITIVITY_PS2 1
#define MOUSE_SENSITIVITY_TOUCHPAD 1
#define CURSOR_WIDTH 13
#define CURSOR_HEIGHT 17

#include "usb_hid.h"
#include "input.h"
#include "cursor.h"
#include "desktop.h"
#include "window.h"
#include "framebuffer.h"

static uint8_t pointer_buttons[POINTER_SOURCE_COUNT] = {0};
static bool mouse_initialized = false;

void usb_hid_init(void)
{
    for (uint8_t i = 0; i < POINTER_SOURCE_COUNT; i++)
        pointer_buttons[i] = 0;

    mouse_initialized = true;
}

bool usb_hid_pointer_event(uint8_t source,
                           uint8_t buttons,
                                 int32_t dx,
                                 int32_t dy,
                                 int32_t wheel,
                                 bool has_wheel)
{
    if (!mouse_initialized || source >= POINTER_SOURCE_COUNT)
        return false;

    uint8_t old_buttons = pointer_buttons[source];
    buttons &= 0x07U;
    pointer_buttons[source] = buttons;

    /* Publish normalized events before updating GUI-specific consumers. */
    input_report_rel(INPUT_REL_X, dx);
    input_report_rel(INPUT_REL_Y, dy);
    input_report_key(INPUT_BTN_LEFT, (buttons & 0x01U) != 0);
    input_report_key(INPUT_BTN_RIGHT, (buttons & 0x02U) != 0);
    input_report_key(INPUT_BTN_MIDDLE, (buttons & 0x04U) != 0);
    if (has_wheel)
        input_report_rel(INPUT_REL_WHEEL, wheel);
    input_sync();

    int old_cursor_x = cursor_x();
    int old_cursor_y = cursor_y();

    if (dx != 0 || dy != 0) {
        /* Clamp before scaling to avoid integer overflow on malformed reports. */
        if (dx > 8191) dx = 8191;
        if (dx < -8191) dx = -8191;
        if (dy > 8191) dy = 8191;
        if (dy < -8191) dy = -8191;
        /* PS/2 packets are already in device counts; keep them 1:1.
           USB mice/touchpads retain the existing desktop sensitivity. */
        int sensitivity = source == POINTER_SOURCE_PS2
                        ? MOUSE_SENSITIVITY_PS2
                        : (source == POINTER_SOURCE_TOUCHPAD
                           ? MOUSE_SENSITIVITY_TOUCHPAD
                           : MOUSE_SENSITIVITY_DEFAULT);
        cursor_move((int)(dx * sensitivity),
                    (int)(dy * sensitivity));
    }

    int new_cursor_x = cursor_x();
    int new_cursor_y = cursor_y();

    bool cursor_moved = old_cursor_x != new_cursor_x ||
                        old_cursor_y != new_cursor_y;
    bool full_redraw = false;

    /* Handle a newly pressed left button. */
    if ((buttons & 1U) && !(old_buttons & 1U)) {
        window_mouse_click(new_cursor_x, new_cursor_y);
        full_redraw = true;
    }

    /* Update a window currently being dragged. */
    bool window_moved = window_mouse_move(
        new_cursor_x, new_cursor_y, (buttons & 1U) != 0);

    if (full_redraw) {
        desktop_draw();
    } else if (window_moved) {
        int damage_x, damage_y, damage_w, damage_h;
        window_get_drag_damage(&damage_x, &damage_y, &damage_w, &damage_h);

        int cursor_left = old_cursor_x < new_cursor_x ? old_cursor_x : new_cursor_x;
        int cursor_top = old_cursor_y < new_cursor_y ? old_cursor_y : new_cursor_y;
        int cursor_right = (old_cursor_x > new_cursor_x ? old_cursor_x : new_cursor_x)
                           + CURSOR_WIDTH;
        int cursor_bottom = (old_cursor_y > new_cursor_y ? old_cursor_y : new_cursor_y)
                            + CURSOR_HEIGHT;
        int damage_right = damage_x + damage_w;
        int damage_bottom = damage_y + damage_h;

        if (cursor_left < damage_x) damage_x = cursor_left;
        if (cursor_top < damage_y) damage_y = cursor_top;
        if (cursor_right > damage_right) damage_right = cursor_right;
        if (cursor_bottom > damage_bottom) damage_bottom = cursor_bottom;

        desktop_draw_region(damage_x, damage_y,
                            damage_right - damage_x,
                            damage_bottom - damage_y);
    } else if (cursor_moved) {
        int left = old_cursor_x < new_cursor_x ? old_cursor_x : new_cursor_x;
        int top = old_cursor_y < new_cursor_y ? old_cursor_y : new_cursor_y;
        int right = (old_cursor_x > new_cursor_x ? old_cursor_x : new_cursor_x)
                    + CURSOR_WIDTH;
        int bottom = (old_cursor_y > new_cursor_y ? old_cursor_y : new_cursor_y)
                     + CURSOR_HEIGHT;
        framebuffer_present_region(left, top, right - left, bottom - top);
    }

    return true;
}

bool usb_hid_mouse_report(const uint8_t *report, size_t length)
{
    if (report == NULL || length < 3U)
        return false;

    int32_t dx = (int8_t)report[1];
    int32_t dy = (int8_t)report[2];
    int32_t wheel = length >= 4U ? (int8_t)report[3] : 0;
    return usb_hid_pointer_event(
        POINTER_SOURCE_USB, report[0], dx, dy, wheel, length >= 4U
    );
}

bool usb_hid_pixart_093a_2510_report(const uint8_t *report, size_t length)
{
    if (report == NULL || length < 8U)
        return false;

    /*
     * Parsed from the descriptor supplied for VID:PID 093A:2510:
     *   byte 0: three button bits + five constant padding bits
     *   byte 1-2: vendor-defined absolute data (not X/Y movement)
     *   byte 3: signed 8-bit relative wheel
     *   byte 4-5: signed 16-bit relative X, little-endian
     *   byte 6-7: signed 16-bit relative Y, little-endian
     * No Report ID is declared, so the report starts at byte zero.
     */
    uint8_t buttons = report[0] & 0x07U;
    int16_t dx = (int16_t)((uint16_t)report[4] |
                           ((uint16_t)report[5] << 8));
    int16_t dy = (int16_t)((uint16_t)report[6] |
                           ((uint16_t)report[7] << 8));
    int8_t wheel = (int8_t)report[3];

    return usb_hid_pointer_event(
        POINTER_SOURCE_USB, buttons, dx, dy, wheel, true
    );
}

uint8_t usb_hid_mouse_buttons(void)
{
    return pointer_buttons[POINTER_SOURCE_USB];
}
