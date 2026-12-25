#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include "ps2_mouse_packet.h"

static void check(const uint8_t p[3], int expected_x, int expected_y,
                  unsigned expected_buttons)
{
    int16_t dx = 1234;
    int16_t dy = 1234;
    uint8_t buttons = 0xFF;
    assert(ps2_mouse_decode_packet(p, &dx, &dy, &buttons));
    assert(dx == expected_x);
    assert(dy == expected_y);
    assert(buttons == expected_buttons);
}

int main(void)
{
    /* Small positive and negative movements. */
    const uint8_t right_down[3] = {0x09, 5, 7};
    check(right_down, 5, 7, 1);

    const uint8_t left_up[3] = {0x39, 0xFB, 0xF9};
    check(left_up, -5, -7, 1);

    /* Full signed 9-bit range, which the old int8_t casts decoded wrongly. */
    const uint8_t x_negative_255[3] = {0x19, 1, 0};
    check(x_negative_255, -255, 0, 1);

    const uint8_t y_negative_255[3] = {0x29, 0, 1};
    check(y_negative_255, 0, -255, 1);

    const uint8_t positive_255[3] = {0x09, 255, 255};
    check(positive_255, 255, 255, 1);

    /* Buttons and packet validation. */
    const uint8_t all_buttons[3] = {0x0F, 0, 0};
    check(all_buttons, 0, 0, 7);

    const uint8_t missing_sync[3] = {0x01, 0, 0};
    int16_t dx, dy;
    uint8_t buttons;
    assert(!ps2_mouse_decode_packet(missing_sync, &dx, &dy, &buttons));

    const uint8_t overflow[3] = {0x49, 0, 0};
    assert(!ps2_mouse_decode_packet(overflow, &dx, &dy, &buttons));

    puts("ps2_mouse_host_test: PASS");
    return 0;
}
