#ifndef SERIAL_H
#define SERIAL_H

#include <stdint.h>
#include <stddef.h>

void serial_init(void);
void serial_print(const char *s);
void serial_write(const char *data, size_t length);
void serial_print_hex(uint32_t value);

#endif
