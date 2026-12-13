#ifndef USB_HID_H
#define USB_HID_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

void usb_hid_init(void);

/* Called when xHCI receives a USB HID mouse report. */
bool usb_hid_mouse_report(const uint8_t *report, size_t length);

uint8_t usb_hid_mouse_buttons(void);

#endif
