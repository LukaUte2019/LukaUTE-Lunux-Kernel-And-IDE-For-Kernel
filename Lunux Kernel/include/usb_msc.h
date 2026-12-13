#ifndef LUKAUTE_USB_MSC_H
#define LUKAUTE_USB_MSC_H

#include <stdint.h>
#include <stdbool.h>

void usb_msc_init(void);
bool usb_msc_probe(uint8_t slot, uint8_t speed);

#endif
