#include <stddef.h>
#include <stdint.h>

#include "window.h"
#include "framebuffer.h"

#define MAX_DRAW_OPS 96
#define MAX_BUTTONS 16
#define OUTPUT_SIZE 512

#define OP_PIXEL 1
#define OP_RECT  2
#define OP_LINE  3
#define OP_TEXT  4

typedef struct {
    int type;
    int x1, y1, x2, y2;
    uint32_t color;
    char text[64];
} DrawOp;

typedef struct {
    int x, y, w, h;
    int id;
    int visible;
    uint32_t color;
    char label[32];
} WindowButton;

typedef struct {
    int x, y, width, height;
    int visible, minimized, maximized;

    char title[32];

    uint32_t canvas_color;

    DrawOp ops[MAX_DRAW_OPS];
    int op_count;

    WindowButton buttons[MAX_BUTTONS];
    int button_count;

    char output[OUTPUT_SIZE];
    size_t output_length;
    int terminal_mode;

    window_button_handler_t button_handler;
    window_close_handler_t close_handler;
} Window;

static Window windows[MAX_WINDOWS];
static window_button_handler_t button_handler;
static window_close_handler_t close_handler;

/* Window IDs remain stable; this array controls visual stacking. */
static int z_order[MAX_WINDOWS];
static int z_count;

static int dragging_window = -1;
static int drag_offset_x;
static int drag_offset_y;

static int drag_damage_x;
static int drag_damage_y;
static int drag_damage_w;
static int drag_damage_h;


static void order_remove(int id)
{
    for (int i = 0; i < z_count; i++) {
        if (z_order[i] == id) {
            for (int j = i; j < z_count - 1; j++)
                z_order[j] = z_order[j + 1];

            z_count--;
            return;
        }
    }
}

static void order_front(int id)
{
    order_remove(id);

    if (z_count < MAX_WINDOWS)
        z_order[z_count++] = id;
}

static void clamp_window_position(Window *w)
{
    int screen_w = (int)framebuffer_width();
    int screen_h = (int)framebuffer_height();

    int max_x = screen_w - w->width;
    int max_y = screen_h - w->height;

    if (max_x < 0) max_x = 0;
    if (max_y < 0) max_y = 0;

    if (w->x < 0) w->x = 0;
    if (w->y < 0) w->y = 0;
    if (w->x > max_x) w->x = max_x;
    if (w->y > max_y) w->y = max_y;
}

static int valid_window(int id) {
    return id >= 0 && id < MAX_WINDOWS && windows[id].visible;
}

static void copy_string(char *dst, size_t capacity, const char *src) {
    size_t i = 0;

    if (!capacity)
        return;

    while (src && src[i] && i + 1 < capacity) {
        dst[i] = src[i];
        i++;
    }

    dst[i] = '\0';
}

static int client_x(const Window *w) {
    return w->x + 8;
}

static int client_y(const Window *w) {
    return w->y + 32;
}

static int client_width(const Window *w) {
    return w->width - 16;
}

static int client_height(const Window *w) {
    return w->height - 76;
}

void window_init(void) {
    z_count = 0;
    dragging_window = -1;
    drag_offset_x = 0;
    drag_offset_y = 0;

    for (int i = 0; i < MAX_WINDOWS; i++) {
        windows[i].visible = 0;
        windows[i].op_count = 0;
        windows[i].button_count = 0;
        windows[i].output_length = 0;
        windows[i].terminal_mode = 0;
        windows[i].button_handler = 0;
        windows[i].close_handler = 0;
    }

    button_handler = 0;
    close_handler = 0;
}

int window_create(const char *title, int x, int y, int w, int h) {
    if (!title || w < 180 || h < 140)
        return -1;

    for (int i = 0; i < MAX_WINDOWS; i++) {
        if (!windows[i].visible) {
            Window *win = &windows[i];

            win->x = x;
            win->y = y;
            win->width = w;
            win->height = h;

            win->visible = 1;
            win->minimized = 0;
            win->maximized = 0;

            win->canvas_color = 0x00F4F6FA;

            win->op_count = 0;
            win->button_count = 0;

            win->output_length = 0;
            win->output[0] = '\0';
            win->terminal_mode = 0;

            /* A reused window must not inherit old callbacks. */
            win->button_handler = 0;
            win->close_handler = 0;

            copy_string(win->title, sizeof(win->title), title);

            clamp_window_position(win);
            order_front(i);

            return i;
        }
    }

    framebuffer_text(10, 80, "WINDOW ALLOCATION FAILED", 0x00FF0000);

    for (int i = 0; i < MAX_WINDOWS; i++) {
        framebuffer_text(
            10, 105 + i * 18,
            windows[i].visible ? "SLOT OCCUPIED" : "SLOT FREE",
            windows[i].visible ? 0x00FF0000 : 0x0000AA00
        );
    }

    return -1;
}

void window_append_text(int id, const char *text) {
    if (!valid_window(id) || !text)
        return;

    Window *w = &windows[id];

    while (*text) {
        char ch = *text++;
        if (ch == '\b') {
            /* Do not backspace across a previous line boundary. */
            if (w->output_length &&
                w->output[w->output_length - 1U] != '\n') {
                w->output_length--;
                w->output[w->output_length] = '\0';
            }
            continue;
        }
        if (ch == '\r') {
            while (w->output_length &&
                   w->output[w->output_length - 1U] != '\n')
                w->output_length--;
            w->output[w->output_length] = '\0';
            continue;
        }
        if (w->output_length >= OUTPUT_SIZE - 1) {
            for (size_t i = 1; i < w->output_length; i++)
                w->output[i - 1] = w->output[i];
            w->output_length--;
        }
        w->output[w->output_length++] = ch;
    }

    w->output[w->output_length] = '\0';
}

void window_set_terminal_mode(int id, int enabled)
{
    if (!valid_window(id))
        return;
    windows[id].terminal_mode = enabled ? 1 : 0;
}

void window_clear_text(int id) {
    if (!valid_window(id))
        return;

    windows[id].output_length = 0;
    windows[id].output[0] = '\0';
}

static DrawOp *new_op(int id, int type) {
    if (!valid_window(id))
        return 0;

    Window *w = &windows[id];

    if (w->op_count >= MAX_DRAW_OPS)
        return 0;

    DrawOp *op = &w->ops[w->op_count++];

    op->type = type;
    op->x1 = op->y1 = op->x2 = op->y2 = 0;
    op->color = 0;
    op->text[0] = '\0';

    return op;
}

void window_canvas_clear(int id, uint32_t color) {
    if (!valid_window(id))
        return;

    windows[id].canvas_color = color;
    windows[id].op_count = 0;
}

void window_canvas_pixel(int id, int x, int y, uint32_t color) {
    DrawOp *op = new_op(id, OP_PIXEL);
    if (!op) return;

    op->x1 = x;
    op->y1 = y;
    op->color = color;
}

void window_canvas_rect(int id, int x, int y, int w, int h,
                        uint32_t color) {
    if (w <= 0 || h <= 0)
        return;

    DrawOp *op = new_op(id, OP_RECT);
    if (!op) return;

    op->x1 = x;
    op->y1 = y;
    op->x2 = w;
    op->y2 = h;
    op->color = color;
}

void window_canvas_line(int id, int x1, int y1, int x2, int y2,
                        uint32_t color) {
    DrawOp *op = new_op(id, OP_LINE);
    if (!op) return;

    op->x1 = x1;
    op->y1 = y1;
    op->x2 = x2;
    op->y2 = y2;
    op->color = color;
}

void window_canvas_text(int id, int x, int y, uint32_t color,
                        const char *text) {
    if (!text)
        return;

    DrawOp *op = new_op(id, OP_TEXT);
    if (!op) return;

    op->x1 = x;
    op->y1 = y;
    op->color = color;

    copy_string(op->text, sizeof(op->text), text);
}

int window_add_button(int id, int x, int y, int w, int h,
                      int button_id, uint32_t color, const char *label) {
    if (!valid_window(id) || !label || w < 20 || h < 16)
        return -1;

    Window *win = &windows[id];

    if (win->button_count >= MAX_BUTTONS)
        return -1;

    if (x < 0 || y < 0 ||
        w > client_width(win) ||
        h > client_height(win) ||
        x > client_width(win) - w ||
        y > client_height(win) - h)
        return -1;

    WindowButton *b = &win->buttons[win->button_count++];

    b->x = x;
    b->y = y;
    b->w = w;
    b->h = h;
    b->id = button_id;
    b->color = color;
    b->visible = 1;

    copy_string(b->label, sizeof(b->label), label);

    return 0;
}

void window_set_button_handler(window_button_handler_t handler) {
    button_handler = handler;
}

void window_set_close_handler(window_close_handler_t handler) {
    close_handler = handler;
}

void window_set_button_handler_for_window(
        int id, window_button_handler_t handler) {
    if (valid_window(id))
        windows[id].button_handler = handler;
}

void window_set_close_handler_for_window(
        int id, window_close_handler_t handler) {
    if (valid_window(id))
        windows[id].close_handler = handler;
}

void window_mouse_click(int mouse_x, int mouse_y) {
    dragging_window = -1;

    /* Search from front to back. */
    for (int z = z_count - 1; z >= 0; z--) {
        int i = z_order[z];

        if (i < 0 || i >= MAX_WINDOWS)
            continue;

        Window *w = &windows[i];

        if (!w->visible || w->minimized)
            continue;

        if (mouse_x < w->x || mouse_x >= w->x + w->width ||
            mouse_y < w->y || mouse_y >= w->y + w->height)
            continue;

        /* Focus this window without changing its ID. */
        order_front(i);

        /* Title-bar close button. */
        if (mouse_x >= w->x + w->width - 24 &&
            mouse_x < w->x + w->width - 5 &&
            mouse_y >= w->y + 3 &&
            mouse_y < w->y + 23) {
            window_close(i);
            return;
        }

        /* Application buttons. */
        for (int b = 0; b < w->button_count; b++) {
            WindowButton *button = &w->buttons[b];

            if (!button->visible)
                continue;

            int left = client_x(w) + button->x;
            int top = client_y(w) + button->y;

            if (mouse_x >= left && mouse_x < left + button->w &&
                mouse_y >= top && mouse_y < top + button->h) {
                window_button_handler_t handler =
                    w->button_handler ? w->button_handler : button_handler;

                if (handler)
                    handler(i, button->id);

                return;
            }
        }

        /* Start dragging from the title bar, except the close button. */
        if (mouse_y >= w->y && mouse_y < w->y + 25) {
            dragging_window = i;
            drag_offset_x = mouse_x - w->x;
            drag_offset_y = mouse_y - w->y;
        }

        return;
    }
}

/* Called for every mouse report, including reports while the button is held. */


int window_mouse_move(int mouse_x, int mouse_y, int left_button_down) {
    if (!left_button_down) {
        dragging_window = -1;
        return 0;
    }

    if (dragging_window < 0 || dragging_window >= MAX_WINDOWS)
        return 0;

    Window *w = &windows[dragging_window];

    if (!w->visible || w->minimized) {
        dragging_window = -1;
        return 0;
    }

    int old_x = w->x;
    int old_y = w->y;

    int new_x = mouse_x - drag_offset_x;
    int new_y = mouse_y - drag_offset_y;

    w->x = new_x;
    w->y = new_y;

    clamp_window_position(w);

    if (w->x == old_x && w->y == old_y)
        return 0;

    int left = old_x < w->x ? old_x : w->x;
    int top = old_y < w->y ? old_y : w->y;

    int old_right = old_x + w->width;
    int new_right = w->x + w->width;
    int old_bottom = old_y + w->height;
    int new_bottom = w->y + w->height;

    int right = old_right > new_right ? old_right : new_right;
    int bottom = old_bottom > new_bottom ? old_bottom : new_bottom;

    drag_damage_x = left;
    drag_damage_y = top;
    drag_damage_w = right - left;
    drag_damage_h = bottom - top;

    return 1;
}

void window_get_drag_damage(int *x, int *y, int *w, int *h)
{
    if (x) *x = drag_damage_x;
    if (y) *y = drag_damage_y;
    if (w) *w = drag_damage_w;
    if (h) *h = drag_damage_h;
}

static void draw_pixel(Window *w, int x, int y, uint32_t color) {
    if (x < 0 || y < 0 ||
        x >= client_width(w) ||
        y >= client_height(w))
        return;

    framebuffer_pixel(client_x(w) + x, client_y(w) + y, color);
}

static void draw_rect(Window *w, int x, int y, int width, int height,
                      uint32_t color) {
    if (width <= 0 || height <= 0)
        return;

    int64_t x1 = x;
    int64_t y1 = y;
    int64_t x2 = (int64_t)x + width;
    int64_t y2 = (int64_t)y + height;

    if (x1 < 0) x1 = 0;
    if (y1 < 0) y1 = 0;
    if (x2 > client_width(w)) x2 = client_width(w);
    if (y2 > client_height(w)) y2 = client_height(w);

    if (x2 <= x1 || y2 <= y1)
        return;

    framebuffer_rect(
        client_x(w) + (int)x1,
        client_y(w) + (int)y1,
        (int)(x2 - x1),
        (int)(y2 - y1),
        color
    );
}

static void draw_line(Window *w, int x0, int y0, int x1, int y1,
                      uint32_t color) {
    int64_t ax = x0, ay = y0, bx = x1, by = y1;
    int64_t dx = bx >= ax ? bx - ax : ax - bx;
    int64_t sx = ax < bx ? 1 : -1;
    int64_t dy = by >= ay ? ay - by : by - ay;
    int64_t sy = ay < by ? 1 : -1;
    int64_t error = dx + dy;

    for (int steps = 0; steps < 2048; steps++) {
        draw_pixel(w, (int)ax, (int)ay, color);

        if (ax == bx && ay == by)
            break;

        int64_t e2 = 2 * error;

        if (e2 >= dy) {
            error += dy;
            ax += sx;
        }

        if (e2 <= dx) {
            error += dx;
            ay += sy;
        }
    }
}

static void draw_text(Window *w, int x, int y,
                      uint32_t color, const char *text) {
    if (x < 0 || y < 0 ||
        x >= client_width(w) ||
        y + 7 > client_height(w))
        return;

    int max_chars = (client_width(w) - x) / 6;
    char clipped[64];
    int i = 0;

    while (text[i] && i < max_chars && i < 63) {
        clipped[i] = text[i];
        i++;
    }

    clipped[i] = '\0';

    framebuffer_text(
        client_x(w) + x,
        client_y(w) + y,
        clipped,
        color
    );
}

static void draw_operations(Window *w) {
    for (int i = 0; i < w->op_count; i++) {
        DrawOp *op = &w->ops[i];

        switch (op->type) {
            case OP_PIXEL:
                draw_pixel(w, op->x1, op->y1, op->color);
                break;

            case OP_RECT:
                draw_rect(w, op->x1, op->y1,
                          op->x2, op->y2, op->color);
                break;

            case OP_LINE:
                draw_line(w, op->x1, op->y1,
                          op->x2, op->y2, op->color);
                break;

            case OP_TEXT:
                draw_text(w, op->x1, op->y1,
                          op->color, op->text);
                break;
        }
    }
}

static void draw_buttons(Window *w) {
    for (int i = 0; i < w->button_count; i++) {
        WindowButton *b = &w->buttons[i];

        if (!b->visible)
            continue;

        int x = client_x(w) + b->x;
        int y = client_y(w) + b->y;

        framebuffer_rect(x, y, b->w, b->h, b->color);

        /* Light top and left borders. */
        framebuffer_rect(x, y, b->w, 2, 0x00FFFFFF);
        framebuffer_rect(x, y, 2, b->h, 0x00FFFFFF);

        int label_width = 0;
        for (int j = 0; b->label[j]; j++)
            label_width += 6;

        int tx = x + (b->w - label_width) / 2;
        int ty = y + (b->h - 7) / 2;

        framebuffer_text(tx, ty, b->label, 0x00FFFFFF);
    }
}

static void draw_terminal_output(Window *w)
{
    int left = client_x(w) + 4;
    int top = client_y(w) + 4;
    int width = client_width(w) - 8;
    int height = client_height(w) - 8;
    if (width <= 0 || height <= 0)
        return;

    framebuffer_rect(left, top, width, height, 0x00101828);

    /* The 5x7 framebuffer font advances six pixels horizontally. */
    size_t columns = (size_t)(width - 12) / 6U;
    size_t rows = (size_t)(height - 12) / 10U;
    if (columns == 0 || rows == 0)
        return;
    if (columns > 120U) columns = 120U;
    if (rows > 48U) rows = 48U;

    size_t line_starts[OUTPUT_SIZE + 1U];
    size_t line_count = 1;
    size_t col = 0;
    line_starts[0] = 0;

    for (size_t i = 0; i < w->output_length; ++i) {
        char ch = w->output[i];
        if (ch == '\n') {
            if (line_count < OUTPUT_SIZE)
                line_starts[line_count++] = i + 1U;
            col = 0;
        } else {
            col++;
            if (col >= columns && i + 1U < w->output_length) {
                if (line_count < OUTPUT_SIZE)
                    line_starts[line_count++] = i + 1U;
                col = 0;
            }
        }
    }

    size_t first = line_count > rows ? line_count - rows : 0;
    char line[121];
    size_t draw_y = (size_t)top + 6U;
    size_t bottom = (size_t)(top + height - 4);

    for (size_t n = first; n < line_count && draw_y + 7U <= bottom; ++n) {
        size_t begin = line_starts[n];
        size_t limit = (n + 1U < line_count)
                     ? line_starts[n + 1U] : w->output_length;
        while (limit > begin && w->output[limit - 1U] == '\n')
            limit--;

        size_t count = limit - begin;
        if (count > columns) count = columns;
        for (size_t i = 0; i < count; ++i)
            line[i] = w->output[begin + i];
        line[count] = '\0';

        framebuffer_text(left + 6, (int)draw_y,
                         line, 0x00D8E6F5);
        draw_y += 10U;
    }
}

static void draw_output(Window *w) {
    if (w->terminal_mode) {
        draw_terminal_output(w);
        return;
    }

    int panel_y = w->y + w->height - 38;

    framebuffer_rect(
        w->x + 5, panel_y,
        w->width - 10, 32,
        0x00101828
    );

    size_t start = w->output_length;

    while (start > 0 && w->output[start - 1] != '\n')
        start--;

    char line[76];
    size_t count = w->output_length - start;

    if (count > 74) {
        start = w->output_length - 74;
        count = 74;
    }

    for (size_t i = 0; i < count; i++)
        line[i] = w->output[start + i];

    line[count] = '\0';

    framebuffer_text(
        w->x + 12, panel_y + 12,
        line, 0x0028BEA0
    );
}

void window_draw_all(void) {
    for (int z = 0; z < z_count; z++) {
        int i = z_order[z];

        if (i < 0 || i >= MAX_WINDOWS)
            continue;

        Window *w = &windows[i];

        if (!w->visible || w->minimized)
            continue;

        framebuffer_rect(
            w->x, w->y,
            w->width, w->height,
            0x00E8EAF0
        );

        framebuffer_rect(
            w->x, w->y,
            w->width, 25,
            0x00313C55
        );

        framebuffer_text(
            w->x + 8, w->y + 9,
            w->title, 0x00FFFFFF
        );

        framebuffer_rect(
            w->x + w->width - 22,
            w->y + 5, 15, 15,
            0x00D94B55
        );

        framebuffer_rect(
            client_x(w), client_y(w),
            client_width(w), client_height(w),
            w->canvas_color
        );

        draw_operations(w);
        draw_buttons(w);
        draw_output(w);
    }
}

int window_set_title(int id, const char *title)
{
    if (!valid_window(id) || !title)
        return -1;
    copy_string(windows[id].title, sizeof(windows[id].title), title);
    return 0;
}

int window_get_rect(int id, int *x, int *y, int *width, int *height)
{
    if (!valid_window(id))
        return -1;
    if (x) *x = windows[id].x;
    if (y) *y = windows[id].y;
    if (width) *width = windows[id].width;
    if (height) *height = windows[id].height;
    return 0;
}

int window_get_client_rect(int id, int *width, int *height)
{
    if (!valid_window(id))
        return -1;
    if (width) *width = client_width(&windows[id]);
    if (height) *height = client_height(&windows[id]);
    return 0;
}

int window_set_rect(int id, int x, int y, int width, int height)
{
    if (!valid_window(id))
        return -1;

    Window *window = &windows[id];
    if (width < 180) width = 180;
    if (height < 140) height = 140;
    if (width > 8192) width = 8192;
    if (height > 8192) height = 8192;

    window->x = x;
    window->y = y;
    window->width = width;
    window->height = height;
    clamp_window_position(window);
    return 0;
}

void window_show(int id) {
    if (!valid_window(id))
        return;
    windows[id].visible = 1;
    windows[id].minimized = 0;
    order_front(id);
}

void window_hide(int id) {
    if (!valid_window(id))
        return;
    windows[id].visible = 0;
    order_remove(id);
}

void window_close(int id) {
    if (id < 0 || id >= MAX_WINDOWS || !windows[id].visible)
        return;

    window_close_handler_t handler =
        windows[id].close_handler ?
        windows[id].close_handler : close_handler;

    if (handler)
        handler(id);

    windows[id].visible = 0;
    order_remove(id);

    if (dragging_window == id)
        dragging_window = -1;
}

void window_minimize(int id) {
    if (id >= 0 && id < MAX_WINDOWS)
        windows[id].minimized = 1;
}

void window_maximize(int id) {
    if (id >= 0 && id < MAX_WINDOWS)
        windows[id].maximized = !windows[id].maximized;
}
