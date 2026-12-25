#ifndef LUKAUTE_VFS_H
#define LUKAUTE_VFS_H

#include <stdint.h>
#include <stddef.h>

#define VFS_MAX_NODES 64
#define VFS_MAX_PATH 128
#define VFS_MAX_FILE_SIZE 4096

typedef void (*vfs_list_callback)(const char *path, int is_directory);

void vfs_init(void);
int vfs_mkdir(const char *path);
int vfs_create_file(const char *path);
int vfs_write_file(const char *path, const void *data, size_t size);
int vfs_read_file(const char *path, void *buffer,
                  size_t capacity, size_t *bytes_read);
int vfs_read_file_range(const char *path, uint64_t offset, void *buffer,
                        size_t length, size_t *bytes_read);
int vfs_is_directory(const char *path);
int vfs_get_file_size(const char *path, uint64_t *size);
int vfs_list(const char *path, vfs_list_callback callback);

#endif
