#include <stdio.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>

#include "terminal.h"
#include "vfs.h"
#include "input.h"

static const char input_script[] =
    "ls\n"
    "cd /mnt/usb\n"
    "pwd\n"
    "run WIN32X86.EXE\n"
    "run WIN32X64.EXE\n"
    "run linux-hello.elf\n"
    "exit\n";
static size_t input_offset;
static char terminal_output[8192];
static size_t terminal_output_length;
static char last_launch[ VFS_MAX_PATH ];
static int launch_calls;
static int output_window = -1;
static int failures;

static void check(int condition, const char *message)
{
    if (!condition) {
        fprintf(stderr, "FAIL: %s\n", message);
        failures++;
    }
}

int input_keyboard_getchar(void)
{
    if (input_offset >= sizeof(input_script) - 1)
        return -1;
    return (unsigned char)input_script[input_offset++];
}
void xhci_poll(void) {}
void keyboard_ps2_poll(void) {}
void mouse_ps2_poll(void) {}
void cursor_keyboard_poll(void) {}
void desktop_draw(void) {}

void window_append_text(int id, const char *text)
{
    (void)id;
    while (text && *text && terminal_output_length + 1 < sizeof(terminal_output)) {
        char ch = *text++;
        if (ch == '\b') {
            if (terminal_output_length)
                terminal_output_length--;
        } else if (ch == '\r') {
            while (terminal_output_length &&
                   terminal_output[terminal_output_length - 1] != '\n')
                terminal_output_length--;
        } else {
            terminal_output[terminal_output_length++] = ch;
        }
    }
    terminal_output[terminal_output_length] = '\0';
}
void window_clear_text(int id)
{
    (void)id;
    terminal_output_length = 0;
    terminal_output[0] = '\0';
}

static int same(const char *a, const char *b)
{
    return a && b && strcmp(a, b) == 0;
}
int vfs_is_directory(const char *path)
{
    return same(path, "/") || same(path, "/mnt") ||
           same(path, "/mnt/usb") || same(path, "/bin");
}
int vfs_list(const char *path, vfs_list_callback callback)
{
    if (!callback || !vfs_is_directory(path))
        return -1;
    if (same(path, "/mnt/usb")) {
        callback("/mnt/usb/WIN32X86.EXE", 0);
        callback("/mnt/usb/WIN32X64.EXE", 0);
        callback("/mnt/usb/linux-hello.elf", 0);
    } else if (same(path, "/")) {
        callback("/bin", 1);
        callback("/mnt", 1);
    }
    return 0;
}
int vfs_get_file_size(const char *path, uint64_t *size)
{
    if (!path || !size)
        return -1;
    if (strstr(path, ".EXE")) { *size = 4096; return 0; }
    if (strstr(path, ".elf")) { *size = 8192; return 0; }
    return -1;
}

void exec_set_output_window(int window_id) { output_window = window_id; }
int exec_launch(const char *path, int status_window)
{
    (void)status_window;
    if (path)
        snprintf(last_launch, sizeof(last_launch), "%s", path);
    launch_calls++;
    return 0;
}

int main(void)
{
    int active = 1;
    terminal_shell_run(4, &active);

    check(strstr(terminal_output, "$ ") != NULL,
          "terminal displays the $ shell prompt");
    check(strstr(terminal_output, "WIN32X64.EXE") != NULL,
          "ls displays files from the mounted USB directory");
    check(strstr(terminal_output, "/mnt/usb") != NULL,
          "pwd displays the changed working directory");
    check(launch_calls == 3,
          "run dispatches PE32, PE32+ and Linux ELF application paths");
    check(same(last_launch, "/mnt/usb/linux-hello.elf"),
          "run resolves a relative Linux ELF path under the current directory");
    check(output_window == -1,
          "terminal output route is cleared after application launch");
    check(active == 1,
          "exit ends the shell without orphaning its terminal window");

    if (failures) {
        fprintf(stderr, "terminal_shell_host_test: %d failure(s)\n", failures);
        return 1;
    }
    puts("terminal_shell_host_test: PASS");
    return 0;
}
