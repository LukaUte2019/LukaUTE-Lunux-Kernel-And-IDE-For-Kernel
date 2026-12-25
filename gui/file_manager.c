#include <stdint.h>
#include <stddef.h>

#include "exec.h"
#include "file_manager.h"
#include "vfs.h"
#include "window.h"

#define FM_MAX_ENTRIES 14

typedef struct {
    char path[VFS_MAX_PATH];
    int is_directory;
} FileEntry;

static FileEntry entries[FM_MAX_ENTRIES];
static int entry_count;
static int fm_window = -1;
static char current_path[VFS_MAX_PATH] = "/";

static void copy_string(char *dst, const char *src, size_t cap)
{
    size_t i = 0;

    if (!cap) return;

    while (src && src[i] && i + 1 < cap) {
        dst[i] = src[i];
        i++;
    }

    dst[i] = '\0';
}

static const char *basename(const char *path)
{
    const char *name = path;

    while (*path) {
        if (*path == '/')
            name = path + 1;
        path++;
    }

    return name;
}

static int is_device_path(const char *path)
{
    return path && path[0] == '/' && path[1] == 'd' &&
           path[2] == 'e' && path[3] == 'v' && path[4] == '/';
}

static int ends_with(const char *text, const char *suffix)
{
    size_t text_len = 0;
    size_t suffix_len = 0;
    while (text && text[text_len]) text_len++;
    while (suffix && suffix[suffix_len]) suffix_len++;
    if (!text || !suffix || suffix_len > text_len)
        return 0;
    size_t offset = text_len - suffix_len;
    for (size_t i = 0; i < suffix_len; i++) {
        char a = text[offset + i];
        char b = suffix[i];
        if (a >= 'A' && a <= 'Z') a = (char)(a + ('a' - 'A'));
        if (b >= 'A' && b <= 'Z') b = (char)(b + ('a' - 'A'));
        if (a != b) return 0;
    }
    return 1;
}

static const char *file_type(const char *name)
{
    if (ends_with(name, ".lnx")) return "LukaUTE Program";
    if (ends_with(name, ".elf") || ends_with(name, ".so"))
        return "Linux Binary";
    if (ends_with(name, ".exe")) return "Windows Program";
    if (ends_with(name, ".dll")) return "Windows Library";
    if (ends_with(name, ".txt")) return "Text File";
    if (ends_with(name, ".cfg")) return "Config";
    if (ends_with(name, ".bin")) return "Binary";
    return "File";
}


static void collect_entry(const char *path, int is_directory)
{
    if (entry_count >= FM_MAX_ENTRIES)
        return;

    copy_string(entries[entry_count].path,
                path, sizeof(entries[entry_count].path));

    entries[entry_count].is_directory = is_directory;
    entry_count++;
}

static void parent_directory(void)
{
    if (current_path[0] == '/' && current_path[1] == '\0')
        return;

    size_t length = 0;

    while (current_path[length])
        length++;

    while (length > 1 && current_path[length - 1] != '/')
        length--;

    if (length > 1)
        length--;

    current_path[length] = '\0';
}

static void draw_file_manager(void);

static void file_manager_closed(int id)
{
    if (id == fm_window)
        fm_window = -1;
}

static void file_manager_clicked(int id, int button_id)
{
    if (id != fm_window)
        return;

    if (button_id == 0) {
        parent_directory();
        draw_file_manager();
        return;
    }

    int index = button_id - 1;

    if (index < 0 || index >= entry_count)
        return;

    if (entries[index].is_directory) {
        copy_string(current_path, entries[index].path,
                    sizeof(current_path));
        draw_file_manager();
        return;
    }

    const char *name = basename(entries[index].path);

    window_clear_text(fm_window);
    window_append_text(fm_window, "Opening file:");
    window_append_text(fm_window, name);

    int launch_result = exec_launch(entries[index].path, fm_window);
    if (launch_result == EXEC_NOT_EXECUTABLE) {
        window_clear_text(fm_window);
        window_append_text(fm_window, "Selected file:");
        window_append_text(fm_window, name);
    }
}

static void draw_file_manager(void)
{
    if (fm_window >= 0)
        window_close(fm_window);

    fm_window = window_create(
        "LukaUTE File Manager",
        40, 35, 570, 440
    );

    if (fm_window < 0)
        return;

    window_set_button_handler_for_window(
        fm_window, file_manager_clicked
    );

    window_set_close_handler_for_window(
        fm_window, file_manager_closed
    );

    window_canvas_clear(fm_window, 0x00F4F6FA);

    window_canvas_text(fm_window, 8, 7,
                       0x00182840, "LOCATION:");

    window_canvas_text(fm_window, 85, 7,
                       0x0028BEA0, current_path);

    window_add_button(
        fm_window, 8, 25, 520, 25,
        0, 0x00313C55, "UP / BACK"
    );

    window_canvas_text(fm_window, 12, 62,
                       0x00182840, "NAME");

    window_canvas_text(fm_window, 300, 62,
                       0x00182840, "TYPE");

    window_canvas_text(fm_window, 425, 62,
                       0x00182840, "SIZE");

    window_canvas_rect(fm_window, 8, 77,
                       520, 2, 0x0028BEA0);

    entry_count = 0;
    vfs_list(current_path, collect_entry);

    for (int i = 0; i < entry_count; i++) {
        int y = 88 + i * 34;

        const char *name = basename(entries[i].path);
        const char *type = entries[i].is_directory ?
                           "Folder" : (is_device_path(entries[i].path) ?
                           "Block Device" : file_type(name));

        char label[64];
        copy_string(label, name, sizeof(label));

        window_add_button(
            fm_window, 8, y - 5, 270, 28,
            i + 1,
            entries[i].is_directory ?
                0x003C75A5 : 0x00505B70,
            label
        );

        window_canvas_text(
            fm_window, 300, y,
            0x00182840, type
        );

        if (entries[i].is_directory) {
            window_canvas_text(
                fm_window, 425, y,
                0x00607080, "--"
            );
        } else {
            uint64_t size = 0;
            if (vfs_get_file_size(entries[i].path, &size) == 0) {
                char number[24];
                char reverse[24];
                int n = 0;
                int r = 0;

                do {
                    reverse[r++] = '0' + (char)(size % 10U);
                    size /= 10U;
                } while (size && r < 23);

                while (r > 0)
                    number[n++] = reverse[--r];

                number[n] = '\0';
                window_canvas_text(fm_window, 425, y,
                                   0x00182840, number);
            }
        }
    }

    if (entry_count == 0) {
        window_canvas_text(
            fm_window, 15, 100,
            0x00607080, "This folder is empty."
        );
    }
}

void file_manager_open(void)
{
    copy_string(current_path, "/", sizeof(current_path));
    draw_file_manager();
}
