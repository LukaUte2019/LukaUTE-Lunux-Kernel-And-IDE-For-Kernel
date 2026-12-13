#include "taskbar.h"
#include "framebuffer.h"

void taskbar_draw(void) {
    int h = framebuffer_height();
    int w = framebuffer_width();

    if (h < 40)
        return;

    framebuffer_rect(0, h - 40, w, 40, 0x00182030);

    framebuffer_rect(
        10, h - 32, 26, 25,
        0x0028BEA0
    );

    framebuffer_text(
        45, h - 25, "START",
        0x00FFFFFF
    );

    framebuffer_text(
        w - 100, h - 25, "LUKAUTE",
        0x00FFFFFF
    );
}
