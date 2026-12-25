#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#include "win32_gui.h"
#include "memory.h"
#include "window.h"
#include "desktop.h"
#include "framebuffer.h"

#define GUI_WINDOW_LIMIT 16U
#define GUI_OBJECT_LIMIT 32U
#define GUI_HWND_BASE 0x00010000U
#define GUI_HDC_BASE  0x00020000U
#define GUI_GDI_BASE  0x00030000U
#define GUI_HANDLE_STRIDE 16U
#define GUI_TEXT_LIMIT 63U

#define WIN32_ERROR_INVALID_HANDLE 6U
#define WIN32_ERROR_INVALID_PARAMETER 87U
#define WIN32_ERROR_NOT_SUPPORTED 50U

#define SW_HIDE 0U
#define SW_MINIMIZE 6U
#define SM_CXSCREEN 0U
#define SM_CYSCREEN 1U
#define IDOK 1U

typedef struct {
    bool used;
    int native_id;
    uint32_t hwnd;
    uint32_t hdc;
    uint32_t text_color;
    uint32_t background_color;
    uint32_t pen_color;
    uint32_t brush_handle;
    uint32_t pen_handle;
    int current_x;
    int current_y;
} gui_window_t;

typedef struct {
    bool used;
    uint32_t handle;
    uint32_t color;
    bool is_pen;
} gui_gdi_object_t;

static gui_window_t gui_windows[GUI_WINDOW_LIMIT];
static gui_gdi_object_t gui_objects[GUI_OBJECT_LIMIT];
static uint64_t gui_process_cr3;
static bool gui_is_32bit;

static uint32_t colorref_to_rgb(uint32_t color)
{
    return ((color & 0x000000FFU) << 16) |
           (color & 0x0000FF00U) |
           ((color & 0x00FF0000U) >> 16);
}

static bool guest_read(uint64_t root, uint64_t address,
                       void *destination, size_t length)
{
    if ((!destination && length) || !address || length > 65536U)
        return false;
    return memory_read_address_space(root, address, destination, length);
}

static bool guest_write(uint64_t root, uint64_t address,
                        const void *source, size_t length)
{
    if ((!source && length) || !address || length > 65536U)
        return false;
    return memory_write_address_space(root, address, source, length);
}

static bool guest_string(uint64_t root, uint64_t address, bool wide,
                         char *output, size_t capacity)
{
    if (!output || capacity < 2U || !address)
        return false;

    size_t used = 0;
    while (used + 1U < capacity) {
        if (wide) {
            uint16_t ch = 0;
            if (!guest_read(root, address + used * 2U, &ch, sizeof(ch)))
                return false;
            if (ch == 0) {
                output[used] = '\0';
                return true;
            }
            output[used++] = ch < 0x80U ? (char)ch : '?';
        } else {
            char ch = 0;
            if (!guest_read(root, address + used, &ch, sizeof(ch)))
                return false;
            if (ch == '\0') {
                output[used] = '\0';
                return true;
            }
            output[used++] = ch;
        }
    }

    output[capacity - 1U] = '\0';
    return false;
}

static gui_window_t *window_from_hwnd(uint64_t handle)
{
    for (unsigned i = 0; i < GUI_WINDOW_LIMIT; ++i) {
        if (gui_windows[i].used && gui_windows[i].hwnd == (uint32_t)handle)
            return &gui_windows[i];
    }
    return NULL;
}

static gui_window_t *window_from_dc(uint64_t handle)
{
    for (unsigned i = 0; i < GUI_WINDOW_LIMIT; ++i) {
        if (gui_windows[i].used && gui_windows[i].hdc == (uint32_t)handle)
            return &gui_windows[i];
    }
    return NULL;
}

static gui_gdi_object_t *object_from_handle(uint64_t handle)
{
    for (unsigned i = 0; i < GUI_OBJECT_LIMIT; ++i) {
        if (gui_objects[i].used && gui_objects[i].handle == (uint32_t)handle)
            return &gui_objects[i];
    }
    return NULL;
}

static gui_window_t *allocate_window(void)
{
    for (unsigned i = 0; i < GUI_WINDOW_LIMIT; ++i) {
        if (!gui_windows[i].used) {
            gui_windows[i].used = true;
            gui_windows[i].native_id = -1;
            gui_windows[i].hwnd = GUI_HWND_BASE + i * GUI_HANDLE_STRIDE + 1U;
            gui_windows[i].hdc = GUI_HDC_BASE + i * GUI_HANDLE_STRIDE + 1U;
            gui_windows[i].text_color = 0x00000000U;
            gui_windows[i].background_color = 0x00FFFFFFU;
            gui_windows[i].pen_color = 0x00000000U;
            gui_windows[i].brush_handle = 0;
            gui_windows[i].pen_handle = 0;
            gui_windows[i].current_x = 0;
            gui_windows[i].current_y = 0;
            return &gui_windows[i];
        }
    }
    return NULL;
}

static gui_window_t *create_native_window(uint64_t title_pointer,
                                          bool wide,
                                          int x, int y, int width, int height)
{
    char title[96];
    if (!guest_string(gui_process_cr3, title_pointer, wide,
                      title, sizeof(title)))
        return NULL;

    if (width < 180 || width > 4096)
        width = 420;
    if (height < 140 || height > 2160)
        height = 260;
    if (x < 0 || x > 8192)
        x = 45;
    if (y < 0 || y > 8192)
        y = 75;

    gui_window_t *entry = allocate_window();
    if (!entry)
        return NULL;

    int native_id = window_create(title, x, y, width, height);
    if (native_id < 0) {
        entry->used = false;
        return NULL;
    }
    entry->native_id = native_id;
    return entry;
}

static uint32_t create_gdi_object(uint32_t color, bool is_pen)
{
    for (unsigned i = 0; i < GUI_OBJECT_LIMIT; ++i) {
        if (!gui_objects[i].used) {
            gui_objects[i].used = true;
            gui_objects[i].handle = GUI_GDI_BASE + i + 1U;
            gui_objects[i].color = colorref_to_rgb(color);
            gui_objects[i].is_pen = is_pen;
            return gui_objects[i].handle;
        }
    }
    return 0;
}

static void draw_text(gui_window_t *entry, int x, int y,
                      uint64_t text_pointer, uint64_t count, bool wide)
{
    char text[GUI_TEXT_LIMIT + 1U];
    if (!entry || !text_pointer)
        return;
    if (count > GUI_TEXT_LIMIT)
        count = GUI_TEXT_LIMIT;

    size_t output_length = 0;
    for (; output_length < (size_t)count; ++output_length) {
        if (wide) {
            uint16_t ch = 0;
            if (!guest_read(gui_process_cr3,
                            text_pointer + output_length * 2U,
                            &ch, sizeof(ch)))
                return;
            text[output_length] = ch < 0x80U ? (char)ch : '?';
        } else if (!guest_read(gui_process_cr3,
                               text_pointer + output_length,
                               &text[output_length], 1U)) {
            return;
        }
    }
    text[output_length] = '\0';
    window_canvas_text(entry->native_id, x, y,
                       entry->text_color, text);
}

void win32_gui_reset(void)
{
    for (unsigned i = 0; i < GUI_WINDOW_LIMIT; ++i)
        gui_windows[i].used = false;
    for (unsigned i = 0; i < GUI_OBJECT_LIMIT; ++i)
        gui_objects[i].used = false;
    gui_process_cr3 = 0;
    gui_is_32bit = false;
}

unsigned win32_gui_api_argument_count(uint32_t id)
{
    switch (id) {
        case WIN32_SC_REGISTERCLASSA:
        case WIN32_SC_REGISTERCLASSW:
        case WIN32_SC_UPDATEWINDOW:
        case WIN32_SC_GETDC:
        case WIN32_SC_DESTROYWINDOW:
        case WIN32_SC_GETSYSTEMMETRICS:
        case WIN32_SC_CREATESOLIDBRUSH:
        case WIN32_SC_DELETEOBJECT:
            return 1;
        case WIN32_SC_SHOWWINDOW:
        case WIN32_SC_RELEASEDC:
        case WIN32_SC_GETCLIENTRECT:
        case WIN32_SC_GETWINDOWRECT:
        case WIN32_SC_SETWINDOWTEXTA:
        case WIN32_SC_SETWINDOWTEXTW:
        case WIN32_SC_ENDPAINT:
        case WIN32_SC_BEGINPAINT:
        case WIN32_SC_SETTEXTCOLOR:
        case WIN32_SC_SETBKCOLOR:
        case WIN32_SC_SETBKMODE:
        case WIN32_SC_SELECTOBJECT:
            return 2;
        case WIN32_SC_INVALIDATERECT:
        case WIN32_SC_FILLRECT:
        case WIN32_SC_CREATEPEN:
        case WIN32_SC_LINETO:
            return 3;
        case WIN32_SC_MESSAGEBOXA:
        case WIN32_SC_MESSAGEBOXW:
        case WIN32_SC_DEFWINDOWPROCA:
        case WIN32_SC_DEFWINDOWPROCW:
        case WIN32_SC_MOVETOEX:
            return 4;
        case WIN32_SC_TEXTOUTA:
        case WIN32_SC_TEXTOUTW:
        case WIN32_SC_RECTANGLE:
            return 5;
        case WIN32_SC_CREATEWINDOWEXA:
        case WIN32_SC_CREATEWINDOWEXW:
            return 12;
        default:
            return 0;
    }
}

int64_t win32_gui_dispatch(uint32_t id,
                           const uint64_t args[WIN32_GUI_MAX_ARGS],
                           bool is_32bit,
                           uint64_t process_cr3)
{
    if (!args || !process_cr3)
        return 0;
    gui_process_cr3 = process_cr3;
    gui_is_32bit = is_32bit;
    (void)gui_is_32bit;

    switch (id) {
        case WIN32_SC_REGISTERCLASSA:
        case WIN32_SC_REGISTERCLASSW:
            /* WNDCLASS registration is accepted. Native window creation is
               backed by LukaUTE's own window manager; class procedures are
               not yet called back into Ring 3. */
            return 1;

        case WIN32_SC_CREATEWINDOWEXA:
        case WIN32_SC_CREATEWINDOWEXW: {
            bool wide = id == WIN32_SC_CREATEWINDOWEXW;
            int x = (int32_t)args[4];
            int y = (int32_t)args[5];
            int width = (int32_t)args[6];
            int height = (int32_t)args[7];
            gui_window_t *entry = create_native_window(args[2], wide,
                                                        x, y, width, height);
            if (!entry)
                return 0;
            desktop_draw();
            return entry->hwnd;
        }

        case WIN32_SC_SHOWWINDOW: {
            gui_window_t *entry = window_from_hwnd(args[0]);
            if (!entry)
                return 0;
            if ((uint32_t)args[1] == SW_HIDE)
                window_hide(entry->native_id);
            else if ((uint32_t)args[1] == SW_MINIMIZE)
                window_minimize(entry->native_id);
            else
                window_show(entry->native_id);
            desktop_draw();
            return 1;
        }

        case WIN32_SC_UPDATEWINDOW: {
            if (!window_from_hwnd(args[0]))
                return 0;
            desktop_draw();
            return 1;
        }

        case WIN32_SC_GETDC: {
            gui_window_t *entry = window_from_hwnd(args[0]);
            return entry ? entry->hdc : 0;
        }

        case WIN32_SC_RELEASEDC:
            return window_from_hwnd(args[0]) && window_from_dc(args[1]) ? 1 : 0;

        case WIN32_SC_INVALIDATERECT:
            if (!window_from_hwnd(args[0]))
                return 0;
            desktop_draw();
            return 1;

        case WIN32_SC_GETCLIENTRECT:
        case WIN32_SC_GETWINDOWRECT: {
            gui_window_t *entry = window_from_hwnd(args[0]);
            if (!entry || !args[1])
                return 0;
            int32_t rect[4] = {0, 0, 0, 0};
            if (id == WIN32_SC_GETCLIENTRECT) {
                int width = 0, height = 0;
                if (window_get_client_rect(entry->native_id,
                                           &width, &height) != 0)
                    return 0;
                rect[2] = width;
                rect[3] = height;
            } else {
                int x = 0, y = 0, width = 0, height = 0;
                if (window_get_rect(entry->native_id, &x, &y,
                                    &width, &height) != 0)
                    return 0;
                rect[0] = x;
                rect[1] = y;
                rect[2] = x + width;
                rect[3] = y + height;
            }
            return guest_write(process_cr3, args[1], rect, sizeof(rect)) ? 1 : 0;
        }

        case WIN32_SC_DESTROYWINDOW: {
            gui_window_t *entry = window_from_hwnd(args[0]);
            if (!entry)
                return 0;
            window_close(entry->native_id);
            entry->used = false;
            desktop_draw();
            return 1;
        }

        case WIN32_SC_SETWINDOWTEXTA:
        case WIN32_SC_SETWINDOWTEXTW: {
            gui_window_t *entry = window_from_hwnd(args[0]);
            char title[96];
            bool wide = id == WIN32_SC_SETWINDOWTEXTW;
            if (!entry || !guest_string(process_cr3, args[1], wide,
                                        title, sizeof(title)))
                return 0;
            if (window_set_title(entry->native_id, title) != 0)
                return 0;
            desktop_draw();
            return 1;
        }

        case WIN32_SC_DEFWINDOWPROCA:
        case WIN32_SC_DEFWINDOWPROCW:
            return 0;

        case WIN32_SC_MESSAGEBOXA:
        case WIN32_SC_MESSAGEBOXW: {
            bool wide = id == WIN32_SC_MESSAGEBOXW;
            char message[96] = "Windows message";
            char caption[96] = "Message";
            if (args[1] && !guest_string(process_cr3, args[1], wide,
                                         message, sizeof(message)))
                return 0;
            if (args[2] && !guest_string(process_cr3, args[2], wide,
                                         caption, sizeof(caption)))
                return 0;
            int native_id = window_create(caption, 80, 90, 360, 190);
            if (native_id < 0)
                return 0;
            window_canvas_text(native_id, 16, 24, 0x00182030U, message);
            window_canvas_text(native_id, 130, 112, 0x00182030U, "[ OK ]");
            desktop_draw();
            return IDOK;
        }

        case WIN32_SC_BEGINPAINT: {
            gui_window_t *entry = window_from_hwnd(args[0]);
            if (!entry || !args[1])
                return 0;
            uint8_t paint[72] = {0};
            uint64_t hdc = entry->hdc;
            size_t hdc_size = is_32bit ? 4U : 8U;
            for (size_t i = 0; i < hdc_size; ++i)
                paint[i] = (uint8_t)(hdc >> (i * 8U));
            if (!guest_write(process_cr3, args[1], paint,
                             is_32bit ? 64U : 72U))
                return 0;
            return entry->hdc;
        }

        case WIN32_SC_ENDPAINT:
            if (!window_from_hwnd(args[0]))
                return 0;
            desktop_draw();
            return 1;

        case WIN32_SC_GETSYSTEMMETRICS:
            if ((uint32_t)args[0] == SM_CXSCREEN)
                return framebuffer_width();
            if ((uint32_t)args[0] == SM_CYSCREEN)
                return framebuffer_height();
            return 0;

        case WIN32_SC_CREATESOLIDBRUSH:
            return create_gdi_object((uint32_t)args[0], false);

        case WIN32_SC_CREATEPEN:
            return create_gdi_object((uint32_t)args[2], true);

        case WIN32_SC_DELETEOBJECT: {
            gui_gdi_object_t *object = object_from_handle(args[0]);
            if (!object)
                return 0;
            object->used = false;
            return 1;
        }

        case WIN32_SC_SELECTOBJECT: {
            gui_window_t *entry = window_from_dc(args[0]);
            gui_gdi_object_t *object = object_from_handle(args[1]);
            if (!entry || !object)
                return 0;
            uint32_t previous;
            if (object->is_pen) {
                previous = entry->pen_handle;
                entry->pen_handle = object->handle;
                entry->pen_color = object->color;
            } else {
                previous = entry->brush_handle;
                entry->brush_handle = object->handle;
            }
            return previous;
        }

        case WIN32_SC_SETTEXTCOLOR:
        case WIN32_SC_SETBKCOLOR: {
            gui_window_t *entry = window_from_dc(args[0]);
            if (!entry)
                return 0xFFFFFFFFU;
            uint32_t color = colorref_to_rgb((uint32_t)args[1]);
            if (id == WIN32_SC_SETTEXTCOLOR) {
                uint32_t previous = entry->text_color;
                entry->text_color = color;
                return previous;
            }
            uint32_t previous = entry->background_color;
            entry->background_color = color;
            return previous;
        }

        case WIN32_SC_SETBKMODE:
            return 1; /* TRANSPARENT is the only supported mode. */

        case WIN32_SC_TEXTOUTA:
        case WIN32_SC_TEXTOUTW: {
            gui_window_t *entry = window_from_dc(args[0]);
            if (!entry || args[4] > 4096U)
                return 0;
            draw_text(entry, (int32_t)args[1], (int32_t)args[2],
                      args[3], args[4], id == WIN32_SC_TEXTOUTW);
            desktop_draw();
            return 1;
        }

        case WIN32_SC_RECTANGLE: {
            gui_window_t *entry = window_from_dc(args[0]);
            if (!entry)
                return 0;
            int left = (int32_t)args[1];
            int top = (int32_t)args[2];
            int right = (int32_t)args[3];
            int bottom = (int32_t)args[4];
            if (right <= left || bottom <= top)
                return 0;
            uint32_t fill = 0x00FFFFFFU;
            gui_gdi_object_t *brush = object_from_handle(entry->brush_handle);
            if (brush && !brush->is_pen)
                fill = brush->color;
            window_canvas_rect(entry->native_id, left, top,
                               right - left, bottom - top, fill);
            window_canvas_line(entry->native_id, left, top, right - 1, top,
                               entry->pen_color);
            window_canvas_line(entry->native_id, right - 1, top,
                               right - 1, bottom - 1, entry->pen_color);
            window_canvas_line(entry->native_id, right - 1, bottom - 1,
                               left, bottom - 1, entry->pen_color);
            window_canvas_line(entry->native_id, left, bottom - 1,
                               left, top, entry->pen_color);
            desktop_draw();
            return 1;
        }

        case WIN32_SC_MOVETOEX: {
            gui_window_t *entry = window_from_dc(args[0]);
            if (!entry)
                return 0;
            if (args[3]) {
                int32_t point[2] = { entry->current_x, entry->current_y };
                if (!guest_write(process_cr3, args[3], point, sizeof(point)))
                    return 0;
            }
            entry->current_x = (int32_t)args[1];
            entry->current_y = (int32_t)args[2];
            return 1;
        }

        case WIN32_SC_LINETO: {
            gui_window_t *entry = window_from_dc(args[0]);
            if (!entry)
                return 0;
            window_canvas_line(entry->native_id,
                               entry->current_x, entry->current_y,
                               (int32_t)args[1], (int32_t)args[2],
                               entry->pen_color);
            entry->current_x = (int32_t)args[1];
            entry->current_y = (int32_t)args[2];
            desktop_draw();
            return 1;
        }

        case WIN32_SC_FILLRECT: {
            gui_window_t *entry = window_from_dc(args[0]);
            if (!entry || !args[1])
                return 0;
            int32_t rect[4];
            if (!guest_read(process_cr3, args[1], rect, sizeof(rect)))
                return 0;
            uint32_t color = 0x00FFFFFFU;
            gui_gdi_object_t *brush = object_from_handle(args[2]);
            if (brush && !brush->is_pen)
                color = brush->color;
            if (rect[2] > rect[0] && rect[3] > rect[1])
                window_canvas_rect(entry->native_id, rect[0], rect[1],
                                   rect[2] - rect[0], rect[3] - rect[1], color);
            desktop_draw();
            return 1;
        }

        default:
            return 0;
    }
}
