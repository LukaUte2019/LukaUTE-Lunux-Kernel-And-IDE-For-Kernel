#include "block.h"
#include "serial.h"

static block_device_t devices[BLOCK_MAX_DEVICES];
static block_partition_t partitions[BLOCK_MAX_PARTITIONS];
static unsigned device_count;
static unsigned partition_count;

static void copy_string(char *dst, const char *src, size_t capacity)
{
    size_t i = 0;
    if (!dst || capacity == 0)
        return;
    while (src && src[i] && i + 1 < capacity) {
        dst[i] = src[i];
        i++;
    }
    dst[i] = '\0';
}

static int strings_equal(const char *a, const char *b)
{
    size_t i = 0;
    if (!a || !b)
        return 0;
    while (a[i] && b[i] && a[i] == b[i])
        i++;
    return a[i] == b[i];
}

static uint16_t read_le16(const uint8_t *p)
{
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static uint32_t read_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void print_u32(uint32_t value)
{
    char digits[11];
    unsigned count = 0;
    if (value == 0) {
        serial_print("0");
        return;
    }
    while (value && count < sizeof(digits)) {
        digits[count++] = (char)('0' + value % 10U);
        value /= 10U;
    }
    while (count) {
        char out[2] = { digits[--count], '\0' };
        serial_print(out);
    }
}

void block_init(void)
{
    for (unsigned i = 0; i < BLOCK_MAX_DEVICES; i++) {
        devices[i].present = 0;
        devices[i].context = 0;
        devices[i].read = 0;
        devices[i].write = 0;
        devices[i].sector_count = 0;
    }
    for (unsigned i = 0; i < BLOCK_MAX_PARTITIONS; i++)
        partitions[i].present = 0;
    device_count = 0;
    partition_count = 0;
}

int block_register_device(const block_device_t *device)
{
    if (!device || !device->name[0] || !device->read ||
        device->sector_count == 0 || device->sector_size != BLOCK_SECTOR_SIZE)
        return -1;

    for (unsigned i = 0; i < device_count; i++) {
        if (devices[i].present && strings_equal(devices[i].name, device->name))
            return -1;
    }
    if (device_count >= BLOCK_MAX_DEVICES)
        return -1;

    block_device_t *dst = &devices[device_count];
    copy_string(dst->name, device->name, sizeof(dst->name));
    dst->sector_count = device->sector_count;
    dst->sector_size = device->sector_size;
    dst->context = device->context;
    dst->read = device->read;
    dst->write = device->write;
    dst->present = 1;

    serial_print("BLOCK: Registered /dev/");
    serial_print(dst->name);
    serial_print(" (");
    print_u32((uint32_t)(dst->sector_count > 0xFFFFFFFFULL ?
                         0xFFFFFFFFU : dst->sector_count));
    serial_print(" sectors).\r\n");
    return (int)device_count++;
}

block_device_t *block_get_device(unsigned index)
{
    if (index >= device_count || !devices[index].present)
        return 0;
    return &devices[index];
}

block_device_t *block_find_device(const char *name)
{
    for (unsigned i = 0; i < device_count; i++)
        if (devices[i].present && strings_equal(devices[i].name, name))
            return &devices[i];
    return 0;
}

static int add_partition(block_device_t *device, unsigned number,
                         uint8_t type, uint64_t first, uint64_t count)
{
    if (!device || count == 0 || first >= device->sector_count ||
        count > device->sector_count - first ||
        partition_count >= BLOCK_MAX_PARTITIONS)
        return -1;

    block_partition_t *p = &partitions[partition_count];
    copy_string(p->name, device->name, sizeof(p->name));
    size_t n = 0;
    while (p->name[n] && n + 2 < sizeof(p->name))
        n++;
    p->name[n++] = (char)('0' + (number % 10U));
    p->name[n] = '\0';
    p->device = device;
    p->first_lba = first;
    p->sector_count = count;
    p->partition_type = type;
    p->present = 1;
    partition_count++;

    serial_print("BLOCK: Partition /dev/");
    serial_print(p->name);
    serial_print(" start LBA=");
    print_u32((uint32_t)first);
    serial_print(" sectors=");
    print_u32((uint32_t)(count > 0xFFFFFFFFULL ? 0xFFFFFFFFU : count));
    serial_print(" type=0x");
    {
        static const char hex[] = "0123456789ABCDEF";
        char out[2] = { hex[type >> 4], '\0' };
        serial_print(out);
        out[0] = hex[type & 0x0F];
        serial_print(out);
    }
    serial_print("\r\n");
    return 0;
}

int block_scan_partitions(unsigned device_index)
{
    block_device_t *device = block_get_device(device_index);
    uint8_t sector[BLOCK_SECTOR_SIZE];
    if (!device || block_read(device, 0, 1, sector) != 0)
        return -1;

    if (sector[510] != 0x55 || sector[511] != 0xAA) {
        serial_print("BLOCK: No MBR signature on /dev/");
        serial_print(device->name);
        serial_print(".\r\n");
        return -1;
    }

    unsigned before = partition_count;

    /* A FAT32 superfloppy has a BPB at LBA 0 instead of a partition table. */
    if (read_le16(&sector[11]) == BLOCK_SECTOR_SIZE &&
        sector[13] != 0 && read_le16(&sector[14]) != 0 &&
        sector[16] != 0 && read_le16(&sector[17]) == 0 &&
        read_le16(&sector[22]) == 0 && read_le32(&sector[36]) != 0) {
        return add_partition(device, 1, 0, 0, device->sector_count) == 0 ? 1 : -1;
    }

    for (unsigned i = 0; i < 4; i++) {
        const uint8_t *entry = &sector[446 + i * 16];
        uint8_t type = entry[4];
        uint32_t first = read_le32(&entry[8]);
        uint32_t count = read_le32(&entry[12]);
        if (type == 0 || count == 0)
            continue;
        /* 0xEE is a protective GPT entry; GPT parsing is not enabled yet. */
        if (type == 0xEE) {
            serial_print("BLOCK: Protective GPT MBR found; GPT partitions are not supported yet.\r\n");
            continue;
        }
        (void)add_partition(device, i + 1, type, first, count);
    }

    /* Also allow a FAT volume formatted directly on the whole USB device. */
    if (partition_count == before &&
        read_le16(&sector[11]) == BLOCK_SECTOR_SIZE &&
        sector[13] != 0 && read_le16(&sector[14]) != 0 &&
        sector[16] != 0 && read_le16(&sector[17]) == 0 &&
        read_le16(&sector[22]) == 0 && read_le32(&sector[36]) != 0) {
        (void)add_partition(device, 1, 0, 0, device->sector_count);
    }

    return (int)(partition_count - before);
}

unsigned block_partition_count(void)
{
    return partition_count;
}

block_partition_t *block_get_partition(unsigned index)
{
    if (index >= partition_count || !partitions[index].present)
        return 0;
    return &partitions[index];
}

block_partition_t *block_find_partition(const char *name)
{
    for (unsigned i = 0; i < partition_count; i++)
        if (partitions[i].present && strings_equal(partitions[i].name, name))
            return &partitions[i];
    return 0;
}

int block_read(block_device_t *device, uint64_t lba,
               uint32_t count, void *buffer)
{
    if (!device || !device->present || !device->read || !buffer || count == 0 ||
        lba >= device->sector_count || count > device->sector_count - lba)
        return -1;
    return device->read(device->context, lba, count, buffer);
}

int block_write(block_device_t *device, uint64_t lba,
                uint32_t count, const void *buffer)
{
    if (!device || !device->present || !device->write || !buffer || count == 0 ||
        lba >= device->sector_count || count > device->sector_count - lba)
        return -1;
    return device->write(device->context, lba, count, buffer);
}


block_device_t *block_find_device_path(const char *path)
{
    if (!path || path[0] != '/' || path[1] != 'd' ||
        path[2] != 'e' || path[3] != 'v' || path[4] != '/')
        return 0;
    return block_find_device(path + 5);
}

block_partition_t *block_find_partition_path(const char *path)
{
    if (!path || path[0] != '/' || path[1] != 'd' ||
        path[2] != 'e' || path[3] != 'v' || path[4] != '/')
        return 0;
    return block_find_partition(path + 5);
}

int block_read_path(const char *path, uint64_t lba,
                    uint32_t count, void *buffer)
{
    block_partition_t *partition = block_find_partition_path(path);
    if (partition) {
        if (lba >= partition->sector_count ||
            count > partition->sector_count - lba)
            return -1;
        return block_read(partition->device,
                          partition->first_lba + lba, count, buffer);
    }
    return block_read(block_find_device_path(path), lba, count, buffer);
}

int block_write_path(const char *path, uint64_t lba,
                     uint32_t count, const void *buffer)
{
    block_partition_t *partition = block_find_partition_path(path);
    if (partition) {
        if (lba >= partition->sector_count ||
            count > partition->sector_count - lba)
            return -1;
        return block_write(partition->device,
                           partition->first_lba + lba, count, buffer);
    }
    return block_write(block_find_device_path(path), lba, count, buffer);
}

int block_list_paths(block_list_callback callback)
{
    if (!callback)
        return -1;
    char path[24];
    for (unsigned i = 0; i < device_count; i++) {
        if (!devices[i].present)
            continue;
        copy_string(path, "/dev/", sizeof(path));
        size_t n = 5;
        for (size_t j = 0; devices[i].name[j] && n + 1 < sizeof(path); j++)
            path[n++] = devices[i].name[j];
        path[n] = '\0';
        callback(path, 0);
    }
    for (unsigned i = 0; i < partition_count; i++) {
        if (!partitions[i].present)
            continue;
        copy_string(path, "/dev/", sizeof(path));
        size_t n = 5;
        for (size_t j = 0; partitions[i].name[j] && n + 1 < sizeof(path); j++)
            path[n++] = partitions[i].name[j];
        path[n] = '\0';
        callback(path, 1);
    }
    return 0;
}
