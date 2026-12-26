#include <assert.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include "limine.h"
#include "framebuffer.h"
#include "memory.h"

volatile struct limine_framebuffer_request framebuffer_request;
static bool test_backbuffer;
static uint32_t simulated_backbuffer[4096 / sizeof(uint32_t)];
static uint64_t next_physical_page = 0x1000;

bool memory_is_ready(void) { return test_backbuffer; }
uint64_t physical_alloc_page(void)
{
    uint64_t result = next_physical_page;
    next_physical_page += PAGE_SIZE;
    return result;
}
uint64_t memory_get_hhdm_offset(void)
{
    return (uint64_t)(uintptr_t)simulated_backbuffer - 0x1000;
}

int main(int argc, char **argv)
{
    test_backbuffer = argc > 1 && strcmp(argv[1], "backbuffer") == 0;
    uint32_t primary_pixels[4 * 4];
    uint32_t secondary_pixels[8 * 8];
    uint8_t edid[128] = {0};
    memset(primary_pixels, 0, sizeof(primary_pixels));
    memset(secondary_pixels, 0, sizeof(secondary_pixels));

    struct limine_framebuffer primary = {
        .address = primary_pixels,
        .width = 4,
        .height = 4,
        .pitch = 4 * 4,
        .bpp = 32,
        .memory_model = LIMINE_FRAMEBUFFER_RGB,
        .red_mask_size = 8, .red_mask_shift = 16,
        .green_mask_size = 8, .green_mask_shift = 8,
        .blue_mask_size = 8, .blue_mask_shift = 0
    };
    struct limine_framebuffer secondary = {
        .address = secondary_pixels,
        .width = 8,
        .height = 8,
        .pitch = 8 * 4,
        .bpp = 32,
        .memory_model = LIMINE_FRAMEBUFFER_RGB,
        .red_mask_size = 8, .red_mask_shift = 16,
        .green_mask_size = 8, .green_mask_shift = 8,
        .blue_mask_size = 8, .blue_mask_shift = 0,
        .edid_size = sizeof(edid), .edid = edid
    };
    struct limine_framebuffer *list[] = { &primary, &secondary };
    struct limine_framebuffer_response response = {
        .revision = 0, .framebuffer_count = 2, .framebuffers = list
    };
    framebuffer_request.response = &response;

    framebuffer_init();
    assert(framebuffer_output_count() == 2);
    assert(framebuffer_output_width(0) == 4);
    assert(framebuffer_output_height(1) == 8);
    assert(framebuffer_output_has_edid(1) == 1);

    framebuffer_pixel(1, 1, 0x00FF0000U);
    if (test_backbuffer)
        framebuffer_present();
    assert(primary_pixels[1 * 4 + 1] == 0x00FF0000U);
    assert(secondary_pixels[2 * 8 + 2] == 0x00FF0000U);
    assert(secondary_pixels[2 * 8 + 3] == 0x00FF0000U);
    assert(secondary_pixels[3 * 8 + 2] == 0x00FF0000U);
    assert(secondary_pixels[3 * 8 + 3] == 0x00FF0000U);
    assert(framebuffer_get_pixel(1, 1) == 0x00FF0000U);

    puts(test_backbuffer ?
         "framebuffer_multi_output_host_test (backbuffer): PASS" :
         "framebuffer_multi_output_host_test (direct): PASS");
    return 0;
}
