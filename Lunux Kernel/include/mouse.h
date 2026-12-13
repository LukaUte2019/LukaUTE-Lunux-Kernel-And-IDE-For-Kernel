#ifndef LUKAUTE_MOUSE_H
#define LUKAUTE_MOUSE_H

#include <stdint.h>

typedef struct {
    int x;
    int y;
    int dx;
    int dy;
    uint8_t buttons;
} MouseState;

void mouse_ps2_init(void);
void mouse_ps2_poll(void);
MouseState mouse_ps2_get_state(void);

#endif
