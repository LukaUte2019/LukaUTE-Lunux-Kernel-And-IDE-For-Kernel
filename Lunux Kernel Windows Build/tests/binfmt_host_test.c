#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "binfmt.h"
#include "vfs.h"

/* Minimal host VFS fixture for testing the file-probe path. */
static uint8_t vfs_fixture[70U * 1024U];
static size_t vfs_fixture_size;
static size_t vfs_largest_read_request;
int vfs_get_file_size(const char *path, uint64_t *size)
{
    if (!path || strcmp(path, "/fixture.elf") != 0 || !size)
        return -1;
    *size = vfs_fixture_size;
    return 0;
}
int vfs_read_file_range(const char *path, uint64_t offset, void *buffer,
                        size_t length, size_t *bytes_read)
{
    if (!path || strcmp(path, "/fixture.elf") != 0 || !buffer ||
        offset > vfs_fixture_size || length > vfs_fixture_size - offset)
        return -1;
    if (length > vfs_largest_read_request)
        vfs_largest_read_request = length;
    memcpy(buffer, vfs_fixture + (size_t)offset, length);
    if (bytes_read) *bytes_read = length;
    return 0;
}

static void put16(uint8_t *p, uint16_t value)
{
    p[0] = (uint8_t)value;
    p[1] = (uint8_t)(value >> 8);
}

static void put32(uint8_t *p, uint32_t value)
{
    p[0] = (uint8_t)value;
    p[1] = (uint8_t)(value >> 8);
    p[2] = (uint8_t)(value >> 16);
    p[3] = (uint8_t)(value >> 24);
}

static void make_elf64(uint8_t image[120])
{
    memset(image, 0, 120);
    image[0] = 0x7F;
    image[1] = 'E';
    image[2] = 'L';
    image[3] = 'F';
    image[4] = 2;       /* ELFCLASS64 */
    image[5] = 1;       /* little-endian */
    image[6] = 1;       /* ELF version */
    put16(image + 16, 2);  /* ET_EXEC */
    put16(image + 18, 62); /* EM_X86_64 */
    put32(image + 20, 1);
    put32(image + 24, 0x400000);
    put32(image + 32, 64); /* program header table */
    put16(image + 52, 64);
    put16(image + 54, 56);
    put16(image + 56, 1);
    put32(image + 64, 1);  /* PT_LOAD */
    put32(image + 68, 5);  /* PF_R | PF_X */
}

static size_t make_pe64(uint8_t image[0x188])
{
    memset(image, 0, 0x188);
    image[0] = 'M';
    image[1] = 'Z';
    put32(image + 0x3C, 0x80);

    image[0x80] = 'P';
    image[0x81] = 'E';
    put16(image + 0x84, 0x8664); /* IMAGE_FILE_MACHINE_AMD64 */
    put16(image + 0x86, 1);      /* sections */
    put16(image + 0x94, 0xF0);    /* optional header size */
    put16(image + 0x96, 0x0022);  /* executable + large-address-aware */
    put16(image + 0x98, 0x020B);  /* PE32+ */
    put32(image + 0x98 + 16, 0x1000); /* entry RVA */
    put16(image + 0x98 + 68, 3);      /* console subsystem */
    return 0x188;
}

static size_t make_pe32(uint8_t image[0x200])
{
    memset(image, 0, 0x200);
    image[0] = 'M';
    image[1] = 'Z';
    put32(image + 0x3C, 0x80);
    image[0x80] = 'P';
    image[0x81] = 'E';
    put16(image + 0x84, 0x014C); /* IMAGE_FILE_MACHINE_I386 */
    put16(image + 0x86, 1);
    put16(image + 0x94, 0xE0);
    put16(image + 0x96, 0x0102);
    put16(image + 0x98, 0x010B); /* PE32 */
    put32(image + 0x98 + 16, 0x1000);
    put32(image + 0x98 + 28, 0x00400000);
    put16(image + 0x98 + 68, 3);
    return 0x200;
}

int main(void)
{
    binfmt_info_t info;
    uint8_t lnx[] = { 'L', 'N', 'X', '1', 1, 16, 0, 0 };
    assert(binfmt_inspect_memory(lnx, sizeof(lnx), sizeof(lnx), &info) == 0);
    assert(info.type == BINFMT_LNX);

    uint8_t elf[120];
    make_elf64(elf);
    assert(binfmt_inspect_memory(elf, sizeof(elf), sizeof(elf), &info) == 0);
    assert(info.type == BINFMT_ELF64);
    assert(info.machine == 62);
    assert(info.entry == 0x400000);
    assert(info.program_header_count == 1);

    memset(vfs_fixture, 0, sizeof(vfs_fixture));
    memcpy(vfs_fixture, elf, sizeof(elf));
    vfs_fixture_size = sizeof(vfs_fixture); /* much larger than the ELF headers */
    vfs_largest_read_request = 0;
    assert(binfmt_probe_file("/fixture.elf", &info) == 0);
    assert(info.type == BINFMT_ELF64);
    assert(vfs_largest_read_request < 4096U);

    assert(binfmt_probe_file("/missing.exe", &info) != 0);
    assert(info.type == BINFMT_IO_ERROR);

    memset(vfs_fixture, 0xA5, 16U);
    vfs_fixture_size = 16U;
    assert(binfmt_probe_file("/fixture.elf", &info) != 0);
    assert(info.type == BINFMT_UNKNOWN);

    elf[18] = 3; /* EM_386: valid ELF class, unsupported machine */
    elf[19] = 0;
    assert(binfmt_inspect_memory(elf, sizeof(elf), sizeof(elf), &info) != 0);
    assert(info.type == BINFMT_UNSUPPORTED_ARCH);

    uint8_t pe[0x188];
    size_t pe_size = make_pe64(pe);
    assert(binfmt_inspect_memory(pe, pe_size, pe_size, &info) == 0);
    assert(info.type == BINFMT_PE32_PLUS);
    assert(info.machine == 0x8664);
    assert(info.subsystem == 3);
    assert(info.entry == 0x1000);
    assert(info.is_dll == 0);

    put16(pe + 0x96, 0x2022); /* IMAGE_FILE_DLL */
    assert(binfmt_inspect_memory(pe, pe_size, pe_size, &info) == 0);
    assert(info.is_dll == 1);
    put16(pe + 0x96, 0x0022);

    uint8_t pe32[0x200];
    size_t pe32_size = make_pe32(pe32);
    assert(binfmt_inspect_memory(pe32, pe32_size, pe32_size, &info) == 0);
    assert(info.type == BINFMT_PE32);
    assert(info.machine == 0x014C);
    assert(info.subsystem == 3);
    assert(info.entry == 0x1000);
    assert(info.is_dll == 0);

    pe32[0x96] = 0x02; /* IMAGE_FILE_DLL */
    pe32[0x97] = 0x20;
    assert(binfmt_inspect_memory(pe32, pe32_size, pe32_size, &info) == 0);
    assert(info.type == BINFMT_PE32 && info.is_dll == 1);

    pe32[0x96] = 0x02;
    pe32[0x97] = 0x01;
    put16(pe32 + 0x98, 0x020B); /* I386 with PE32+ magic is malformed */
    assert(binfmt_inspect_memory(pe32, pe32_size, pe32_size, &info) != 0);
    assert(info.type == BINFMT_INVALID);

    pe[0x84] = 0x4C; /* IMAGE_FILE_MACHINE_I386 */
    pe[0x85] = 0x01;
    assert(binfmt_inspect_memory(pe, pe_size, pe_size, &info) != 0);
    assert(info.type == BINFMT_INVALID);

    const uint8_t junk[] = { 0x12, 0x34, 0x56, 0x78 };
    assert(binfmt_inspect_memory(junk, sizeof(junk), sizeof(junk), &info) != 0);
    assert(info.type == BINFMT_UNKNOWN);

    puts("binfmt_host_test: PASS");
    return 0;
}
