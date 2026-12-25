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

/* Minimal process address-space primitives for x86-64 user mode. */
uint64_t memory_current_address_space(void);
uint64_t memory_create_address_space(void);
bool memory_map_user_page(uint64_t root_physical, uint64_t virtual_address,
                          uint64_t physical_address, bool writable);
bool memory_map_user_page_ex(uint64_t root_physical, uint64_t virtual_address,
                             uint64_t physical_address, bool writable,
                             bool executable);
void memory_switch_address_space(uint64_t root_physical);
bool memory_validate_user_range(const void *address, size_t length);
bool memory_validate_user_write_range(const void *address, size_t length);
bool memory_read_address_space(uint64_t root_physical, uint64_t virtual_address,
                               void *destination, size_t length);
bool memory_write_address_space(uint64_t root_physical, uint64_t virtual_address,
                                const void *source, size_t length);
void *memory_physical_to_virtual(uint64_t physical_address);

#endif
