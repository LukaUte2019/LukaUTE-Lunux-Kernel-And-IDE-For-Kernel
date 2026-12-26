#ifndef LUKAUTE_BINFMT_H
#define LUKAUTE_BINFMT_H

#include <stddef.h>
#include <stdint.h>

typedef enum {
    BINFMT_UNKNOWN = 0,
    BINFMT_LNX,
    BINFMT_ELF64,
    BINFMT_PE32,
    BINFMT_PE32_PLUS,
    BINFMT_INVALID,
    BINFMT_UNSUPPORTED_ARCH,
    BINFMT_UNSUPPORTED_TYPE,
    BINFMT_IO_ERROR
} binfmt_type_t;

typedef struct {
    binfmt_type_t type;
    uint16_t machine;
    uint16_t subsystem;
    uint16_t section_count;
    uint16_t program_header_count;
    uint8_t is_dynamic;
    uint8_t has_interpreter;
    uint8_t is_dll;
    uint64_t entry;
} binfmt_info_t;

/* Inspect a file image already present in memory. */
int binfmt_inspect_memory(const void *data, size_t available,
                          uint64_t file_size, binfmt_info_t *info);

/* Read only the executable headers from the VFS and inspect them. */
int binfmt_probe_file(const char *path, binfmt_info_t *info);

const char *binfmt_name(binfmt_type_t type);
const char *binfmt_description(const binfmt_info_t *info);

#endif
