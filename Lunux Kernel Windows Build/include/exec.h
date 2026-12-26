#ifndef LUKAUTE_EXEC_H
#define LUKAUTE_EXEC_H

#define EXEC_NOT_EXECUTABLE (-3)

int exec_launch(const char *path, int status_window);

/* Route console output from a synchronously launched guest to a window. */
void exec_set_output_window(int window_id);
void exec_output_write(const char *text);
int exec_elf64_launch(const char *path);
int exec_pe32_launch(const char *path);
int exec_pe64_launch(const char *path);

#endif
