#include <stddef.h>
#include <stdint.h>

#include "terminal.h"
#include "exec.h"
#include "vfs.h"
#include "window.h"
#include "desktop.h"
#include "input.h"
#include "keyboard_ps2.h"
#include "mouse.h"
#include "cursor.h"
#include "xhci.h"
#include "serial.h"

#define TERMINAL_LINE_MAX 128U
#define TERMINAL_PATH_MAX VFS_MAX_PATH

static int terminal_window = -1;
static int *terminal_active;
static int shell_running;
static char terminal_cwd[TERMINAL_PATH_MAX] = "/";

static size_t str_len(const char *s)
{
    size_t n = 0;
    while (s && s[n])
        ++n;
    return n;
}

static int ascii_equal_nocase(const char *a, const char *b)
{
    size_t i = 0;
    if (!a || !b)
        return 0;
    while (a[i] && b[i]) {
        char x = a[i];
        char y = b[i];
        if (x >= 'A' && x <= 'Z') x = (char)(x + ('a' - 'A'));
        if (y >= 'A' && y <= 'Z') y = (char)(y + ('a' - 'A'));
        if (x != y)
            return 0;
        ++i;
    }
    return a[i] == '\0' && b[i] == '\0';
}

static void copy_string(char *dst, const char *src, size_t cap)
{
    size_t i = 0;
    if (!dst || cap == 0)
        return;
    while (src && src[i] && i + 1 < cap) {
        dst[i] = src[i];
        ++i;
    }
    dst[i] = '\0';
}

static void term_write(const char *text)
{
    if (!text || terminal_window < 0)
        return;
    window_append_text(terminal_window, text);
    desktop_draw();
}

static void term_write_u64(uint64_t value)
{
    char digits[21];
    size_t n = 0;
    do {
        digits[n++] = (char)('0' + (value % 10U));
        value /= 10U;
    } while (value && n < sizeof(digits));
    while (n) {
        char out[2] = { digits[--n], '\0' };
        term_write(out);
    }
}

static int term_getchar(void)
{
    for (;;) {
        int ch = input_keyboard_getchar();
        if (ch >= 0)
            return ch;
        if (!terminal_active || !*terminal_active)
            return -1;

        /* Keep both keyboard paths, USB enumeration and pointer navigation
         * alive while the foreground terminal is waiting for input. */
        xhci_poll();
        keyboard_ps2_poll();
        mouse_ps2_poll();
        cursor_keyboard_poll();
        __asm__ volatile ("pause");
    }
}

static int append_component(char *out, size_t cap, const char *part,
                            size_t length)
{
    size_t used = str_len(out);
    size_t need = length + (used > 1 ? 1U : 0U);
    if (used + need + 1U > cap)
        return -1;
    if (used > 1)
        out[used++] = '/';
    for (size_t i = 0; i < length; ++i)
        out[used++] = part[i];
    out[used] = '\0';
    return 0;
}

/* Resolve absolute and current-directory-relative paths and collapse . / .. . */
static int resolve_path(const char *input, char *out, size_t cap)
{
    char joined[TERMINAL_PATH_MAX * 2U];
    size_t used = 0;
    if (!input || !out || cap < 2)
        return -1;

    if (input[0] == '/') {
        copy_string(joined, input, sizeof(joined));
    } else {
        size_t cwd_len = str_len(terminal_cwd);
        for (size_t i = 0; i < cwd_len && used + 1 < sizeof(joined); ++i)
            joined[used++] = terminal_cwd[i];
        if (used > 1 && used + 1 < sizeof(joined))
            joined[used++] = '/';
        for (size_t i = 0; input[i] && used + 1 < sizeof(joined); ++i)
            joined[used++] = input[i];
        joined[used] = '\0';
    }

    out[0] = '/';
    out[1] = '\0';
    size_t i = 0;
    while (joined[i]) {
        while (joined[i] == '/') ++i;
        if (!joined[i]) break;
        size_t start = i;
        while (joined[i] && joined[i] != '/') ++i;
        size_t length = i - start;

        if (length == 1 && joined[start] == '.')
            continue;
        if (length == 2 && joined[start] == '.' && joined[start + 1] == '.') {
            size_t out_len = str_len(out);
            if (out_len > 1) {
                while (out_len > 1 && out[out_len - 1] != '/')
                    --out_len;
                if (out_len > 1)
                    --out_len;
                out[out_len] = '\0';
            }
            continue;
        }
        if (append_component(out, cap, &joined[start], length) != 0)
            return -1;
    }
    return 0;
}

static const char *base_name(const char *path)
{
    const char *name = path;
    if (!path)
        return "";
    for (const char *p = path; *p; ++p)
        if (*p == '/') name = p + 1;
    return name;
}

static int listing_count;
static void list_entry(const char *path, int is_directory)
{
    const char *name = base_name(path);
    if (is_directory)
        term_write("[DIR]  ");
    else
        term_write("       ");
    term_write(name);
    if (!is_directory) {
        uint64_t size = 0;
        if (vfs_get_file_size(path, &size) == 0) {
            term_write("  ");
            term_write_u64(size);
            term_write(" B");
        }
    }
    term_write("\n");
    ++listing_count;
}

static void command_ls(const char *argument)
{
    char path[TERMINAL_PATH_MAX];
    const char *target = (argument && *argument) ? argument : terminal_cwd;
    if (resolve_path(target, path, sizeof(path)) != 0) {
        term_write("ls: path is too long\n");
        return;
    }
    if (!vfs_is_directory(path)) {
        term_write("ls: not a directory: ");
        term_write(path);
        term_write("\n");
        return;
    }
    listing_count = 0;
    if (vfs_list(path, list_entry) != 0) {
        term_write("ls: cannot read directory: ");
        term_write(path);
        term_write("\n");
        return;
    }
    if (!listing_count)
        term_write("(empty)\n");
}

static void command_run(const char *argument)
{
    char path[TERMINAL_PATH_MAX];
    if (!argument || !*argument) {
        term_write("usage: run <program-path>\n");
        term_write("example: run /mnt/usb/WIN32X64.EXE\n");
        return;
    }
    if (resolve_path(argument, path, sizeof(path)) != 0) {
        term_write("run: path is too long\n");
        return;
    }
    if (vfs_is_directory(path)) {
        term_write("run: this path is a directory\n");
        return;
    }

    term_write("Starting ");
    term_write(path);
    term_write(" ...\n");

    exec_set_output_window(terminal_window);
    int result = exec_launch(path, -1);
    exec_set_output_window(-1);

    if (result == 0)
        term_write("[program exited successfully]\n");
    else {
        term_write("[program could not run; status ");
        if (result < 0) {
            term_write("-");
            term_write_u64((uint64_t)(-(int64_t)result));
        } else {
            term_write_u64((uint64_t)result);
        }
        term_write("]\n");
    }
}

static void command_help(void)
{
    term_write("Commands:\n");
    term_write("  help             show this help\n");
    term_write("  ls [path]        list files and directories\n");
    term_write("  cd [path]        change current directory\n");
    term_write("  pwd              show current directory\n");
    term_write("  run <path>       launch an application\n");
    term_write("  apps             list built-in /bin programs\n");
    term_write("  clear            clear terminal output\n");
    term_write("  exit             end this shell session\n");
    term_write("\nrun supports LNX, static Linux x86-64 ELF, Windows PE32 x86,\n");
    term_write("and Windows PE32+ x86-64 files supported by this kernel.\n");
}

static void execute_command(char *line)
{
    char *command = line;
    while (*command == ' ' || *command == '\t') ++command;
    if (!*command)
        return;

    char *argument = command;
    while (*argument && *argument != ' ' && *argument != '\t') ++argument;
    if (*argument) {
        *argument++ = '\0';
        while (*argument == ' ' || *argument == '\t') ++argument;
    }

    if (ascii_equal_nocase(command, "help") || ascii_equal_nocase(command, "?")) {
        command_help();
    } else if (ascii_equal_nocase(command, "ls") || ascii_equal_nocase(command, "dir")) {
        command_ls(argument);
    } else if (ascii_equal_nocase(command, "pwd")) {
        term_write(terminal_cwd);
        term_write("\n");
    } else if (ascii_equal_nocase(command, "cd")) {
        char path[TERMINAL_PATH_MAX];
        const char *target = (argument && *argument) ? argument : "/";
        if (resolve_path(target, path, sizeof(path)) != 0) {
            term_write("cd: path is too long\n");
        } else if (!vfs_is_directory(path)) {
            term_write("cd: no such directory: ");
            term_write(path);
            term_write("\n");
        } else {
            copy_string(terminal_cwd, path, sizeof(terminal_cwd));
        }
    } else if (ascii_equal_nocase(command, "run") || ascii_equal_nocase(command, "exec")) {
        command_run(argument);
    } else if (ascii_equal_nocase(command, "apps")) {
        command_ls("/bin");
    } else if (ascii_equal_nocase(command, "clear") || ascii_equal_nocase(command, "cls")) {
        window_clear_text(terminal_window);
        desktop_draw();
    } else if (ascii_equal_nocase(command, "exit") || ascii_equal_nocase(command, "quit")) {
        /* End the command loop but keep the terminal window alive so the
         * user can read the final message and close it normally. */
        term_write("Shell session ended. Close this window when finished.\n");
        shell_running = 0;
    } else {
        term_write("command not found: ");
        term_write(command);
        term_write(" (type 'help')\n");
    }
}

void terminal_shell_run(int window_id, int *active)
{
    char line[TERMINAL_LINE_MAX];
    size_t length = 0;
    terminal_window = window_id;
    terminal_active = active;
    copy_string(terminal_cwd, "/", sizeof(terminal_cwd));
    line[0] = '\0';

    term_write("LukaUTE shell\n");
    term_write("Type 'help' for commands. USB files are under /mnt/usb.\n");
    term_write("$ ");

    shell_running = 1;
    while (terminal_active && *terminal_active && shell_running) {
        int ch = term_getchar();
        if (ch < 0)
            break;

        if (ch == '\r')
            ch = '\n';

        if (ch == '\n') {
            term_write("\n");
            line[length] = '\0';
            execute_command(line);
            length = 0;
            line[0] = '\0';
            if (terminal_active && *terminal_active && shell_running)
                term_write("$ ");
            continue;
        }

        if (ch == '\b' || ch == 127) {
            if (length) {
                --length;
                line[length] = '\0';
                term_write("\b");
            }
            continue;
        }

        if (ch >= 0x20 && ch <= 0x7E && length + 1U < sizeof(line)) {
            line[length++] = (char)ch;
            line[length] = '\0';
            char echo[2] = { (char)ch, '\0' };
            term_write(echo);
        }
    }

    terminal_window = -1;
    terminal_active = 0;
}
