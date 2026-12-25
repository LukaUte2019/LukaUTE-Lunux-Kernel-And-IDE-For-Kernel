#ifndef LUKAUTE_WIN32_H
#define LUKAUTE_WIN32_H

#include <stdint.h>
#include "linux_abi.h"

int exec_pe32_launch(const char *path);
int exec_pe64_launch(const char *path);
int64_t win32_syscall_dispatch(linux_syscall_frame_t *frame);
int64_t win32_syscall_dispatch_user(linux_syscall_frame_t *frame,
                                    uint64_t user_stack_pointer);

#endif
