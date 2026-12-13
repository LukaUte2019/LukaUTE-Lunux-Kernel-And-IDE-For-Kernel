#ifndef PCI_H
#define PCI_H

#include <stdint.h>
#include <stdbool.h>

typedef struct {
    uint8_t bus, device, function;
    uint16_t vendor_id, device_id;
    uint8_t class_code, subclass, prog_if;
    uint32_t bar[6];
} pci_device_t;

bool pci_find_xhci(pci_device_t *result);
void pci_enable_bus_master(const pci_device_t *device);

#endif
