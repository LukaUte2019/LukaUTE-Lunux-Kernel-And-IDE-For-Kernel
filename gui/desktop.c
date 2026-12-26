#include "desktop.h"
#include "framebuffer.h"
#include "window.h"
#include "taskbar.h"
#include "cursor.h"
#include "lnx.h"
#include "file_manager.h"

static int launcher_window = -1;

static void application_button_clicked(int window_id, int button_id)
{
    (void)window_id;

    if (button_id == 1) {
        lnx_run("/bin/calculator.lnx");
    } else if (button_id == 2) {
        lnx_run("/bin/paint.lnx");
    } else if (button_id == 3) {
        file_manager_open();
    } else if (button_id == 4) {
        lnx_run("/bin/terminal.lnx");
    }
}

void desktop_init(void)
{
    window_init();
    cursor_init();

    launcher_window = window_create(
        "Applications",
        25, 70,
        310, 300
    );

    if (launcher_window >= 0) {
        window_add_button(
            launcher_window,
            20, 45, 125, 50,
            1, 0x0028BEA0,
            "CALCULATOR"
        );

        window_add_button(
            launcher_window,
            160, 45, 125, 50,
            2, 0x003C75D5,
            "PAINT"
        );

        window_add_button(
            launcher_window,
            20, 110, 265, 45,
            3, 0x004A657D,
            "FILE MANAGER"
        );

        window_add_button(
            launcher_window,
            20, 165, 265, 45,
            4, 0x003D536D,
            "TERMINAL"
        );

        window_set_button_handler_for_window(
            launcher_window,
            application_button_clicked
        );
    }
}

/* Render the complete desktop into the backbuffer. */
static void desktop_render(void)
{
    framebuffer_clear(0x000D1424);

    framebuffer_rect(
        0, 0,
        framebuffer_width(), 5,
        0x0028BEA0
    );

    framebuffer_text(
        35, 40,
        "LUKAUTE DESKTOP",
        0x00FFFFFF
    );

    window_draw_all();

    taskbar_draw();

    cursor_draw();

    /* Keep diagnostics above desktop windows and the cursor in the right
       sidebar so application redraws cannot cover the boot log. */
    framebuffer_console_redraw();
}

void desktop_draw(void)
{
    desktop_render();
    framebuffer_present();
}

/*
 * Re-render the backbuffer, but only copy the damaged rectangle
 * to the visible framebuffer.
 */
void desktop_draw_region(int x, int y, int width, int height)
{
    if (width <= 0 || height <= 0)
        return;

    framebuffer_clip_begin(x, y, width, height);
    desktop_render();
    framebuffer_clip_end();

    framebuffer_present_region(x, y, width, height);
}
