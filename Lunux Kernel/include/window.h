#ifndef WINDOW_H
#define WINDOW_H

#include <stdint.h>

#define MAX_WINDOWS 32

typedef void (*window_button_handler_t)(int window_id, int button_id);
typedef void (*window_close_handler_t)(int window_id);

void window_init(void);

int window_create(const char *title, int x, int y, int w, int h);
void window_append_text(int id, const char *text);
void window_clear_text(int id);

void window_canvas_clear(int id, uint32_t color);
void window_canvas_pixel(int id, int x, int y, uint32_t color);
void window_canvas_rect(int id, int x, int y, int w, int h,
                        uint32_t color);
void window_canvas_line(int id, int x1, int y1, int x2, int y2,
                        uint32_t color);
void window_canvas_text(int id, int x, int y, uint32_t color,
                        const char *text);

int window_add_button(int id, int x, int y, int w, int h,
                      int button_id, uint32_t color, const char *label);

void window_set_button_handler(window_button_handler_t handler);
void window_set_close_handler(window_close_handler_t handler);

/* New: independent callbacks for individual windows. */
void window_set_button_handler_for_window(
    int id, window_button_handler_t handler);
void window_set_close_handler_for_window(
    int id, window_close_handler_t handler);

void window_mouse_click(int mouse_x, int mouse_y);
int window_mouse_move(int mouse_x, int mouse_y, int left_button_down);
void window_get_drag_damage(int *x, int *y, int *w, int *h);
void window_draw_all(void);
int window_set_title(int id, const char *title);
int window_get_rect(int id, int *x, int *y, int *width, int *height);
int window_get_client_rect(int id, int *width, int *height);
void window_close(int id);
void window_show(int id);
void window_hide(int id);
void window_minimize(int id);
void window_maximize(int id);

#endif
