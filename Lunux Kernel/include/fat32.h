#ifndef LUKAUTE_FAT32_H
#define LUKAUTE_FAT32_H

#include <stddef.h>
#include <stdint.h>
#include "block.h"

#define FAT32_MOUNT_PATH "/mnt/usb"

typedef void (*fat32_list_callback)(const char *path, int is_directory);

int fat32_mount(block_partition_t *partition, const char *mount_path);
int fat32_is_mounted(void);
int fat32_path_is_mounted(const char *path);
int fat32_is_directory(const char *path);
int fat32_list(const char *path, fat32_list_callback callback);
int fat32_read_file(const char *path, void *buffer,
                    size_t capacity, size_t *bytes_read);
int fat32_read_file_range(const char *path, uint64_t offset, void *buffer,
                          size_t length, size_t *bytes_read);
int fat32_get_file_size(const char *path, uint64_t *size);

#endif
