#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#include "win32_gui.h"
#include "memory.h"
#include "window.h"
#include "desktop.h"
#include "framebuffer.h"
#include "cursor.h"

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
    bool visible;
    bool enabled;
    uint32_t wndproc;
    uint32_t user_data;
    uint32_t style;
    uint32_t ex_style;
    uint32_t parent_hwnd;
    char class_name[48];
    char title[96];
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
static uint32_t gui_foreground_hwnd;
static uint32_t gui_focus_hwnd;
static int gui_cursor_show_count = 0;
static bool gui_quit_pending;
static int32_t gui_quit_code;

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

static bool gui_text_equal_ci(const char *left, const char *right)
{
    if (!left || !right) return left == right;
    while (*left && *right) {
        unsigned char a = (unsigned char)*left++;
        unsigned char b = (unsigned char)*right++;
        if (a >= 'A' && a <= 'Z') a = (unsigned char)(a + ('a' - 'A'));
        if (b >= 'A' && b <= 'Z') b = (unsigned char)(b + ('a' - 'A'));
        if (a != b) return false;
    }
    return *left == *right;
}

static bool gui_optional_string_matches(uint64_t address, bool wide,
                                        const char *candidate)
{
    char requested[96];
    if (!address) return true;
    if (!guest_string(gui_process_cr3, address, wide,
                      requested, sizeof(requested)))
        return false;
    return gui_text_equal_ci(requested, candidate);
}

static gui_window_t *find_window_match(uint32_t parent, uint32_t child_after,
                                       uint64_t class_pointer,
                                       uint64_t title_pointer, bool wide)
{
    bool after_seen = child_after == 0;
    for (unsigned i = 0; i < GUI_WINDOW_LIMIT; ++i) {
        gui_window_t *entry = &gui_windows[i];
        if (!entry->used) continue;
        if (!after_seen) {
            if (entry->hwnd == child_after) after_seen = true;
            continue;
        }
        if (entry->hwnd == child_after) continue;
        if (entry->parent_hwnd != parent) continue;
        if (!gui_optional_string_matches(class_pointer, wide,
                                         entry->class_name))
            continue;
        if (!gui_optional_string_matches(title_pointer, wide,
                                         entry->title))
            continue;
        return entry;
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
            gui_windows[i].visible = false;
            gui_windows[i].enabled = true;
            gui_windows[i].wndproc = 0;
            gui_windows[i].user_data = 0;
            gui_windows[i].style = 0;
            gui_windows[i].ex_style = 0;
            gui_windows[i].parent_hwnd = 0;
            gui_windows[i].class_name[0] = '\0';
            gui_windows[i].title[0] = '\0';
            return &gui_windows[i];
        }
    }
    return NULL;
}

static gui_window_t *create_native_window(uint64_t class_pointer,
                                          uint64_t title_pointer,
                                          uint64_t parent_handle,
                                          bool wide,
                                          int x, int y, int width, int height)
{
    char title[96];
    char class_name[48];
    if (!guest_string(gui_process_cr3, title_pointer, wide,
                      title, sizeof(title)))
        return NULL;
    if (class_pointer <= 0xFFFFU) {
        /* Win32 permits integer resource atoms in the class-name slot. */
        class_name[0] = '#';
        class_name[1] = '0';
        class_name[2] = 'x';
        static const char hex[] = "0123456789ABCDEF";
        uint32_t atom = (uint32_t)class_pointer;
        class_name[3] = hex[(atom >> 12) & 0xFU];
        class_name[4] = hex[(atom >> 8) & 0xFU];
        class_name[5] = hex[(atom >> 4) & 0xFU];
        class_name[6] = hex[atom & 0xFU];
        class_name[7] = '\0';
    } else if (!guest_string(gui_process_cr3, class_pointer, wide,
                             class_name, sizeof(class_name))) {
        return NULL;
    }
    if (parent_handle && !window_from_hwnd(parent_handle))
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
    entry->parent_hwnd = (uint32_t)parent_handle;
    size_t class_length = 0;
    while (class_name[class_length] && class_length + 1U < sizeof(entry->class_name)) {
        entry->class_name[class_length] = class_name[class_length];
        ++class_length;
    }
    entry->class_name[class_length] = '\0';
    size_t title_length = 0;
    while (title[title_length] && title_length + 1U < sizeof(entry->title)) {
        entry->title[title_length] = title[title_length];
        ++title_length;
    }
    entry->title[title_length] = '\0';
    entry->visible = false;
    entry->enabled = true;
    gui_foreground_hwnd = entry->hwnd;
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
    gui_foreground_hwnd = 0;
    gui_focus_hwnd = 0;
    gui_cursor_show_count = 0;
    gui_quit_pending = false;
    gui_quit_code = 0;
}

unsigned win32_gui_api_argument_count(uint32_t id)
{
    switch (id) {
        case WIN32_SC_REGISTERCLASSA: case WIN32_SC_REGISTERCLASSW:
        case WIN32_SC_REGISTERCLASSEXA: case WIN32_SC_REGISTERCLASSEXW:
        case WIN32_SC_UPDATEWINDOW: case WIN32_SC_GETDC:
        case WIN32_SC_DESTROYWINDOW: case WIN32_SC_GETSYSTEMMETRICS:
        case WIN32_SC_CREATESOLIDBRUSH: case WIN32_SC_DELETEOBJECT:
        case WIN32_SC_TRANSLATEMESSAGE: case WIN32_SC_DISPATCHMESSAGEA:
        case WIN32_SC_DISPATCHMESSAGEW: case WIN32_SC_POSTQUITMESSAGE:
        case WIN32_SC_GETWINDOWTEXTLENA: case WIN32_SC_GETWINDOWTEXTLENW:
        case WIN32_SC_ISWINDOW: case WIN32_SC_ISWINDOWVISIBLE:
        case WIN32_SC_SETFOREGROUNDWINDOW: case WIN32_SC_SETFOCUS:
        case WIN32_SC_SHOWCURSOR: case WIN32_SC_GETKEYSTATE:
        case WIN32_SC_GETASYNCKEYSTATE:
            return 1;
        case WIN32_SC_SHOWWINDOW: case WIN32_SC_RELEASEDC:
        case WIN32_SC_GETCLIENTRECT: case WIN32_SC_GETWINDOWRECT:
        case WIN32_SC_SETWINDOWTEXTA: case WIN32_SC_SETWINDOWTEXTW:
        case WIN32_SC_ENDPAINT: case WIN32_SC_BEGINPAINT:
        case WIN32_SC_SETTEXTCOLOR: case WIN32_SC_SETBKCOLOR:
        case WIN32_SC_SETBKMODE: case WIN32_SC_SELECTOBJECT:
        case WIN32_SC_UNREGISTERCLASSA: case WIN32_SC_UNREGISTERCLASSW:
        case WIN32_SC_SETCURSORPOS: case WIN32_SC_LOADCURSORA:
        case WIN32_SC_LOADCURSORW: case WIN32_SC_LOADICONA:
        case WIN32_SC_LOADICONW: case WIN32_SC_KILLTIMER:
        case WIN32_SC_GETWINDOWLONGPTRA: case WIN32_SC_GETWINDOWLONGPTRW:
        case WIN32_SC_GETDLGITEM:
            return 2;
        case WIN32_SC_INVALIDATERECT: case WIN32_SC_FILLRECT:
        case WIN32_SC_CREATEPEN: case WIN32_SC_LINETO:
        case WIN32_SC_GETWINDOWTEXTA: case WIN32_SC_GETWINDOWTEXTW:
        case WIN32_SC_ENABLEWINDOW:
        case WIN32_SC_SETWINDOWLONGPTRA: case WIN32_SC_SETWINDOWLONGPTRW:
            return 3;
        case WIN32_SC_MESSAGEBOXA: case WIN32_SC_MESSAGEBOXW:
        case WIN32_SC_DEFWINDOWPROCA: case WIN32_SC_DEFWINDOWPROCW:
        case WIN32_SC_MOVETOEX: case WIN32_SC_GETMESSAGEA:
        case WIN32_SC_GETMESSAGEW: case WIN32_SC_POSTMESSAGEA:
        case WIN32_SC_POSTMESSAGEW: case WIN32_SC_SENDMESSAGEA:
        case WIN32_SC_SENDMESSAGEW: case WIN32_SC_GETCURSORPOS:
            return 4;
        case WIN32_SC_PEEKMESSAGEA: case WIN32_SC_PEEKMESSAGEW:
        case WIN32_SC_SETTIMER: case WIN32_SC_TEXTOUTA:
        case WIN32_SC_TEXTOUTW: case WIN32_SC_RECTANGLE:
            return 5;
        case WIN32_SC_CREATEWINDOWEXA: case WIN32_SC_CREATEWINDOWEXW:
            return 12;
        case 0x7080U: case 0x7085U: case 0x708BU:
        case 0x708AU:
            return 2;
        case 0x7086U: case 0x7087U: case 0x7088U: case 0x7089U:
            return 4;
        case 0x7081U: case 0x7082U:
            return 3;
        case 0x7083U:
            return 7;
        case 0x7084U: case 0x708CU:
        case 0x70ADU: case 0x70AEU:
            return 1;
        case 0x70AFU:
            return 2;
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
        case WIN32_SC_REGISTERCLASSEXA:
        case WIN32_SC_REGISTERCLASSEXW:
            /* Class metadata is accepted; callback delivery is not yet active. */
            return 1;

        case WIN32_SC_UNREGISTERCLASSA:
        case WIN32_SC_UNREGISTERCLASSW:
            return 1;

        case WIN32_SC_CREATEWINDOWEXA:
        case WIN32_SC_CREATEWINDOWEXW: {
            bool wide = id == WIN32_SC_CREATEWINDOWEXW;
            int x = (int32_t)args[4];
            int y = (int32_t)args[5];
            int width = (int32_t)args[6];
            int height = (int32_t)args[7];
            gui_window_t *entry = create_native_window(args[1], args[2],
                                                        args[8], wide,
                                                        x, y, width, height);
            if (!entry)
                return 0;
            desktop_draw();
            return entry->hwnd;
        }

        case 0x7080U: { /* GetWindowThreadProcessId */
            if (!window_from_hwnd(args[0]))
                return 0;
            if (args[1]) {
                uint32_t process_id = 1U;
                if (!guest_write(process_cr3, args[1],
                                 &process_id, sizeof(process_id)))
                    return 0;
            }
            return 1U; /* one-process, one-thread MVP */
        }

        case 0x7081U:
        case 0x7082U: { /* GetClassNameA/W */
            gui_window_t *entry = window_from_hwnd(args[0]);
            if (!entry || !args[1] || args[2] == 0)
                return 0;
            size_t length = 0;
            while (entry->class_name[length]) ++length;
            size_t capacity = (size_t)args[2];
            size_t copy = length < capacity - 1U ? length : capacity - 1U;
            if (id == 0x7081U) {
                if (!guest_write(process_cr3, args[1], entry->class_name, copy))
                    return 0;
                const char zero = '\0';
                if (!guest_write(process_cr3, args[1] + copy, &zero, 1U))
                    return 0;
            } else {
                for (size_t i = 0; i < copy; ++i) {
                    uint16_t ch = (uint8_t)entry->class_name[i];
                    if (!guest_write(process_cr3, args[1] + i * 2U,
                                     &ch, sizeof(ch)))
                        return 0;
                }
                uint16_t zero = 0;
                if (!guest_write(process_cr3, args[1] + copy * 2U,
                                 &zero, sizeof(zero)))
                    return 0;
            }
            return (int64_t)copy;
        }

        case 0x7086U:
        case 0x7087U: { /* FindWindowA/W */
            bool wide = id == 0x7087U;
            gui_window_t *entry = find_window_match(0U, 0U,
                args[0], args[1], wide);
            return entry ? entry->hwnd : 0;
        }

        case 0x7088U:
        case 0x7089U: { /* FindWindowExA/W */
            bool wide = id == 0x7089U;
            gui_window_t *entry = find_window_match((uint32_t)args[0],
                (uint32_t)args[1], args[2], args[3], wide);
            return entry ? entry->hwnd : 0;
        }

        case 0x708AU: { /* GetWindow */
            gui_window_t *entry = window_from_hwnd(args[0]);
            uint32_t command = (uint32_t)args[1];
            if (!entry) return 0;
            if (command == 5U) { /* GW_CHILD */
                for (unsigned i = 0; i < GUI_WINDOW_LIMIT; ++i)
                    if (gui_windows[i].used &&
                        gui_windows[i].parent_hwnd == entry->hwnd)
                        return gui_windows[i].hwnd;
                return 0;
            }
            if (command == 4U) return 0; /* GW_OWNER: owners not modeled */
            if (command == 2U || command == 3U || command == 0U || command == 1U) {
                int found = -1;
                for (unsigned i = 0; i < GUI_WINDOW_LIMIT; ++i)
                    if (gui_windows[i].used &&
                        gui_windows[i].parent_hwnd == entry->parent_hwnd &&
                        gui_windows[i].hwnd == entry->hwnd) { found = (int)i; break; }
                if (found < 0) return 0;
                if (command == 0U || command == 3U) {
                    while (found > 0) {
                        --found;
                        if (gui_windows[found].used &&
                            gui_windows[found].parent_hwnd == entry->parent_hwnd)
                            return gui_windows[found].hwnd;
                    }
                    return 0;
                }
                for (unsigned i = (unsigned)found + 1U; i < GUI_WINDOW_LIMIT; ++i)
                    if (gui_windows[i].used &&
                        gui_windows[i].parent_hwnd == entry->parent_hwnd)
                        return gui_windows[i].hwnd;
            }
            return 0;
        }

        case 0x708CU: { /* GetTopWindow */
            gui_window_t *parent = window_from_hwnd(args[0]);
            uint32_t parent_hwnd = parent ? parent->hwnd : 0U;
            for (unsigned i = 0; i < GUI_WINDOW_LIMIT; ++i)
                if (gui_windows[i].used &&
                    gui_windows[i].parent_hwnd == parent_hwnd)
                    return gui_windows[i].hwnd;
            return 0;
        }

        case 0x7084U: { /* GetParent */
            gui_window_t *entry = window_from_hwnd(args[0]);
            return entry ? entry->parent_hwnd : 0;
        }

        case 0x7085U: { /* SetParent: logical hierarchy, no child clipping yet */
            gui_window_t *entry = window_from_hwnd(args[0]);
            uint32_t parent = (uint32_t)args[1];
            if (!entry || (parent && (!window_from_hwnd(parent) || parent == entry->hwnd)))
                return 0;
            gui_window_t *ancestor = parent ? window_from_hwnd(parent) : NULL;
            for (unsigned depth = 0; ancestor && depth < GUI_WINDOW_LIMIT; ++depth) {
                if (ancestor->hwnd == entry->hwnd) return 0;
                ancestor = ancestor->parent_hwnd ?
                    window_from_hwnd(ancestor->parent_hwnd) : NULL;
            }
            uint32_t previous = entry->parent_hwnd;
            entry->parent_hwnd = parent;
            return previous;
        }

        case 0x708BU: { /* IsChild */
            uint32_t parent = (uint32_t)args[0];
            gui_window_t *entry = window_from_hwnd(args[1]);
            for (unsigned depth = 0; entry && entry->parent_hwnd && depth < GUI_WINDOW_LIMIT; ++depth) {
                if (entry->parent_hwnd == parent)
                    return 1;
                entry = window_from_hwnd(entry->parent_hwnd);
            }
            return 0;
        }

        case 0x70AFU: { /* GetAncestor */
            gui_window_t *entry = window_from_hwnd(args[0]);
            uint32_t flags = (uint32_t)args[1];
            if (!entry || flags < 1U || flags > 3U)
                return 0;
            if (!entry->parent_hwnd)
                return 0;
            if (flags == 1U) /* GA_PARENT */
                return entry->parent_hwnd;
            for (unsigned depth = 0; entry->parent_hwnd && depth < GUI_WINDOW_LIMIT; ++depth) {
                gui_window_t *parent = window_from_hwnd(entry->parent_hwnd);
                if (!parent) break;
                if (!parent->parent_hwnd)
                    return parent->hwnd;
                entry = parent;
            }
            return 0;
        }

        case 0x7083U: { /* SetWindowPos */
            gui_window_t *entry = window_from_hwnd(args[0]);
            if (!entry) return 0;
            int x = (int32_t)args[2];
            int y = (int32_t)args[3];
            int width = (int32_t)args[4];
            int height = (int32_t)args[5];
            uint32_t flags = (uint32_t)args[6];
            int old_x = 0, old_y = 0, old_width = 0, old_height = 0;
            if (window_get_rect(entry->native_id, &old_x, &old_y,
                                &old_width, &old_height) != 0)
                return 0;
            if (flags & 0x0002U) { x = old_x; y = old_y; } /* SWP_NOMOVE */
            if (flags & 0x0001U) { width = old_width; height = old_height; } /* SWP_NOSIZE */
            if (window_set_rect(entry->native_id, x, y, width, height) != 0)
                return 0;
            if (flags & 0x0040U) { window_show(entry->native_id); entry->visible = true; }
            if (flags & 0x0080U) { window_hide(entry->native_id); entry->visible = false; }
            if (!(flags & 0x4000U)) desktop_draw(); /* SWP_DEFERERASE */
            return 1;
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
            entry->visible = ((uint32_t)args[1] != SW_HIDE);
            gui_foreground_hwnd = entry->visible ? entry->hwnd : gui_foreground_hwnd;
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
            size_t n = 0;
            while (title[n] && n + 1U < sizeof(entry->title)) {
                entry->title[n] = title[n];
                ++n;
            }
            entry->title[n] = '\0';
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

        case WIN32_SC_GETWINDOWTEXTA:
        case WIN32_SC_GETWINDOWTEXTW: {
            gui_window_t *entry = window_from_hwnd(args[0]);
            if (!entry || !args[1] || args[2] == 0) return 0;
            uint32_t copied = 0;
            bool wide = id == WIN32_SC_GETWINDOWTEXTW;
            uint32_t cap = (uint32_t)args[2];
            size_t length = 0;
            while (entry->title[length] && length + 1U < cap && length + 1U < sizeof(entry->title)) ++length;
            if (wide) {
                for (size_t i = 0; i <= length; ++i) {
                    uint16_t ch = (uint8_t)entry->title[i];
                    if (!guest_write(process_cr3, args[1] + i * 2U, &ch, sizeof(ch))) return 0;
                }
            } else if (!guest_write(process_cr3, args[1], entry->title, length + 1U)) return 0;
            copied = (uint32_t)length;
            return copied;
        }
        case WIN32_SC_GETWINDOWTEXTLENA:
        case WIN32_SC_GETWINDOWTEXTLENW: {
            gui_window_t *entry = window_from_hwnd(args[0]);
            if (!entry) return 0;
            size_t n = 0; while (entry->title[n]) ++n;
            return (int64_t)n;
        }
        case WIN32_SC_ISWINDOW:
            return window_from_hwnd(args[0]) ? 1 : 0;
        case WIN32_SC_ISWINDOWVISIBLE: {
            gui_window_t *entry = window_from_hwnd(args[0]);
            return entry && entry->visible ? 1 : 0;
        }
        case WIN32_SC_ENABLEWINDOW: {
            gui_window_t *entry = window_from_hwnd(args[0]);
            if (!entry) return 0;
            uint32_t previous = entry->enabled ? 1U : 0U;
            entry->enabled = args[1] != 0;
            return previous;
        }
        case 0x70ADU: /* GetLastActivePopup */
            return window_from_hwnd(args[0]) ? args[0] : 0;
        case 0x70AEU: { /* BringWindowToTop */
            gui_window_t *entry = window_from_hwnd(args[0]);
            if (!entry) return 0;
            gui_foreground_hwnd = entry->hwnd;
            window_show(entry->native_id);
            entry->visible = true;
            desktop_draw();
            return 1;
        }

        case WIN32_SC_SETFOREGROUNDWINDOW: {
            gui_window_t *entry = window_from_hwnd(args[0]);
            if (!entry) return 0;
            gui_foreground_hwnd = entry->hwnd;
            return 1;
        }
        case WIN32_SC_GETFOREGROUNDWINDOW:
        case WIN32_SC_GETACTIVEWINDOW:
            return gui_foreground_hwnd;
        case WIN32_SC_GETDESKTOPWINDOW:
            return 0x0000FFFFU;
        case WIN32_SC_SETFOCUS: {
            uint32_t previous = gui_focus_hwnd;
            gui_focus_hwnd = window_from_hwnd(args[0]) ? (uint32_t)args[0] : 0;
            return previous;
        }
        case WIN32_SC_GETFOCUS:
            return gui_focus_hwnd;
        case WIN32_SC_GETCURSORPOS: {
            int32_t point[2] = { cursor_x(), cursor_y() };
            return args[0] && guest_write(process_cr3, args[0], point, sizeof(point));
        }
        case WIN32_SC_SETCURSORPOS:
            cursor_set_position((int32_t)args[0], (int32_t)args[1]);
            desktop_draw();
            return 1;
        case WIN32_SC_SHOWCURSOR:
            gui_cursor_show_count += (int32_t)args[0];
            return gui_cursor_show_count;
        case WIN32_SC_GETKEYSTATE:
        case WIN32_SC_GETASYNCKEYSTATE:
            return 0; /* keyboard state is not yet translated to Win32 VK codes */
        case WIN32_SC_LOADCURSORA:
        case WIN32_SC_LOADCURSORW:
        case WIN32_SC_LOADICONA:
        case WIN32_SC_LOADICONW:
            return 0xC1000000U | ((uint32_t)args[1] & 0xFFFFU);
        case WIN32_SC_SETTIMER:
            return args[1] ? (int64_t)args[1] : 1; /* timers are not scheduled yet */
        case WIN32_SC_KILLTIMER:
            return 1;
        case WIN32_SC_GETWINDOWLONGPTRA:
        case WIN32_SC_GETWINDOWLONGPTRW: {
            gui_window_t *entry = window_from_hwnd(args[0]);
            if (!entry) return 0;
            int32_t index = (int32_t)args[1];
            if (index == -4) return entry->wndproc;
            if (index == -21) return entry->user_data;
            if (index == -16) return entry->style;
            if (index == -20) return entry->ex_style;
            return 0;
        }
        case WIN32_SC_SETWINDOWLONGPTRA:
        case WIN32_SC_SETWINDOWLONGPTRW: {
            gui_window_t *entry = window_from_hwnd(args[0]);
            if (!entry) return 0;
            int32_t index = (int32_t)args[1];
            uint32_t value = (uint32_t)args[2];
            uint32_t previous = 0;
            if (index == -4) { previous = entry->wndproc; entry->wndproc = value; }
            else if (index == -21) { previous = entry->user_data; entry->user_data = value; }
            else if (index == -16) { previous = entry->style; entry->style = value; }
            else if (index == -20) { previous = entry->ex_style; entry->ex_style = value; }
            return previous;
        }
        case WIN32_SC_GETDLGITEM:
            return 0;
        case WIN32_SC_POSTQUITMESSAGE:
            gui_quit_pending = true;
            gui_quit_code = (int32_t)args[0];
            return 0;
        case WIN32_SC_GETMESSAGEA:
        case WIN32_SC_GETMESSAGEW: {
            /* No Ring-3 WNDPROC callback transport exists yet. Return a
               deterministic WM_QUIT when the queue has no translated input. */
            if (!args[0]) return -1;
            uint32_t message = 0x0012U; /* WM_QUIT */
            int32_t code = gui_quit_pending ? gui_quit_code : 0;
            if (gui_is_32bit) {
                (void)guest_write(process_cr3, args[0] + 4U, &message, 4U);
                (void)guest_write(process_cr3, args[0] + 8U, &code, 4U);
            } else {
                uint64_t wide_code = (uint32_t)code;
                (void)guest_write(process_cr3, args[0] + 8U, &message, 4U);
                (void)guest_write(process_cr3, args[0] + 16U, &wide_code, 8U);
            }
            gui_quit_pending = false;
            return 0;
        }
        case WIN32_SC_PEEKMESSAGEA:
        case WIN32_SC_PEEKMESSAGEW:
            return 0;
        case WIN32_SC_TRANSLATEMESSAGE:
            return 1;
        case WIN32_SC_DISPATCHMESSAGEA:
        case WIN32_SC_DISPATCHMESSAGEW:
            return 0;
        case WIN32_SC_POSTMESSAGEA:
        case WIN32_SC_POSTMESSAGEW:
            return window_from_hwnd(args[0]) ? 1 : 0;
        case WIN32_SC_SENDMESSAGEA:
        case WIN32_SC_SENDMESSAGEW: {
            gui_window_t *entry = window_from_hwnd(args[0]);
            uint32_t message = (uint32_t)args[1];
            if (!entry) return 0;
            if (message == 0x0010U) { /* WM_CLOSE */
                window_close(entry->native_id);
                entry->used = false;
                return 0;
            }
            if (message == 0x000CU) { /* WM_SETTEXT */
                char title[96];
                bool wide = id == WIN32_SC_SENDMESSAGEW;
                if (!guest_string(process_cr3, args[3], wide, title, sizeof(title))) return 0;
                if (window_set_title(entry->native_id, title) != 0) return 0;
                size_t n = 0; while (title[n] && n + 1U < sizeof(entry->title)) { entry->title[n] = title[n]; ++n; }
                entry->title[n] = '\0';
                desktop_draw();
                return 1;
            }
            if (message == 0x000EU) { size_t n = 0; while (entry->title[n]) ++n; return n; }
            return 0;
        }
        default:
            return 0;
    }
}
