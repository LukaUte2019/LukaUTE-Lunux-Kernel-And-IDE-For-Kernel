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

static void print_u32(uint32_t value);
static int add_partition(block_device_t *device, unsigned number,
                         uint8_t type, uint64_t first, uint64_t count);

static uint64_t read_le64(const uint8_t *p)
{
    return (uint64_t)read_le32(p) | ((uint64_t)read_le32(p + 4) << 32);
}

static uint32_t crc32_update(uint32_t crc, const uint8_t *data, size_t length)
{
    for (size_t i = 0; i < length; ++i) {
        crc ^= data[i];
        for (unsigned bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ (0xEDB88320U & (uint32_t)-(int32_t)(crc & 1U));
    }
    return crc;
}

static uint32_t crc32_buffer(const uint8_t *data, size_t length)
{
    return crc32_update(0xFFFFFFFFU, data, length) ^ 0xFFFFFFFFU;
}

static int guid_is_basic_data(const uint8_t *guid)
{
    static const uint8_t basic_data_guid[16] = {
        0xA2, 0xA0, 0xD0, 0xEB, 0xE5, 0xB9, 0x33, 0x44,
        0x87, 0xC0, 0x68, 0xB6, 0xB7, 0x26, 0x99, 0xC7
    };
    for (unsigned i = 0; i < 16; ++i)
        if (guid[i] != basic_data_guid[i]) return 0;
    return 1;
}

static int block_scan_gpt(block_device_t *device, unsigned before)
{
    uint8_t header[BLOCK_SECTOR_SIZE];
    if (!device || device->sector_count < 2 ||
        block_read(device, 1, 1, header) != 0 ||
        header[0] != 'E' || header[1] != 'F' || header[2] != 'I' ||
        header[3] != ' ' || header[4] != 'P' || header[5] != 'A' ||
        header[6] != 'R' || header[7] != 'T')
        return -1;

    uint32_t header_size = read_le32(&header[12]);
    uint32_t stored_header_crc = read_le32(&header[16]);
    uint64_t current_lba = read_le64(&header[24]);
    uint64_t first_usable = read_le64(&header[40]);
    uint64_t last_usable = read_le64(&header[48]);
    uint64_t entries_lba = read_le64(&header[72]);
    uint32_t entry_count = read_le32(&header[80]);
    uint32_t entry_size = read_le32(&header[84]);
    uint32_t stored_entries_crc = read_le32(&header[88]);
    if (header_size < 92U || header_size > BLOCK_SECTOR_SIZE ||
        current_lba != 1U || first_usable > last_usable ||
        last_usable >= device->sector_count ||
        entries_lba >= device->sector_count || entry_count == 0 ||
        entry_count > 4096U || entry_size < 128U || entry_size > 512U ||
        (entry_size & 7U) || (BLOCK_SECTOR_SIZE % entry_size) != 0)
        return -1;

    uint8_t header_copy[BLOCK_SECTOR_SIZE];
    for (unsigned i = 0; i < BLOCK_SECTOR_SIZE; ++i) header_copy[i] = header[i];
    for (unsigned i = 16; i < 20; ++i) header_copy[i] = 0;
    if (crc32_buffer(header_copy, header_size) != stored_header_crc) {
        serial_print("BLOCK: GPT header CRC mismatch.\r\n");
        return -1;
    }

    uint64_t array_bytes = (uint64_t)entry_count * entry_size;
    uint64_t array_sectors = (array_bytes + BLOCK_SECTOR_SIZE - 1U) / BLOCK_SECTOR_SIZE;
    if (array_sectors > device->sector_count - entries_lba ||
        entries_lba + array_sectors > first_usable)
        return -1;

    /* Verify the complete partition-entry array before trusting any LBA. */
    uint32_t crc = 0xFFFFFFFFU;
    uint8_t sector[BLOCK_SECTOR_SIZE];
    uint64_t remaining = array_bytes;
    for (uint64_t i = 0; i < array_sectors; ++i) {
        if (block_read(device, entries_lba + i, 1, sector) != 0)
            return -1;
        size_t amount = remaining > BLOCK_SECTOR_SIZE ? BLOCK_SECTOR_SIZE : (size_t)remaining;
        crc = crc32_update(crc, sector, amount);
        remaining -= amount;
    }
    crc ^= 0xFFFFFFFFU;
    if (crc != stored_entries_crc) {
        serial_print("BLOCK: GPT partition-array CRC mismatch.\r\n");
        return -1;
    }

    unsigned per_sector = BLOCK_SECTOR_SIZE / entry_size;
    uint64_t entry_index = 0;
    for (uint64_t sec = 0; sec < array_sectors && entry_index < entry_count; ++sec) {
        if (block_read(device, entries_lba + sec, 1, sector) != 0)
            return -1;
        for (unsigned slot = 0; slot < per_sector && entry_index < entry_count;
             ++slot, ++entry_index) {
            const uint8_t *entry = sector + slot * entry_size;
            int empty = 1;
            for (unsigned g = 0; g < 16; ++g) if (entry[g]) { empty = 0; break; }
            if (empty || !guid_is_basic_data(entry)) continue;
            uint64_t first = read_le64(entry + 32);
            uint64_t last = read_le64(entry + 40);
            if (last < first || first < first_usable || last > last_usable)
                continue;
            if (add_partition(device, (unsigned)(entry_index + 1U), 0x07U,
                              first, last - first + 1U) != 0)
                break;
        }
    }
    unsigned added = partition_count - before;
    serial_print("BLOCK: GPT scan added ");
    print_u32(added);
    serial_print(" Microsoft Basic Data partition(s).\r\n");
    return (int)added;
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
        devices[i].flags = 0;
        devices[i].vendor[0] = '\0';
        devices[i].product[0] = '\0';
        devices[i].revision[0] = '\0';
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
    dst->flags = device->flags;
    copy_string(dst->vendor, device->vendor, sizeof(dst->vendor));
    copy_string(dst->product, device->product, sizeof(dst->product));
    copy_string(dst->revision, device->revision, sizeof(dst->revision));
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
    char digits[10];
    unsigned digit_count = 0;
    do {
        digits[digit_count++] = (char)('0' + (number % 10U));
        number /= 10U;
    } while (number && digit_count < sizeof(digits));
    while (digit_count && n + 1U < sizeof(p->name))
        p->name[n++] = digits[--digit_count];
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

    /* NTFS can also occupy a whole device without an MBR/GPT partition entry. */
    static const char ntfs_oem[] = "NTFS    ";
    int is_ntfs_bpb = 1;
    for (unsigned i = 0; i < 8; ++i)
        if (sector[3 + i] != (uint8_t)ntfs_oem[i]) is_ntfs_bpb = 0;
    uint8_t ntfs_spc = sector[13];
    uint64_t ntfs_total = read_le64(&sector[40]);
    if (is_ntfs_bpb && read_le16(&sector[11]) == BLOCK_SECTOR_SIZE &&
        ntfs_spc && !(ntfs_spc & (ntfs_spc - 1U)) &&
        ntfs_total && ntfs_total <= device->sector_count &&
        sector[510] == 0x55 && sector[511] == 0xAA) {
        return add_partition(device, 1, 0x07U, 0, ntfs_total) == 0 ? 1 : -1;
    }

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
            serial_print("BLOCK: Protective GPT MBR found; scanning GPT partition table.\r\n");
            return block_scan_gpt(device, before);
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
