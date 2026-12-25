#ifndef PCI_H
#define PCI_H

#include <stdint.h>
#include <stdbool.h>

typedef struct {
    uint8_t bus;
    uint8_t device;
    uint8_t function;

    uint16_t vendor_id;
    uint16_t device_id;

    uint8_t class_code;
    uint8_t subclass;
    uint8_t prog_if;

    uint32_t bar[6];
} pci_device_t;

bool pci_find_xhci(pci_device_t *result);
bool pci_find_intel_lpss_i2c(pci_device_t *result);

void pci_enable_bus_master(const pci_device_t *device);
void pci_enable_memory_space(const pci_device_t *device);

void pci_debug_intel_lpss_i2c(void);
void pci_probe_lpss_bar_size(void);
void pci_debug_lpss_bar(void);

#endif
