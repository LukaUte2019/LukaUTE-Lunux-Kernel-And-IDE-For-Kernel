#ifndef LUKAUTE_KEYBOARD_PS2_H
#define LUKAUTE_KEYBOARD_PS2_H

#include <stdbool.h>

void keyboard_ps2_init(void);
void keyboard_ps2_poll(void);
bool keyboard_ps2_is_ready(void);

#endif
