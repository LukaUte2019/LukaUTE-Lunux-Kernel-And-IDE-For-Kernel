#include "vfs.h"
#include "hello_lnx.h"
#include "paint_lnx.h"
#include "calculator_lnx.h"
#include "terminal_lnx.h"
#include "fat32.h"
#include "ntfs.h"
#include "block.h"

typedef struct {
    char path[VFS_MAX_PATH];
    uint8_t data[VFS_MAX_FILE_SIZE];
    size_t size;
    int used;
    int is_directory;
} VfsNode;

static VfsNode nodes[VFS_MAX_NODES];

static size_t string_length(const char *s) {
    size_t n = 0;
    while (s && s[n]) n++;
    return n;
}

static int string_equal(const char *a, const char *b) {
    size_t i = 0;

    if (!a || !b)
        return 0;

    while (a[i] && b[i]) {
        if (a[i] != b[i])
            return 0;
        i++;
    }

    return a[i] == b[i];
}

static void string_copy(char *dst, const char *src, size_t capacity) {
    size_t i = 0;

    while (src && src[i] && i + 1 < capacity) {
        dst[i] = src[i];
        i++;
    }

    dst[i] = '\0';
}

static int find_node(const char *path) {
    for (int i = 0; i < VFS_MAX_NODES; i++) {
        if (nodes[i].used && string_equal(nodes[i].path, path))
            return i;
    }

    return -1;
}

static int parent_exists(const char *path) {
    size_t len = string_length(path);
    size_t slash = 0;

    if (!path || len < 2 || path[0] != '/')
        return 0;

    for (size_t i = 1; i < len; i++) {
        if (path[i] == '/')
            slash = i;
    }

    if (slash == 0)
        return nodes[0].used && nodes[0].is_directory;

    char parent[VFS_MAX_PATH];

    for (size_t i = 0; i < slash; i++)
        parent[i] = path[i];

    parent[slash] = '\0';

    int index = find_node(parent);

    return index >= 0 && nodes[index].is_directory;
}

static int add_node(const char *path, int is_directory) {
    if (!path || path[0] != '/' ||
        string_length(path) >= VFS_MAX_PATH)
        return -1;

    if (find_node(path) >= 0 || !parent_exists(path))
        return -1;

    for (int i = 0; i < VFS_MAX_NODES; i++) {
        if (!nodes[i].used) {
            string_copy(nodes[i].path, path, VFS_MAX_PATH);

            nodes[i].size = 0;
            nodes[i].used = 1;
            nodes[i].is_directory = is_directory;

            return i;
        }
    }

    return -1;
}

void vfs_init(void) {
    for (int i = 0; i < VFS_MAX_NODES; i++) {
        nodes[i].used = 0;
        nodes[i].size = 0;
        nodes[i].is_directory = 0;
    }

    string_copy(nodes[0].path, "/", VFS_MAX_PATH);
    nodes[0].used = 1;
    nodes[0].is_directory = 1;

    vfs_mkdir("/bin");
    vfs_mkdir("/etc");
    vfs_mkdir("/home");
    vfs_mkdir("/tmp");
    vfs_mkdir("/dev");
    vfs_mkdir("/mnt");
    vfs_mkdir(FAT32_MOUNT_PATH);

    /* Load the assembled graphical LNX application. */
    vfs_write_file(
        "/bin/hello.lnx",
        lnx_program,
        lnx_program_len
    );

    /* Register the additional built-in LNX applications. */
    vfs_write_file("/bin/calculator.lnx",
                   calculator_lnx_program,
                   calculator_lnx_program_len);

    vfs_write_file("/bin/paint.lnx",
                   paint_lnx_program,
                   paint_lnx_program_len);

    vfs_write_file("/bin/terminal.lnx",
                   terminal_lnx_program,
                   terminal_lnx_program_len);
}

int vfs_mkdir(const char *path) {
    return add_node(path, 1) >= 0 ? 0 : -1;
}

int vfs_create_file(const char *path) {
    return add_node(path, 0) >= 0 ? 0 : -1;
}

int vfs_write_file(const char *path, const void *data, size_t size) {
    if (!path || (!data && size) || size > VFS_MAX_FILE_SIZE)
        return -1;

    int index = find_node(path);

    if (index < 0)
        index = add_node(path, 0);

    if (index < 0 || nodes[index].is_directory)
        return -1;

    const uint8_t *source = (const uint8_t *)data;

    for (size_t i = 0; i < size; i++)
        nodes[index].data[i] = source[i];

    nodes[index].size = size;

    return 0;
}

int vfs_read_file(const char *path, void *buffer,
                  size_t capacity, size_t *bytes_read) {
    if (fat32_path_is_mounted(path))
        return fat32_read_file(path, buffer, capacity, bytes_read);
    if (ntfs_path_is_mounted(path))
        return ntfs_read_file(path, buffer, capacity, bytes_read);

    int index = find_node(path);

    if (index < 0 || nodes[index].is_directory ||
        (!buffer && nodes[index].size != 0))
        return -1;

    size_t count = nodes[index].size;

    if (count > capacity)
        return -1;

    uint8_t *destination = (uint8_t *)buffer;

    for (size_t i = 0; i < count; i++)
        destination[i] = nodes[index].data[i];

    if (bytes_read)
        *bytes_read = count;

    return 0;
}

int vfs_read_file_range(const char *path, uint64_t offset, void *buffer,
                        size_t length, size_t *bytes_read) {
    if (bytes_read)
        *bytes_read = 0;
    if (!path || (!buffer && length))
        return -1;

    if (fat32_path_is_mounted(path))
        return fat32_read_file_range(path, offset, buffer, length, bytes_read);
    if (ntfs_path_is_mounted(path))
        return ntfs_read_file_range(path, offset, buffer, length, bytes_read);

    int index = find_node(path);
    if (index < 0 || nodes[index].is_directory ||
        offset > nodes[index].size ||
        (uint64_t)length > (uint64_t)nodes[index].size - offset)
        return -1;

    const uint8_t *source = nodes[index].data + (size_t)offset;
    uint8_t *destination = (uint8_t *)buffer;
    for (size_t i = 0; i < length; i++)
        destination[i] = source[i];

    if (bytes_read)
        *bytes_read = length;
    return 0;
}

int vfs_is_directory(const char *path) {
    if (fat32_path_is_mounted(path))
        return fat32_is_directory(path);
    if (ntfs_path_is_mounted(path))
        return ntfs_is_directory(path);

    int index = find_node(path);
    return index >= 0 && nodes[index].is_directory;
}

int vfs_get_file_size(const char *path, uint64_t *size) {
    if (!path || !size)
        return -1;
    if (fat32_path_is_mounted(path))
        return fat32_get_file_size(path, size);
    if (ntfs_path_is_mounted(path))
        return ntfs_get_file_size(path, size);

    int index = find_node(path);
    if (index < 0 || nodes[index].is_directory)
        return -1;
    *size = nodes[index].size;
    return 0;
}

int vfs_list(const char *path, vfs_list_callback callback) {
    if (!callback || !vfs_is_directory(path))
        return -1;

    if (fat32_path_is_mounted(path))
        return fat32_list(path, callback);
    if (ntfs_path_is_mounted(path))
        return ntfs_list(path, callback);

    if (string_equal(path, "/dev"))
        return block_list_paths(callback);

    size_t prefix = string_length(path);

    for (int i = 0; i < VFS_MAX_NODES; i++) {
        if (!nodes[i].used || string_equal(nodes[i].path, path))
            continue;

        const char *candidate = nodes[i].path;

        if (prefix == 1 && path[0] == '/') {
            candidate++;
        } else {
            size_t j = 0;

            while (j < prefix && candidate[j] == path[j])
                j++;

            if (j != prefix || candidate[j] != '/')
                continue;

            candidate += prefix + 1;
        }

        int nested = 0;

        for (size_t j = 0; candidate[j]; j++) {
            if (candidate[j] == '/') {
                nested = 1;
                break;
            }
        }

        if (!nested)
            callback(nodes[i].path, nodes[i].is_directory);
    }

    return 0;
}
