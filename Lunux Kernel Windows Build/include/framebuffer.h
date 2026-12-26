#ifndef FRAMEBUFFER_H
#define FRAMEBUFFER_H

#include <stdint.h>

void framebuffer_init(void);
void framebuffer_present(void);
void framebuffer_present_region(int x, int y, int width, int height);
void framebuffer_clip_begin(int x, int y, int width, int height);
void framebuffer_clip_end(void);
int framebuffer_backbuffer_active(void);
void framebuffer_clear(uint32_t color);
void framebuffer_pixel(int x, int y, uint32_t color);
uint32_t framebuffer_get_pixel(int x, int y);
void framebuffer_rect(int x, int y, int w, int h, uint32_t color);
void framebuffer_text(int x, int y, const char *text, uint32_t color);

void framebuffer_console_write(const char *text);
void framebuffer_console_redraw(void);
void framebuffer_console_set_visible(int visible);

uint32_t framebuffer_width(void);
uint32_t framebuffer_height(void);
/* Framebuffers advertised by the bootloader (normally UEFI GOP outputs). */
uint32_t framebuffer_output_count(void);
uint32_t framebuffer_output_width(uint32_t index);
uint32_t framebuffer_output_height(uint32_t index);
uint32_t framebuffer_output_has_edid(uint32_t index);

#endif
