#ifndef LUKAUTE_EXEC_H
#define LUKAUTE_EXEC_H

#define EXEC_NOT_EXECUTABLE (-3)

int exec_launch(const char *path, int status_window);
int exec_elf64_launch(const char *path);
int exec_pe32_launch(const char *path);
int exec_pe64_launch(const char *path);

#endif
