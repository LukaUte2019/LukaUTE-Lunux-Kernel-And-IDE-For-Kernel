#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include "ps2_keyboard_scancode.h"

static bool decode(ps2_keyboard_decoder_t *decoder, uint8_t byte,
                   uint16_t expected_key, bool expected_pressed)
{
    uint16_t key = 0;
    bool pressed = false;
    bool ready = ps2_set1_decode_byte(decoder, byte, &key, &pressed);
    if (expected_key == 0) {
        assert(!ready);
    } else {
        assert(ready);
        assert(key == expected_key);
        assert(pressed == expected_pressed);
    }
    return ready;
}

int main(void)
{
    ps2_keyboard_decoder_t decoder = {0};

    /* Set-1 Q down/up. */
    decode(&decoder, 0x10, 16, true);
    decode(&decoder, 0x90, 16, false);

    /* Enter and Backspace. */
    decode(&decoder, 0x1C, 28, true);
    decode(&decoder, 0x8E, 14, false);

    /* Extended arrow and right-control events. */
    decode(&decoder, 0xE0, 0, false);
    decode(&decoder, 0x48, 103, true);
    decode(&decoder, 0xE0, 0, false);
    decode(&decoder, 0xC8, 103, false);
    decode(&decoder, 0xE0, 0, false);
    decode(&decoder, 0x1D, 97, true);

    /* Pause make sequence is consumed without producing phantom keys. */
    decode(&decoder, 0xE1, 0, false);
    decode(&decoder, 0x1D, 0, false);
    decode(&decoder, 0x45, 0, false);
    decode(&decoder, 0xE1, 0, false);
    decode(&decoder, 0x9D, 0, false);
    decode(&decoder, 0xC5, 0, false);

    /* Print Screen fake shift is ignored. */
    decode(&decoder, 0xE0, 0, false);
    decode(&decoder, 0x2A, 0, false);
    decode(&decoder, 0xE0, 0, false);
    decode(&decoder, 0x37, 0, false);

    puts("ps2_keyboard_host_test: PASS");
    return 0;
}
