#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#include "intel_lpss_i2c.h"
#include "pci.h"
#include "memory.h"
#include "serial.h"

/* DesignWare APB I2C register offsets (Intel LPSS integration). */
#define DW_IC_CON              0x00U
#define DW_IC_TAR              0x04U
#define DW_IC_DATA_CMD         0x10U
#define DW_IC_SS_SCL_HCNT      0x14U
#define DW_IC_SS_SCL_LCNT      0x18U
#define DW_IC_FS_SCL_HCNT      0x1CU
#define DW_IC_FS_SCL_LCNT      0x20U
#define DW_IC_INTR_STAT        0x2CU
#define DW_IC_INTR_MASK        0x30U
#define DW_IC_RAW_INTR_STAT    0x34U
#define DW_IC_RX_TL            0x38U
#define DW_IC_TX_TL            0x3CU
#define DW_IC_CLR_INTR         0x40U
#define DW_IC_CLR_TX_ABRT      0x54U
#define DW_IC_ENABLE           0x6CU
#define DW_IC_STATUS           0x70U
#define DW_IC_TXFLR            0x74U
#define DW_IC_RXFLR            0x78U
#define DW_IC_TX_ABRT_SOURCE   0x80U
#define DW_IC_ENABLE_STATUS    0x9CU
#define DW_IC_SDA_HOLD         0x7CU
#define DW_IC_COMP_PARAM_1     0xF4U
#define DW_IC_COMP_TYPE        0xFCU

#define DW_IC_COMP_TYPE_VALUE  0x44570140U
#define DW_IC_STATUS_ACTIVITY  (1U << 0)
#define DW_IC_STATUS_TFNF      (1U << 1)
#define DW_IC_STATUS_TFE       (1U << 2)
#define DW_IC_STATUS_RFNE      (1U << 3)
#define DW_IC_INTR_TX_ABRT     (1U << 6)
#define DW_IC_CMD_READ         (1U << 8)
#define DW_IC_CMD_STOP         (1U << 9)
#define DW_IC_CMD_RESTART      (1U << 10)
#define DW_IC_ENABLE_BIT       (1U << 0)

#define I2C_TX_FIFO_DEPTH      16U
#define I2C_TIMEOUT_SPINS      5000000U
#define I2C_MMIO_BYTES         0x1000U

/* Intel LPSS PCI core-private registers (BAR0-relative). */
#define LPSS_PRIV_RESETS       0x204U
#define LPSS_PRIV_REMAP_ADDR   0x240U
#define LPSS_PRIV_CAPS         0x2FCU
#define LPSS_RESET_FUNC        (1U << 0)
#define LPSS_RESET_APB         (1U << 1)
#define LPSS_PRIV_TYPE_MASK    (0xFU << 4)
#define LPSS_PRIV_TYPE_I2C    0U

/* CML-H/Comet Lake LPSS I2C input clock; Dell G5 5500 uses 8086:06E9. */
#define DELL_CML_I2C_INPUT_HZ  216000000U

static volatile uint32_t *i2c_regs;
static bool i2c_initialized;
static uint8_t current_target = 0xFFU;
static uint32_t tx_fifo_depth = I2C_TX_FIFO_DEPTH;
static uint32_t transfer_errors;

static inline uint32_t reg_read(uint32_t offset)
{
    return i2c_regs[offset / sizeof(uint32_t)];
}

static inline void reg_write(uint32_t offset, uint32_t value)
{
    i2c_regs[offset / sizeof(uint32_t)] = value;
    __asm__ volatile ("mfence" ::: "memory");
}

static uint64_t read_tsc(void)
{
    uint32_t lo, hi;
    __asm__ volatile ("rdtsc" : "=a"(lo), "=d"(hi));
    return ((uint64_t)hi << 32) | lo;
}

static void cpuid_leaf(uint32_t leaf, uint32_t subleaf,
                       uint32_t *a, uint32_t *b,
                       uint32_t *c, uint32_t *d)
{
    uint32_t ra, rb, rc, rd;
    __asm__ volatile ("cpuid"
        : "=a"(ra), "=b"(rb), "=c"(rc), "=d"(rd)
        : "a"(leaf), "c"(subleaf));
    if (a) *a = ra;
    if (b) *b = rb;
    if (c) *c = rc;
    if (d) *d = rd;
}

static uint64_t tsc_frequency_hz(void)
{
    uint32_t max_leaf, a, b, c, d;
    cpuid_leaf(0, 0, &max_leaf, NULL, NULL, NULL);
    if (max_leaf >= 0x15U) {
        cpuid_leaf(0x15U, 0, &a, &b, &c, &d);
        if (a && b && c)
            return ((uint64_t)c * (uint64_t)b) / (uint64_t)a;
    }
    if (max_leaf >= 0x16U) {
        cpuid_leaf(0x16U, 0, &a, &b, &c, &d);
        if (a)
            return (uint64_t)a * 1000000ULL;
    }
    return 0;
}

static void delay_ms(uint32_t milliseconds)
{
    uint64_t hz = tsc_frequency_hz();
    if (hz) {
        uint64_t start = read_tsc();
        uint64_t ticks = (hz / 1000ULL) * milliseconds;
        while ((read_tsc() - start) < ticks)
            __asm__ volatile ("pause");
    } else {
        /* Conservative fallback for CPUs that do not enumerate TSC rate. */
        volatile uint64_t loops = (uint64_t)milliseconds * 5000000ULL;
        while (loops--)
            __asm__ volatile ("pause");
    }
}

static bool lpss_core_initialize(uint64_t physical_base)
{
    uint32_t caps = reg_read(LPSS_PRIV_CAPS);
    uint32_t device_type = (caps & LPSS_PRIV_TYPE_MASK) >> 4;

    serial_print("LPSS I2C: private CAPS=");
    serial_print_hex(caps);
    serial_print(" type=");
    serial_print_hex(device_type);
    serial_print("\r\n");

    if (device_type != LPSS_PRIV_TYPE_I2C) {
        serial_print("LPSS I2C: private capability block does not identify an I2C function.\r\n");
        return false;
    }

    /* Intel's LPSS core initialization sequence: assert both function and
     * APB reset, deassert them, then program the BAR remap address. */
    reg_write(LPSS_PRIV_RESETS, 0U);
    for (volatile uint32_t wait = 0; wait < 10000U; ++wait)
        __asm__ volatile ("pause");
    reg_write(LPSS_PRIV_RESETS, LPSS_RESET_FUNC | LPSS_RESET_APB);

    uint32_t resets = reg_read(LPSS_PRIV_RESETS);
    if ((resets & (LPSS_RESET_FUNC | LPSS_RESET_APB)) !=
        (LPSS_RESET_FUNC | LPSS_RESET_APB)) {
        serial_print("LPSS I2C: failed to deassert private reset.\r\n");
        return false;
    }

    reg_write(LPSS_PRIV_REMAP_ADDR, (uint32_t)physical_base);
    reg_write(LPSS_PRIV_REMAP_ADDR + 4U,
              (uint32_t)(physical_base >> 32));
    if (reg_read(LPSS_PRIV_REMAP_ADDR) != (uint32_t)physical_base ||
        reg_read(LPSS_PRIV_REMAP_ADDR + 4U) !=
            (uint32_t)(physical_base >> 32)) {
        serial_print("LPSS I2C: BAR remap register verification failed.\r\n");
        return false;
    }

    serial_print("LPSS I2C: private reset deasserted; BAR remap programmed.\r\n");
    return true;
}

static bool wait_register(uint32_t offset,
                          uint32_t mask,
                          bool set,
                          uint32_t spins)
{
    while (spins--) {
        bool present = (reg_read(offset) & mask) != 0;
        if (present == set)
            return true;
        __asm__ volatile ("pause");
    }
    return false;
}

static bool controller_disable(void)
{
    reg_write(DW_IC_ENABLE, 0);
    return wait_register(DW_IC_ENABLE_STATUS, DW_IC_ENABLE_BIT,
                         false, I2C_TIMEOUT_SPINS);
}

static bool controller_enable(void)
{
    reg_write(DW_IC_ENABLE, DW_IC_ENABLE_BIT);
    return wait_register(DW_IC_ENABLE_STATUS, DW_IC_ENABLE_BIT,
                         true, I2C_TIMEOUT_SPINS);
}

static bool controller_select_target(uint8_t address)
{
    if (address > 0x7FU)
        return false;
    if (current_target == address)
        return true;

    if (!wait_register(DW_IC_STATUS, DW_IC_STATUS_ACTIVITY,
                       false, I2C_TIMEOUT_SPINS))
        return false;
    if (!controller_disable())
        return false;

    (void)reg_read(DW_IC_CLR_INTR);
    (void)reg_read(DW_IC_CLR_TX_ABRT);
    reg_write(DW_IC_TAR, address & 0x7FU);

    if (!controller_enable())
        return false;

    current_target = address;
    return true;
}

static bool transfer_aborted(void)
{
    if (!(reg_read(DW_IC_RAW_INTR_STAT) & DW_IC_INTR_TX_ABRT))
        return false;

    uint32_t source = reg_read(DW_IC_TX_ABRT_SOURCE);
    (void)reg_read(DW_IC_CLR_TX_ABRT);

    serial_print("LPSS I2C: transaction aborted, source=");
    serial_print_hex(source);
    serial_print("\r\n");
    transfer_errors++;
    return true;
}

static bool i2c_transfer(uint8_t address,
                         const uint8_t *tx,
                         size_t tx_length,
                         uint8_t *rx,
                         size_t rx_length)
{
    if (!i2c_initialized || !i2c_regs || address > 0x7FU ||
        (tx_length && !tx) || (rx_length && !rx) ||
        (tx_length == 0 && rx_length == 0) ||
        tx_length > 4096U || rx_length > 4096U)
        return false;

    if (!controller_select_target(address)) {
        transfer_errors++;
        return false;
    }

    if (!wait_register(DW_IC_STATUS, DW_IC_STATUS_ACTIVITY,
                       false, I2C_TIMEOUT_SPINS)) {
        transfer_errors++;
        return false;
    }

    size_t tx_sent = 0;
    size_t reads_queued = 0;
    size_t reads_received = 0;
    uint32_t spins = I2C_TIMEOUT_SPINS;

    while (tx_sent < tx_length || reads_queued < rx_length ||
           reads_received < rx_length) {
        bool progressed = false;

        if (transfer_aborted())
            return false;

        /* Queue write bytes first. For a combined transaction, omit STOP so
           the first read command can issue a repeated START. */
        while (tx_sent < tx_length &&
               (reg_read(DW_IC_STATUS) & DW_IC_STATUS_TFNF)) {
            uint32_t command = tx[tx_sent];
            if (tx_sent + 1U == tx_length && rx_length == 0)
                command |= DW_IC_CMD_STOP;
            reg_write(DW_IC_DATA_CMD, command);
            tx_sent++;
            progressed = true;
        }

        /* Read commands are queued after all register/address bytes. */
        while (reads_queued < rx_length &&
               (reg_read(DW_IC_STATUS) & DW_IC_STATUS_TFNF)) {
            uint32_t command = DW_IC_CMD_READ;
            if (reads_queued == 0 && tx_length != 0)
                command |= DW_IC_CMD_RESTART;
            if (reads_queued + 1U == rx_length)
                command |= DW_IC_CMD_STOP;
            reg_write(DW_IC_DATA_CMD, command);
            reads_queued++;
            progressed = true;
        }

        /* Drain received bytes on every pass to prevent RX FIFO overflow. */
        while (reads_received < rx_length &&
               (reg_read(DW_IC_STATUS) & DW_IC_STATUS_RFNE)) {
            rx[reads_received++] = (uint8_t)(reg_read(DW_IC_DATA_CMD) & 0xFFU);
            progressed = true;
        }

        if (!spins--) {
            serial_print("LPSS I2C: transfer timeout.\r\n");
            transfer_errors++;
            (void)reg_read(DW_IC_CLR_INTR);
            return false;
        }

        if (!progressed)
            __asm__ volatile ("pause");
    }

    if (!wait_register(DW_IC_STATUS, DW_IC_STATUS_TFE, true,
                       I2C_TIMEOUT_SPINS) ||
        !wait_register(DW_IC_STATUS, DW_IC_STATUS_ACTIVITY, false,
                       I2C_TIMEOUT_SPINS)) {
        serial_print("LPSS I2C: controller did not become idle.\r\n");
        transfer_errors++;
        return false;
    }

    (void)reg_read(DW_IC_CLR_INTR);
    return true;
}

bool intel_lpss_i2c_init(void)
{
    i2c_initialized = false;
    i2c_regs = NULL;
    current_target = 0xFFU;
    transfer_errors = 0;

    pci_device_t device;
    if (!pci_find_intel_lpss_i2c(&device)) {
        serial_print("LPSS I2C: Intel 8086:06E9 (I2C1) not found.\r\n");
        return false;
    }

    serial_print("LPSS I2C: selected PCI ");
    serial_print_hex(device.bus);
    serial_print(":");
    serial_print_hex(device.device);
    serial_print(".");
    serial_print_hex(device.function);
    serial_print(" VID:DID=");
    serial_print_hex(device.vendor_id);
    serial_print(":");
    serial_print_hex(device.device_id);
    serial_print("\r\n");

    /* The Dell DSDT's I2C1._PS0 calls SOD0(IC01), which writes zero to
     * config-space byte 0x84. Do this before touching the BAR. */
    if (!pci_lpss_i2c_power_on(&device)) {
        serial_print("LPSS I2C: failed to enter D0 through PMEC 0x84.\r\n");
        return false;
    }
    delay_ms(10U); /* PCI D3->D0 device-ready delay. */

    uint32_t bar_low = device.bar[0];
    uint32_t bar_high = device.bar[1];
    uint64_t physical_base;

    if (bar_low & 1U) {
        serial_print("LPSS I2C: I2C1 BAR0 is an I/O BAR; expected MMIO.\r\n");
        return false;
    }

    uint32_t bar_type = (bar_low >> 1) & 0x3U;
    if (bar_type == 0x2U) {
        physical_base = ((uint64_t)bar_high << 32) |
                        (uint64_t)(bar_low & 0xFFFFFFF0U);
    } else if (bar_type == 0x0U) {
        physical_base = (uint64_t)(bar_low & 0xFFFFFFF0U);
    } else {
        serial_print("LPSS I2C: unsupported BAR type.\r\n");
        return false;
    }

    if (physical_base == 0) {
        serial_print("LPSS I2C: I2C1 BAR0 is not assigned.\r\n");
        return false;
    }

    pci_enable_memory_space(&device);
    pci_enable_bus_master(&device);

    i2c_regs = (volatile uint32_t *)memory_map_mmio(
        physical_base, I2C_MMIO_BYTES);
    if (!i2c_regs) {
        serial_print("LPSS I2C: could not map controller MMIO.\r\n");
        return false;
    }

    if (!lpss_core_initialize(physical_base)) {
        i2c_regs = NULL;
        return false;
    }

    /* Core reset can disable the DesignWare block; explicitly leave it
     * disabled before setting its clock timing and transfer registers. */
    reg_write(DW_IC_ENABLE, 0U);
    delay_ms(1U);

    uint32_t component = reg_read(DW_IC_COMP_TYPE);
    serial_print("LPSS I2C: 8086:06E9 BAR0 MMIO=");
    serial_print_hex((uint32_t)physical_base);
    serial_print(" COMP_TYPE=");
    serial_print_hex(component);
    serial_print("\r\n");

    if (component != DW_IC_COMP_TYPE_VALUE) {
        serial_print("LPSS I2C: unexpected DesignWare COMP_TYPE; refusing MMIO programming.\r\n");
        i2c_regs = NULL;
        return false;
    }

    uint32_t parameters = reg_read(DW_IC_COMP_PARAM_1);
    uint32_t reported_depth = ((parameters >> 16) & 0xFFU) + 1U;
    if (reported_depth >= 2U && reported_depth <= 256U)
        tx_fifo_depth = reported_depth;
    else
        tx_fifo_depth = I2C_TX_FIFO_DEPTH;

    if (!controller_disable()) {
        serial_print("LPSS I2C: controller disable timed out.\r\n");
        i2c_regs = NULL;
        return false;
    }

    /* 400 kHz Fast-mode timing for the Comet Lake-H 216 MHz LPSS clock.
       216 + 324 cycles gives a conservative 2.5 us SCL period. */
    reg_write(DW_IC_CON, (1U << 0) | (2U << 1) |
                         (1U << 5) | (1U << 6));
    reg_write(DW_IC_FS_SCL_HCNT, 216U);
    reg_write(DW_IC_FS_SCL_LCNT, 324U);
    /* CML-H LPSS software node supplies 230 ns SDA hold-time. */
    reg_write(DW_IC_SDA_HOLD, 50U); /* ceil(216 MHz * 230 ns) */
    reg_write(DW_IC_SS_SCL_HCNT, 1000U);
    reg_write(DW_IC_SS_SCL_LCNT, 1100U);
    reg_write(DW_IC_INTR_MASK, 0U); /* Polled operation; GPIO IRQ not wired yet. */
    reg_write(DW_IC_RX_TL, 0U);
    reg_write(DW_IC_TX_TL, 0U);
    (void)reg_read(DW_IC_CLR_INTR);
    (void)reg_read(DW_IC_CLR_TX_ABRT);

    if (!controller_enable()) {
        serial_print("LPSS I2C: controller enable timed out.\r\n");
        i2c_regs = NULL;
        return false;
    }

    i2c_initialized = true;
    serial_print("LPSS I2C: DesignWare controller ready; polling mode, FIFO=");
    serial_print_hex(tx_fifo_depth);
    serial_print("\r\n");
    return true;
}

bool intel_lpss_i2c_ready(void)
{
    return i2c_initialized;
}

bool intel_lpss_i2c_write(uint8_t address,
                          const uint8_t *data,
                          size_t length)
{
    return i2c_transfer(address, data, length, NULL, 0);
}

bool intel_lpss_i2c_read(uint8_t address,
                         uint8_t *data,
                         size_t length)
{
    return i2c_transfer(address, NULL, 0, data, length);
}

bool intel_lpss_i2c_read_register16(uint8_t address,
                                    uint16_t reg,
                                    uint8_t *data,
                                    size_t length)
{
    uint8_t reg_bytes[2] = {
        (uint8_t)(reg & 0xFFU),
        (uint8_t)(reg >> 8)
    };
    return i2c_transfer(address, reg_bytes, sizeof(reg_bytes), data, length);
}
