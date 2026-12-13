#include <stdint.h>
#include <stdbool.h>
#include "pci.h"

static inline void outl(uint16_t port, uint32_t value) {
    __asm__ volatile ("outl %0, %1" :: "a"(value), "Nd"(port));
}

static inline uint32_t inl(uint16_t port) {
    uint32_t value;
    __asm__ volatile ("inl %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

static uint32_t pci_read(uint8_t bus, uint8_t dev,
                         uint8_t fn, uint8_t offset) {
    uint32_t address = (1U << 31) |
        ((uint32_t)bus << 16) |
        ((uint32_t)dev << 11) |
        ((uint32_t)fn << 8) | (offset & 0xFC);

    outl(0xCF8, address);
    return inl(0xCFC);
}

static void pci_write(uint8_t bus, uint8_t dev,
                      uint8_t fn, uint8_t offset,
                      uint32_t value) {
    uint32_t address = (1U << 31) |
        ((uint32_t)bus << 16) |
        ((uint32_t)dev << 11) |
        ((uint32_t)fn << 8) | (offset & 0xFC);

    outl(0xCF8, address);
    outl(0xCFC, value);
}

bool pci_find_xhci(pci_device_t *result) {
    for (uint16_t bus = 0; bus < 256; bus++) {
        for (uint8_t dev = 0; dev < 32; dev++) {
            for (uint8_t fn = 0; fn < 8; fn++) {
                uint32_t id = pci_read(bus, dev, fn, 0x00);

                if ((id & 0xFFFF) == 0xFFFF)
                    continue;

                uint32_t class_reg = pci_read(bus, dev, fn, 0x08);

                uint8_t class_code = class_reg >> 24;
                uint8_t subclass = class_reg >> 16;
                uint8_t prog_if = class_reg >> 8;

                if (class_code == 0x0C &&
                    subclass == 0x03 &&
                    prog_if == 0x30) {

                    result->bus = bus;
                    result->device = dev;
                    result->function = fn;
                    result->vendor_id = id & 0xFFFF;
                    result->device_id = id >> 16;
                    result->class_code = class_code;
                    result->subclass = subclass;
                    result->prog_if = prog_if;

                    for (int i = 0; i < 6; i++)
                        result->bar[i] =
                            pci_read(bus, dev, fn, 0x10 + i * 4);

                    return true;
                }
            }
        }
    }

    return false;
}

void pci_enable_bus_master(const pci_device_t *d) {
    uint32_t command = pci_read(
        d->bus, d->device, d->function, 0x04
    );

    command |= (1U << 1) | (1U << 2);

    pci_write(
        d->bus, d->device, d->function, 0x04, command
    );
}
