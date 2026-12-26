#ifndef LUKAUTE_BLOCK_H
#define LUKAUTE_BLOCK_H

#include <stdint.h>
#include <stddef.h>

#define BLOCK_MAX_DEVICES 4
#define BLOCK_MAX_PARTITIONS 16
#define BLOCK_SECTOR_SIZE 512U

#define BLOCK_DEVICE_FLAG_USB        0x00000001U
#define BLOCK_DEVICE_FLAG_REMOVABLE  0x00000002U
#define BLOCK_DEVICE_FLAG_WRITABLE   0x00000004U
/* Only QEMU's disposable virtual USB disk is writable by Win32 raw-disk APIs. */
#define BLOCK_DEVICE_FLAG_TEST_MEDIA 0x00000008U

typedef int (*block_read_fn)(void *context, uint64_t lba,
                             uint32_t count, void *buffer);
typedef int (*block_write_fn)(void *context, uint64_t lba,
                              uint32_t count, const void *buffer);

typedef struct block_device {
    char name[8];
    uint64_t sector_count;
    uint32_t sector_size;
    void *context;
    block_read_fn read;
    block_write_fn write;
    uint32_t flags;
    char vendor[9];
    char product[17];
    char revision[5];
    int present;
} block_device_t;

typedef void (*block_list_callback)(const char *path, int is_partition);

typedef struct block_partition {
    char name[12];
    block_device_t *device;
    uint64_t first_lba;
    uint64_t sector_count;
    uint8_t partition_type;
    int present;
} block_partition_t;

void block_init(void);
int block_register_device(const block_device_t *device);
block_device_t *block_get_device(unsigned index);
block_device_t *block_find_device(const char *name);
int block_scan_partitions(unsigned device_index);
unsigned block_partition_count(void);
block_partition_t *block_get_partition(unsigned index);
block_partition_t *block_find_partition(const char *name);
int block_read(block_device_t *device, uint64_t lba,
               uint32_t count, void *buffer);
int block_write(block_device_t *device, uint64_t lba,
                uint32_t count, const void *buffer);
block_device_t *block_find_device_path(const char *path);
block_partition_t *block_find_partition_path(const char *path);
int block_read_path(const char *path, uint64_t lba,
                    uint32_t count, void *buffer);
int block_write_path(const char *path, uint64_t lba,
                     uint32_t count, const void *buffer);
int block_list_paths(block_list_callback callback);

#endif
