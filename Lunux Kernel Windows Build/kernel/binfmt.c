#include <stddef.h>
#include <stdint.h>

#include "binfmt.h"
#include "vfs.h"

#define BINFMT_HEADER_WINDOW (64U * 1024U)
#define ELF64_HEADER_SIZE 64U
#define ELF64_PROGRAM_HEADER_SIZE 56U
#define ELF_PT_INTERP 3U
#define ELF_ET_EXEC 2U
#define ELF_ET_DYN 3U
#define ELF_EM_386 3U
#define ELF_EM_X86_64 62U
#define PE_MACHINE_I386 0x014CU
#define PE_MACHINE_AMD64 0x8664U
#define PE_MAGIC_PE32 0x010BU
#define PE_MAGIC_PE32_PLUS 0x020BU
#define PE_FILE_DLL 0x2000U

/* Header scratch space is static to avoid consuming the small kernel stack. */
static uint8_t header_window[BINFMT_HEADER_WINDOW];

static uint16_t get_u16(const uint8_t *p)
{
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static uint32_t get_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint64_t get_u64(const uint8_t *p)
{
    return (uint64_t)get_u32(p) | ((uint64_t)get_u32(p + 4) << 32);
}

static int range_valid(uint64_t offset, uint64_t length, uint64_t total)
{
    return offset <= total && length <= total - offset;
}

static void clear_info(binfmt_info_t *info)
{
    uint8_t *p = (uint8_t *)info;
    for (size_t i = 0; i < sizeof(*info); i++)
        p[i] = 0;
    info->type = BINFMT_UNKNOWN;
}

static int inspect_elf64(const uint8_t *p, size_t available,
                         uint64_t file_size, binfmt_info_t *info)
{
    if (available < ELF64_HEADER_SIZE || file_size < ELF64_HEADER_SIZE) {
        info->type = BINFMT_INVALID;
        return -1;
    }

    if (p[4] != 2 || p[5] != 1 || p[6] != 1) {
        info->type = BINFMT_UNSUPPORTED_TYPE;
        return -1;
    }

    uint16_t type = get_u16(p + 16);
    uint16_t machine = get_u16(p + 18);
    uint32_t version = get_u32(p + 20);
    uint64_t entry = get_u64(p + 24);
    uint64_t phoff = get_u64(p + 32);
    uint16_t ehsize = get_u16(p + 52);
    uint16_t phentsize = get_u16(p + 54);
    uint16_t phnum = get_u16(p + 56);

    info->machine = machine;
    info->entry = entry;

    if (machine != ELF_EM_X86_64) {
        info->type = (machine == ELF_EM_386) ?
                     BINFMT_UNSUPPORTED_ARCH : BINFMT_UNSUPPORTED_TYPE;
        return -1;
    }

    if ((type != ELF_ET_EXEC && type != ELF_ET_DYN) ||
        version != 1 || ehsize != ELF64_HEADER_SIZE ||
        phnum == 0 || phnum > 128 ||
        phentsize < ELF64_PROGRAM_HEADER_SIZE ||
        !range_valid(phoff, (uint64_t)phentsize * phnum, file_size) ||
        !range_valid(phoff, (uint64_t)phentsize * phnum, available)) {
        info->type = BINFMT_INVALID;
        return -1;
    }

    info->type = BINFMT_ELF64;
    info->is_dynamic = (uint8_t)(type == ELF_ET_DYN);
    info->program_header_count = phnum;

    for (uint16_t i = 0; i < phnum; i++) {
        const uint8_t *ph = p + phoff + (uint64_t)i * phentsize;
        uint32_t p_type = get_u32(ph);

        if (p_type == ELF_PT_INTERP)
            info->has_interpreter = 1;
    }

    return 0;
}

static int inspect_pe(const uint8_t *p, size_t available,
                      uint64_t file_size, binfmt_info_t *info)
{
    if (available < 64 || file_size < 64 || p[0] != 'M' || p[1] != 'Z') {
        info->type = BINFMT_INVALID;
        return -1;
    }

    uint32_t pe_offset = get_u32(p + 0x3C);
    if (pe_offset < 64 ||
        !range_valid(pe_offset, 24, file_size) ||
        !range_valid(pe_offset, 24, available)) {
        info->type = BINFMT_INVALID;
        return -1;
    }

    const uint8_t *coff = p + pe_offset;
    if (coff[0] != 'P' || coff[1] != 'E' ||
        coff[2] != 0 || coff[3] != 0) {
        info->type = BINFMT_INVALID;
        return -1;
    }

    uint16_t machine = get_u16(coff + 4);
    uint16_t sections = get_u16(coff + 6);
    uint16_t optional_size = get_u16(coff + 20);
    uint16_t characteristics = get_u16(coff + 22);
    uint64_t optional_offset = (uint64_t)pe_offset + 24U;

    info->machine = machine;
    info->section_count = sections;
    info->is_dll = (uint8_t)((characteristics & PE_FILE_DLL) != 0);

    if (sections == 0 || sections > 96 || optional_size < 70 ||
        !range_valid(optional_offset, optional_size, file_size) ||
        !range_valid(optional_offset, optional_size, available)) {
        info->type = BINFMT_INVALID;
        return -1;
    }

    const uint8_t *optional = p + optional_offset;
    uint16_t magic = get_u16(optional);
    if (machine == PE_MACHINE_I386 && magic == PE_MAGIC_PE32) {
        if (optional_size < 112) {
            info->type = BINFMT_INVALID;
            return -1;
        }
        info->type = BINFMT_PE32;
    } else if (machine == PE_MACHINE_AMD64 && magic == PE_MAGIC_PE32_PLUS) {
        if (optional_size < 128) {
            info->type = BINFMT_INVALID;
            return -1;
        }
        info->type = BINFMT_PE32_PLUS;
    } else if (machine == PE_MACHINE_I386 || machine == PE_MACHINE_AMD64) {
        /* A known x86 machine with a mismatched optional-header bitness. */
        info->type = BINFMT_INVALID;
        return -1;
    } else {
        info->type = BINFMT_UNSUPPORTED_ARCH;
        return -1;
    }

    info->subsystem = get_u16(optional + 68);
    info->entry = get_u32(optional + 16);
    return 0;
}

int binfmt_inspect_memory(const void *data, size_t available,
                          uint64_t file_size, binfmt_info_t *info)
{
    if (!data || !info || available > file_size) {
        if (info)
            clear_info(info);
        return -1;
    }

    clear_info(info);
    const uint8_t *p = (const uint8_t *)data;

    if (available >= 4 && p[0] == 'L' && p[1] == 'N' &&
        p[2] == 'X' && p[3] == '1') {
        info->type = BINFMT_LNX;
        return 0;
    }

    if (available >= 4 && p[0] == 0x7F && p[1] == 'E' &&
        p[2] == 'L' && p[3] == 'F')
        return inspect_elf64(p, available, file_size, info);

    if (available >= 2 && p[0] == 'M' && p[1] == 'Z')
        return inspect_pe(p, available, file_size, info);

    info->type = BINFMT_UNKNOWN;
    return -1;
}

static int probe_read_exact(const char *path, uint64_t offset,
                            void *buffer, size_t length)
{
    size_t bytes_read = 0;
    if (vfs_read_file_range(path, offset, buffer, length, &bytes_read) != 0 ||
        bytes_read != length)
        return -1;
    return 0;
}

int binfmt_probe_file(const char *path, binfmt_info_t *info)
{
    if (!info)
        return -1;
    if (!path) {
        clear_info(info);
        info->type = BINFMT_IO_ERROR;
        return -1;
    }

    uint64_t file_size = 0;
    if (vfs_get_file_size(path, &file_size) != 0) {
        clear_info(info);
        info->type = BINFMT_IO_ERROR;
        return -1;
    }
    if (file_size == 0) {
        clear_info(info);
        info->type = BINFMT_INVALID;
        return -1;
    }

    /* Start with the smallest common header.  Never issue a 64 KiB read just
       to decide which executable loader should receive a file. */
    size_t first_size = file_size < 64U ? (size_t)file_size : 64U;
    if (probe_read_exact(path, 0, header_window, first_size) != 0) {
        clear_info(info);
        info->type = BINFMT_IO_ERROR;
        return -1;
    }

    if (first_size >= 4U && header_window[0] == 'L' &&
        header_window[1] == 'N' && header_window[2] == 'X' &&
        header_window[3] == '1')
        return binfmt_inspect_memory(header_window, first_size,
                                     file_size, info);

    if (first_size >= 4U && header_window[0] == 0x7FU &&
        header_window[1] == 'E' && header_window[2] == 'L' &&
        header_window[3] == 'F') {
        if (first_size < ELF64_HEADER_SIZE)
            return binfmt_inspect_memory(header_window, first_size,
                                         file_size, info);

        uint64_t phoff = get_u64(header_window + 32);
        uint16_t phentsize = get_u16(header_window + 54);
        uint16_t phnum = get_u16(header_window + 56);
        uint64_t table_size = (uint64_t)phentsize * phnum;
        uint64_t required = phoff + table_size;
        if (required < phoff || required > file_size ||
            required > sizeof(header_window)) {
            info->type = BINFMT_INVALID;
            return -1;
        }
        if (required > first_size &&
            probe_read_exact(path, first_size, header_window + first_size,
                             (size_t)(required - first_size)) != 0) {
            clear_info(info);
            info->type = BINFMT_IO_ERROR;
            return -1;
        }
        return binfmt_inspect_memory(header_window, (size_t)required,
                                     file_size, info);
    }

    if (first_size >= 2U && header_window[0] == 'M' &&
        header_window[1] == 'Z') {
        if (first_size < 64U)
            return binfmt_inspect_memory(header_window, first_size,
                                         file_size, info);

        uint32_t pe_offset = get_u32(header_window + 0x3CU);
        uint64_t coff_end = (uint64_t)pe_offset + 24U;
        if (pe_offset < 64U || coff_end < pe_offset ||
            coff_end > file_size || coff_end > sizeof(header_window)) {
            info->type = BINFMT_INVALID;
            return -1;
        }
        if (coff_end > first_size &&
            probe_read_exact(path, first_size, header_window + first_size,
                             (size_t)(coff_end - first_size)) != 0) {
            clear_info(info);
            info->type = BINFMT_IO_ERROR;
            return -1;
        }

        uint16_t optional_size = get_u16(header_window + pe_offset + 20U);
        uint64_t required = coff_end + optional_size;
        if (required < coff_end || required > file_size ||
            required > sizeof(header_window)) {
            info->type = BINFMT_INVALID;
            return -1;
        }
        if (required > coff_end &&
            probe_read_exact(path, coff_end, header_window + coff_end,
                             (size_t)(required - coff_end)) != 0) {
            clear_info(info);
            info->type = BINFMT_IO_ERROR;
            return -1;
        }
        return binfmt_inspect_memory(header_window, (size_t)required,
                                     file_size, info);
    }

    return binfmt_inspect_memory(header_window, first_size, file_size, info);
}

const char *binfmt_name(binfmt_type_t type)
{
    switch (type) {
        case BINFMT_LNX: return "LNX1";
        case BINFMT_ELF64: return "ELF64";
        case BINFMT_PE32: return "PE32";
        case BINFMT_PE32_PLUS: return "PE32+";
        case BINFMT_INVALID: return "Invalid executable";
        case BINFMT_UNSUPPORTED_ARCH: return "Unsupported architecture";
        case BINFMT_UNSUPPORTED_TYPE: return "Unsupported executable type";
        case BINFMT_IO_ERROR: return "Executable file could not be read from the VFS or USB drive";
        default: return "Unknown file format";
    }
}

const char *binfmt_description(const binfmt_info_t *info)
{
    if (!info)
        return "No executable information.";

    switch (info->type) {
        case BINFMT_LNX:
            return "LukaUTE bytecode program. This format is currently executable.";
        case BINFMT_ELF64:
            if (info->has_interpreter)
                return "Linux ELF requests PT_INTERP; the current launcher accepts static ELF only.";
            if (info->is_dynamic)
                return "Linux ELF is ET_DYN/PIE; the current launcher accepts fixed-address ET_EXEC only.";
            return "Static x86-64 Linux ELF found. The limited Ring-3 write/exit ABI is available.";
        case BINFMT_PE32:
            if (info->is_dll)
                return "32-bit Windows DLL found. DLL loading is not supported as a standalone launch.";
            return "32-bit x86 Windows EXE found. It can run in compatibility mode with the built-in Win32 console API subset.";
        case BINFMT_PE32_PLUS:
            if (info->is_dll)
                return "64-bit Windows DLL found. DLL loading is not supported as a standalone launch.";
            return "64-bit Windows EXE found. Only the initial PE32+ console API subset is supported.";
        case BINFMT_UNSUPPORTED_ARCH:
            return "This executable targets a CPU architecture/bitness LukaUTE does not support.";
        case BINFMT_UNSUPPORTED_TYPE:
            return "This executable variant is not supported by the current x86-64 loader foundation.";
        case BINFMT_INVALID:
            return "The executable headers are invalid or incomplete.";
        case BINFMT_IO_ERROR:
            return "The file could not be read from the VFS or storage device.";
        default:
            return "This file is not a recognized LukaUTE, ELF, or PE executable.";
    }
}
