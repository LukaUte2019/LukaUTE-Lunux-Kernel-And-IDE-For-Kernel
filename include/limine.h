#ifndef LIMINE_H
#define LIMINE_H
#include <stdint.h>
#define LIMINE_REQUESTS_START_MARKER { UINT64_C(0xf6b8f4b39de7d1ae), UINT64_C(0xfab91a6940fcb9cf), UINT64_C(0x785c6ed015d3e316), UINT64_C(0x181e920a7852b9d9) }
#define LIMINE_REQUESTS_END_MARKER { UINT64_C(0xadc0e0531bb10d03), UINT64_C(0x9572709f31764c62) }
#define LIMINE_BASE_REVISION(N) { UINT64_C(0xf9562b2d5c95a6c8), UINT64_C(0x6a7b384944536bdc), (N) }
#define LIMINE_BASE_REVISION_SUPPORTED(VAR) ((VAR)[2] == 0)
#define LIMINE_COMMON_MAGIC UINT64_C(0xc7b1dd30df4c8b88), UINT64_C(0x0a82e883a194f07b)
#define LIMINE_FRAMEBUFFER_REQUEST_ID { LIMINE_COMMON_MAGIC, UINT64_C(0x9d5827dcd881dd75), UINT64_C(0xa3148604f6fab11b) }
#define LIMINE_FRAMEBUFFER_RGB 1
struct limine_framebuffer {
    void *address;
    uint64_t width, height, pitch;
    uint16_t bpp;
    uint8_t memory_model;
    uint8_t red_mask_size, red_mask_shift;
    uint8_t green_mask_size, green_mask_shift;
    uint8_t blue_mask_size, blue_mask_shift;
    uint8_t unused[7];
    uint64_t edid_size;
    void *edid;
    uint64_t mode_count;
    void *modes;
    uint64_t upright_rotation;
};
struct limine_framebuffer_response {
    uint64_t revision, framebuffer_count;
    struct limine_framebuffer **framebuffers;
};
struct limine_framebuffer_request {
    uint64_t id[4];
    uint64_t revision;
    struct limine_framebuffer_response *response;
};

/* Limine HHDM request */

#define LIMINE_HHDM_REQUEST_ID { \
    LIMINE_COMMON_MAGIC, \
    UINT64_C(0x48dcf1cb8ad2b852), \
    UINT64_C(0x63984e959a98244b) \
}

struct limine_hhdm_response {
    uint64_t revision;
    uint64_t offset;
};

struct limine_hhdm_request {
    uint64_t id[4];
    uint64_t revision;
    struct limine_hhdm_response *response;
};


#define LIMINE_MEMMAP_REQUEST_ID { \
    LIMINE_COMMON_MAGIC, \
    UINT64_C(0x67cf3d9d378a806f), \
    UINT64_C(0xe304acdfc50c3c62) \
}

struct limine_memmap_entry {
    uint64_t base;
    uint64_t length;
    uint64_t type;
};

struct limine_memmap_response {
    uint64_t revision;
    uint64_t entry_count;
    struct limine_memmap_entry **entries;
};

struct limine_memmap_request {
    uint64_t id[4];
    uint64_t revision;
    struct limine_memmap_response *response;
};


/* Limine Module Request */

#define LIMINE_MODULE_REQUEST_ID { \
    LIMINE_COMMON_MAGIC, \
    UINT64_C(0x3e7e279702be32af), \
    UINT64_C(0xca1c4f3bd1280cee) \
}

struct limine_file {
    uint64_t revision;
    void *address;
    uint64_t size;
    char *path;
    char *string;
};

struct limine_module_response {
    uint64_t revision;
    uint64_t module_count;
    struct limine_file **modules;
};

struct limine_module_request {
    uint64_t id[4];
    uint64_t revision;
    struct limine_module_response *response;
};

#endif
