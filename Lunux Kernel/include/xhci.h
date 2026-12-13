#ifndef XHCI_H
#define XHCI_H

#include <stdint.h>
#include <stdbool.h>

bool xhci_init(void);
bool xhci_scan_ports(void);
bool xhci_enumerate_ports(void);
void xhci_poll(void);
bool xhci_is_available(void);

/* USB class-driver helpers. Buffers passed to bulk I/O must be DMA-capable. */
bool xhci_usb_control_transfer(uint8_t slot, uint8_t request_type,
                               uint8_t request, uint16_t value,
                               uint16_t index, uint8_t *data,
                               uint16_t length, bool data_in);
bool xhci_usb_read_configuration(uint8_t slot, uint8_t *buffer,
                                 uint16_t capacity, uint16_t *actual_length);
bool xhci_bulk_configure(uint8_t slot, uint8_t endpoint_in,
                         uint16_t packet_in, uint8_t endpoint_out,
                         uint16_t packet_out);
bool xhci_bulk_transfer(uint8_t slot, uint8_t endpoint_address,
                        uint64_t buffer_physical, uint32_t length,
                        uint32_t *actual_length);

uint16_t xhci_get_version(void);
uint8_t xhci_get_max_slots(void);
uint8_t xhci_get_max_ports(void);

#endif
