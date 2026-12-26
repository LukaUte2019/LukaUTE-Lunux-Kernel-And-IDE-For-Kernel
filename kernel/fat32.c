#include "fat32.h"
#include "serial.h"

#define FAT32_MAX_PATH 128
#define FAT32_MAX_NAME 256
#define FAT32_MAX_CLUSTERS_WALK 262144U

/* USB MSC currently stages up to 8 sectors (4 KiB) per SCSI READ(10).
 * Cache four independent windows so FAT metadata, directory entries and
 * sequential file data do not evict one another on every lookup. */
#define FAT32_CACHE_SECTORS 8U
#define FAT32_CACHE_SLOTS   4U
#define FAT32_CACHE_BYTES   (FAT32_CACHE_SECTORS * 512U)

#define FAT_ATTR_READ_ONLY 0x01U
#define FAT_ATTR_HIDDEN    0x02U
#define FAT_ATTR_SYSTEM    0x04U
#define FAT_ATTR_VOLUME    0x08U
#define FAT_ATTR_DIRECTORY 0x10U
#define FAT_ATTR_LFN       0x0FU

static struct {
    block_partition_t *partition;
    char mount_path[FAT32_MAX_PATH];
    uint32_t bytes_per_sector;
    uint32_t sectors_per_cluster;
    uint32_t reserved_sectors;
    uint32_t fat_count;
    uint32_t sectors_per_fat;
    uint32_t total_sectors;
    uint32_t root_cluster;
    uint32_t first_data_sector;
    uint32_t cluster_count;
    int mounted;
} fs;

typedef struct {
    uint32_t first_sector;
    uint32_t sector_count;
    uint32_t age;
    int valid;
    uint8_t data[FAT32_CACHE_BYTES];
} fat32_cache_entry_t;

static fat32_cache_entry_t sector_cache[FAT32_CACHE_SLOTS];
static uint32_t sector_cache_clock;

typedef struct {
    char name[FAT32_MAX_NAME];
    uint32_t first_cluster;
    uint32_t size;
    uint8_t attributes;
} fat_entry_t;

static uint16_t le16(const uint8_t *p)
{
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static uint32_t le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void copy_string(char *dst, const char *src, size_t cap)
{
    size_t i = 0;
    if (cap == 0)
        return;
    while (src && src[i] && i + 1 < cap) {
        dst[i] = src[i];
        i++;
    }
    dst[i] = '\0';
}

static size_t string_length(const char *s)
{
    size_t n = 0;
    while (s && s[n])
        n++;
    return n;
}

static int equal_case_insensitive(const char *a, const char *b)
{
    size_t i = 0;
    while (a && b && a[i] && b[i]) {
        char x = a[i];
        char y = b[i];
        if (x >= 'A' && x <= 'Z') x = (char)(x + ('a' - 'A'));
        if (y >= 'A' && y <= 'Z') y = (char)(y + ('a' - 'A'));
        if (x != y)
            return 0;
        i++;
    }
    return a && b && a[i] == b[i];
}

static void print_u32(uint32_t value)
{
    char digits[11];
    unsigned n = 0;
    if (value == 0) {
        serial_print("0");
        return;
    }
    while (value && n < sizeof(digits)) {
        digits[n++] = (char)('0' + value % 10U);
        value /= 10U;
    }
    while (n) {
        char out[2] = { digits[--n], '\0' };
        serial_print(out);
    }
}

static void sector_cache_invalidate(void)
{
    for (unsigned i = 0; i < FAT32_CACHE_SLOTS; ++i) {
        sector_cache[i].valid = 0;
        sector_cache[i].sector_count = 0;
        sector_cache[i].age = 0;
    }
    sector_cache_clock = 1;
}

static int read_volume_sector(uint32_t relative_lba, uint8_t *buffer)
{
    if (!fs.partition || !buffer || relative_lba >= fs.total_sectors)
        return -1;

    /* Fast path: satisfy single-sector metadata/data reads from the cache.
     * An aligned 8-sector fill maps directly to one MSC READ(10) command. */
    for (unsigned i = 0; i < FAT32_CACHE_SLOTS; ++i) {
        fat32_cache_entry_t *entry = &sector_cache[i];
        if (entry->valid && relative_lba >= entry->first_sector &&
            relative_lba - entry->first_sector < entry->sector_count) {
            const uint8_t *source = entry->data +
                (size_t)(relative_lba - entry->first_sector) * 512U;
            for (unsigned b = 0; b < 512U; ++b)
                buffer[b] = source[b];
            entry->age = ++sector_cache_clock;
            return 0;
        }
    }

    /* Choose an invalid slot first, otherwise evict the least-recently-used
     * window. A cache miss reads several contiguous sectors at once. */
    unsigned victim = 0;
    for (unsigned i = 0; i < FAT32_CACHE_SLOTS; ++i) {
        if (!sector_cache[i].valid) {
            victim = i;
            break;
        }
        if (sector_cache[i].age < sector_cache[victim].age)
            victim = i;
    }

    uint32_t first = relative_lba & ~(FAT32_CACHE_SECTORS - 1U);
    uint32_t count = fs.total_sectors - first;
    if (count > FAT32_CACHE_SECTORS)
        count = FAT32_CACHE_SECTORS;
    if (count == 0 || count > FAT32_CACHE_SECTORS)
        return -1;

    fat32_cache_entry_t *entry = &sector_cache[victim];
    entry->valid = 0; /* Do not expose stale contents after a failed read. */
    if (block_read(fs.partition->device,
                   fs.partition->first_lba + first, count,
                   entry->data) != 0)
        return -1;

    entry->first_sector = first;
    entry->sector_count = count;
    entry->age = ++sector_cache_clock;
    entry->valid = 1;

    uint32_t index = relative_lba - first;
    if (index >= count)
        return -1;
    const uint8_t *source = entry->data + (size_t)index * 512U;
    for (unsigned b = 0; b < 512U; ++b)
        buffer[b] = source[b];
    return 0;
}

static uint32_t cluster_to_sector(uint32_t cluster)
{
    return fs.first_data_sector + (cluster - 2U) * fs.sectors_per_cluster;
}

static int valid_cluster(uint32_t cluster)
{
    return cluster >= 2U && cluster < fs.cluster_count + 2U;
}

static int fat_next_cluster(uint32_t cluster, uint32_t *next)
{
    uint8_t sector[512];
    uint32_t byte_offset = cluster * 4U;
    uint32_t fat_sector = fs.reserved_sectors + byte_offset / 512U;
    uint32_t offset = byte_offset % 512U;
    if (read_volume_sector(fat_sector, sector) != 0)
        return -1;
    *next = le32(&sector[offset]) & 0x0FFFFFFFU;
    return 0;
}

static int cluster_is_eoc(uint32_t cluster)
{
    return cluster >= 0x0FFFFFF8U;
}

static void lfn_store_chars(char *name, uint8_t ordinal,
                            const uint8_t *entry)
{
    static const uint8_t offsets[13] = {
        1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30
    };
    if (ordinal == 0 || ordinal > 20)
        return;
    size_t base = (size_t)(ordinal - 1U) * 13U;
    for (unsigned i = 0; i < 13; i++) {
        uint16_t ch = le16(&entry[offsets[i]]);
        size_t position = base + i;
        if (position >= FAT32_MAX_NAME - 1U ||
            ch == 0x0000U || ch == 0xFFFFU)
            continue;
        name[position] = (ch < 0x80U) ? (char)ch : '?';
    }
}

static void short_name_to_string(const uint8_t *entry, char *out, size_t cap)
{
    size_t n = 0;
    unsigned base_len = 8;
    unsigned ext_len = 3;
    while (base_len && entry[base_len - 1] == ' ')
        base_len--;
    while (ext_len && entry[8 + ext_len - 1] == ' ')
        ext_len--;
    if (entry[0] == 0x05)
        out[n++] = (char)0xE5;
    else if (entry[0] != ' ' && n + 1 < cap)
        out[n++] = (char)entry[0];
    for (unsigned i = 1; i < base_len && n + 1 < cap; i++)
        out[n++] = (char)entry[i];
    if (ext_len && n + 1 < cap)
        out[n++] = '.';
    for (unsigned i = 0; i < ext_len && n + 1 < cap; i++)
        out[n++] = (char)entry[8 + i];
    out[n] = '\0';
}

static int find_in_directory(uint32_t directory_cluster,
                             const char *wanted, fat_entry_t *result)
{
    uint32_t cluster = directory_cluster;
    uint8_t sector[512];
    char long_name[FAT32_MAX_NAME];
    for (size_t i = 0; i < sizeof(long_name); i++)
        long_name[i] = '\0';

    for (uint32_t walked = 0; walked < FAT32_MAX_CLUSTERS_WALK; walked++) {
        if (!valid_cluster(cluster))
            return -1;
        uint32_t first_sector = cluster_to_sector(cluster);
        for (uint32_t s = 0; s < fs.sectors_per_cluster; s++) {
            if (read_volume_sector(first_sector + s, sector) != 0)
                return -1;
            for (unsigned offset = 0; offset < 512; offset += 32) {
                const uint8_t *entry = &sector[offset];
                if (entry[0] == 0x00)
                    return -1;
                if (entry[0] == 0xE5) {
                    for (size_t k = 0; k < sizeof(long_name); k++)
                        long_name[k] = '\0';
                    continue;
                }
                if (entry[11] == FAT_ATTR_LFN) {
                    uint8_t ordinal = entry[0] & 0x1FU;
                    if (entry[0] & 0x40U) {
                        for (size_t k = 0; k < sizeof(long_name); k++)
                            long_name[k] = '\0';
                    }
                    lfn_store_chars(long_name, ordinal, entry);
                    continue;
                }
                if (entry[11] & FAT_ATTR_VOLUME)
                    continue;

                char short_name[16];
                short_name_to_string(entry, short_name, sizeof(short_name));
                const char *candidate = long_name[0] ? long_name : short_name;
                if (equal_case_insensitive(candidate, wanted)) {
                    copy_string(result->name, candidate, sizeof(result->name));
                    result->attributes = entry[11];
                    result->first_cluster =
                        ((uint32_t)le16(&entry[20]) << 16) |
                        le16(&entry[26]);
                    result->size = le32(&entry[28]);
                    return 0;
                }
                for (size_t k = 0; k < sizeof(long_name); k++)
                    long_name[k] = '\0';
            }
        }
        uint32_t next = 0;
        if (fat_next_cluster(cluster, &next) != 0 || cluster_is_eoc(next))
            return -1;
        if (next == 0x0FFFFFF7U || !valid_cluster(next))
            return -1;
        cluster = next;
    }
    return -1;
}

static int resolve_path(const char *path, fat_entry_t *entry, int *is_root)
{
    if (!fs.mounted || !path || !fat32_path_is_mounted(path))
        return -1;

    size_t mount_len = string_length(fs.mount_path);
    const char *relative = path + mount_len;
    while (*relative == '/')
        relative++;

    if (!*relative) {
        if (entry) {
            copy_string(entry->name, fs.mount_path, sizeof(entry->name));
            entry->first_cluster = fs.root_cluster;
            entry->size = 0;
            entry->attributes = FAT_ATTR_DIRECTORY;
        }
        if (is_root) *is_root = 1;
        return 0;
    }
    if (is_root) *is_root = 0;

    uint32_t current_cluster = fs.root_cluster;
    const char *cursor = relative;
    fat_entry_t found;

    while (*cursor) {
        char component[FAT32_MAX_NAME];
        size_t n = 0;
        while (*cursor && *cursor != '/') {
            if (n + 1 < sizeof(component))
                component[n++] = *cursor;
            cursor++;
        }
        component[n] = '\0';
        while (*cursor == '/') cursor++;
        if (!n || find_in_directory(current_cluster, component, &found) != 0)
            return -1;
        if (*cursor && !(found.attributes & FAT_ATTR_DIRECTORY))
            return -1;
        current_cluster = found.first_cluster;
    }

    if (entry)
        *entry = found;
    return 0;
}

int fat32_mount(block_partition_t *partition, const char *mount_path)
{
    if (fs.mounted)
        return -1;
    uint8_t boot[512];
    if (!partition || !partition->present || !mount_path ||
        mount_path[0] != '/' ||
        block_read(partition->device, partition->first_lba, 1, boot) != 0)
        return -1;

    uint16_t bytes_per_sector = le16(&boot[11]);
    uint8_t sectors_per_cluster = boot[13];
    uint16_t reserved = le16(&boot[14]);
    uint8_t fats = boot[16];
    uint16_t root_entries = le16(&boot[17]);
    uint16_t total16 = le16(&boot[19]);
    uint16_t fat16 = le16(&boot[22]);
    uint32_t total32 = le32(&boot[32]);
    uint32_t fat32 = le32(&boot[36]);
    uint32_t root_cluster = le32(&boot[44]) & 0x0FFFFFFFU;
    uint32_t total = total16 ? total16 : total32;

    if (boot[510] != 0x55 || boot[511] != 0xAA ||
        bytes_per_sector != 512 || sectors_per_cluster == 0 ||
        (sectors_per_cluster & (sectors_per_cluster - 1U)) != 0 ||
        reserved == 0 || fats == 0 || root_entries != 0 ||
        fat16 != 0 || fat32 == 0 || total == 0 ||
        total > partition->sector_count || root_cluster < 2 ||
        root_cluster >= 0x0FFFFFF8U) {
        serial_print("FAT32: Partition is not a supported FAT32 volume.\r\n");
        return -1;
    }

    uint64_t fat_area = (uint64_t)fats * fat32;
    uint64_t first_data = (uint64_t)reserved + fat_area;
    if (first_data >= total || fat32 > total ||
        (total - first_data) / sectors_per_cluster < 1U)
        return -1;

    uint32_t cluster_count = (uint32_t)((total - first_data) / sectors_per_cluster);
    uint64_t fat_entries = ((uint64_t)fat32 * 512U) / 4U;
    if (root_cluster >= cluster_count + 2U ||
        fat_entries < (uint64_t)cluster_count + 2U)
        return -1;

    fs.partition = partition;
    copy_string(fs.mount_path, mount_path, sizeof(fs.mount_path));
    fs.bytes_per_sector = bytes_per_sector;
    fs.sectors_per_cluster = sectors_per_cluster;
    fs.reserved_sectors = reserved;
    fs.fat_count = fats;
    fs.sectors_per_fat = fat32;
    fs.total_sectors = total;
    fs.root_cluster = root_cluster;
    fs.first_data_sector = (uint32_t)first_data;
    fs.cluster_count = cluster_count;
    sector_cache_invalidate();
    fs.mounted = 1;

    serial_print("FAT32: Mounted /dev/");
    serial_print(partition->name);
    serial_print(" at ");
    serial_print(fs.mount_path);
    serial_print(" (root cluster ");
    print_u32(root_cluster);
    serial_print(").\r\n");
    return 0;
}

int fat32_is_mounted(void)
{
    return fs.mounted;
}

int fat32_path_is_mounted(const char *path)
{
    if (!fs.mounted || !path)
        return 0;
    size_t n = string_length(fs.mount_path);
    for (size_t i = 0; i < n; i++)
        if (path[i] != fs.mount_path[i])
            return 0;
    return path[n] == '\0' || path[n] == '/';
}

int fat32_is_directory(const char *path)
{
    fat_entry_t entry;
    if (resolve_path(path, &entry, 0) != 0)
        return 0;
    return (entry.attributes & FAT_ATTR_DIRECTORY) != 0;
}

int fat32_list(const char *path, fat32_list_callback callback)
{
    fat_entry_t directory;
    if (!callback || resolve_path(path, &directory, 0) != 0 ||
        !(directory.attributes & FAT_ATTR_DIRECTORY))
        return -1;

    uint32_t cluster = directory.first_cluster;
    uint8_t sector[512];
    char long_name[FAT32_MAX_NAME];
    for (size_t i = 0; i < sizeof(long_name); i++)
        long_name[i] = '\0';

    for (uint32_t walked = 0; walked < FAT32_MAX_CLUSTERS_WALK; walked++) {
        if (!valid_cluster(cluster))
            return -1;
        uint32_t first_sector = cluster_to_sector(cluster);
        for (uint32_t s = 0; s < fs.sectors_per_cluster; s++) {
            if (read_volume_sector(first_sector + s, sector) != 0)
                return -1;
            for (unsigned offset = 0; offset < 512; offset += 32) {
                const uint8_t *raw = &sector[offset];
                if (raw[0] == 0x00)
                    return 0;
                if (raw[0] == 0xE5) {
                    for (size_t k = 0; k < sizeof(long_name); k++)
                        long_name[k] = '\0';
                    continue;
                }
                if (raw[11] == FAT_ATTR_LFN) {
                    uint8_t ordinal = raw[0] & 0x1FU;
                    if (raw[0] & 0x40U) {
                        for (size_t k = 0; k < sizeof(long_name); k++)
                            long_name[k] = '\0';
                    }
                    lfn_store_chars(long_name, ordinal, raw);
                    continue;
                }
                if ((raw[11] & FAT_ATTR_VOLUME) ||
                    (raw[0] == '.' && (raw[1] == ' ' || raw[1] == '.'))) {
                    for (size_t k = 0; k < sizeof(long_name); k++)
                        long_name[k] = '\0';
                    continue;
                }

                char short_name[16];
                short_name_to_string(raw, short_name, sizeof(short_name));
                const char *name = long_name[0] ? long_name : short_name;
                char full[FAT32_MAX_PATH];
                size_t plen = string_length(path);
                size_t n = 0;
                if (plen + 1 < sizeof(full)) {
                    for (; n < plen; n++) full[n] = path[n];
                    if (n == 0 || full[n - 1] != '/') full[n++] = '/';
                    for (size_t j = 0; name[j] && n + 1 < sizeof(full); j++)
                        full[n++] = name[j];
                    full[n] = '\0';
                    callback(full, (raw[11] & FAT_ATTR_DIRECTORY) != 0);
                }
                for (size_t k = 0; k < sizeof(long_name); k++)
                    long_name[k] = '\0';
            }
        }
        uint32_t next = 0;
        if (fat_next_cluster(cluster, &next) != 0 || cluster_is_eoc(next))
            return 0;
        if (next == 0x0FFFFFF7U || !valid_cluster(next))
            return -1;
        cluster = next;
    }
    return -1;
}

int fat32_read_file(const char *path, void *buffer,
                    size_t capacity, size_t *bytes_read)
{
    fat_entry_t file;
    if (!buffer || resolve_path(path, &file, 0) != 0 ||
        (file.attributes & FAT_ATTR_DIRECTORY) || file.size > capacity)
        return -1;

    uint8_t sector[512];
    uint32_t cluster = file.first_cluster;
    size_t remaining = file.size;
    size_t output = 0;
    uint32_t walked = 0;

    while (remaining) {
        if (!valid_cluster(cluster) || walked++ >= FAT32_MAX_CLUSTERS_WALK)
            return -1;
        uint32_t first_sector = cluster_to_sector(cluster);
        for (uint32_t s = 0; s < fs.sectors_per_cluster && remaining; s++) {
            if (read_volume_sector(first_sector + s, sector) != 0)
                return -1;
            size_t amount = remaining < 512U ? remaining : 512U;
            uint8_t *dst = (uint8_t *)buffer;
            for (size_t i = 0; i < amount; i++)
                dst[output + i] = sector[i];
            output += amount;
            remaining -= amount;
        }
        if (remaining) {
            uint32_t next = 0;
            if (fat_next_cluster(cluster, &next) != 0 ||
                cluster_is_eoc(next) || next == 0x0FFFFFF7U)
                return -1;
            cluster = next;
        }
    }
    if (bytes_read)
        *bytes_read = output;
    return 0;
}

int fat32_read_file_range(const char *path, uint64_t offset, void *buffer,
                          size_t length, size_t *bytes_read)
{
    if (bytes_read)
        *bytes_read = 0;

    fat_entry_t file;
    if ((!buffer && length) || resolve_path(path, &file, 0) != 0 ||
        (file.attributes & FAT_ATTR_DIRECTORY) ||
        offset > file.size || (uint64_t)length > (uint64_t)file.size - offset)
        return -1;

    if (bytes_read)
        *bytes_read = 0;
    if (length == 0)
        return 0;

    uint64_t cluster_bytes = (uint64_t)fs.sectors_per_cluster * 512U;
    uint64_t skip_clusters = offset / cluster_bytes;
    if (skip_clusters >= FAT32_MAX_CLUSTERS_WALK)
        return -1;

    uint32_t cluster = file.first_cluster;
    uint32_t walked = 0;

    for (uint64_t i = 0; i < skip_clusters; i++) {
        if (walked++ >= FAT32_MAX_CLUSTERS_WALK)
            return -1;
        uint32_t next = 0;
        if (!valid_cluster(cluster) ||
            fat_next_cluster(cluster, &next) != 0 ||
            cluster_is_eoc(next) || next == 0x0FFFFFF7U ||
            !valid_cluster(next))
            return -1;
        cluster = next;
    }

    uint64_t in_cluster = offset % cluster_bytes;
    size_t output = 0;
    uint8_t sector[512];

    while (output < length) {
        if (!valid_cluster(cluster))
            return -1;

        uint32_t first_sector = cluster_to_sector(cluster);
        uint32_t sector_index = (uint32_t)(in_cluster / 512U);
        uint32_t byte_index = (uint32_t)(in_cluster % 512U);

        while (sector_index < fs.sectors_per_cluster && output < length) {
            if (read_volume_sector(first_sector + sector_index, sector) != 0)
                return -1;

            size_t amount = 512U - byte_index;
            if (amount > length - output)
                amount = length - output;

            uint8_t *dst = (uint8_t *)buffer;
            for (size_t i = 0; i < amount; i++)
                dst[output + i] = sector[byte_index + i];

            output += amount;
            sector_index++;
            byte_index = 0;
        }

        in_cluster = 0;
        if (output < length) {
            uint32_t next = 0;
            if (walked++ >= FAT32_MAX_CLUSTERS_WALK ||
                fat_next_cluster(cluster, &next) != 0 ||
                cluster_is_eoc(next) || next == 0x0FFFFFF7U ||
                !valid_cluster(next))
                return -1;
            cluster = next;
        }
    }

    if (bytes_read)
        *bytes_read = output;
    return 0;
}

int fat32_get_file_size(const char *path, uint64_t *size)
{
    fat_entry_t entry;
    if (!size || resolve_path(path, &entry, 0) != 0 ||
        (entry.attributes & FAT_ATTR_DIRECTORY))
        return -1;
    *size = entry.size;
    return 0;
}
