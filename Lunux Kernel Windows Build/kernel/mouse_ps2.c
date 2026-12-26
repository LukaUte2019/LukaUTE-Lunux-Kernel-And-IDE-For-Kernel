#include <stdint.h>
#include <stdbool.h>

#include "mouse.h"
#include "usb_hid.h"
#include "serial.h"
#include "cursor.h"
#include "ps2_mouse_packet.h"

/*
 * i8042 PS/2 auxiliary-device driver.
 *
 * This works with a real 8042 controller and with QEMU's emulated i8042
 * (the usual q35/pc machine configuration). Some modern UEFI systems do not
 * expose an i8042 at all; in that case initialization fails cleanly and USB
 * HID remains available.
 */
#define PS2_STATUS 0x64U
#define PS2_COMMAND 0x64U
#define PS2_DATA    0x60U

#define PS2_STATUS_OUTPUT_FULL 0x01U
#define PS2_STATUS_INPUT_FULL  0x02U
#define PS2_STATUS_AUXILIARY   0x20U

static MouseState mouse;
static bool mouse_ready;

static void ps2_print_number(uint8_t value)
{
    char digits[4];
    unsigned count = 0;
    if (value == 0U) { serial_print("0"); return; }
    while (value && count < sizeof(digits)) {
        digits[count++] = (char)('0' + (value % 10U));
        value = (uint8_t)(value / 10U);
    }
    while (count) {
        char out[2] = { digits[--count], '\0' };
        serial_print(out);
    }
}

static uint8_t packet[3];
static unsigned packet_index;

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
        if (!(inb(PS2_STATUS) & PS2_STATUS_INPUT_FULL))
            return true;
        __asm__ volatile ("pause");
    }
    return false;
}

static bool wait_output_full(void)
{
    for (uint32_t i = 0; i < 1000000U; ++i) {
        if (inb(PS2_STATUS) & PS2_STATUS_OUTPUT_FULL)
            return true;
        __asm__ volatile ("pause");
    }
    return false;
}

/* Read only a byte from the auxiliary (mouse) device. */
static bool wait_aux_byte(uint8_t *value)
{
    for (uint32_t i = 0; i < 1000000U; ++i) {
        uint8_t status = inb(PS2_STATUS);
        if (status & PS2_STATUS_OUTPUT_FULL) {
            uint8_t data = inb(PS2_DATA);
            if (status & PS2_STATUS_AUXILIARY) {
                *value = data;
                return true;
            }
            /* Discard stale keyboard/controller data during mouse setup. */
        }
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

static bool mouse_write(uint8_t value)
{
    return controller_command(0xD4U) && controller_data(value);
}

static bool mouse_command(uint8_t command)
{
    for (unsigned retry = 0; retry < 3; ++retry) {
        uint8_t response;
        if (!mouse_write((uint8_t)command) || !wait_aux_byte(&response))
            return false;
        if (response == 0xFAU)
            return true;              /* ACK */
        if (response != 0xFEU)
            return false;             /* Not ACK or RESEND */
    }
    return false;
}

static bool mouse_read_id(uint8_t *id)
{
    return wait_aux_byte(id);
}

void mouse_ps2_init(void)
{
    /* desktop_init() has already centered the cursor; mirror that position. */
    mouse.x = cursor_x();
    mouse.y = cursor_y();
    mouse.dx = 0;
    mouse.dy = 0;
    mouse.buttons = 0;
    mouse_ready = false;
    packet_index = 0;

    serial_print("PS/2: Initializing i8042 auxiliary mouse...\r\n");

    /* Disable both ports while configuring the controller. */
    if (!controller_command(0xADU) || !controller_command(0xA7U))
        goto failed;

    /* Drain any stale output bytes. */
    for (unsigned i = 0; i < 32U && (inb(PS2_STATUS) & 1U); ++i)
        (void)inb(PS2_DATA);

    /* Controller self-test: a functioning 8042 returns 0x55. */
    uint8_t response;
    if (!controller_command(0xAAU) || !wait_output_full())
        goto failed;
    response = inb(PS2_DATA);
    if (response != 0x55U) {
        serial_print("PS/2: i8042 self-test failed (");
        ps2_print_number(response);
        serial_print(").\r\n");
        return;
    }

    /* Test the auxiliary port. A zero result means it passed. */
    if (!controller_command(0xA9U) || !wait_output_full())
        goto failed;
    response = inb(PS2_DATA);
    if (response != 0x00U) {
        serial_print("PS/2: Auxiliary port test failed.\r\n");
        return;
    }

    if (!controller_command(0xA8U)) /* Enable auxiliary port clock. */
        goto failed;

    /* Read controller configuration byte. */
    if (!controller_command(0x20U) || !wait_output_full())
        goto failed;
    uint8_t config = inb(PS2_DATA);

    /* Poll both ports without IRQs: clear IRQ1/IRQ12 enable bits, enable
       both port clocks, and enable translation so the keyboard emits Set-1
       scan codes consumed by keyboard_ps2.c. */
    config &= (uint8_t)~0x01U; /* IRQ1 disabled: polling driver */
    config &= (uint8_t)~0x02U; /* IRQ12 disabled: polling driver */
    config &= (uint8_t)~0x10U; /* keyboard clock enabled */
    config &= (uint8_t)~0x20U; /* auxiliary clock enabled */
    config |= 0x40U;           /* translate keyboard Set-2 to Set-1 */

    if (!controller_command(0x60U) || !controller_data(config) ||
        !controller_command(0xAEU) || !controller_command(0xA8U))
        goto failed;

    /* Reset mouse: ACK, BAT success (0xAA), then device ID. */
    if (!mouse_write(0xFFU) || !wait_aux_byte(&response) ||
        response != 0xFAU)
        goto failed;
    if (!mouse_read_id(&response) || response != 0xAAU)
        goto failed;
    if (!mouse_read_id(&response))
        goto failed;

    /* Set defaults, then enable streaming/reporting. */
    if (!mouse_command(0xF6U) ||
        !mouse_command(0xE6U) || /* Explicit 1:1 scaling; avoid PS/2 2:1 jumps. */
        !mouse_command(0xF4U))
        goto failed;

    mouse_ready = true;
    serial_print("PS/2: Mouse initialized; streaming enabled (device ID ");
    ps2_print_number(response);
    serial_print(").\r\n");
    return;

failed:
    mouse_ready = false;
    serial_print("PS/2: Mouse initialization failed or no i8042 present; USB input can still be used.\r\n");
}

bool mouse_ps2_is_ready(void)
{
    return mouse_ready;
}

void mouse_ps2_poll(void)
{
    if (!mouse_ready)
        return;

    uint8_t status = inb(PS2_STATUS);
    if (!(status & PS2_STATUS_OUTPUT_FULL))
        return;

    /* The i8042 output byte belongs to the mouse only when AUX is set.
       A separate PS/2 keyboard driver owns non-AUX bytes. */
    if (!(status & PS2_STATUS_AUXILIARY))
        return;
    uint8_t data = inb(PS2_DATA);

    /* First byte must have the always-one synchronization bit. */
    if (packet_index == 0U && !(data & 0x08U))
        return;

    packet[packet_index++] = data;
    if (packet_index < 3U)
        return;
    packet_index = 0;

    int16_t device_dx;
    int16_t device_dy;
    uint8_t buttons;
    if (!ps2_mouse_decode_packet(packet, &device_dx, &device_dy, &buttons))
        return;

    /* PS/2 uses +Y=up; the GUI pointer API uses +Y=down. */
    int screen_dx = (int)device_dx;
    int screen_dy = -(int)device_dy;

    mouse.dx = screen_dx;
    mouse.dy = screen_dy;
    mouse.buttons = buttons;

    /* Keep PS/2 independent from USB button state while sharing GUI handling. */
    (void)usb_hid_pointer_event(POINTER_SOURCE_PS2, buttons,
                                screen_dx, screen_dy, 0, false);

    /* Track the actual clamped framebuffer position, not an unbounded delta sum. */
    mouse.x = cursor_x();
    mouse.y = cursor_y();
}

MouseState mouse_ps2_get_state(void)
{
    return mouse;
}
