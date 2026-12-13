#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#define MOUSE_SENSITIVITY 4
#define CURSOR_WIDTH 13
#define CURSOR_HEIGHT 17

#include "usb_hid.h"
#include "input.h"
#include "cursor.h"
#include "desktop.h"
#include "window.h"
#include "framebuffer.h"

static uint8_t mouse_buttons = 0;
static bool mouse_initialized = false;

void usb_hid_init(void)
{
    mouse_buttons = 0;
    mouse_initialized = true;
}

bool usb_hid_mouse_report(const uint8_t *report, size_t length)
{
    if (!mouse_initialized || report == NULL || length < 3)
        return false;

    uint8_t old_buttons = mouse_buttons;
    uint8_t buttons = report[0] & 0x07;

    int dx = (int8_t)report[1];
    int dy = (int8_t)report[2];

    mouse_buttons = buttons;

    /* Publish normalized events before updating GUI-specific consumers. */
    input_report_rel(INPUT_REL_X, dx);
    input_report_rel(INPUT_REL_Y, dy);
    input_report_key(INPUT_BTN_LEFT, (buttons & 0x01U) != 0);
    input_report_key(INPUT_BTN_RIGHT, (buttons & 0x02U) != 0);
    input_report_key(INPUT_BTN_MIDDLE, (buttons & 0x04U) != 0);
    if (length >= 4U)
        input_report_rel(INPUT_REL_WHEEL, (int8_t)report[3]);
    input_sync();

    int old_cursor_x = cursor_x();
    int old_cursor_y = cursor_y();

    if (dx != 0 || dy != 0) {
        cursor_move(
            dx * MOUSE_SENSITIVITY,
            dy * MOUSE_SENSITIVITY
        );
    }

    int new_cursor_x = cursor_x();
    int new_cursor_y = cursor_y();

    bool cursor_moved =
        old_cursor_x != new_cursor_x ||
        old_cursor_y != new_cursor_y;

    bool full_redraw = false;

    /* Handle a newly pressed left button. */
    if ((buttons & 1U) && !(old_buttons & 1U)) {
        window_mouse_click(new_cursor_x, new_cursor_y);
        full_redraw = true;
    }

    /* Update a window currently being dragged. */
    bool window_moved = window_mouse_move(
        new_cursor_x,
        new_cursor_y,
        (buttons & 1U) != 0
    );

    if (full_redraw) {
        /*
         * A click may change focus, close a window,
         * or activate an application button.
         */
        desktop_draw();
    } else if (window_moved) {
        int damage_x, damage_y, damage_w, damage_h;

        window_get_drag_damage(
            &damage_x,
            &damage_y,
            &damage_w,
            &damage_h
        );

        /* Include the cursor's old and new positions. */
        int cursor_left =
            old_cursor_x < new_cursor_x ? old_cursor_x : new_cursor_x;

        int cursor_top =
            old_cursor_y < new_cursor_y ? old_cursor_y : new_cursor_y;

        int cursor_right =
            (old_cursor_x > new_cursor_x ? old_cursor_x : new_cursor_x)
            + CURSOR_WIDTH;

        int cursor_bottom =
            (old_cursor_y > new_cursor_y ? old_cursor_y : new_cursor_y)
            + CURSOR_HEIGHT;

        int damage_right = damage_x + damage_w;
        int damage_bottom = damage_y + damage_h;

        if (cursor_left < damage_x)
            damage_x = cursor_left;

        if (cursor_top < damage_y)
            damage_y = cursor_top;

        if (cursor_right > damage_right)
            damage_right = cursor_right;

        if (cursor_bottom > damage_bottom)
            damage_bottom = cursor_bottom;

        desktop_draw_region(
            damage_x,
            damage_y,
            damage_right - damage_x,
            damage_bottom - damage_y
        );
    } else if (cursor_moved) {
        /*
         * Normal mouse movement only updates the old and
         * new cursor rectangles. No full desktop redraw.
         */
        int left =
            old_cursor_x < new_cursor_x ? old_cursor_x : new_cursor_x;

        int top =
            old_cursor_y < new_cursor_y ? old_cursor_y : new_cursor_y;

        int right =
            (old_cursor_x > new_cursor_x ? old_cursor_x : new_cursor_x)
            + CURSOR_WIDTH;

        int bottom =
            (old_cursor_y > new_cursor_y ? old_cursor_y : new_cursor_y)
            + CURSOR_HEIGHT;

        framebuffer_present_region(
            left,
            top,
            right - left,
            bottom - top
        );
    }

    return true;
}

uint8_t usb_hid_mouse_buttons(void)
{
    return mouse_buttons;
}
