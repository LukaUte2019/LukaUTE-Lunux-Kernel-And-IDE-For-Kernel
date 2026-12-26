#include "serial.h"
#include <stddef.h>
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

static inline void outb(uint16_t port, uint8_t value) {
    __asm__ volatile ("outb %0, %1" :: "a"(value), "Nd"(port));
}

static inline uint8_t inb(uint16_t port) {
    uint8_t value;
    __asm__ volatile ("inb %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

static inline void outw(uint16_t port, uint16_t value) {
    __asm__ volatile ("outw %0, %1" :: "a"(value), "Nd"(port));
}

static inline uint16_t inw(uint16_t port) {
    uint16_t value;
    __asm__ volatile ("inw %1, %0" : "=a"(value) : "Nd"(port));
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

/* Use byte I/O for LPSS PMEC at config offset 0x84. A dword read/modify/write
 * could accidentally write back adjacent write-one-to-clear status bits. */
static uint8_t pci_read8(uint8_t bus, uint8_t dev,
                         uint8_t fn, uint8_t offset)
{
    uint32_t address = (1U << 31) |
        ((uint32_t)bus << 16) |
        ((uint32_t)dev << 11) |
        ((uint32_t)fn << 8) | (offset & 0xFCU);
    outl(0xCF8, address);
    return inb((uint16_t)(0xCFCU + (offset & 3U)));
}

static void pci_write8(uint8_t bus, uint8_t dev,
                       uint8_t fn, uint8_t offset, uint8_t value)
{
    uint32_t address = (1U << 31) |
        ((uint32_t)bus << 16) |
        ((uint32_t)dev << 11) |
        ((uint32_t)fn << 8) | (offset & 0xFCU);
    outl(0xCF8, address);
    outb((uint16_t)(0xCFCU + (offset & 3U)), value);
}

static uint16_t pci_read16(uint8_t bus, uint8_t dev,
                           uint8_t fn, uint8_t offset)
{
    uint32_t address = (1U << 31) |
        ((uint32_t)bus << 16) |
        ((uint32_t)dev << 11) |
        ((uint32_t)fn << 8) | (offset & 0xFCU);
    outl(0xCF8, address);
    return inw((uint16_t)(0xCFCU + (offset & 2U)));
}

static void pci_write16(uint8_t bus, uint8_t dev,
                        uint8_t fn, uint8_t offset, uint16_t value)
{
    uint32_t address = (1U << 31) |
        ((uint32_t)bus << 16) |
        ((uint32_t)dev << 11) |
        ((uint32_t)fn << 8) | (offset & 0xFCU);
    outl(0xCF8, address);
    outw((uint16_t)(0xCFCU + (offset & 2U)), value);
}

static bool pci_read_device(uint8_t bus, uint8_t dev, uint8_t fn,
                            pci_device_t *candidate)
{
    uint32_t id;
    uint32_t class_reg;
    if (!candidate)
        return false;
    id = pci_read(bus, dev, fn, 0x00);
    if ((id & 0xFFFFU) == 0xFFFFU)
        return false;
    class_reg = pci_read(bus, dev, fn, 0x08);
    *candidate = (pci_device_t){0};
    candidate->bus = bus;
    candidate->device = dev;
    candidate->function = fn;
    candidate->vendor_id = (uint16_t)id;
    candidate->device_id = (uint16_t)(id >> 16);
    candidate->class_code = (uint8_t)(class_reg >> 24);
    candidate->subclass = (uint8_t)(class_reg >> 16);
    candidate->prog_if = (uint8_t)(class_reg >> 8);
    for (int i = 0; i < 6; ++i)
        candidate->bar[i] = pci_read(bus, dev, fn,
                                     (uint8_t)(0x10 + i * 4));
    return true;
}

bool pci_find_xhci(pci_device_t *result) {
    pci_device_t fallback;
    bool have_fallback = false;

    if (result == NULL)
        return false;

    for (uint16_t bus = 0; bus < 256; bus++) {
        for (uint8_t dev = 0; dev < 32; dev++) {
            for (uint8_t fn = 0; fn < 8; fn++) {
                uint32_t id = pci_read((uint8_t)bus, dev, fn, 0x00);
                if ((id & 0xFFFFU) == 0xFFFFU)
                    continue;

                uint32_t class_reg = pci_read((uint8_t)bus, dev, fn, 0x08);
                uint8_t class_code = (uint8_t)(class_reg >> 24);
                uint8_t subclass = (uint8_t)(class_reg >> 16);
                uint8_t prog_if = (uint8_t)(class_reg >> 8);

                if (class_code != 0x0CU || subclass != 0x03U ||
                    prog_if != 0x30U)
                    continue;

                pci_device_t candidate = {0};
                candidate.bus = (uint8_t)bus;
                candidate.device = dev;
                candidate.function = fn;
                candidate.vendor_id = (uint16_t)(id & 0xFFFFU);
                candidate.device_id = (uint16_t)(id >> 16);
                candidate.class_code = class_code;
                candidate.subclass = subclass;
                candidate.prog_if = prog_if;

                for (int i = 0; i < 6; i++)
                    candidate.bar[i] = pci_read((uint8_t)bus, dev, fn,
                                                (uint8_t)(0x10 + i * 4));

                /* On the Dell G5 15 5500, prefer the integrated Comet Lake
                 * controller. Leave a generic fallback for other machines. */
                if (candidate.vendor_id == 0x8086U &&
                    candidate.device_id == 0x06EDU) {
                    *result = candidate;
                    return true;
                }

                if (!have_fallback) {
                    fallback = candidate;
                    have_fallback = true;
                }
            }
        }
    }

    if (have_fallback) {
        *result = fallback;
        return true;
    }

    return false;
}

void pci_enable_bus_master(const pci_device_t *d) {
    if (!d)
        return;
    uint16_t command = pci_read16(
        d->bus, d->device, d->function, 0x04
    );
    command |= (1U << 1) | (1U << 2);
    pci_write16(d->bus, d->device, d->function, 0x04, command);
}

bool pci_find_intel_lpss_i2c(pci_device_t *result)
{
    pci_device_t candidate;
    if (!result)
        return false;

    /* The supplied Dell G5 5500 DSDT describes I2C1 as _ADR 0x00150001,
     * which is PCI 00:15.1. Prefer that exact ACPI-matched function. */
    if (pci_read_device(0x00U, 0x15U, 0x01U, &candidate) &&
        candidate.vendor_id == 0x8086U &&
        candidate.device_id == 0x06E9U) {
        *result = candidate;
        return true;
    }

    /* Fallback for the same CML-H I2C1 ID relocated by firmware. */
    for (uint16_t bus = 0; bus < 256; ++bus) {
        for (uint8_t dev = 0; dev < 32; ++dev) {
            for (uint8_t fn = 0; fn < 8; ++fn) {
                if (!pci_read_device((uint8_t)bus, dev, fn, &candidate))
                    continue;
                if (candidate.vendor_id == 0x8086U &&
                    candidate.device_id == 0x06E9U) {
                    *result = candidate;
                    return true;
                }
            }
        }
    }
    return false;
}

void pci_enable_memory_space(const pci_device_t *device)
{
    if (device == NULL)
        return;

    uint16_t command = pci_read16(
        device->bus, device->device, device->function, 0x04
    );
    command |= (1U << 1);
    pci_write16(device->bus, device->device, device->function,
                0x04, command);
}

bool pci_lpss_i2c_power_on(const pci_device_t *device)
{
    if (!device || device->vendor_id != 0x8086U ||
        device->device_id != 0x06E9U)
        return false;

    uint8_t before = pci_read8(device->bus, device->device,
                               device->function, 0x84U);
    /* Mirrors _SB.PCI0.I2C1._PS0 -> SOD0(IC01): PMEC = 0. */
    pci_write8(device->bus, device->device, device->function,
               0x84U, 0x00U);
    uint8_t after = pci_read8(device->bus, device->device,
                              device->function, 0x84U);

    serial_print("LPSS I2C: ACPI _PS0 PMEC 0x84 ");
    serial_print_hex(before);
    serial_print(" -> ");
    serial_print_hex(after);
    serial_print("\r\n");

    return (after & 0x03U) == 0U;
}

void pci_debug_intel_lpss_i2c(void)
{
    pci_device_t device;

    if (!pci_find_intel_lpss_i2c(&device)) {
        serial_print("LPSS: I2C controller not found.\r\n");
        return;
    }

    serial_print("LPSS: Intel I2C controller found.\r\n");

    serial_print("LPSS: BAR0 = ");
    serial_print_hex(device.bar[0]);
    serial_print("\r\n");

    serial_print("LPSS: BAR1 = ");
    serial_print_hex(device.bar[1]);
    serial_print("\r\n");

    serial_print("LPSS: BAR2 = ");
    serial_print_hex(device.bar[2]);
    serial_print("\r\n");
}

void pci_probe_lpss_bar_size(void)
{
    pci_device_t device;

    if (!pci_find_intel_lpss_i2c(&device)) {
        serial_print("LPSS: Device not found.\r\n");
        return;
    }

    uint8_t bus = device.bus;
    uint8_t dev = device.device;
    uint8_t fn = device.function;

    uint32_t command = pci_read(bus, dev, fn, 0x04);
    uint32_t old_low = pci_read(bus, dev, fn, 0x10);
    uint32_t old_high = pci_read(bus, dev, fn, 0x14);

    serial_print("LPSS: Original BAR low = ");
    serial_print_hex(old_low);
    serial_print("\r\n");

    serial_print("LPSS: Original BAR high = ");
    serial_print_hex(old_high);
    serial_print("\r\n");

    /* Disable memory decoding. */
    pci_write(bus, dev, fn, 0x04, command & ~(1U << 1));

    /* Probe BAR size. */
    pci_write(bus, dev, fn, 0x10, 0xFFFFFFFF);
    pci_write(bus, dev, fn, 0x14, 0xFFFFFFFF);

    uint32_t mask_low = pci_read(bus, dev, fn, 0x10);
    uint32_t mask_high = pci_read(bus, dev, fn, 0x14);

    /* Restore original values. */
    pci_write(bus, dev, fn, 0x10, old_low);
    pci_write(bus, dev, fn, 0x14, old_high);
    pci_write(bus, dev, fn, 0x04, command);

    serial_print("LPSS: BAR mask LOW = ");
    serial_print_hex(mask_low);
    serial_print("\r\n");

    serial_print("LPSS: BAR mask HIGH = ");
    serial_print_hex(mask_high);
    serial_print("\r\n");
}

#include "serial.h"

void pci_debug_lpss_bar(void)
{
    pci_device_t device;

    if (!pci_find_intel_lpss_i2c(&device)) {
        serial_print("LPSS: Controller not found.\r\n");
        return;
    }

    uint32_t low = device.bar[0];
    uint32_t high = device.bar[1];

    serial_print("LPSS BAR0: ");
    serial_print_hex(low);

    serial_print("\r\nLPSS BAR1: ");
    serial_print_hex(high);

    if ((low & 0x6) != 0x4) {
        serial_print("\r\nLPSS: BAR0 is not a 64-bit memory BAR.\r\n");
        return;
    }

    uint64_t base =
        ((uint64_t)high << 32) |
        (uint64_t)(low & 0xFFFFFFF0U);

    serial_print("\r\nLPSS MMIO base high: ");
    serial_print_hex((uint32_t)(base >> 32));

    serial_print("\r\nLPSS MMIO base low: ");
    serial_print_hex((uint32_t)base);

    serial_print("\r\n");
}


/* Inventory display-class PCI functions without changing device state.
 * This is diagnostic only: it does not program GPU scanout or link training. */
void pci_debug_display_controllers(void)
{
    uint32_t found = 0;

    serial_print("PCI: scanning display controllers...\r\n");
    for (uint16_t bus = 0; bus < 256; bus++) {
        for (uint8_t dev = 0; dev < 32; dev++) {
            for (uint8_t fn = 0; fn < 8; fn++) {
                uint32_t id = pci_read((uint8_t)bus, dev, fn, 0x00);
                if ((id & 0xFFFFU) == 0xFFFFU)
                    continue;

                uint32_t class_reg = pci_read((uint8_t)bus, dev, fn, 0x08);
                uint8_t class_code = (uint8_t)(class_reg >> 24);
                if (class_code != 0x03U)
                    continue;

                uint8_t subclass = (uint8_t)(class_reg >> 16);
                uint8_t prog_if = (uint8_t)(class_reg >> 8);
                serial_print("PCI display B/D/F=");
                serial_print_hex(((uint32_t)bus << 16) |
                                 ((uint32_t)dev << 8) | fn);
                serial_print(" VID:DID=");
                serial_print_hex(id);
                serial_print(" class=");
                serial_print_hex(((uint32_t)class_code << 16) |
                                 ((uint32_t)subclass << 8) | prog_if);
                serial_print("\r\n");
                found++;
            }
        }
    }

    if (!found)
        serial_print("PCI: no display-class controller found.\r\n");
}
