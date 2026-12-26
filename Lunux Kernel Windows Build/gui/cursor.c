#include <stdint.h>
#include <stdbool.h>

#include "cursor.h"
#include "framebuffer.h"
#include "input.h"
#include "desktop.h"
#include "window.h"

#define CURSOR_WIDTH  13
#define CURSOR_HEIGHT 17

static int mouse_x;
static int mouse_y;

static uint32_t background[CURSOR_HEIGHT][CURSOR_WIDTH];

static int saved_width;
static int saved_height;
static bool background_saved = false;

static const char *arrow[] = {
    "X............",
    "XX...........",
    "X.X..........",
    "X..X.........",
    "X...X........",
    "X....X.......",
    "X.....X......",
    "X......X.....",
    "X.......X....",
    "X........X...",
    "X.....XXXXX..",
    "X..X..X.......",
    "X.X....X......",
    "XX.....XX.....",
    "X.......XX....",
    "............"
};

static void clamp_position(int *x, int *y)
{
    int max_x = (int)framebuffer_width() - 1;
    int max_y = (int)framebuffer_height() - 1;

    if (max_x < 0 || max_y < 0) {
        *x = 0;
        *y = 0;
        return;
    }

    if (*x < 0) *x = 0;
    if (*y < 0) *y = 0;
    if (*x > max_x) *x = max_x;
    if (*y > max_y) *y = max_y;
}

static void restore_background(void)
{
    if (!background_saved)
        return;

    for (int y = 0; y < saved_height; y++) {
        for (int x = 0; x < saved_width; x++) {
            framebuffer_pixel(
                mouse_x + x,
                mouse_y + y,
                background[y][x]
            );
        }
    }

    background_saved = false;
}

void cursor_init(void)
{
    mouse_x = (int)framebuffer_width() / 2;
    mouse_y = (int)framebuffer_height() / 2;
    background_saved = false;
    cursor_draw();
}

void cursor_set_position(int x, int y)
{
    restore_background();

    mouse_x = x;
    mouse_y = y;

    clamp_position(&mouse_x, &mouse_y);
    cursor_draw();
}

void cursor_move(int dx, int dy)
{
    restore_background();

    mouse_x += dx;
    mouse_y += dy;

    clamp_position(&mouse_x, &mouse_y);
    cursor_draw();
}

int cursor_x(void)
{
    return mouse_x;
}

int cursor_y(void)
{
    return mouse_y;
}

void cursor_draw(void)
{
    int width = (int)framebuffer_width();
    int height = (int)framebuffer_height();

    if (width <= 0 || height <= 0)
        return;

    saved_width = width - mouse_x;
    saved_height = height - mouse_y;

    if (saved_width > CURSOR_WIDTH)
        saved_width = CURSOR_WIDTH;

    if (saved_height > CURSOR_HEIGHT)
        saved_height = CURSOR_HEIGHT;

    if (saved_width <= 0 || saved_height <= 0)
        return;

    for (int y = 0; y < saved_height; y++) {
        for (int x = 0; x < saved_width; x++) {
            background[y][x] =
                framebuffer_get_pixel(mouse_x + x, mouse_y + y);
        }
    }

    background_saved = true;

    /* Black outline / shadow */
    for (int y = 0; y < 16; y++) {
        for (int x = 0; x < 12; x++) {
            if (arrow[y][x] == 'X') {
                framebuffer_pixel(
                    mouse_x + x + 1,
                    mouse_y + y + 1,
                    0x00000000
                );
            }
        }
    }

    /* Bright yellow pointer */
    for (int y = 0; y < 16; y++) {
        for (int x = 0; x < 12; x++) {
            if (arrow[y][x] == 'X') {
                framebuffer_pixel(
                    mouse_x + x,
                    mouse_y + y,
                    0x00FFFF00
                );
            }
        }
    }
}

/* Ctrl+Arrow from either PS/2 or USB HID moves the desktop pointer;
   Ctrl+Enter dispatches a click at that pointer location. */
void cursor_keyboard_poll(void)
{
    int32_t dx = 0;
    int32_t dy = 0;
    input_keyboard_take_pointer_delta(&dx, &dy);
    bool click = input_keyboard_take_pointer_click();
    if (!dx && !dy && !click)
        return;

    int old_x = mouse_x;
    int old_y = mouse_y;
    if (dx || dy)
        cursor_move((int)dx, (int)dy);

    if (click)
        window_mouse_click(mouse_x, mouse_y);

    if (mouse_x != old_x || mouse_y != old_y || click)
        desktop_draw();
}
