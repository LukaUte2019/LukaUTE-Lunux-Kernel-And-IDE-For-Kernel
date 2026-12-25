#ifndef LUKAUTE_PS2_MOUSE_PACKET_H
#define LUKAUTE_PS2_MOUSE_PACKET_H

#include <stdbool.h>
#include <stdint.h>

/*
 * Decode the standard three-byte PS/2 mouse packet.
 *
 * X and Y are signed 9-bit two's-complement values: the low eight bits are
 * in bytes 1/2 and the ninth (sign) bit is in byte 0.  The result uses the
 * device convention: +X is right and +Y is up.
 *
 * Overflowed packets are rejected because their movement magnitude cannot
 * be represented exactly.  The caller should continue with the next packet.
 */
static inline int16_t ps2_mouse_decode_axis(uint8_t low, bool sign)
{
    uint16_t value = (uint16_t)low | (sign ? 0x0100U : 0U);
    if (value & 0x0100U)
        return (int16_t)((int32_t)value - 0x0200);
    return (int16_t)value;
}

static inline bool ps2_mouse_decode_packet(const uint8_t packet[3],
                                           int16_t *dx,
                                           int16_t *dy,
                                           uint8_t *buttons)
{
    if (!packet || !dx || !dy || !buttons)
        return false;

    /* Bit 3 of the first byte is always one; bits 6/7 indicate overflow. */
    if (!(packet[0] & 0x08U) || (packet[0] & 0xC0U))
        return false;

    *dx = ps2_mouse_decode_axis(packet[1], (packet[0] & 0x10U) != 0);
    *dy = ps2_mouse_decode_axis(packet[2], (packet[0] & 0x20U) != 0);
    *buttons = packet[0] & 0x07U;
    return true;
}

#endif
