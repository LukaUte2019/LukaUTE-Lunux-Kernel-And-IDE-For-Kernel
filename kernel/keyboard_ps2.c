#include <stdint.h>
#include <stdbool.h>

#include "keyboard_ps2.h"
#include "ps2_keyboard_scancode.h"
#include "input.h"
#include "serial.h"

#define PS2_STATUS 0x64U
#define PS2_COMMAND 0x64U
#define PS2_DATA 0x60U
#define PS2_OUTPUT_FULL 0x01U
#define PS2_INPUT_FULL 0x02U
#define PS2_AUXILIARY 0x20U

static bool keyboard_ready;
static ps2_keyboard_decoder_t decoder;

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

static bool wait_input_clear(void)
{
    for (uint32_t i = 0; i < 1000000U; ++i) {
        if (!(inb(PS2_STATUS) & PS2_INPUT_FULL))
            return true;
        __asm__ volatile ("pause");
    }
    return false;
}

static bool controller_command(uint8_t command)
{
    if (!wait_input_clear())
        return false;
    outb(PS2_COMMAND, command);
    return true;
}

static bool controller_data(uint8_t value)
{
    if (!wait_input_clear())
        return false;
    outb(PS2_DATA, value);
    return true;
}

static bool wait_keyboard_response(uint8_t *response)
{
    if (!response)
        return false;
    for (uint32_t i = 0; i < 1000000U; ++i) {
        uint8_t status = inb(PS2_STATUS);
        if (status & PS2_OUTPUT_FULL) {
            uint8_t value = inb(PS2_DATA);
            if (status & PS2_AUXILIARY)
                continue; /* Leave mouse protocol bytes to mouse_ps2_poll(). */
            *response = value;
            return true;
        }
        __asm__ volatile ("pause");
    }
    return false;
}

static bool keyboard_command(uint8_t command)
{
    for (unsigned attempt = 0; attempt < 3U; ++attempt) {
        uint8_t response = 0;
        if (!controller_data(command) || !wait_keyboard_response(&response))
            return false;
        if (response == 0xFAU) /* ACK */
            return true;
        if (response != 0xFEU) /* RESEND */
            return false;
    }
    return false;
}

void keyboard_ps2_init(void)
{
    decoder.extended = false;
    decoder.pause_remaining = 0;
    keyboard_ready = false;

    /* Set polling mode, enable keyboard clock, and ask the controller to
       translate the device's default Set-2 stream into Set-1 scan codes. */
    uint8_t config = 0;
    bool got_config = false;
    if (!controller_command(0x20U))
        goto failed;
    for (uint32_t i = 0; i < 1000000U; ++i) {
        if (inb(PS2_STATUS) & PS2_OUTPUT_FULL) {
            uint8_t status = inb(PS2_STATUS);
            uint8_t value = inb(PS2_DATA);
            if (!(status & PS2_AUXILIARY)) {
                config = value;
                got_config = true;
                break;
            }
        }
        __asm__ volatile ("pause");
    }
    if (!got_config)
        goto failed;

    config &= (uint8_t)~(0x01U | 0x10U); /* no IRQ1, keyboard clock on */
    config |= 0x40U;                    /* Set-2 -> Set-1 translation */
    if (!controller_command(0x60U) || !controller_data(config) ||
        !controller_command(0xAEU))
        goto failed;

    /* Explicitly enable keyboard scanning; a controller port being enabled
       does not guarantee the keyboard itself is sending scan codes. */
    if (!keyboard_command(0xF4U))
        goto failed;

    /* Drain stale non-auxiliary controller bytes; leave mouse bytes to its driver. */
    for (unsigned i = 0; i < 16U; ++i) {
        uint8_t status = inb(PS2_STATUS);
        if (!(status & PS2_OUTPUT_FULL) || (status & PS2_AUXILIARY))
            break;
        (void)inb(PS2_DATA);
    }

    keyboard_ready = true;
    serial_print("PS/2 keyboard: Set-1 polling input enabled.\r\n");
    return;

failed:
    keyboard_ready = false;
    serial_print("PS/2 keyboard: controller setup failed; USB keyboard remains available.\r\n");
}

bool keyboard_ps2_is_ready(void)
{
    return keyboard_ready;
}

void keyboard_ps2_poll(void)
{
    if (!keyboard_ready)
        return;

    /* Bound each poll so USB and the desktop remain responsive. */
    for (unsigned i = 0; i < 16U; ++i) {
        uint8_t status = inb(PS2_STATUS);
        if (!(status & PS2_OUTPUT_FULL) || (status & PS2_AUXILIARY))
            return;

        uint8_t byte = inb(PS2_DATA);
        /* ACK/RESEND and controller replies are not scan codes. */
        if (byte == 0xFAU || byte == 0xFEU || byte == 0xAAU || byte == 0xFCU)
            continue;

        uint16_t keycode = 0;
        bool pressed = false;
        if (ps2_set1_decode_byte(&decoder, byte, &keycode, &pressed)) {
            input_keyboard_keycode(keycode, pressed);
            input_sync();
        }
    }
}
