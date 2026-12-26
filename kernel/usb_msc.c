#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#include "usb_msc.h"
#include "xhci.h"
#include "memory.h"
#include "block.h"
#include "fat32.h"
#include "ntfs.h"
#include "serial.h"

#define USB_CLASS_MASS_STORAGE 0x08U
#define USB_MSC_SUBCLASS_SCSI  0x06U
#define USB_MSC_PROTOCOL_BOT   0x50U
#define USB_DESC_INTERFACE     4U
#define USB_DESC_ENDPOINT      5U
#define USB_ENDPOINT_BULK      2U

#define MSC_CBW_SIGNATURE 0x43425355U
#define MSC_CSW_SIGNATURE 0x53425355U
#define MSC_CBW_SIZE 31U
#define MSC_CSW_SIZE 13U
#define MSC_MAX_DATA 4096U

#define SCSI_TEST_UNIT_READY 0x00U
#define SCSI_INQUIRY         0x12U
#define SCSI_READ_CAPACITY10 0x25U
#define SCSI_READ10          0x28U
#define SCSI_WRITE10         0x2AU

#define MSC_MAX_DEVICES 2U

typedef struct {
    uint8_t slot;
    uint8_t endpoint_in;
    uint8_t endpoint_out;
    uint8_t interface_number;
    uint8_t configuration_value;
    uint16_t max_packet_in;
    uint16_t max_packet_out;
    uint32_t next_tag;
    uint64_t sectors;
    uint32_t sector_size;
    uint64_t command_physical;
    uint8_t *command_buffer;
    uint64_t data_physical;
    uint8_t *data_buffer;
    char vendor[9];
    char product[17];
    char revision[5];
    int active;
    int registered;
} usb_msc_device_t;

static usb_msc_device_t msc_devices[MSC_MAX_DEVICES];
static unsigned msc_count;

static uint16_t get_le16(const uint8_t *p)
{
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static uint32_t get_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint32_t get_be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | p[3];
}

static void put_le32(uint8_t *p, uint32_t value)
{
    p[0] = (uint8_t)value;
    p[1] = (uint8_t)(value >> 8);
    p[2] = (uint8_t)(value >> 16);
    p[3] = (uint8_t)(value >> 24);
}

static void put_be32(uint8_t *p, uint32_t value)
{
    p[0] = (uint8_t)(value >> 24);
    p[1] = (uint8_t)(value >> 16);
    p[2] = (uint8_t)(value >> 8);
    p[3] = (uint8_t)value;
}

static void *msc_dma_alloc(uint64_t *physical)
{
    uint64_t address = physical_alloc_page();
    if (!address)
        return 0;
    *physical = address;
    return (void *)(uintptr_t)(memory_get_hhdm_offset() + address);
}

static int msc_bulk_only_reset(usb_msc_device_t *device)
{
    /* Class-specific Mass Storage Reset. Some devices STALL this optional
       recovery request during initial setup; BOT commands are still tried. */
    (void)xhci_usb_control_transfer(device->slot, 0x21U, 0xFFU, 0,
                                    device->interface_number, 0, 0, false);
    return 0;
}

static int msc_scsi_command(usb_msc_device_t *device,
                            const uint8_t *cdb, uint8_t cdb_length,
                            int data_in, uint32_t data_length,
                            uint64_t data_physical,
                            uint32_t *data_actual)
{
    if (!device || !device->active || !cdb || cdb_length == 0 ||
        cdb_length > 16U || data_length > MSC_MAX_DATA ||
        (data_length && !data_physical))
        return -1;

    uint8_t *cbw = device->command_buffer;
    for (unsigned i = 0; i < 64; i++)
        cbw[i] = 0;

    uint32_t tag = ++device->next_tag;
    put_le32(&cbw[0], MSC_CBW_SIGNATURE);
    put_le32(&cbw[4], tag);
    put_le32(&cbw[8], data_length);
    cbw[12] = data_length && data_in ? 0x80U : 0x00U;
    cbw[13] = 0; /* LUN 0 */
    cbw[14] = cdb_length;
    for (uint8_t i = 0; i < cdb_length; i++)
        cbw[15 + i] = cdb[i];

    uint32_t actual = 0;
    if (!xhci_bulk_transfer(device->slot, device->endpoint_out,
                            device->command_physical, MSC_CBW_SIZE, &actual) ||
        actual != MSC_CBW_SIZE)
        return -1;

    uint32_t transferred = 0;
    if (data_length) {
        uint8_t endpoint = data_in ? device->endpoint_in : device->endpoint_out;
        if (!xhci_bulk_transfer(device->slot, endpoint, data_physical,
                                data_length, &transferred))
            return -1;
    }

    for (unsigned i = 0; i < 64; i++)
        cbw[i] = 0;
    if (!xhci_bulk_transfer(device->slot, device->endpoint_in,
                            device->command_physical, MSC_CSW_SIZE, &actual) ||
        actual != MSC_CSW_SIZE)
        return -1;

    if (get_le32(&cbw[0]) != MSC_CSW_SIGNATURE ||
        get_le32(&cbw[4]) != tag || cbw[12] != 0U)
        return -1;

    if (data_actual)
        *data_actual = transferred;
    return 0;
}

static int msc_read_write(usb_msc_device_t *device, uint64_t lba,
                          uint32_t count, void *buffer, int write)
{
    if (!device || !buffer || count == 0 || device->sector_size != 512U)
        return -1;

    uint8_t *bytes = (uint8_t *)buffer;
    while (count) {
        uint32_t batch = count > 8U ? 8U : count;
        uint32_t length = batch * 512U;
        uint8_t cdb[10] = {0};
        cdb[0] = write ? SCSI_WRITE10 : SCSI_READ10;
        put_be32(&cdb[2], (uint32_t)lba);
        cdb[7] = (uint8_t)(batch >> 8);
        cdb[8] = (uint8_t)batch;

        if (lba > 0xFFFFFFFFULL)
            return -1;

        if (write) {
            /* Data OUT must be copied into the DMA-safe staging page first. */
            for (uint32_t i = 0; i < length; i++)
                device->data_buffer[i] = bytes[i];
            uint32_t actual = 0;
            if (msc_scsi_command(device, cdb, sizeof(cdb), 0,
                                 length, device->data_physical, &actual) != 0 ||
                actual != length)
                return -1;
        } else {
            uint32_t actual = 0;
            if (msc_scsi_command(device, cdb, sizeof(cdb), 1,
                                 length, device->data_physical, &actual) != 0 ||
                actual != length)
                return -1;
            for (uint32_t i = 0; i < length; i++)
                bytes[i] = device->data_buffer[i];
        }

        bytes += length;
        lba += batch;
        count -= batch;
    }
    return 0;
}

static int msc_block_read(void *context, uint64_t lba,
                          uint32_t count, void *buffer)
{
    return msc_read_write((usb_msc_device_t *)context,
                          lba, count, buffer, 0);
}

static int msc_block_write(void *context, uint64_t lba,
                           uint32_t count, const void *buffer)
{
    return msc_read_write((usb_msc_device_t *)context,
                          lba, count, (void *)buffer, 1);
}

static void copy_inquiry_text(char *destination, size_t capacity,
                              const uint8_t *source, size_t length)
{
    size_t n = length < capacity - 1U ? length : capacity - 1U;
    while (n && source[n - 1U] == ' ')
        n--;
    for (size_t i = 0; i < n; ++i) {
        uint8_t c = source[i];
        destination[i] = (c >= 0x20U && c < 0x7FU) ? (char)c : '?';
    }
    destination[n] = '\0';
}

static bool text_contains_ci(const char *text, const char *needle)
{
    if (!text || !needle || !*needle)
        return false;
    for (size_t i = 0; text[i]; ++i) {
        size_t j = 0;
        while (needle[j]) {
            char a = text[i + j];
            char b = needle[j];
            if (a >= 'a' && a <= 'z') a = (char)(a - 32);
            if (b >= 'a' && b <= 'z') b = (char)(b - 32);
            if (!a || a != b)
                break;
            ++j;
        }
        if (!needle[j])
            return true;
    }
    return false;
}

static bool parse_storage_interface(const uint8_t *configuration,
                                    uint16_t length,
                                    uint8_t *interface_number,
                                    uint8_t *configuration_value,
                                    uint8_t *endpoint_in,
                                    uint16_t *packet_in,
                                    uint8_t *endpoint_out,
                                    uint16_t *packet_out)
{
    if (!configuration || length < 9U)
        return false;

    *configuration_value = configuration[5];
    bool selected = false;
    bool current_selected = false;
    *endpoint_in = 0;
    *endpoint_out = 0;
    *packet_in = 0;
    *packet_out = 0;

    uint16_t offset = 0;
    while (offset + 2U <= length) {
        uint8_t descriptor_length = configuration[offset];
        uint8_t descriptor_type = configuration[offset + 1U];
        if (descriptor_length < 2U || offset + descriptor_length > length)
            return false;

        if (descriptor_type == USB_DESC_INTERFACE && descriptor_length >= 9U) {
            bool matches = configuration[offset + 5U] == USB_CLASS_MASS_STORAGE &&
                           configuration[offset + 6U] == USB_MSC_SUBCLASS_SCSI &&
                           configuration[offset + 7U] == USB_MSC_PROTOCOL_BOT;
            current_selected = matches && !selected;
            if (current_selected) {
                *interface_number = configuration[offset + 2U];
                selected = true;
            }
        } else if (descriptor_type == USB_DESC_ENDPOINT &&
                   descriptor_length >= 7U && current_selected) {
            uint8_t address = configuration[offset + 2U];
            uint8_t attributes = configuration[offset + 3U] & 0x03U;
            uint16_t packet = get_le16(&configuration[offset + 4U]) & 0x07FFU;
            if (attributes == USB_ENDPOINT_BULK && packet != 0) {
                if (address & 0x80U) {
                    *endpoint_in = address;
                    *packet_in = packet;
                } else {
                    *endpoint_out = address;
                    *packet_out = packet;
                }
            }
        }
        offset = (uint16_t)(offset + descriptor_length);
    }
    return selected && *endpoint_in != 0 && *endpoint_out != 0;
}

void usb_msc_init(void)
{
    msc_count = 0;
    for (unsigned i = 0; i < MSC_MAX_DEVICES; i++)
        msc_devices[i].active = 0;
}

bool usb_msc_probe(uint8_t slot, uint8_t speed)
{
    (void)speed;
    if (msc_count >= MSC_MAX_DEVICES) {
        serial_print("USB MSC: Maximum number of supported disks reached.\r\n");
        return false;
    }

    uint64_t config_physical = 0;
    uint8_t *configuration = (uint8_t *)(uintptr_t)
        (memory_get_hhdm_offset() + (config_physical = physical_alloc_page()));
    if (!config_physical || !configuration) {
        serial_print("USB MSC: Configuration DMA page allocation failed.\r\n");
        return false;
    }

    uint16_t config_length = 0;
    if (!xhci_usb_read_configuration(slot, configuration, 4096U,
                                     &config_length)) {
        serial_print("USB MSC: Could not read configuration descriptor.\r\n");
        return false;
    }

    usb_msc_device_t *device = &msc_devices[msc_count];
    device->slot = slot;
    if (!parse_storage_interface(configuration, config_length,
                                 &device->interface_number,
                                 &device->configuration_value,
                                 &device->endpoint_in,
                                 &device->max_packet_in,
                                 &device->endpoint_out,
                                 &device->max_packet_out)) {
        serial_print("USB MSC: No SCSI/Bulk-Only interface with bulk IN and OUT endpoints.\r\n");
        return false;
    }

    serial_print("USB MSC: SCSI transparent / Bulk-Only interface found.\r\n");

    if (!xhci_usb_control_transfer(slot, 0x00U, 9U,
                                   device->configuration_value, 0,
                                   0, 0, false)) {
        serial_print("USB MSC: SET_CONFIGURATION failed.\r\n");
        return false;
    }

    (void)msc_bulk_only_reset(device);
    uint8_t max_lun = 0;
    (void)xhci_usb_control_transfer(slot, 0xA1U, 0xFEU, 0,
                                    device->interface_number,
                                    &max_lun, 1U, true);
    if (max_lun != 0) {
        serial_print("USB MSC: Only LUN 0 is supported by this driver.\r\n");
    }

    if (!xhci_bulk_configure(slot, device->endpoint_in,
                             device->max_packet_in,
                             device->endpoint_out,
                             device->max_packet_out)) {
        serial_print("USB MSC: Bulk endpoint configuration failed.\r\n");
        return false;
    }

    device->command_buffer = (uint8_t *)msc_dma_alloc(&device->command_physical);
    device->data_buffer = (uint8_t *)msc_dma_alloc(&device->data_physical);
    if (!device->command_buffer || !device->data_buffer) {
        serial_print("USB MSC: DMA buffer allocation failed.\r\n");
        return false;
    }
    device->next_tag = 0;
    device->active = 1;

    uint8_t inquiry_cdb[6] = { SCSI_INQUIRY, 0, 0, 0, 36, 0 };
    uint32_t inquiry_actual = 0;
    if (msc_scsi_command(device, inquiry_cdb, sizeof(inquiry_cdb),
                         1, 36U, device->data_physical,
                         &inquiry_actual) != 0 || inquiry_actual < 36U) {
        serial_print("USB MSC: INQUIRY failed; disk not registered.\r\n");
        device->active = 0;
        return false;
    }

    /* Check readiness first. Only issue START STOP UNIT when the medium
       reports not-ready, as many flash devices do not need that command. */
    uint8_t start_cdb[6] = { 0x1BU, 0, 0, 0, 1, 0 };
    uint8_t ready_cdb[6] = { SCSI_TEST_UNIT_READY, 0, 0, 0, 0, 0 };
    bool ready = msc_scsi_command(device, ready_cdb, sizeof(ready_cdb),
                                  0, 0, 0, 0) == 0;
    if (!ready) {
        (void)msc_scsi_command(device, start_cdb, sizeof(start_cdb),
                               0, 0, 0, 0);
        for (unsigned attempt = 0; attempt < 3; attempt++) {
            if (msc_scsi_command(device, ready_cdb, sizeof(ready_cdb),
                                 0, 0, 0, 0) == 0) {
                ready = true;
                break;
            }
        }
    }
    if (!ready)
        serial_print("USB MSC: TEST UNIT READY did not succeed; trying capacity command.\r\n");

    uint8_t capacity_cdb[10] = { SCSI_READ_CAPACITY10, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
    uint32_t capacity_actual = 0;
    if (msc_scsi_command(device, capacity_cdb, sizeof(capacity_cdb),
                         1, 8U, device->data_physical,
                         &capacity_actual) != 0 || capacity_actual < 8U) {
        serial_print("USB MSC: READ CAPACITY failed.\r\n");
        device->active = 0;
        return false;
    }

    uint32_t last_lba = get_be32(&device->data_buffer[0]);
    device->sector_size = get_be32(&device->data_buffer[4]);
    if (last_lba == 0xFFFFFFFFU || device->sector_size != BLOCK_SECTOR_SIZE) {
        serial_print("USB MSC: Unsupported disk capacity or sector size.\r\n");
        device->active = 0;
        return false;
    }
    device->sectors = (uint64_t)last_lba + 1ULL;
    copy_inquiry_text(device->vendor, sizeof(device->vendor),
                      &device->data_buffer[8], 8U);
    copy_inquiry_text(device->product, sizeof(device->product),
                      &device->data_buffer[16], 16U);
    copy_inquiry_text(device->revision, sizeof(device->revision),
                      &device->data_buffer[32], 4U);

    block_device_t block = {0};
    block.name[0] = 's';
    block.name[1] = 'd';
    block.name[2] = (char)('a' + msc_count);
    block.name[3] = '\0';
    block.sector_count = device->sectors;
    block.sector_size = device->sector_size;
    block.context = device;
    block.read = msc_block_read;
    block.write = msc_block_write;
    block.flags = BLOCK_DEVICE_FLAG_USB | BLOCK_DEVICE_FLAG_REMOVABLE |
                  BLOCK_DEVICE_FLAG_WRITABLE;
    /* Do not let Windows formatting tools overwrite real removable media by
       default. QEMU's virtual USB test disk is explicitly recognized as the
       disposable development target. */
    if (text_contains_ci(device->vendor, "QEMU") ||
        text_contains_ci(device->product, "QEMU") ||
        text_contains_ci(device->product, "VIRTUAL"))
        block.flags |= BLOCK_DEVICE_FLAG_TEST_MEDIA;
    for (size_t i = 0; i < sizeof(block.vendor); ++i)
        block.vendor[i] = device->vendor[i];
    for (size_t i = 0; i < sizeof(block.product); ++i)
        block.product[i] = device->product[i];
    for (size_t i = 0; i < sizeof(block.revision); ++i)
        block.revision[i] = device->revision[i];
    block.present = 1;

    serial_print("USB MSC: INQUIRY vendor=");
    serial_print(device->vendor);
    serial_print(" product=");
    serial_print(device->product);
    serial_print("\r\n");

    int index = block_register_device(&block);
    if (index < 0) {
        serial_print("USB MSC: Block device registration failed.\r\n");
        device->active = 0;
        return false;
    }
    device->registered = 1;
    msc_count++;

    int found = block_scan_partitions((unsigned)index);
    if (found <= 0) {
        serial_print("USB MSC: No supported MBR partition found.\r\n");
        return true;
    }

    bool mounted = false;
    for (unsigned i = 0; i < block_partition_count(); i++) {
        block_partition_t *partition = block_get_partition(i);
        if (!partition)
            continue;
        /* MBR type 0x07 and GPT Microsoft Basic Data commonly contain NTFS.
         * Probe NTFS first for those partitions; all probes are read-only. */
        if (partition->partition_type == 0x07U) {
            if (ntfs_mount(partition, NTFS_MOUNT_PATH) == 0) {
                mounted = true;
                break;
            }
            if (fat32_mount(partition, FAT32_MOUNT_PATH) == 0) {
                mounted = true;
                break;
            }
        } else {
            if (fat32_mount(partition, FAT32_MOUNT_PATH) == 0) {
                mounted = true;
                break;
            }
            if (ntfs_mount(partition, NTFS_MOUNT_PATH) == 0) {
                mounted = true;
                break;
            }
        }
    }
    if (!mounted)
        serial_print("USB MSC: No supported FAT32 or NTFS volume could be mounted at /mnt/usb.\r\n");

    return true;
}
