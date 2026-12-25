#ifndef LUKAUTE_LINUX_ABI_H
#define LUKAUTE_LINUX_ABI_H

#include <stdint.h>

/* Register image saved by the SYSCALL and INT 0x80 entry paths. */
typedef struct {
    uint64_t rax;
    uint64_t rbx;
    uint64_t rcx;
    uint64_t rdx;
    uint64_t rsi;
    uint64_t rdi;
    uint64_t rbp;
    uint64_t r8;
    uint64_t r9;
    uint64_t r10;
    uint64_t r11;
    uint64_t r12;
    uint64_t r13;
    uint64_t r14;
    uint64_t r15;
} linux_syscall_frame_t;

/* Return 1 only when the current user process has exited. */
int64_t linux_syscall_dispatch(linux_syscall_frame_t *frame,
                               uint64_t user_stack_pointer);

#endif
