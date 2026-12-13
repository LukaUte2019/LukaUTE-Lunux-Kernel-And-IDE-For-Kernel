#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include "limine.h"
#include "framebuffer.h"
#include "memory.h"

extern volatile struct limine_framebuffer_request framebuffer_request;

static struct limine_framebuffer *fb;

/* 8192 pages = 32 MiB maximum backbuffer. */
#define BACKBUFFER_MAX_PAGES 8192
static uint32_t *backbuffer_pages[BACKBUFFER_MAX_PAGES];
static size_t backbuffer_page_count;
static size_t backbuffer_bytes;
static bool backbuffer_enabled;

/* Optional render clip used for dirty-rectangle updates. */
static bool framebuffer_clip_enabled;
static int framebuffer_clip_x1;
static int framebuffer_clip_y1;
static int framebuffer_clip_x2;
static int framebuffer_clip_y2;

static uint32_t *backbuffer_word(size_t byte_offset)
{
    size_t page = byte_offset / PAGE_SIZE;
    size_t word = (byte_offset % PAGE_SIZE) / sizeof(uint32_t);

    if (page >= backbuffer_page_count)
        return NULL;

    return &backbuffer_pages[page][word];
}

static void backbuffer_init(void)
{
    backbuffer_enabled = false;
    backbuffer_page_count = 0;

    if (!fb || fb->bpp != 32 || !memory_is_ready())
        return;

    backbuffer_bytes = (size_t)fb->pitch * (size_t)fb->height;

    if (!backbuffer_bytes || (backbuffer_bytes & 3))
        return;

    size_t pages = (backbuffer_bytes + PAGE_SIZE - 1) / PAGE_SIZE;

    if (pages > BACKBUFFER_MAX_PAGES)
        return;

    for (size_t i = 0; i < pages; i++) {
        uint64_t physical = physical_alloc_page();

        if (!physical)
            return;

        backbuffer_pages[i] = (uint32_t *)(uintptr_t)(
            memory_get_hhdm_offset() + physical
        );
    }

    backbuffer_page_count = pages;
    backbuffer_enabled = true;

    /* Preserve the framebuffer's current contents. */
    volatile uint32_t *source =
        (volatile uint32_t *)(uintptr_t)fb->address;

    for (size_t i = 0; i < backbuffer_bytes / 4; i++) {
        uint32_t *destination = backbuffer_word(i * 4);
        if (destination)
            *destination = source[i];
    }
}

static const uint8_t font[37][7] = {
    {14,17,17,31,17,17,17},
    {30,17,17,30,17,17,30},
    {14,17,16,16,16,17,14},
    {30,17,17,17,17,17,30},
    {31,16,16,30,16,16,31},
    {31,16,16,30,16,16,16},
    {14,17,16,23,17,17,15},
    {17,17,17,31,17,17,17},
    {14,4,4,4,4,4,14},
    {7,2,2,2,18,18,12},
    {17,18,20,24,20,18,17},
    {16,16,16,16,16,16,31},
    {17,27,21,21,17,17,17},
    {17,25,21,19,17,17,17},
    {14,17,17,17,17,17,14},
    {30,17,17,30,16,16,16},
    {14,17,17,17,21,18,13},
    {30,17,17,30,20,18,17},
    {15,16,16,14,1,1,30},
    {31,4,4,4,4,4,4},
    {17,17,17,17,17,17,14},
    {17,17,17,17,17,10,4},
    {17,17,17,21,21,21,10},
    {17,17,10,4,10,17,17},
    {17,17,10,4,4,4,4},
    {31,1,2,4,8,16,31},
    {14,17,19,21,25,17,14},
    {4,12,4,4,4,4,14},
    {14,17,1,2,4,8,31},
    {30,1,1,14,1,1,30},
    {2,6,10,18,31,2,2},
    {31,16,16,30,1,1,30},
    {14,16,16,30,17,17,14},
    {31,1,2,4,8,8,8},
    {14,17,17,14,17,17,14},
    {14,17,17,15,1,1,14},
    {0,0,0,0,0,0,0}
};


static const uint8_t punctuation[19][7] = {
    {0,4,4,0,4,4,0},       /* : */
    {0,0,0,0,0,12,12},     /* . */
    {0,0,0,31,0,0,0},      /* - */
    {1,2,2,4,8,8,16},      /* / */
    {6,8,8,8,8,8,6},       /* ( */
    {12,2,2,2,2,2,12},     /* ) */
    {0,0,0,0,0,4,8},       /* , */
    {0,0,0,0,0,0,31},      /* _ */
    {0,31,0,31,0,0,0},     /* = */
    {16,8,4,2,4,8,16},     /* > */
    {1,2,4,8,4,2,1},       /* < */
    {14,8,8,8,8,8,14},     /* [ */
    {14,2,2,2,2,2,14},     /* ] */
    {0,4,4,31,4,4,0},      /* + */
    {4,4,4,4,4,0,4},       /* ! */
    {14,17,1,2,4,0,4},      /* ? */
    {4,4,8,0,0,0,0},        /* ' */
    {10,31,10,10,31,10,0}, /* # */
    {0,0,0,0,0,0,0}         /* reserved */
};

#define CONSOLE_ROWS 64
#define CONSOLE_COLS 256
#define CONSOLE_LINE_HEIGHT 16
#define CONSOLE_MARGIN 8
#define CONSOLE_SCALE 2
#define CONSOLE_TITLE_HEIGHT 28
#define CONSOLE_SCREEN_FRACTION 3

static char console_lines[CONSOLE_ROWS][CONSOLE_COLS];
static uint32_t console_head = 0;
static uint32_t console_count = 1;
static uint32_t console_column = 0;
static bool console_ready = false;
static bool console_visible = true;

static void console_newline(void)
{
    console_head = (console_head + 1) % CONSOLE_ROWS;
    console_lines[console_head][0] = '\0';
    if (console_count < CONSOLE_ROWS)
        console_count++;
    console_column = 0;
}


static int glyph(char c) {
    if (c >= 'a' && c <= 'z')
        c -= 32;

    if (c >= 'A' && c <= 'Z')
        return c - 'A';

    if (c >= '0' && c <= '9')
        return 26 + c - '0';

    switch (c) {
        case ':': return 37;
        case '.': return 38;
        case '-': return 39;
        case '/': return 40;
        case '(': return 41;
        case ')': return 42;
        case ',': return 43;
        case '_': return 44;
        case '=': return 45;
        case '>': return 46;
        case '<': return 47;
        case '[': return 48;
        case ']': return 49;
        case '+': return 50;
        case '!': return 51;
        case '?': return 52;
        case '\'': return 53;
        case '#': return 54;
        default: return 36;
    }
}

void framebuffer_init(void)
{
    if (!framebuffer_request.response ||
        framebuffer_request.response->framebuffer_count == 0)
        return;

    fb = framebuffer_request.response->framebuffers[0];

    backbuffer_init();

    console_ready = true;
    framebuffer_console_redraw();
}

void framebuffer_pixel(int x, int y, uint32_t color)
{
    if (!fb || fb->bpp != 32)
        return;

    if (x < 0 || y < 0 ||
        x >= (int)fb->width ||
        y >= (int)fb->height)
        return;

    if (framebuffer_clip_enabled &&
        (x < framebuffer_clip_x1 || x >= framebuffer_clip_x2 ||
         y < framebuffer_clip_y1 || y >= framebuffer_clip_y2))
        return;

    size_t offset = (size_t)y * fb->pitch + (size_t)x * 4;

    if (backbuffer_enabled) {
        uint32_t *pixel = backbuffer_word(offset);
        if (pixel)
            *pixel = color;
        return;
    }

    volatile uint32_t *pixel = (volatile uint32_t *)(
        (uintptr_t)fb->address + offset
    );

    *pixel = color;
}

void framebuffer_rect(int x, int y, int w, int h, uint32_t color)
{
    if (!fb || fb->bpp != 32 || w <= 0 || h <= 0)
        return;

    int64_t x1 = x;
    int64_t y1 = y;
    int64_t x2 = x1 + (int64_t)w;
    int64_t y2 = y1 + (int64_t)h;

    if (x1 < 0) x1 = 0;
    if (y1 < 0) y1 = 0;
    if (x2 > (int64_t)fb->width) x2 = (int64_t)fb->width;
    if (y2 > (int64_t)fb->height) y2 = (int64_t)fb->height;

    if (framebuffer_clip_enabled) {
        if (x1 < framebuffer_clip_x1) x1 = framebuffer_clip_x1;
        if (y1 < framebuffer_clip_y1) y1 = framebuffer_clip_y1;
        if (x2 > framebuffer_clip_x2) x2 = framebuffer_clip_x2;
        if (y2 > framebuffer_clip_y2) y2 = framebuffer_clip_y2;
    }

    if (x2 <= x1 || y2 <= y1)
        return;

    for (int64_t yy = y1; yy < y2; yy++) {
        for (int64_t xx = x1; xx < x2; xx++)
            framebuffer_pixel((int)xx, (int)yy, color);
    }
}

void framebuffer_clear(uint32_t color) {
    framebuffer_rect(
        0, 0,
        framebuffer_width(),
        framebuffer_height(),
        color
    );
}

void framebuffer_text(int x, int y, const char *s, uint32_t color) {
    while (*s) {
        int g = glyph(*s++);

        for (int row = 0; row < 7; row++) {
            for (int col = 0; col < 5; col++) {
                uint8_t bits = (g < 37) ? font[g][row] : punctuation[g - 37][row];
                if (bits & (1 << (4 - col)))
                    framebuffer_pixel(x + col, y + row, color);
            }
        }

        x += 6;
    }
}


/* Draw console glyphs at 2x scale without changing the desktop font. */
static void console_text_large(int x, int y, const char *s, uint32_t color)
{
    while (*s) {
        int g = glyph(*s++);

        for (int row = 0; row < 7; row++) {
            uint8_t bits = (g < 37) ? font[g][row] : punctuation[g - 37][row];

            for (int col = 0; col < 5; col++) {
                if (bits & (1U << (4 - col))) {
                    framebuffer_rect(
                        x + col * CONSOLE_SCALE,
                        y + row * CONSOLE_SCALE,
                        CONSOLE_SCALE,
                        CONSOLE_SCALE,
                        color
                    );
                }
            }
        }

        x += 6 * CONSOLE_SCALE;
    }
}

void framebuffer_console_redraw(void)
{
    if (!console_visible || !fb || fb->bpp != 32)
        return;

    uint32_t width = framebuffer_width();
    uint32_t height = framebuffer_height();

    uint32_t max_cols = width > 24 ? (width - 24) / (6 * CONSOLE_SCALE) : 1;
    if (max_cols > CONSOLE_COLS - 1)
        max_cols = CONSOLE_COLS - 1;

    /* Use up to 75% of the screen for diagnostics. */
    uint32_t panel_limit = (height * CONSOLE_SCREEN_FRACTION) / 4;
    if (panel_limit > height)
        panel_limit = height;

    uint32_t visible_rows = 1;
    if (panel_limit > CONSOLE_TITLE_HEIGHT)
        visible_rows = (panel_limit - CONSOLE_TITLE_HEIGHT) / CONSOLE_LINE_HEIGHT;

    if (visible_rows > CONSOLE_ROWS)
        visible_rows = CONSOLE_ROWS;

    uint32_t rows = console_count;
    if (rows > visible_rows)
        rows = visible_rows;

    uint32_t panel_height = CONSOLE_TITLE_HEIGHT + rows * CONSOLE_LINE_HEIGHT;
    if (panel_height > panel_limit)
        panel_height = panel_limit;

    framebuffer_rect(0, 0, (int)width, (int)panel_height, 0x00101828);
    framebuffer_rect(0, 0, (int)width, 3, 0x0028BEA0);
    console_text_large(8, 6, "LUKAUTE BOOT LOG - 2X", 0x0028BEA0);

    uint32_t first = (console_head + CONSOLE_ROWS + 1 - rows) % CONSOLE_ROWS;
    uint32_t y = CONSOLE_TITLE_HEIGHT;

    for (uint32_t line = 0; line < rows; line++) {
        uint32_t index = (first + line) % CONSOLE_ROWS;
        char clipped[CONSOLE_COLS];
        uint32_t i = 0;

        while (i < max_cols && console_lines[index][i]) {
            clipped[i] = console_lines[index][i];
            i++;
        }
        clipped[i] = '\0';

        console_text_large(8, (int)y, clipped, 0x00E8EDF5);
        y += CONSOLE_LINE_HEIGHT;
    }
}

void framebuffer_console_set_visible(int visible)
{
    console_visible = (visible != 0);

    if (console_visible)
        framebuffer_console_redraw();
}

void framebuffer_console_write(const char *text)
{
    if (!text)
        return;

    while (*text) {
        char c = *text++;

        if (c == '\r')
            continue;

        if (c == '\n') {
            console_newline();
            continue;
        }

        if (c == '\t') {
            for (int i = 0; i < 4; i++) {
                if (console_column >= CONSOLE_COLS - 1)
                    console_newline();
                console_lines[console_head][console_column++] = ' ';
                console_lines[console_head][console_column] = '\0';
            }
            continue;
        }

        if (console_column >= CONSOLE_COLS - 1)
            console_newline();

        console_lines[console_head][console_column++] = c;
        console_lines[console_head][console_column] = '\0';
    }

    if (console_ready && console_visible)
        framebuffer_console_redraw();
}

uint32_t framebuffer_width(void) {
    return fb ? (uint32_t)fb->width : 0;
}

uint32_t framebuffer_height(void) {
    return fb ? (uint32_t)fb->height : 0;
}

uint32_t framebuffer_get_pixel(int x, int y)
{
    if (!fb || fb->bpp != 32)
        return 0;

    if (x < 0 || y < 0 ||
        x >= (int)fb->width ||
        y >= (int)fb->height)
        return 0;

    size_t offset = (size_t)y * fb->pitch + (size_t)x * 4;

    if (backbuffer_enabled) {
        uint32_t *pixel = backbuffer_word(offset);
        return pixel ? *pixel : 0;
    }

    volatile uint32_t *pixel = (volatile uint32_t *)(
        (uintptr_t)fb->address + offset
    );

    return *pixel;
}

void framebuffer_clip_begin(int x, int y, int width, int height)
{
    framebuffer_clip_enabled = true;

    if (!fb || width <= 0 || height <= 0) {
        framebuffer_clip_x1 = 0;
        framebuffer_clip_y1 = 0;
        framebuffer_clip_x2 = 0;
        framebuffer_clip_y2 = 0;
        return;
    }

    int64_t x1 = x;
    int64_t y1 = y;
    int64_t x2 = x1 + (int64_t)width;
    int64_t y2 = y1 + (int64_t)height;

    if (x1 < 0) x1 = 0;
    if (y1 < 0) y1 = 0;
    if (x2 > (int64_t)fb->width) x2 = (int64_t)fb->width;
    if (y2 > (int64_t)fb->height) y2 = (int64_t)fb->height;

    if (x2 < x1) x2 = x1;
    if (y2 < y1) y2 = y1;

    framebuffer_clip_x1 = (int)x1;
    framebuffer_clip_y1 = (int)y1;
    framebuffer_clip_x2 = (int)x2;
    framebuffer_clip_y2 = (int)y2;
}

void framebuffer_clip_end(void)
{
    framebuffer_clip_enabled = false;
}

int framebuffer_backbuffer_active(void)
{
    return backbuffer_enabled ? 1 : 0;
}

void framebuffer_present(void)
{
    if (!fb || !backbuffer_enabled)
        return;

    volatile uint32_t *destination =
        (volatile uint32_t *)(uintptr_t)fb->address;

    size_t words = backbuffer_bytes / 4;

    for (size_t i = 0; i < words; i++) {
        uint32_t *source = backbuffer_word(i * 4);
        if (source)
            destination[i] = *source;
    }
}

void framebuffer_present_region(int x, int y, int width, int height)
{
    if (!fb || !backbuffer_enabled || width <= 0 || height <= 0)
        return;

    int64_t x1 = x;
    int64_t y1 = y;
    int64_t x2 = x1 + width;
    int64_t y2 = y1 + height;

    if (x1 < 0) x1 = 0;
    if (y1 < 0) y1 = 0;
    if (x2 > (int64_t)fb->width) x2 = (int64_t)fb->width;
    if (y2 > (int64_t)fb->height) y2 = (int64_t)fb->height;

    if (x2 <= x1 || y2 <= y1)
        return;

    volatile uint32_t *destination =
        (volatile uint32_t *)(uintptr_t)fb->address;

    for (int64_t row = y1; row < y2; row++) {
        for (int64_t col = x1; col < x2; col++) {
            size_t offset =
                (size_t)row * fb->pitch + (size_t)col * 4;

            uint32_t *source = backbuffer_word(offset);

            if (source) {
                size_t destination_index =
                    ((size_t)row * fb->pitch + (size_t)col * 4) / 4;

                destination[destination_index] = *source;
            }
        }
    }
}
