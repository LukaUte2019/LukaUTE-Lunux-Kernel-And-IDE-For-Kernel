#include <stdint.h>

#include "serial.h"
#include "framebuffer.h"

#define COM1 0x3F8

static inline void outb(uint16_t port, uint8_t value)
{
    __asm__ volatile ("outb %0, %1" :: "a"(value), "Nd"(port));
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

void serial_write(const char *data, size_t length)
{
    if (!data)
        return;

    for (size_t i = 0; i < length; i++) {
        while (!(inb(COM1 + 5) & 0x20))
            __asm__ volatile ("pause");
        outb(COM1, (uint8_t)data[i]);
    }
}

void serial_print(const char *str)
{
    if (!str)
        return;

    const char *original = str;

    while (*str) {
        /* Wait until UART transmitter is ready. */
        while (!(inb(COM1 + 5) & 0x20)) {
            __asm__ volatile ("pause");
        }

        outb(COM1, (uint8_t)*str);
        str++;
    }

    /* Mirror the original string to framebuffer. */
    framebuffer_console_write(original);
}

void serial_print_hex(uint32_t value)
{
    static const char digits[] = "0123456789ABCDEF";
    char buffer[11];

    buffer[0] = '0';
    buffer[1] = 'x';

    for (int i = 0; i < 8; i++) {
        unsigned shift = (unsigned)(7 - i) * 4;
        buffer[2 + i] = digits[(value >> shift) & 0xF];
    }

    buffer[10] = '\0';

    serial_print(buffer);
}
