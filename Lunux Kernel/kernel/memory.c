#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#include "limine.h"
#include "memory.h"
#include "serial.h"

#define MEMMAP_USABLE       0
#define MAX_MEMORY_REGIONS  128

#define PTE_PRESENT         (1ULL << 0)
#define PTE_WRITABLE        (1ULL << 1)
#define PTE_PWT             (1ULL << 3)
#define PTE_PCD             (1ULL << 4)

#define PAGE_ADDRESS_MASK   0x000FFFFFFFFFF000ULL

typedef struct {
    uint64_t next;
    uint64_t end;
} memory_region_t;

static memory_region_t regions[MAX_MEMORY_REGIONS];

static size_t region_count = 0;
static size_t current_region = 0;

static uint64_t hhdm_offset = 0;
static uint64_t mmio_region_base = 0;
static uint64_t mmio_next_virtual = 0;
static uint8_t map_failure_stage = 0;

#define PML4_REGION_SIZE (1ULL << 39)

static bool memory_ready = false;

/* Limine memory map request */

__attribute__((used, section(".limine_requests"), aligned(8)))
static volatile struct limine_memmap_request memmap_request = {
    .id = LIMINE_MEMMAP_REQUEST_ID,
    .revision = 0,
    .response = NULL
};

/* Limine HHDM request */

__attribute__((used, section(".limine_requests"), aligned(8)))
static volatile struct limine_hhdm_request hhdm_request = {
    .id = LIMINE_HHDM_REQUEST_ID,
    .revision = 0,
    .response = NULL
};

/* Read current CR3 */

static inline uint64_t read_cr3(void)
{
    uint64_t value;

    __asm__ volatile (
        "mov %%cr3, %0"
        : "=r"(value)
    );

    return value;
}

/* Invalidate one virtual address */

static inline void invalidate_page(uint64_t address)
{
    __asm__ volatile (
        "invlpg (%0)"
        :
        : "r"((void *)(uintptr_t)address)
        : "memory"
    );
}

/* Convert a physical page-table address to HHDM */

static uint64_t *physical_to_virtual(uint64_t physical)
{
    return (uint64_t *)(uintptr_t)(hhdm_offset + physical);
}



static void memory_print_number(uint32_t value)
{
    char digits[10];
    uint32_t n = 0;

    if (value == 0) {
        serial_print("0");
        return;
    }

    while (value && n < sizeof(digits)) {
        digits[n++] = (char)('0' + (value % 10));
        value /= 10;
    }

    while (n) {
        char out[2] = { digits[--n], 0 };
        serial_print(out);
    }
}

/*
 * Reserve an entirely unused PML4 slot for MMIO mappings.
 * Limine may already occupy the old fixed MMIO address with a large page
 * or another mapping.  A fresh PML4 slot avoids colliding with those entries.
 */
static bool reserve_mmio_region(void)
{
    uint64_t cr3 = read_cr3();
    uint64_t pml4_physical = cr3 & PAGE_ADDRESS_MASK;

    if (pml4_physical == 0 || hhdm_offset == 0)
        return false;

    uint64_t *pml4 = physical_to_virtual(pml4_physical);
    int selected = -1;

    /* Prefer unused lower-half slots; kernel and HHDM remain untouched. */
    for (int i = 255; i >= 1; i--) {
        if ((pml4[i] & PTE_PRESENT) == 0) {
            selected = i;
            break;
        }
    }

    /* Fallback to unused upper-half slots, excluding HHDM and kernel slots. */
    if (selected < 0) {
        for (int i = 510; i >= 257; i--) {
            if ((pml4[i] & PTE_PRESENT) == 0) {
                selected = i;
                break;
            }
        }
    }

    if (selected < 0)
        return false;

    uint64_t base = (uint64_t)selected << 39;

    if (selected >= 256)
        base |= 0xFFFF000000000000ULL;

    mmio_region_base = base;
    mmio_next_virtual = base;

    serial_print("MEM: Reserved MMIO PML4 slot ");
    memory_print_number((uint32_t)selected);
    serial_print(".\r\n");

    return true;
}

/* Clear an allocated physical page */

static void zero_page(uint64_t physical_address)
{
    volatile uint64_t *page =
        (volatile uint64_t *)(uintptr_t)
        (hhdm_offset + physical_address);

    for (size_t i = 0; i < PAGE_SIZE / sizeof(uint64_t); i++) {
        page[i] = 0;
    }
}

/* Initialize physical memory manager */

void memory_init(void)
{
    serial_print("MEM: Initializing memory manager...\r\n");

    memory_ready = false;
    region_count = 0;
    current_region = 0;
    mmio_region_base = 0;
    mmio_next_virtual = 0;
    map_failure_stage = 0;

    if (memmap_request.response == NULL) {
        serial_print("MEM ERROR: Memory map unavailable!\r\n");
        return;
    }

    if (hhdm_request.response == NULL) {
        serial_print("MEM ERROR: HHDM unavailable!\r\n");
        return;
    }

    hhdm_offset = hhdm_request.response->offset;

    struct limine_memmap_response *map =
        memmap_request.response;

    for (uint64_t i = 0; i < map->entry_count; i++) {

        struct limine_memmap_entry *entry =
            map->entries[i];

        if (entry == NULL || entry->type != MEMMAP_USABLE)
            continue;

        if (entry->base > UINT64_MAX - entry->length)
            continue;

        uint64_t start =
            (entry->base + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);

        uint64_t end =
            (entry->base + entry->length) & ~(PAGE_SIZE - 1);

        /* Physical address 0 is the allocator's failure sentinel. */
        if (start == 0)
            start = PAGE_SIZE;

        if (end <= start)
            continue;

        if (region_count >= MAX_MEMORY_REGIONS) {
            serial_print("MEM WARNING: Region limit reached.\r\n");
            break;
        }

        regions[region_count].next = start;
        regions[region_count].end = end;

        region_count++;
    }

    if (region_count == 0) {
        serial_print("MEM ERROR: No usable RAM regions!\r\n");
        return;
    }

    memory_ready = true;

    serial_print("MEM: Memory manager ready.\r\n");
}

/* Allocate one physical page */

uint64_t physical_alloc_page(void)
{
    if (!memory_ready)
        return 0;

    while (current_region < region_count) {

        memory_region_t *region =
            &regions[current_region];

        if (region->next <= region->end &&
            region->end - region->next >= PAGE_SIZE) {

            uint64_t result = region->next;

            region->next += PAGE_SIZE;

            /* Never return physical page zero: 0 means allocation failure. */
            if (result == 0)
                continue;

            zero_page(result);

            return result;
        }

        current_region++;
    }

    serial_print("MEM ERROR: Out of physical memory!\r\n");

    return 0;
}

/* Allocate a new zeroed page-table page */

static uint64_t *allocate_table(void)
{
    uint64_t physical = physical_alloc_page();

    if (physical == 0)
        return NULL;

    return physical_to_virtual(physical);
}

/*
 * Map one 4 KiB page.
 *
 * Uses four-level x86-64 paging:
 * PML4 -> PDPT -> PD -> PT
 */

static bool map_page(uint64_t virtual_address,
                     uint64_t physical_address)
{
    map_failure_stage = 1;
    uint64_t cr3 = read_cr3();

    uint64_t pml4_physical = cr3 & PAGE_ADDRESS_MASK;

    if (pml4_physical == 0)
        return false;

    uint64_t *pml4 =
        physical_to_virtual(pml4_physical);

    uint64_t pml4_index =
        (virtual_address >> 39) & 0x1FF;

    uint64_t pdpt_index =
        (virtual_address >> 30) & 0x1FF;

    uint64_t pd_index =
        (virtual_address >> 21) & 0x1FF;

    uint64_t pt_index =
        (virtual_address >> 12) & 0x1FF;

    /* PML4 */

    uint64_t *pml4_entry = &pml4[pml4_index];

    map_failure_stage = 2;
    if (!(*pml4_entry & PTE_PRESENT)) {

        uint64_t *new_table = allocate_table();

        if (new_table == NULL)
            return false;

        *pml4_entry =
            ((uint64_t)(uintptr_t)new_table - hhdm_offset)
            | PTE_PRESENT | PTE_WRITABLE;
    }

    *pml4_entry |= PTE_WRITABLE;

    /* PDPT */

    map_failure_stage = 3;
    uint64_t *pdpt =
        physical_to_virtual(*pml4_entry & PAGE_ADDRESS_MASK);

    uint64_t *pdpt_entry = &pdpt[pdpt_index];

    if (!(*pdpt_entry & PTE_PRESENT)) {

        uint64_t *new_table = allocate_table();

        if (new_table == NULL)
            return false;

        *pdpt_entry =
            ((uint64_t)(uintptr_t)new_table - hhdm_offset)
            | PTE_PRESENT | PTE_WRITABLE;
    }

    if (*pdpt_entry & (1ULL << 7)) {
        map_failure_stage = 4;
        return false;
    }

    *pdpt_entry |= PTE_WRITABLE;

    /* Page directory */

    map_failure_stage = 5;
    uint64_t *pd =
        physical_to_virtual(*pdpt_entry & PAGE_ADDRESS_MASK);

    uint64_t *pd_entry = &pd[pd_index];

    if (!(*pd_entry & PTE_PRESENT)) {

        uint64_t *new_table = allocate_table();

        if (new_table == NULL)
            return false;

        *pd_entry =
            ((uint64_t)(uintptr_t)new_table - hhdm_offset)
            | PTE_PRESENT | PTE_WRITABLE;
    }

    if (*pd_entry & (1ULL << 7)) {
        map_failure_stage = 6;
        return false;
    }

    *pd_entry |= PTE_WRITABLE;

    /* Page table */

    map_failure_stage = 7;
    uint64_t *pt =
        physical_to_virtual(*pd_entry & PAGE_ADDRESS_MASK);

    uint64_t *pt_entry = &pt[pt_index];

    /* Never overwrite an existing mapping. */

    if (*pt_entry & PTE_PRESENT) {
        map_failure_stage = 8;
        return false;
    }

    *pt_entry =
        (physical_address & PAGE_ADDRESS_MASK)
        | PTE_PRESENT
        | PTE_WRITABLE
        | PTE_PCD
        | PTE_PWT;

    invalidate_page(virtual_address);
    map_failure_stage = 0;

    return true;
}

/*
 * Map a physical MMIO range into the dedicated
 * virtual MMIO region.
 */

void *memory_map_mmio(uint64_t physical_address, size_t size)
{
    if (!memory_ready || size == 0)
        return NULL;

    if (physical_address > UINT64_MAX - size)
        return NULL;

    uint64_t physical_start =
        physical_address & ~(PAGE_SIZE - 1);

    uint64_t offset = physical_address - physical_start;

    if ((uint64_t)size > UINT64_MAX - offset)
        return NULL;

    uint64_t total_size = offset + (uint64_t)size;

    if (total_size > UINT64_MAX - (PAGE_SIZE - 1))
        return NULL;

    uint64_t mapped_size =
        (total_size + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);

    if (physical_start > PAGE_ADDRESS_MASK ||
        mapped_size - PAGE_SIZE > PAGE_ADDRESS_MASK - physical_start)
        return NULL;

    if (mmio_region_base == 0 && !reserve_mmio_region()) {
        serial_print("MEM ERROR: No free PML4 slot for MMIO.\r\n");
        return NULL;
    }

    uint64_t used = mmio_next_virtual - mmio_region_base;

    if (used > PML4_REGION_SIZE ||
        mapped_size > PML4_REGION_SIZE - used) {
        serial_print("MEM ERROR: MMIO virtual region exhausted.\r\n");
        return NULL;
    }

    uint64_t virtual_start = mmio_next_virtual;

    serial_print("MEM: Mapping MMIO region...\r\n");

    for (uint64_t i = 0; i < mapped_size; i += PAGE_SIZE) {
        if (!map_page(virtual_start + i, physical_start + i)) {
            serial_print("MEM ERROR: MMIO page mapping failed; stage=");
            memory_print_number(map_failure_stage);
            serial_print(" page=");
            memory_print_number((uint32_t)(i / PAGE_SIZE));
            serial_print("\r\n");
            return NULL;
        }
    }

    mmio_next_virtual += mapped_size;

    serial_print("MEM: MMIO mapping complete.\r\n");

    return (void *)(uintptr_t)(virtual_start + offset);
}

/* Return HHDM offset */

uint64_t memory_get_hhdm_offset(void)
{
    return hhdm_offset;
}

/* Check memory manager status */

bool memory_is_ready(void)
{
    return memory_ready;
}
