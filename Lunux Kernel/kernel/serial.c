#include <stdint.h>
#include "serial.h"
#include "framebuffer.h"

#define COM1 0x3F8

static inline void outb(uint16_t port, uint8_t value)
{
    __asm__ volatile ("outb %0, %1" : : "a"(value), "Nd"(port));
}

static inline uint8_t inb(uint16_t port)
{
    uint8_t value;
    __asm__ volatile ("inb %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

void serial_init(void)
{
    outb(COM1 + 1, 0x00);
    outb(COM1 + 3, 0x80);
    outb(COM1 + 0, 0x03);
    outb(COM1 + 1, 0x00);
    outb(COM1 + 3, 0x03);
    outb(COM1 + 2, 0xC7);
    outb(COM1 + 4, 0x0B);
}

void serial_print(const char *str)
{
    if (str == 0)
        return;

    /* Keep COM1 output non-blocking on laptops without a UART. */
    const char *p = str;
    while (*p) {
        if (inb(COM1 + 5) & 0x20)
            outb(COM1, (uint8_t)*p);
        p++;
    }

    /* Mirror the exact same log stream to the Limine framebuffer. */
    framebuffer_console_write(str);
}
