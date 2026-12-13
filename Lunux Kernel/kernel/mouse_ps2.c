#include <stdint.h>
#include "mouse.h"

static MouseState mouse;

#define PS2_STATUS 0x64
#define PS2_COMMAND 0x64
#define PS2_DATA    0x60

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

static int wait_input(void)
{
    for (int i = 0; i < 100000; i++) {
        if (!(inb(PS2_STATUS) & 2))
            return 1;
    }
    return 0;
}

static int wait_output(void)
{
    for (int i = 0; i < 100000; i++) {
        if (inb(PS2_STATUS) & 1)
            return 1;
    }
    return 0;
}

static void ps2_command(uint8_t command)
{
    if (wait_input())
        outb(PS2_COMMAND, command);
}

static void mouse_write(uint8_t value)
{
    ps2_command(0xD4);

    if (wait_input())
        outb(PS2_DATA, value);
}

static int mouse_read(void)
{
    if (!wait_output())
        return -1;

    return inb(PS2_DATA);
}

static int mouse_command(uint8_t command)
{
    for (int retry = 0; retry < 3; retry++) {
        mouse_write(command);

        int response = mouse_read();

        if (response == 0xFA)
            return 1;

        if (response != 0xFE)
            return 0;
    }

    return 0;
}

void mouse_ps2_init(void)
{
    mouse.x = 400;
    mouse.y = 300;
    mouse.dx = 0;
    mouse.dy = 0;
    mouse.buttons = 0;

    /* Enable the auxiliary PS/2 port. */
    ps2_command(0xA8);

    /* Read controller configuration. */
    ps2_command(0x20);

    int config = mouse_read();

    if (config < 0)
        return;

    /* Enable mouse clock, disable mouse interrupts for polling. */
    config &= ~0x20;
    config &= ~0x02;

    ps2_command(0x60);

    if (wait_input())
        outb(PS2_DATA, (uint8_t)config);

    /* Reset mouse to default settings. */
    if (!mouse_command(0xF6))
        return;

    /* Enable mouse data reporting. */
    mouse_command(0xF4);
}

void mouse_ps2_poll(void)
{
    static uint8_t packet[3];
    static unsigned int packet_index = 0;

    uint8_t status = inb(PS2_STATUS);

    /* Only consume bytes originating from the mouse. */
    if ((status & 0x21) != 0x21)
        return;

    uint8_t data = inb(PS2_DATA);

    if (packet_index == 0 && !(data & 0x08))
        return;

    packet[packet_index++] = data;

    if (packet_index < 3)
        return;

    packet_index = 0;

    /* Ignore packets with coordinate overflow. */
    if (packet[0] & 0xC0)
        return;

    int dx = (int8_t)packet[1];
    int dy = (int8_t)packet[2];

    mouse.dx = dx;
    mouse.dy = -dy;

    mouse.x += dx;
    mouse.y -= dy;

    mouse.buttons = packet[0] & 0x07;
}

MouseState mouse_ps2_get_state(void)
{
    return mouse;
}
