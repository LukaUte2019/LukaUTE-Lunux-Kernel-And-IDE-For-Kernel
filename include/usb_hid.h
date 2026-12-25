#ifndef USB_HID_H
#define USB_HID_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#define POINTER_SOURCE_USB       0
#define POINTER_SOURCE_PS2       1
#define POINTER_SOURCE_TOUCHPAD  2
#define POINTER_SOURCE_COUNT     3

void usb_hid_init(void);

bool usb_hid_mouse_report(const uint8_t *report, size_t length);
bool usb_hid_pixart_093a_2510_report(const uint8_t *report, size_t length);

uint8_t usb_hid_mouse_buttons(void);

/* Shared pointer handler. dx/dy use screen coordinates (+X right, +Y down). */
bool usb_hid_pointer_event(uint8_t source,
                           uint8_t buttons,
                           int32_t dx,
                           int32_t dy,
                           int32_t wheel,
                           bool has_wheel);

#endif
