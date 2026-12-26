#include "ntfs.h"
#include "serial.h"

#define NTFS_SECTOR_SIZE       512U
#define NTFS_MAX_PATH          128U
#define NTFS_MAX_NAME          128U
#define NTFS_MAX_RECORD_SIZE   16384U
#define NTFS_MAX_INDEX_SIZE    16384U
#define NTFS_MAX_RUNS          96U
#define NTFS_MAX_INDEX_BLOCKS  65536U
#define NTFS_CACHE_SLOTS       4U
#define NTFS_CACHE_SECTORS     8U
#define NTFS_CACHE_BYTES       (NTFS_CACHE_SLOTS * NTFS_CACHE_SECTORS * NTFS_SECTOR_SIZE)

#define NTFS_ATTR_VOLUME_INFO     0x70U
#define NTFS_ATTR_FILE_NAME       0x30U
#define NTFS_ATTR_DATA            0x80U
#define NTFS_ATTR_INDEX_ROOT      0x90U
#define NTFS_ATTR_INDEX_ALLOC     0xA0U
#define NTFS_ATTR_BITMAP           0xB0U
#define NTFS_FILE_IN_USE          0x0001U
#define NTFS_FILE_DIRECTORY       0x0002U
#define NTFS_FILE_NAME_DIRECTORY  0x10000000U
#define NTFS_ATTR_FLAG_COMPRESSED 0x0001U
#define NTFS_ATTR_FLAG_ENCRYPTED  0x4000U

struct ntfs_run {
    uint64_t vcn;
    uint64_t count;
    int64_t lcn;
    int sparse;
};

typedef struct {
    struct ntfs_run runs[NTFS_MAX_RUNS];
    uint32_t run_count;
    uint64_t data_size;
    uint64_t initialized_size;
    uint16_t flags;
    int valid;
} ntfs_stream_t;

typedef struct {
    uint64_t first_sector;
    uint32_t sector_count;
    uint32_t age;
    int valid;
    uint8_t data[NTFS_CACHE_SECTORS * NTFS_SECTOR_SIZE];
} ntfs_cache_entry_t;

typedef struct {
    uint64_t record;
    uint64_t size;
    int is_directory;
} ntfs_file_ref_t;

typedef int (*ntfs_index_visitor)(const char *name, uint64_t record,
                                  int is_directory, uint64_t size,
                                  void *context);

static struct {
    block_partition_t *partition;
    char mount_path[NTFS_MAX_PATH];
    uint64_t total_sectors;
    uint64_t mft_lcn;
    uint32_t bytes_per_sector;
    uint32_t sectors_per_cluster;
    uint32_t cluster_size;
    uint32_t file_record_size;
    uint32_t index_record_size;
    ntfs_stream_t mft;
    int mounted;
} fs;

static ntfs_cache_entry_t cache[NTFS_CACHE_SLOTS];
static uint32_t cache_clock;
static uint8_t record_scratch[NTFS_MAX_RECORD_SIZE];
static uint8_t index_scratch[NTFS_MAX_INDEX_SIZE];

static uint16_t rd16(const uint8_t *p)
{
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint64_t rd64(const uint8_t *p)
{
    return (uint64_t)rd32(p) | ((uint64_t)rd32(p + 4) << 32);
}

static int64_t sign_extend(uint64_t value, unsigned bytes)
{
    unsigned bits = bytes * 8U;
    if (bytes == 0 || bits >= 64U)
        return (int64_t)value;
    if (value & (1ULL << (bits - 1U)))
        value |= (~0ULL) << bits;
    return (int64_t)value;
}

static size_t str_len(const char *s)
{
    size_t n = 0;
    while (s && s[n]) n++;
    return n;
}

static void str_copy(char *dst, const char *src, size_t cap)
{
    size_t i = 0;
    if (!dst || cap == 0) return;
    while (src && src[i] && i + 1U < cap) {
        dst[i] = src[i];
        i++;
    }
    dst[i] = '\0';
}

static char ascii_lower(char c)
{
    return (c >= 'A' && c <= 'Z') ? (char)(c + ('a' - 'A')) : c;
}

static int ascii_equal_ci(const char *a, const char *b)
{
    size_t i = 0;
    if (!a || !b) return 0;
    while (a[i] && b[i] && ascii_lower(a[i]) == ascii_lower(b[i])) i++;
    return a[i] == b[i];
}

static void cache_reset(void)
{
    for (unsigned i = 0; i < NTFS_CACHE_SLOTS; ++i) {
        cache[i].valid = 0;
        cache[i].sector_count = 0;
        cache[i].age = 0;
    }
    cache_clock = 1;
}

static int read_volume_sector(uint64_t relative_lba, uint8_t *out)
{
    if (!fs.partition || !out || relative_lba >= fs.total_sectors)
        return -1;

    for (unsigned i = 0; i < NTFS_CACHE_SLOTS; ++i) {
        ntfs_cache_entry_t *e = &cache[i];
        if (e->valid && relative_lba >= e->first_sector &&
            relative_lba - e->first_sector < e->sector_count) {
            uint32_t index = (uint32_t)(relative_lba - e->first_sector);
            for (unsigned b = 0; b < NTFS_SECTOR_SIZE; ++b)
                out[b] = e->data[index * NTFS_SECTOR_SIZE + b];
            e->age = ++cache_clock;
            return 0;
        }
    }

    unsigned victim = 0;
    for (unsigned i = 0; i < NTFS_CACHE_SLOTS; ++i) {
        if (!cache[i].valid) { victim = i; break; }
        if (cache[i].age < cache[victim].age) victim = i;
    }
    uint64_t first = relative_lba & ~(uint64_t)(NTFS_CACHE_SECTORS - 1U);
    uint64_t remain = fs.total_sectors - first;
    uint32_t count = (remain > NTFS_CACHE_SECTORS) ? NTFS_CACHE_SECTORS : (uint32_t)remain;
    if (!count) return -1;

    ntfs_cache_entry_t *e = &cache[victim];
    e->valid = 0;
    if (block_read(fs.partition->device, fs.partition->first_lba + first,
                   count, e->data) != 0)
        return -1;
    e->first_sector = first;
    e->sector_count = count;
    e->age = ++cache_clock;
    e->valid = 1;
    for (unsigned b = 0; b < NTFS_SECTOR_SIZE; ++b)
        out[b] = e->data[(uint32_t)(relative_lba - first) * NTFS_SECTOR_SIZE + b];
    return 0;
}

static int read_volume_bytes(uint64_t offset, void *buffer, size_t length)
{
    if ((!buffer && length) || !fs.partition ||
        offset > fs.total_sectors * (uint64_t)NTFS_SECTOR_SIZE ||
        (uint64_t)length > fs.total_sectors * (uint64_t)NTFS_SECTOR_SIZE - offset)
        return -1;
    uint8_t sector[NTFS_SECTOR_SIZE];
    uint8_t *dst = (uint8_t *)buffer;
    size_t copied = 0;
    while (copied < length) {
        uint64_t byte_pos = offset + copied;
        uint64_t lba = byte_pos / NTFS_SECTOR_SIZE;
        uint32_t in_sector = (uint32_t)(byte_pos % NTFS_SECTOR_SIZE);
        if (read_volume_sector(lba, sector) != 0) return -1;
        size_t n = NTFS_SECTOR_SIZE - in_sector;
        if (n > length - copied) n = length - copied;
        for (size_t i = 0; i < n; ++i) dst[copied + i] = sector[in_sector + i];
        copied += n;
    }
    return 0;
}

static int apply_update_sequence(uint8_t *record, uint32_t bytes)
{
    if (!record || bytes < NTFS_SECTOR_SIZE || bytes % NTFS_SECTOR_SIZE)
        return -1;
    uint16_t usa_offset = rd16(record + 4);
    uint16_t usa_count = rd16(record + 6);
    uint32_t sectors = bytes / NTFS_SECTOR_SIZE;
    if (usa_count != sectors + 1U || usa_offset < 8U ||
        (uint32_t)usa_offset + (uint32_t)usa_count * 2U > bytes)
        return -1;
    uint16_t usn = rd16(record + usa_offset);
    for (uint32_t i = 0; i < sectors; ++i) {
        uint32_t tail = (i + 1U) * NTFS_SECTOR_SIZE - 2U;
        if (rd16(record + tail) != usn)
            return -1;
        uint16_t replacement = rd16(record + usa_offset + (i + 1U) * 2U);
        record[tail] = (uint8_t)replacement;
        record[tail + 1U] = (uint8_t)(replacement >> 8);
    }
    return 0;
}

static int parse_nonresident_stream(const uint8_t *attr, uint32_t attr_length,
                                    ntfs_stream_t *stream)
{
    if (!attr || !stream || attr_length < 64U || attr[8] != 1U)
        return -1;
    uint16_t flags = rd16(attr + 12);
    uint16_t run_offset = rd16(attr + 32);
    uint64_t lowest_vcn = rd64(attr + 16);
    if (lowest_vcn != 0 || run_offset < 64U || run_offset >= attr_length ||
        (flags & (NTFS_ATTR_FLAG_COMPRESSED | NTFS_ATTR_FLAG_ENCRYPTED)))
        return -1;

    stream->run_count = 0;
    stream->data_size = rd64(attr + 48);
    stream->initialized_size = rd64(attr + 56);
    stream->flags = flags;
    if (stream->initialized_size > stream->data_size)
        stream->initialized_size = stream->data_size;

    uint64_t vcn = 0;
    uint64_t volume_clusters = fs.total_sectors / fs.sectors_per_cluster;
    int64_t current_lcn = 0;
    uint32_t pos = run_offset;
    while (pos < attr_length) {
        uint8_t header = attr[pos++];
        if (header == 0) break;
        unsigned len_bytes = header & 0x0FU;
        unsigned off_bytes = header >> 4;
        if (len_bytes == 0 || len_bytes > 8U || off_bytes > 8U ||
            pos + len_bytes + off_bytes > attr_length ||
            stream->run_count >= NTFS_MAX_RUNS)
            return -1;
        uint64_t count = 0;
        for (unsigned i = 0; i < len_bytes; ++i)
            count |= (uint64_t)attr[pos + i] << (i * 8U);
        pos += len_bytes;
        if (!count || count > volume_clusters || vcn > volume_clusters - count)
            return -1;
        struct ntfs_run *r = &stream->runs[stream->run_count++];
        r->vcn = vcn;
        r->count = count;
        r->sparse = (off_bytes == 0);
        if (off_bytes) {
            uint64_t delta_bits = 0;
            for (unsigned i = 0; i < off_bytes; ++i)
                delta_bits |= (uint64_t)attr[pos + i] << (i * 8U);
            int64_t delta = sign_extend(delta_bits, off_bytes);
            if ((delta > 0 && current_lcn > 0x7FFFFFFFFFFFFFFFLL - delta) ||
                (delta < 0 && current_lcn < (-0x7FFFFFFFFFFFFFFFLL - 1LL) - delta))
                return -1;
            current_lcn += delta;
            if (current_lcn < 0 || (uint64_t)current_lcn > volume_clusters ||
                count > volume_clusters - (uint64_t)current_lcn)
                return -1;
            r->lcn = current_lcn;
        } else {
            r->lcn = 0;
        }
        pos += off_bytes;
        vcn += count;
    }
    if (stream->run_count == 0 || pos > attr_length || stream->data_size == 0)
        return -1;
    stream->valid = 1;
    return 0;
}

static int stream_read(const ntfs_stream_t *stream, uint64_t offset,
                       void *buffer, size_t length)
{
    if (!stream || !stream->valid || (!buffer && length) ||
        offset > stream->data_size || (uint64_t)length > stream->data_size - offset)
        return -1;
    uint8_t *dst = (uint8_t *)buffer;
    size_t done = 0;
    while (done < length) {
        uint64_t pos = offset + done;
        uint64_t vcn = pos / fs.cluster_size;
        uint64_t in_cluster = pos % fs.cluster_size;
        const struct ntfs_run *run = 0;
        for (uint32_t i = 0; i < stream->run_count; ++i) {
            const struct ntfs_run *candidate = &stream->runs[i];
            if (vcn >= candidate->vcn && vcn - candidate->vcn < candidate->count) {
                run = candidate;
                break;
            }
        }
        if (!run) return -1;
        uint64_t run_bytes = (run->count - (vcn - run->vcn)) * (uint64_t)fs.cluster_size - in_cluster;
        size_t amount = length - done;
        if ((uint64_t)amount > run_bytes) amount = (size_t)run_bytes;
        if (pos >= stream->initialized_size || run->sparse) {
            for (size_t i = 0; i < amount; ++i) dst[done + i] = 0;
        } else {
            uint64_t lcn = (uint64_t)run->lcn + (vcn - run->vcn);
            uint64_t disk_offset = lcn * (uint64_t)fs.cluster_size + in_cluster;
            uint64_t initialized_left = stream->initialized_size - pos;
            size_t data_amount = amount;
            if ((uint64_t)data_amount > initialized_left) data_amount = (size_t)initialized_left;
            if (read_volume_bytes(disk_offset, dst + done, data_amount) != 0)
                return -1;
            for (size_t i = data_amount; i < amount; ++i) dst[done + i] = 0;
        }
        done += amount;
    }
    return 0;
}

static int attr_name_is(const uint8_t *attr, uint32_t attr_length, const char *name)
{
    uint8_t chars = attr[9];
    uint16_t offset = rd16(attr + 10);
    size_t n = str_len(name);
    if (chars != n || (uint32_t)offset + (uint32_t)chars * 2U > attr_length)
        return 0;
    for (size_t i = 0; i < n; ++i) {
        uint16_t wc = rd16(attr + offset + i * 2U);
        if (wc > 0x7FU || ascii_lower((char)wc) != ascii_lower(name[i]))
            return 0;
    }
    return 1;
}

static const uint8_t *find_attribute(const uint8_t *record, uint32_t record_size,
                                     uint32_t type, const char *name,
                                     uint32_t *attribute_length)
{
    if (!record || record_size < 48U) return 0;
    uint32_t used = rd32(record + 24);
    uint16_t offset = rd16(record + 20);
    if (used > record_size || offset < 48U || offset >= used) return 0;
    uint32_t pos = offset;
    while (pos + 16U <= used) {
        uint32_t current_type = rd32(record + pos);
        if (current_type == 0xFFFFFFFFU) break;
        uint32_t length = rd32(record + pos + 4);
        if (length < 16U || pos + length > used) return 0;
        if (current_type == type &&
            ((!name && record[pos + 9] == 0) ||
             (name && attr_name_is(record + pos, length, name)))) {
            if (attribute_length) *attribute_length = length;
            return record + pos;
        }
        pos += length;
    }
    return 0;
}

static int read_mft_record(uint64_t number, uint8_t *out)
{
    if (!fs.mft.valid || number > (fs.mft.data_size / fs.file_record_size) ||
        number > 0x0000FFFFFFFFFFFFULL)
        return -1;
    uint64_t offset = number * (uint64_t)fs.file_record_size;
    if (offset > fs.mft.data_size || fs.file_record_size > fs.mft.data_size - offset)
        return -1;
    if (stream_read(&fs.mft, offset, out, fs.file_record_size) != 0)
        return -1;
    if (rd32(out) != 0x454C4946U ||
        apply_update_sequence(out, fs.file_record_size) != 0)
        return -1;
    if (!(rd16(out + 22) & NTFS_FILE_IN_USE))
        return -1;
    return 0;
}

static void utf16_name_to_ascii(const uint8_t *src, uint8_t chars,
                                char *dst, size_t capacity)
{
    size_t out = 0;
    for (uint8_t i = 0; i < chars && out + 1U < capacity; ++i) {
        uint16_t c = rd16(src + (size_t)i * 2U);
        if (c == 0) break;
        dst[out++] = (c >= 0x20U && c <= 0x7EU) ? (char)c : '?';
    }
    dst[out] = '\0';
}

static int parse_index_entries(const uint8_t *buffer, uint32_t buffer_size,
                               uint32_t header_offset, ntfs_index_visitor visitor,
                               void *context)
{
    if (header_offset + 16U > buffer_size) return -1;
    const uint8_t *header = buffer + header_offset;
    uint32_t entries_offset = rd32(header);
    uint32_t total_size = rd32(header + 4);
    if (entries_offset < 16U || total_size < entries_offset ||
        total_size > buffer_size - header_offset)
        return -1;
    uint32_t pos = header_offset + entries_offset;
    uint32_t end = header_offset + total_size;
    while (pos + 16U <= end) {
        const uint8_t *entry = buffer + pos;
        uint16_t entry_length = rd16(entry + 8);
        uint16_t key_length = rd16(entry + 10);
        uint16_t flags = rd16(entry + 12);
        if (entry_length < 16U || pos + entry_length > end ||
            key_length > entry_length - 16U)
            return -1;
        if (flags & 0x0002U) return 0; /* End-of-index marker. */
        if (key_length >= 66U) {
            const uint8_t *key = entry + 16;
            uint8_t name_chars = key[64];
            if (66U + (uint32_t)name_chars * 2U <= key_length) {
                char name[NTFS_MAX_NAME];
                utf16_name_to_ascii(key + 66, name_chars, name, sizeof(name));
                uint64_t file_ref = rd64(entry);
                uint64_t record = file_ref & 0x0000FFFFFFFFFFFFULL;
                uint32_t file_attrs = rd32(key + 56);
                uint64_t size = rd64(key + 48);
                if (name[0] && visitor &&
                    visitor(name, record,
                            (file_attrs & NTFS_FILE_NAME_DIRECTORY) != 0,
                            size, context))
                    return 1;
            }
        }
        pos += entry_length;
    }
    return 0;
}

static int scan_directory_index(uint64_t directory_record,
                                ntfs_index_visitor visitor, void *context)
{
    uint8_t *record = record_scratch;
    if (read_mft_record(directory_record, record) != 0) return -1;
    uint32_t attr_len = 0;
    const uint8_t *root_attr = find_attribute(record, fs.file_record_size,
                                               NTFS_ATTR_INDEX_ROOT, "$I30", &attr_len);
    if (!root_attr || root_attr[8] != 0 || attr_len < 24U) return -1;
    uint32_t value_len = rd32(root_attr + 16);
    uint16_t value_off = rd16(root_attr + 20);
    if ((uint32_t)value_off + value_len > attr_len || value_len < 32U)
        return -1;
    const uint8_t *root = root_attr + value_off;
    uint32_t index_size = rd32(root + 8);
    if (index_size < NTFS_SECTOR_SIZE || index_size > NTFS_MAX_INDEX_SIZE ||
        (index_size % NTFS_SECTOR_SIZE) || index_size != fs.index_record_size)
        return -1;
    int result = parse_index_entries(root, value_len, 16U, visitor, context);
    if (result != 0) return result;

    /* NTFS directories larger than the resident index root keep additional
       B-tree nodes in the non-resident $I30 index-allocation stream. */
    uint32_t alloc_len = 0;
    const uint8_t *alloc_attr = find_attribute(record, fs.file_record_size,
                                                NTFS_ATTR_INDEX_ALLOC, "$I30", &alloc_len);
    if (!alloc_attr) return 0;
    ntfs_stream_t allocation = {0};
    if (parse_nonresident_stream(alloc_attr, alloc_len, &allocation) != 0 ||
        allocation.data_size % index_size)
        return -1;

    uint32_t bitmap_len = 0;
    const uint8_t *bitmap_attr = find_attribute(record, fs.file_record_size,
                                                 NTFS_ATTR_BITMAP, "$I30", &bitmap_len);
    if (!bitmap_attr) return -1;
    ntfs_stream_t bitmap_stream = {0};
    const uint8_t *bitmap_resident = 0;
    uint32_t bitmap_resident_length = 0;
    if (bitmap_attr[8] == 0) {
        uint16_t value_offset = rd16(bitmap_attr + 20);
        bitmap_resident_length = rd32(bitmap_attr + 16);
        if ((uint32_t)value_offset + bitmap_resident_length > bitmap_len)
            return -1;
        bitmap_resident = bitmap_attr + value_offset;
    } else if (bitmap_attr[8] == 1) {
        if (parse_nonresident_stream(bitmap_attr, bitmap_len, &bitmap_stream) != 0)
            return -1;
    } else {
        return -1;
    }

    uint64_t blocks = allocation.data_size / index_size;
    if (blocks > NTFS_MAX_INDEX_BLOCKS) return -1;
    for (uint64_t i = 0; i < blocks; ++i) {
        uint8_t bitmap_byte = 0;
        uint64_t byte_index = i / 8U;
        if (bitmap_resident) {
            if (byte_index >= bitmap_resident_length) return -1;
            bitmap_byte = bitmap_resident[byte_index];
        } else {
            if (byte_index >= bitmap_stream.data_size ||
                stream_read(&bitmap_stream, byte_index, &bitmap_byte, 1U) != 0)
                return -1;
        }
        if (!(bitmap_byte & (uint8_t)(1U << (i & 7U))))
            continue; /* The INDX block is not allocated. */
        if (stream_read(&allocation, i * index_size, index_scratch, index_size) != 0)
            return -1;
        if (rd32(index_scratch) != 0x58444E49U) /* INDX */
            return -1;
        if (apply_update_sequence(index_scratch, index_size) != 0)
            return -1;
        result = parse_index_entries(index_scratch, index_size, 24U, visitor, context);
        if (result != 0) return result;
    }
    return 0;
}

typedef struct {
    const char *wanted;
    ntfs_file_ref_t *found;
} ntfs_lookup_context_t;

static int lookup_visitor(const char *name, uint64_t record, int is_directory,
                          uint64_t size, void *context)
{
    ntfs_lookup_context_t *lookup = (ntfs_lookup_context_t *)context;
    if (ascii_equal_ci(name, lookup->wanted)) {
        lookup->found->record = record;
        lookup->found->size = size;
        lookup->found->is_directory = is_directory;
        return 1;
    }
    return 0;
}

static int find_child(uint64_t directory_record, const char *name,
                      ntfs_file_ref_t *result)
{
    ntfs_lookup_context_t context = { name, result };
    return scan_directory_index(directory_record, lookup_visitor, &context) == 1 ? 0 : -1;
}

static int resolve_path(const char *path, ntfs_file_ref_t *result)
{
    if (!fs.mounted || !path || !ntfs_path_is_mounted(path)) return -1;
    size_t mount_len = str_len(fs.mount_path);
    const char *cursor = path + mount_len;
    while (*cursor == '/') cursor++;
    ntfs_file_ref_t current = { 5U, 0, 1 };
    if (!*cursor) {
        if (result) *result = current;
        return 0;
    }
    while (*cursor) {
        char component[NTFS_MAX_NAME];
        size_t n = 0;
        while (*cursor && *cursor != '/') {
            if (n + 1U >= sizeof(component)) return -1;
            component[n++] = *cursor++;
        }
        component[n] = '\0';
        while (*cursor == '/') cursor++;
        ntfs_file_ref_t next = {0};
        if (!n || find_child(current.record, component, &next) != 0)
            return -1;
        if (*cursor && !next.is_directory) return -1;
        current = next;
    }
    if (result) *result = current;
    return 0;
}

static int get_file_data_attr(const ntfs_file_ref_t *file, uint8_t *record,
                              const uint8_t **attr, uint32_t *attr_length)
{
    if (!file || file->is_directory || read_mft_record(file->record, record) != 0)
        return -1;
    *attr = find_attribute(record, fs.file_record_size, NTFS_ATTR_DATA, 0, attr_length);
    return *attr ? 0 : -1;
}

int ntfs_mount(block_partition_t *partition, const char *mount_path)
{
    if (fs.mounted || !partition || !partition->present || !mount_path ||
        mount_path[0] != '/')
        return -1;

    fs.partition = partition;
    uint8_t boot[NTFS_SECTOR_SIZE];
    if (block_read(partition->device, partition->first_lba, 1, boot) != 0)
        goto fail;
    static const char oem[] = "NTFS    ";
    for (unsigned i = 0; i < 8; ++i)
        if (boot[3 + i] != (uint8_t)oem[i]) goto fail;

    uint32_t bps = rd16(boot + 11);
    uint32_t spc = boot[13];
    uint64_t total = rd64(boot + 40);
    uint64_t mft_lcn = rd64(boot + 48);
    int8_t clusters_per_record = (int8_t)boot[64];
    int8_t clusters_per_index = (int8_t)boot[68];
    if (boot[510] != 0x55 || boot[511] != 0xAA || bps != 512U ||
        !spc || (spc & (spc - 1U)) || spc > 128U || !total ||
        total > partition->sector_count || total > 0xFFFFFFFFFFFFFFFFULL / 512ULL ||
        mft_lcn >= total / spc || clusters_per_record == 0 ||
        clusters_per_index == 0 || clusters_per_record < -14 ||
        clusters_per_index < -14)
        goto fail;

    uint32_t cluster_size = bps * spc;
    uint32_t record_size;
    if (clusters_per_record > 0) {
        if ((uint32_t)clusters_per_record > NTFS_MAX_RECORD_SIZE / cluster_size)
            goto fail;
        record_size = (uint32_t)clusters_per_record * cluster_size;
    } else {
        record_size = 1U << (unsigned)(-clusters_per_record);
    }
    uint32_t index_size;
    if (clusters_per_index > 0) {
        if ((uint32_t)clusters_per_index > NTFS_MAX_INDEX_SIZE / cluster_size)
            goto fail;
        index_size = (uint32_t)clusters_per_index * cluster_size;
    } else {
        index_size = 1U << (unsigned)(-clusters_per_index);
    }
    if (record_size < 512U || record_size > NTFS_MAX_RECORD_SIZE ||
        record_size % 512U || index_size < 512U ||
        index_size > NTFS_MAX_INDEX_SIZE || index_size % 512U)
        goto fail;

    fs.total_sectors = total;
    fs.bytes_per_sector = bps;
    fs.sectors_per_cluster = spc;
    fs.cluster_size = cluster_size;
    fs.file_record_size = record_size;
    fs.index_record_size = index_size;
    fs.mft_lcn = mft_lcn;
    cache_reset();

    /* Record zero is the $MFT file record and is located at the BPB LCN. */
    if (read_volume_bytes(mft_lcn * (uint64_t)cluster_size,
                          record_scratch, record_size) != 0 ||
        rd32(record_scratch) != 0x454C4946U ||
        apply_update_sequence(record_scratch, record_size) != 0)
        goto fail;
    uint32_t mft_attr_len = 0;
    const uint8_t *mft_attr = find_attribute(record_scratch, record_size,
                                              NTFS_ATTR_DATA, 0, &mft_attr_len);
    if (!mft_attr || parse_nonresident_stream(mft_attr, mft_attr_len, &fs.mft) != 0)
        goto fail;

    /* Do not expose a volume that Windows left dirty. This driver does not
       replay $LogFile, so mounting dirty media could show inconsistent data. */
    if (read_mft_record(3U, record_scratch) != 0)
        goto fail;
    uint32_t volume_attr_len = 0;
    const uint8_t *volume_attr = find_attribute(record_scratch, record_size,
                                                 NTFS_ATTR_VOLUME_INFO, 0,
                                                 &volume_attr_len);
    if (!volume_attr || volume_attr[8] != 0 || volume_attr_len < 36U)
        goto fail;
    uint32_t volume_value_len = rd32(volume_attr + 16);
    uint16_t volume_value_off = rd16(volume_attr + 20);
    if ((uint32_t)volume_value_off + volume_value_len > volume_attr_len ||
        volume_value_len < 12U)
        goto fail;
    const uint8_t *volume_info = volume_attr + volume_value_off;
    if (rd16(volume_info + 10) & 0x0001U) {
        serial_print("NTFS: Volume is marked dirty; refusing read-only mount. Run CHKDSK in Windows first.\r\n");
        goto fail;
    }

    str_copy(fs.mount_path, mount_path, sizeof(fs.mount_path));
    fs.mounted = 1;
    serial_print("NTFS: Mounted read-only /dev/");
    serial_print(partition->name);
    serial_print(" at ");
    serial_print(fs.mount_path);
    serial_print(".\r\n");
    return 0;

fail:
    fs.partition = 0;
    fs.mounted = 0;
    fs.mft.valid = 0;
    serial_print("NTFS: Unsupported or invalid NTFS volume (left unchanged).\r\n");
    return -1;
}

int ntfs_is_mounted(void)
{
    return fs.mounted;
}

int ntfs_path_is_mounted(const char *path)
{
    if (!fs.mounted || !path) return 0;
    size_t n = str_len(fs.mount_path);
    for (size_t i = 0; i < n; ++i)
        if (path[i] != fs.mount_path[i]) return 0;
    return path[n] == '\0' || path[n] == '/';
}

int ntfs_is_directory(const char *path)
{
    ntfs_file_ref_t file;
    return resolve_path(path, &file) == 0 && file.is_directory;
}

typedef struct {
    const char *path;
    ntfs_list_callback callback;
} ntfs_list_context_t;

static int list_visitor(const char *name, uint64_t record, int is_directory,
                        uint64_t size, void *context)
{
    (void)record; (void)size;
    ntfs_list_context_t *list = (ntfs_list_context_t *)context;
    char full[NTFS_MAX_PATH];
    size_t p = str_len(list->path);
    size_t n = 0;
    if (p + 2U >= sizeof(full)) return 0;
    for (; n < p; ++n) full[n] = list->path[n];
    if (n == 0 || full[n - 1U] != '/') full[n++] = '/';
    for (size_t i = 0; name[i] && n + 1U < sizeof(full); ++i)
        full[n++] = name[i];
    full[n] = '\0';
    list->callback(full, is_directory);
    return 0;
}

int ntfs_list(const char *path, ntfs_list_callback callback)
{
    ntfs_file_ref_t directory;
    if (!callback || resolve_path(path, &directory) != 0 || !directory.is_directory)
        return -1;
    ntfs_list_context_t context = { path, callback };
    return scan_directory_index(directory.record, list_visitor, &context);
}

int ntfs_read_file_range(const char *path, uint64_t offset, void *buffer,
                         size_t length, size_t *bytes_read)
{
    if (bytes_read) *bytes_read = 0;
    if ((!buffer && length)) return -1;
    ntfs_file_ref_t file;
    if (resolve_path(path, &file) != 0 || file.is_directory) return -1;
    uint8_t *record = record_scratch;
    const uint8_t *attr = 0;
    uint32_t attr_length = 0;
    if (get_file_data_attr(&file, record, &attr, &attr_length) != 0)
        return -1;

    uint64_t data_size;
    if (attr[8] == 0) {
        if (attr_length < 24U) return -1;
        uint32_t value_length = rd32(attr + 16);
        uint16_t value_offset = rd16(attr + 20);
        if ((uint32_t)value_offset + value_length > attr_length) return -1;
        data_size = value_length;
        if (offset > data_size || (uint64_t)length > data_size - offset) return -1;
        const uint8_t *src = attr + value_offset + (size_t)offset;
        uint8_t *dst = (uint8_t *)buffer;
        for (size_t i = 0; i < length; ++i) dst[i] = src[i];
    } else if (attr[8] == 1) {
        ntfs_stream_t stream = {0};
        if (parse_nonresident_stream(attr, attr_length, &stream) != 0) return -1;
        data_size = stream.data_size;
        if (offset > data_size || (uint64_t)length > data_size - offset ||
            stream_read(&stream, offset, buffer, length) != 0)
            return -1;
    } else {
        return -1;
    }
    if (bytes_read) *bytes_read = length;
    return 0;
}

int ntfs_read_file(const char *path, void *buffer,
                   size_t capacity, size_t *bytes_read)
{
    uint64_t size = 0;
    if (ntfs_get_file_size(path, &size) != 0 || size > capacity || size > (uint64_t)(size_t)-1)
        return -1;
    return ntfs_read_file_range(path, 0, buffer, (size_t)size, bytes_read);
}

int ntfs_get_file_size(const char *path, uint64_t *size)
{
    if (!size) return -1;
    ntfs_file_ref_t file;
    if (resolve_path(path, &file) != 0 || file.is_directory) return -1;
    uint8_t *record = record_scratch;
    const uint8_t *attr = 0;
    uint32_t attr_length = 0;
    if (get_file_data_attr(&file, record, &attr, &attr_length) != 0) return -1;
    if (attr[8] == 0) *size = rd32(attr + 16);
    else if (attr[8] == 1) *size = rd64(attr + 48);
    else return -1;
    return 0;
}
