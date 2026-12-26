#ifndef LUKAUTE_ARCH_H
#define LUKAUTE_ARCH_H

#include <stdint.h>

/* Install LukaUTE's long-mode GDT, TSS, IDT and SYSCALL MSRs. */
int arch_init(void);

/* Set the ring-0 stack used when a privilege transition enters the kernel. */
void arch_set_kernel_stack(uint64_t stack_top);
void arch_set_user_gs_base(uint64_t user_gs_base);
void arch_set_user_fs_base(uint64_t user_fs_base);
void arch_set_user_mode(uint16_t code_selector, uint16_t data_selector);
void arch_reset_user_gs(void);

/* Fatal exception callback receives the saved CPU frame and GPR image. */
void arch_exception_handler(uint64_t vector, uint64_t error,
                            const uint64_t *frame, const uint64_t *regs);

/* Enter a mapped ring-3 context. Returns only after Linux exit(). */
void arch_enter_user(uint64_t entry, uint64_t user_stack);
/* Enter an x86 32-bit compatibility-mode task from the 64-bit kernel. */
void arch_enter_user32(uint32_t entry, uint32_t user_stack);

#endif
