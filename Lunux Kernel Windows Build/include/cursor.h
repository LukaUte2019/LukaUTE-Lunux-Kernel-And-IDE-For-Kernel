#ifndef CURSOR_H
#define CURSOR_H

void cursor_init(void);
void cursor_set_position(int x, int y);
void cursor_move(int dx, int dy);
void cursor_draw(void);
void cursor_keyboard_poll(void);

int cursor_x(void);
int cursor_y(void);

#endif
