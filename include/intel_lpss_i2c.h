#ifndef INTEL_LPSS_I2C_H
#define INTEL_LPSS_I2C_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

bool intel_lpss_i2c_init(void);

bool intel_lpss_i2c_write(
    uint8_t address,
    const uint8_t *data,
    size_t length
);

bool intel_lpss_i2c_read(
    uint8_t address,
    uint8_t *data,
    size_t length
);

bool intel_lpss_i2c_ready(void);

#endif
