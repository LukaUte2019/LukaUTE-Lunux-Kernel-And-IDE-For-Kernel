#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "window.h"

static char rendered[32][128];
static unsigned rendered_count;

uint32_t framebuffer_width(void) { return 1280; }
uint32_t framebuffer_height(void) { return 720; }
void framebuffer_pixel(int x, int y, uint32_t color)
{ (void)x; (void)y; (void)color; }
void framebuffer_rect(int x, int y, int w, int h, uint32_t color)
{ (void)x; (void)y; (void)w; (void)h; (void)color; }
void framebuffer_text(int x, int y, const char *text, uint32_t color)
{
    (void)x; (void)y; (void)color;
    if (!text || !*text || rendered_count >= 32)
        return;
    snprintf(rendered[rendered_count], sizeof(rendered[rendered_count]),
             "%s", text);
    rendered_count++;
}

int main(void)
{
    window_init();
    int id = window_create("LukaUTE Terminal", 100, 80, 640, 440);
    assert(id >= 0);
    window_set_terminal_mode(id, 1);
    window_append_text(id,
        "LukaUTE terminal\nType text and press Enter.\n$ ");
    window_draw_all();

    int title_seen = 0, help_seen = 0, prompt_seen = 0;
    for (unsigned i = 0; i < rendered_count; ++i) {
        if (strcmp(rendered[i], "LukaUTE terminal") == 0) title_seen = 1;
        if (strcmp(rendered[i], "Type text and press Enter.") == 0) help_seen = 1;
        if (strcmp(rendered[i], "$ ") == 0) prompt_seen = 1;
    }
    assert(title_seen && help_seen && prompt_seen);

    /* Backspace must remove the prior character in the visible buffer. */
    window_append_text(id, "x\b");
    rendered_count = 0;
    window_draw_all();
    for (unsigned i = 0; i < rendered_count; ++i)
        assert(strcmp(rendered[i], "$ x") != 0);

    puts("window_terminal_host_test: PASS");
    return 0;
}
