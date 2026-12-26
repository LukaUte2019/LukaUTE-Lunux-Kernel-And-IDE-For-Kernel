#include <stdint.h>
#include <stddef.h>

#include "arch.h"
#include "serial.h"
#include "memory.h"

#define KERNEL_CS 0x08
#define KERNEL_DS 0x10
#define USER_DS   0x1B
#define TSS_SEL   0x30

#define IA32_EFER             0xC0000080U
#define IA32_STAR             0xC0000081U
#define IA32_LSTAR            0xC0000082U
#define IA32_FMASK            0xC0000084U
#define IA32_FS_BASE          0xC0000100U
#define IA32_GS_BASE          0xC0000101U
#define IA32_KERNEL_GS_BASE   0xC0000102U
#define EFER_SCE              (1ULL << 0)
#define EFER_NXE              (1ULL << 11)

#define IDT_ENTRIES 256
#define KERNEL_STACK_BYTES (64U * 1024U)

struct __attribute__((packed)) descriptor_ptr {
    uint16_t limit;
    uint64_t base;
};

typedef struct __attribute__((packed)) {
    uint16_t offset_low;
    uint16_t selector;
    uint8_t ist;
    uint8_t attributes;
    uint16_t offset_middle;
    uint32_t offset_high;
    uint32_t reserved;
} idt_gate_t;

typedef struct __attribute__((packed)) {
    uint32_t reserved0;
    uint64_t rsp0;
    uint64_t rsp1;
    uint64_t rsp2;
    uint64_t reserved1;
    uint64_t ist1;
    uint64_t ist2;
    uint64_t ist3;
    uint64_t ist4;
    uint64_t ist5;
    uint64_t ist6;
    uint64_t ist7;
    uint64_t reserved2;
    uint16_t reserved3;
    uint16_t iomap_base;
} tss_t;

typedef struct {
    uint64_t user_rsp;
    uint64_t kernel_rsp;
} arch_cpu_local_t;

/* Referenced by entry.S after SWAPGS. */
__attribute__((aligned(16)))
arch_cpu_local_t arch_cpu_local;

/* Referenced by syscall_entry when a user process exits. */
uint64_t arch_user_return_rsp;

/* Used by the SYSCALL return path to IRET to either long or compatibility mode. */
uint64_t arch_user_cs = 0x23;
uint64_t arch_user_ss = 0x1B;
uint64_t arch_user_fs_base = 0;

static uint64_t gdt[8] __attribute__((aligned(16)));
static idt_gate_t idt[IDT_ENTRIES] __attribute__((aligned(16)));
static tss_t tss __attribute__((aligned(16)));
static uint8_t kernel_stack[KERNEL_STACK_BYTES] __attribute__((aligned(16)));

extern void arch_load_gdt(const struct descriptor_ptr *ptr);
extern void arch_load_idt(const struct descriptor_ptr *ptr);
extern void arch_load_tss(void);
extern void syscall_entry(void);
extern void isr128(void);
extern void isr_default(void);
#define DECL_ISR(n) extern void isr##n(void)
DECL_ISR(0);  DECL_ISR(1);  DECL_ISR(2);  DECL_ISR(3);
DECL_ISR(4);  DECL_ISR(5);  DECL_ISR(6);  DECL_ISR(7);
DECL_ISR(8);  DECL_ISR(9);  DECL_ISR(10); DECL_ISR(11);
DECL_ISR(12); DECL_ISR(13); DECL_ISR(14); DECL_ISR(15);
DECL_ISR(16); DECL_ISR(17); DECL_ISR(18); DECL_ISR(19);
DECL_ISR(20); DECL_ISR(21); DECL_ISR(22); DECL_ISR(23);
DECL_ISR(24); DECL_ISR(25); DECL_ISR(26); DECL_ISR(27);
DECL_ISR(28); DECL_ISR(29); DECL_ISR(30); DECL_ISR(31);
#undef DECL_ISR

static void write_msr(uint32_t msr, uint64_t value)
{
    uint32_t low = (uint32_t)value;
    uint32_t high = (uint32_t)(value >> 32);
    __asm__ volatile("wrmsr" :: "c"(msr), "a"(low), "d"(high));
}

static uint64_t read_msr(uint32_t msr)
{
    uint32_t low, high;
    __asm__ volatile("rdmsr" : "=a"(low), "=d"(high) : "c"(msr));
    return ((uint64_t)high << 32) | low;
}

static void set_gdt_entry(unsigned index, uint64_t value)
{
    gdt[index] = value;
}

static void set_tss_descriptor(void)
{
    uint64_t base = (uint64_t)(uintptr_t)&tss;
    uint64_t limit = sizeof(tss) - 1;

    /* 64-bit available TSS descriptor, occupying GDT entries 6 and 7. */
    gdt[6] = (limit & 0xFFFFULL) |
             ((base & 0xFFFFFFULL) << 16) |
             (0x89ULL << 40) |
             ((limit & 0xF0000ULL) << 32) |
             ((base & 0xFF000000ULL) << 32);
    gdt[7] = base >> 32;
}

static void set_idt_gate(unsigned vector, void (*handler)(void), uint8_t dpl)
{
    uint64_t address = (uint64_t)(uintptr_t)handler;
    idt_gate_t *gate = &idt[vector];

    gate->offset_low = (uint16_t)address;
    gate->selector = KERNEL_CS;
    gate->ist = 0;
    gate->attributes = (uint8_t)(0x8E | ((dpl & 3U) << 5));
    gate->offset_middle = (uint16_t)(address >> 16);
    gate->offset_high = (uint32_t)(address >> 32);
    gate->reserved = 0;
}

void arch_set_user_gs_base(uint64_t user_gs_base)
{
    write_msr(IA32_FS_BASE, 0);
    write_msr(IA32_GS_BASE, user_gs_base);
    write_msr(IA32_KERNEL_GS_BASE, (uint64_t)(uintptr_t)&arch_cpu_local);
}

/* Win32 x86 uses FS:[0x18] for its TEB; x64 Windows uses GS. */
void arch_set_user_fs_base(uint64_t user_fs_base)
{
    arch_user_fs_base = user_fs_base;
    write_msr(IA32_GS_BASE, 0);
    write_msr(IA32_KERNEL_GS_BASE, (uint64_t)(uintptr_t)&arch_cpu_local);
    write_msr(IA32_FS_BASE, user_fs_base);
}

void arch_set_user_mode(uint16_t code_selector, uint16_t data_selector)
{
    arch_user_cs = code_selector;
    arch_user_ss = data_selector;
}

void arch_reset_user_gs(void)
{
    arch_user_fs_base = 0;
    write_msr(IA32_FS_BASE, 0);
    write_msr(IA32_GS_BASE, 0);
    write_msr(IA32_KERNEL_GS_BASE, (uint64_t)(uintptr_t)&arch_cpu_local);
}

void arch_set_kernel_stack(uint64_t stack_top)
{
    tss.rsp0 = stack_top;
    arch_cpu_local.kernel_rsp = stack_top;
}

int arch_init(void)
{
    __asm__ volatile("cli");

    /* Flat 64-bit kernel/user code and data segments. */
    set_gdt_entry(0, 0);
    set_gdt_entry(1, 0x00AF9A000000FFFFULL); /* kernel code */
    set_gdt_entry(2, 0x00CF92000000FFFFULL); /* kernel data */
    set_gdt_entry(3, 0x00CFF2000000FFFFULL); /* user data */
    set_gdt_entry(4, 0x00AFFA000000FFFFULL); /* user 64-bit code */
    set_gdt_entry(5, 0x00CFFA000000FFFFULL); /* user 32-bit compatibility code */
    set_gdt_entry(6, 0);
    set_gdt_entry(7, 0);

    for (size_t i = 0; i < sizeof(tss); i++)
        ((uint8_t *)&tss)[i] = 0;
    tss.iomap_base = sizeof(tss);
    arch_set_kernel_stack((uint64_t)(uintptr_t)(kernel_stack + sizeof(kernel_stack)));
    set_tss_descriptor();

    struct descriptor_ptr gdtr = {
        .limit = (uint16_t)(sizeof(gdt) - 1),
        .base = (uint64_t)(uintptr_t)gdt
    };
    arch_load_gdt(&gdtr);
    arch_load_tss();

    for (unsigned i = 0; i < IDT_ENTRIES; i++)
        set_idt_gate(i, isr_default, 0);

    /* PE32 compatibility-mode API thunks use a DPL3 software interrupt. */
    set_idt_gate(0x80, isr128, 3);

    void (*const exceptions[32])(void) = {
        isr0, isr1, isr2, isr3, isr4, isr5, isr6, isr7,
        isr8, isr9, isr10, isr11, isr12, isr13, isr14, isr15,
        isr16, isr17, isr18, isr19, isr20, isr21, isr22, isr23,
        isr24, isr25, isr26, isr27, isr28, isr29, isr30, isr31
    };
    for (unsigned i = 0; i < 32; i++)
        set_idt_gate(i, exceptions[i], 0);

    struct descriptor_ptr idtr = {
        .limit = (uint16_t)(sizeof(idt) - 1),
        .base = (uint64_t)(uintptr_t)idt
    };
    arch_load_idt(&idtr);

    /* Configure SYSCALL/SYSRET selectors and entry point. */
    uint64_t efer = read_msr(IA32_EFER);
    write_msr(IA32_EFER, efer | EFER_SCE | EFER_NXE);
    write_msr(IA32_STAR, ((uint64_t)0x10 << 48) | ((uint64_t)KERNEL_CS << 32));
    write_msr(IA32_LSTAR, (uint64_t)(uintptr_t)syscall_entry);
    write_msr(IA32_FMASK, (1ULL << 9) | (1ULL << 10) | (1ULL << 8));

    /* Kernel GS is zero outside SYSCALL; SWAPGS selects this CPU-local block. */
    write_msr(IA32_FS_BASE, 0);
    write_msr(IA32_GS_BASE, 0);
    write_msr(IA32_KERNEL_GS_BASE, (uint64_t)(uintptr_t)&arch_cpu_local);

    serial_print("ARCH: GDT, TSS, IDT, SYSCALL and INT 0x80 initialized.\r\n");
    return 0;
}

static void arch_serial_text(const char *text)
{
    size_t length = 0;
    while (text && text[length])
        length++;
    if (length)
        serial_write(text, length);
}

static void print_hex64(uint64_t value)
{
    static const char digits[] = "0123456789ABCDEF";
    char text[19];
    text[0] = '0';
    text[1] = 'x';
    for (unsigned i = 0; i < 16; i++)
        text[2 + i] = digits[(value >> ((15U - i) * 4U)) & 0xFU];
    text[18] = '\0';
    serial_write(text, sizeof(text) - 1);
}

/*
 * The assembly stub passes both the hardware exception frame and a saved
 * general-register image.  The latter is particularly useful for PE32 faults:
 * a null indirect call leaves the caller's return address and arguments at
 * the user ESP, while the faulting EIP/CR2 are both zero.
 */
static void print_reg(const char *name, uint64_t value)
{
    arch_serial_text("  ");
    arch_serial_text(name);
    arch_serial_text("=");
    print_hex64(value);
    arch_serial_text("\r\n");
}

void arch_exception_handler(uint64_t vector, uint64_t error,
                            const uint64_t *frame, const uint64_t *regs)
{
    uint64_t cr2 = 0;
    uint64_t cr3 = 0;
    __asm__ volatile("mov %%cr3, %0" : "=r"(cr3));
    if (vector == 14)
        __asm__ volatile("mov %%cr2, %0" : "=r"(cr2));

    arch_serial_text("\r\nARCH FATAL: CPU exception vector=");
    print_hex64(vector);
    arch_serial_text(" error=");
    print_hex64(error);

    if (frame) {
        arch_serial_text("\r\n  RIP=");
        print_hex64(frame[2]);
        arch_serial_text(" CS=");
        print_hex64(frame[3]);
        arch_serial_text(" RFLAGS=");
        print_hex64(frame[4]);
        if ((frame[3] & 3U) == 3U) {
            arch_serial_text("\r\n  user RSP=");
            print_hex64(frame[5]);
            arch_serial_text(" SS=");
            print_hex64(frame[6]);
        }
    }

    if (regs && frame && (frame[3] & 3U) == 3U) {
        arch_serial_text("\r\n  Saved user registers (R15..RAX):\r\n");
        print_reg("RAX", regs[14]);
        print_reg("RBX", regs[13]);
        print_reg("RCX", regs[12]);
        print_reg("RDX", regs[11]);
        print_reg("RSI", regs[10]);
        print_reg("RDI", regs[9]);
        print_reg("RBP", regs[8]);
        print_reg("R8", regs[7]);
        print_reg("R9", regs[6]);
        print_reg("R10", regs[5]);
        print_reg("R11", regs[4]);
        print_reg("R12", regs[3]);
        print_reg("R13", regs[2]);
        print_reg("R14", regs[1]);
        print_reg("R15", regs[0]);
    }

    if (vector == 14) {
        arch_serial_text("  CR2=");
        print_hex64(cr2);
        arch_serial_text(" CR3=");
        print_hex64(cr3);
        arch_serial_text("\r\n  PF bits: ");
        arch_serial_text((error & 1U) ? "present/protection " : "not-present ");
        arch_serial_text((error & 2U) ? "write " : "read ");
        arch_serial_text((error & 4U) ? "user " : "supervisor ");
        if (error & 8U) arch_serial_text("reserved-bit ");
        if (error & 16U) arch_serial_text("instruction-fetch ");
        if (error & 32U) arch_serial_text("protection-key ");
        if (error & 64U) arch_serial_text("shadow-stack ");
        arch_serial_text("\r\n");

        if (frame && (frame[3] & 3U) == 3U) {
            if (frame[3] == 0x2BU) {
                uint32_t stack_words[8] = {0};
                arch_serial_text("  PE32 user stack dwords at ESP:\r\n");
                if (memory_read_address_space(cr3, (uint32_t)frame[5],
                                              stack_words, sizeof(stack_words))) {
                    for (unsigned i = 0; i < 8; ++i) {
                        arch_serial_text("    [ESP+");
                        serial_print_hex(i * 4U);
                        arch_serial_text("]=");
                        serial_print_hex(stack_words[i]);
                        arch_serial_text("\r\n");
                    }
                } else {
                    arch_serial_text("    <stack not readable in current address space>\r\n");
                }
            }
            if (cr2 == 0 && frame[2] == 0) {
                arch_serial_text("  DIAGNOSIS: user code attempted to execute address 0. "
                                 "Check the return address or indirect-call/IAT target above.\r\n");
            }
        }
    }

    arch_serial_text("\r\nSystem halted.\r\n");
    for (;;) {
        __asm__ volatile("cli; hlt");
    }
}
