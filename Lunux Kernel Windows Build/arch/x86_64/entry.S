.section .text
.code64

.extern arch_user_return_rsp
.extern arch_reset_user_gs
.extern arch_user_cs
.extern arch_user_ss
.extern linux_syscall_dispatch
.extern arch_exception_handler

/* GDT reload helper. */
.global arch_load_gdt
.type arch_load_gdt,@function
arch_load_gdt:
    lgdt (%rdi)
    mov $0x10, %ax
    mov %ax, %ds
    mov %ax, %es
    mov %ax, %ss
    pushq $0x08
    lea 1f(%rip), %rax
    pushq %rax
    lretq
1:
    ret
.size arch_load_gdt,.-arch_load_gdt

/* Load the IDT. */
.global arch_load_idt
.type arch_load_idt,@function
arch_load_idt:
    lidt (%rdi)
    ret
.size arch_load_idt,.-arch_load_idt

/* Load task register with the TSS selector. */
.global arch_load_tss
.type arch_load_tss,@function
arch_load_tss:
    mov $0x30, %ax
    ltr %ax
    ret
.size arch_load_tss,.-arch_load_tss

/*
 * SYSCALL entry. STAR/LSTAR/FMASK are configured by arch_init().
 * SYSCALL has already saved user RIP in RCX and RFLAGS in R11.
 * GS is swapped so GS:0/GS:8 refer to arch_cpu_local.
 */
.global syscall_entry
.type syscall_entry,@function
syscall_entry:
    swapgs
    mov %rsp, %gs:0
    mov %gs:8, %rsp
    sub $40, %rsp                  /* reserve the five-qword IRETQ frame */

    /* Save every user register before using AX to reload kernel segments. */
    /* Layout must match linux_syscall_frame_t. */
    push %r15
    push %r14
    push %r13
    push %r12
    push %r11
    push %r10
    push %r9
    push %r8
    push %rbp
    push %rdi
    push %rsi
    push %rdx
    push %rcx
    push %rbx
    push %rax

    mov $0x10, %ax
    mov %ax, %ds
    mov %ax, %es

    mov %rsp, %rbx
    mov %rsp, %rdi
    mov %gs:0, %rsi                /* saved user RSP for Win64 stack arguments */
    and $-16, %rsp
    call linux_syscall_dispatch
    mov %rbx, %rsp

    /* A return value of 1 means exit/exit_group. */
    cmp $1, %rax
    je .Luser_exit

    /* Build an IRETQ frame after the saved register image. Unlike SYSRETQ,
       IRETQ can return to either 64-bit user code or 32-bit compatibility
       code, using the selector chosen for the current process. */
    mov 16(%rbx), %rax              /* saved user RCX = SYSCALL return RIP */
    mov %rax, 120(%rbx)             /* user RIP/EIP */
    mov arch_user_cs(%rip), %rax
    mov %rax, 128(%rbx)             /* user CS */
    mov 80(%rbx), %rax              /* saved user R11 = SYSCALL return flags */
    mov %rax, 136(%rbx)             /* user RFLAGS */
    mov %gs:0, %rax
    mov %rax, 144(%rbx)             /* user RSP/ESP */
    mov arch_user_ss(%rip), %rax
    mov %rax, 152(%rbx)             /* user SS */

    /* Pop the original user register image. RSP now points at the IRETQ
       frame we just constructed. */
    mov %rbx, %rsp
    pop %rax
    pop %rbx
    pop %rcx
    pop %rdx
    pop %rsi
    pop %rdi
    pop %rbp
    pop %r8
    pop %r9
    pop %r10
    pop %r11
    pop %r12
    pop %r13
    pop %r14
    pop %r15

    swapgs
    iretq

.Luser_exit:
    /* The dispatcher already restored the kernel CR3. Return from
       arch_enter_user() using the kernel stack saved before IRETQ. */
    /* Reset GS_BASE from the process TEB (or Linux's zero base). */
    mov %rbx, %rsp
    and $-16, %rsp
    call arch_reset_user_gs
    mov %rbx, %rsp

    mov arch_user_return_rsp(%rip), %rsp
    mov $0x10, %ax
    mov %ax, %ds
    mov %ax, %es
    pop %r15
    pop %r14
    pop %r13
    pop %r12
    pop %rbx
    pop %rbp
    xor %eax, %eax
    ret
.size syscall_entry,.-syscall_entry

/* Enter ring 3 with an iretq frame: SS, RSP, RFLAGS, CS, RIP. */
.global arch_enter_user
.type arch_enter_user,@function
arch_enter_user:
    /* Preserve the kernel caller's callee-saved registers. */
    push %rbp
    push %rbx
    push %r12
    push %r13
    push %r14
    push %r15
    mov %rsp, arch_user_return_rsp(%rip)

    mov %rdi, %r12                 /* entry point */
    mov %rsi, %r13                 /* user stack */

    mov $0x1b, %ax
    mov %ax, %ds
    mov %ax, %es

    pushq $0x1b                    /* user SS */
    pushq %r13                     /* user RSP */
    pushq $0x002                   /* keep IF=0 until an IRQ controller exists */
    pushq $0x23                    /* user CS */
    pushq %r12                     /* user RIP */

    /* Do not leak kernel register contents into the new user process. */
    xor %eax, %eax
    xor %ebx, %ebx
    xor %ecx, %ecx
    xor %edx, %edx
    xor %esi, %esi
    xor %edi, %edi
    xor %ebp, %ebp
    xor %r8d, %r8d
    xor %r9d, %r9d
    xor %r10d, %r10d
    xor %r11d, %r11d
    xor %r12d, %r12d
    xor %r13d, %r13d
    xor %r14d, %r14d
    xor %r15d, %r15d
    iretq
.size arch_enter_user,.-arch_enter_user

/* Enter a PE32 image in IA-32e compatibility mode (32-bit EIP/ESP). */
.global arch_enter_user32
.type arch_enter_user32,@function
arch_enter_user32:
    push %rbp
    push %rbx
    push %r12
    push %r13
    push %r14
    push %r15
    mov %rsp, arch_user_return_rsp(%rip)

    mov %rdi, %r12                 /* zero-extended entry point */
    mov %rsi, %r13                 /* zero-extended user ESP */

    mov $0x1b, %ax
    mov %ax, %ds
    mov %ax, %es

    pushq $0x1b                    /* user data SS */
    pushq %r13                     /* 32-bit stack address */
    pushq $0x002                   /* keep IF disabled */
    pushq $0x2b                    /* 32-bit compatibility code */
    pushq %r12                     /* 32-bit EIP */

    xor %eax, %eax
    xor %ebx, %ebx
    xor %ecx, %ecx
    xor %edx, %edx
    xor %esi, %esi
    xor %edi, %edi
    xor %ebp, %ebp
    xor %r8d, %r8d
    xor %r9d, %r9d
    xor %r10d, %r10d
    xor %r11d, %r11d
    xor %r12d, %r12d
    xor %r13d, %r13d
    xor %r14d, %r14d
    xor %r15d, %r15d
    iretq
.size arch_enter_user32,.-arch_enter_user32

/*
 * DPL3 INT 0x80 entry for PE32 processes in compatibility mode. The CPU
 * switches to TSS.RSP0 and pushes a full 64-bit IRET frame when entering
 * the 64-bit kernel interrupt gate. The saved register order matches
 * linux_syscall_frame_t so the same Win32 API dispatcher can be reused.
 */
.global isr128
.type isr128,@function
isr128:
    cld
    push %r15
    push %r14
    push %r13
    push %r12
    push %r11
    push %r10
    push %r9
    push %r8
    push %rbp
    push %rdi
    push %rsi
    push %rdx
    push %rcx
    push %rbx
    push %rax

    mov $0x10, %ax
    mov %ax, %ds
    mov %ax, %es

    mov %rsp, %rbx
    mov %rsp, %rdi
    mov 144(%rbx), %rsi            /* original 32-bit user ESP, zero-extended */
    and $-16, %rsp
    call linux_syscall_dispatch
    mov %rbx, %rsp

    cmp $1, %rax
    je .Lint80_user_exit

    /* Restore user data selectors, then the saved registers and IRET frame. */
    mov $0x1b, %ax
    mov %ax, %ds
    mov %ax, %es
    pop %rax
    pop %rbx
    pop %rcx
    pop %rdx
    pop %rsi
    pop %rdi
    pop %rbp
    pop %r8
    pop %r9
    pop %r10
    pop %r11
    pop %r12
    pop %r13
    pop %r14
    pop %r15
    iretq

.Lint80_user_exit:
    /* The dispatcher switched back to the kernel page table. Return to the
       kernel caller that invoked arch_enter_user32(), not to the user frame. */
    mov %rbx, %rsp
    and $-16, %rsp
    call arch_reset_user_gs
    mov arch_user_return_rsp(%rip), %rsp
    mov $0x10, %ax
    mov %ax, %ds
    mov %ax, %es
    pop %r15
    pop %r14
    pop %r13
    pop %r12
    pop %rbx
    pop %rbp
    xor %eax, %eax
    ret
.size isr128,.-isr128

/*
 * Exception stubs. Vectors with CPU-pushed error codes do not push a
 * synthetic zero; all other vectors do, so the common handler sees
 * [vector, error, RIP, CS, RFLAGS, ...].
 */
.macro ISR_NOERR n
.global isr\n
isr\n:
    pushq $0
    pushq $\n
    jmp isr_common
.endm

.macro ISR_ERR n
.global isr\n
isr\n:
    pushq $\n
    jmp isr_common
.endm

ISR_NOERR 0
ISR_NOERR 1
ISR_NOERR 2
ISR_NOERR 3
ISR_NOERR 4
ISR_NOERR 5
ISR_NOERR 6
ISR_NOERR 7
ISR_ERR   8
ISR_NOERR 9
ISR_ERR   10
ISR_ERR   11
ISR_ERR   12
ISR_ERR   13
ISR_ERR   14
ISR_NOERR 15
ISR_NOERR 16
ISR_ERR   17
ISR_NOERR 18
ISR_NOERR 19
ISR_NOERR 20
ISR_ERR   21
ISR_NOERR 22
ISR_NOERR 23
ISR_NOERR 24
ISR_NOERR 25
ISR_NOERR 26
ISR_NOERR 27
ISR_NOERR 28
ISR_ERR   29
ISR_ERR   30
ISR_NOERR 31

.global isr_default
isr_default:
    pushq $0
    pushq $255
    jmp isr_common

isr_common:
    cld
    /* Save the interrupted register state before using any GPR for C args.
       At the final RSP the order is R15..RAX, followed by the CPU frame. */
    push %rax
    push %rbx
    push %rcx
    push %rdx
    push %rsi
    push %rdi
    push %rbp
    push %r8
    push %r9
    push %r10
    push %r11
    push %r12
    push %r13
    push %r14
    push %r15

    /* 15 saved qwords (120 bytes) precede [vector,error,RIP,...]. */
    mov 120(%rsp), %rdi            /* vector */
    mov 128(%rsp), %rsi            /* error code */
    lea 120(%rsp), %rdx            /* pointer to CPU frame */
    mov %rsp, %rcx                 /* pointer to saved GPRs */
    and $-16, %rsp
    call arch_exception_handler
.Lexception_halt:
    cli
    hlt
    jmp .Lexception_halt

.section .note.GNU-stack,"",@progbits
