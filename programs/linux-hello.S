/* Minimal Linux x86-64 test program: write(1, ...) then exit(0). */
.global _start
.section .text
.type _start,@function
_start:
    mov $1, %rax
    mov $1, %rdi
    lea message(%rip), %rsi
    mov $(message_end-message), %rdx
    syscall

    mov $60, %rax
    xor %rdi, %rdi
    syscall

1:
    jmp 1b

.section .rodata
message:
    .ascii "Hello from a Linux ELF running on LukaUTE!\r\n"
message_end:
