#ifndef MEMORY_H
#define MEMORY_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#define PAGE_SIZE 4096ULL

void memory_init(void);
uint64_t physical_alloc_page(void);
uint64_t memory_get_hhdm_offset(void);
bool memory_is_ready(void);
void *memory_map_mmio(uint64_t physical_address, size_t size);

#endif
