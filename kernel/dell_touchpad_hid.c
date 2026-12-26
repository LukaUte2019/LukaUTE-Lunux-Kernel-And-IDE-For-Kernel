#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#include "dell_touchpad.h"
#include "intel_lpss_i2c.h"
#include "serial.h"

/* Values recovered from this Dell G5 15 5500's supplied DSDT (dsdt.dsl):
   _SB.PCI0.I2C1.TPDA, _HID="DELL09E2", I2C address 0x2C,
   HID descriptor register 0x20, 400 kHz. */
#define DELL_TP_I2C_ADDRESS       0x2CU
#define DELL_TP_HID_DESC_REGISTER 0x20U
#define DELL_TP_HID_DESC_BYTES    30U
#define DELL_TP_MAX_REPORT_DESC   2048U
#define DELL_TP_MAX_INPUT_BYTES   512U
#define DELL_TP_EXPECTED_REPORTID 0x04U
#define DELL_TP_SET_POWER         0x08U
#define DELL_TP_RESET             0x01U
#define DELL_TP_POLL_TSC_CYCLES   10000000ULL /* about 4 ms at 2.5 GHz */

static dell_touchpad_state_t *touch_state;
static dell_touchpad_hid_descriptor_t hid_descriptor;
static uint8_t report_descriptor[DELL_TP_MAX_REPORT_DESC];
static uint8_t input_buffer[DELL_TP_MAX_INPUT_BYTES];
static size_t report_descriptor_size;
static bool hid_ready;
static uint64_t next_poll_tsc;
static uint32_t poll_errors;

static uint16_t le16(const uint8_t *p)
{
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static uint64_t read_tsc(void)
{
    uint32_t lo, hi;
    __asm__ volatile ("rdtsc" : "=a"(lo), "=d"(hi));
    return ((uint64_t)hi << 32) | lo;
}

static void delay_spin(uint32_t loops)
{
    while (loops--)
        __asm__ volatile ("pause");
}

static bool send_hid_command(uint8_t opcode, uint8_t argument)
{
    /* I2C-HID command encoding: command register, reportType|reportId,
       opcode. SET_POWER uses reportType=0, reportId=power state. */
    uint8_t command[4] = {
        (uint8_t)(hid_descriptor.command_register & 0xFFU),
        (uint8_t)(hid_descriptor.command_register >> 8),
        argument,
        opcode
    };
    return intel_lpss_i2c_write(DELL_TP_I2C_ADDRESS,
                                command, sizeof(command));
}

static void log_u16(const char *label, uint16_t value)
{
    serial_print(label);
    serial_print_hex(value);
    serial_print("\r\n");
}

bool dell_touchpad_hid_init(dell_touchpad_state_t *state)
{
    touch_state = state;
    hid_ready = false;
    next_poll_tsc = 0;
    poll_errors = 0;
    report_descriptor_size = 0;

    if (!state) {
        serial_print("Dell touchpad: no state object.\r\n");
        return false;
    }

    if (!intel_lpss_i2c_ready()) {
        serial_print("Dell touchpad: Intel LPSS I2C1 is unavailable.\r\n");
        return false;
    }

    uint8_t raw_descriptor[DELL_TP_HID_DESC_BYTES];
    if (!intel_lpss_i2c_read_register16(
            DELL_TP_I2C_ADDRESS,
            DELL_TP_HID_DESC_REGISTER,
            raw_descriptor,
            sizeof(raw_descriptor))) {
        serial_print("Dell touchpad: HID descriptor read failed at I2C 0x2C / register 0x20.\r\n");
        return false;
    }

    if (!dell_touchpad_parse_hid_descriptor(
            raw_descriptor, sizeof(raw_descriptor), &hid_descriptor)) {
        serial_print("Dell touchpad: invalid HID descriptor.\r\n");
        return false;
    }

    serial_print("Dell touchpad: HID-over-I2C descriptor found; VID=");
    serial_print_hex(hid_descriptor.vendor_id);
    serial_print(" PID=");
    serial_print_hex(hid_descriptor.product_id);
    serial_print("\r\n");
    log_u16("Dell touchpad: report descriptor bytes=", hid_descriptor.report_descriptor_length);
    log_u16("Dell touchpad: maximum input bytes=", hid_descriptor.max_input_length);

    if (!send_hid_command(DELL_TP_SET_POWER, 0x00U)) {
        serial_print("Dell touchpad: SET_POWER(ON) failed.\r\n");
        return false;
    }
    /* The HID-over-I2C spec allows devices time to wake after power-on. */
    delay_spin(30000000U);

    if (!send_hid_command(DELL_TP_RESET, 0x00U)) {
        serial_print("Dell touchpad: host RESET command failed.\r\n");
        return false;
    }
    delay_spin(3000000U);

    /* RESET completion is represented by a zero-length input response. */
    uint8_t reset_response[2] = { 0xFFU, 0xFFU };
    if (intel_lpss_i2c_read(DELL_TP_I2C_ADDRESS,
                            reset_response, sizeof(reset_response))) {
        serial_print("Dell touchpad: reset input length=");
        serial_print_hex(le16(reset_response));
        serial_print("\r\n");
    } else {
        serial_print("Dell touchpad: reset acknowledgement not readable; continuing with report descriptor probe.\r\n");
    }

    report_descriptor_size = hid_descriptor.report_descriptor_length;
    if (report_descriptor_size > sizeof(report_descriptor))
        report_descriptor_size = sizeof(report_descriptor);

    if (!intel_lpss_i2c_read_register16(
            DELL_TP_I2C_ADDRESS,
            hid_descriptor.report_descriptor_register,
            report_descriptor,
            report_descriptor_size)) {
        serial_print("Dell touchpad: report descriptor read failed.\r\n");
        return false;
    }

    if (!dell_touchpad_report_descriptor_has_id(
            report_descriptor, report_descriptor_size,
            DELL_TP_EXPECTED_REPORTID)) {
        serial_print("Dell touchpad WARNING: report descriptor does not advertise Report ID 0x04; built-in DELL09E2 decoder may not match this firmware.\r\n");
    } else {
        serial_print("Dell touchpad: HID Report ID 0x04 confirmed.\r\n");
    }

    hid_ready = true;
    serial_print("Dell touchpad: HID-over-I2C initialized; polled input enabled.\r\n");
    return true;
}

void dell_touchpad_hid_poll(void)
{
    if (!hid_ready || !touch_state)
        return;

    uint64_t now = read_tsc();
    if (next_poll_tsc && now < next_poll_tsc)
        return;
    next_poll_tsc = now + DELL_TP_POLL_TSC_CYCLES;

    size_t read_length = hid_descriptor.max_input_length;
    if (read_length > sizeof(input_buffer))
        read_length = sizeof(input_buffer);
    if (read_length < 4U)
        return;

    if (!intel_lpss_i2c_read(DELL_TP_I2C_ADDRESS,
                             input_buffer, read_length)) {
        poll_errors++;
        if (poll_errors == 1U || (poll_errors % 1000U) == 0U) {
            serial_print("Dell touchpad: input poll failed count=");
            serial_print_hex(poll_errors);
            serial_print("\r\n");
        }
        return;
    }

    uint16_t packet_length = le16(input_buffer);
    if (packet_length == 0U || packet_length == 0xFFFFU)
        return; /* No pending input report, or device-specific empty marker. */

    if (packet_length < 3U || packet_length > read_length) {
        poll_errors++;
        if (poll_errors == 1U)
            serial_print("Dell touchpad: malformed I2C-HID input length.\r\n");
        return;
    }

    /* HID-over-I2C input transfers begin with a 16-bit byte count. The HID
       report (including its Report ID) begins immediately after that count. */
    (void)dell_touchpad_process_report(
        touch_state,
        input_buffer + 2U,
        (size_t)packet_length - 2U);
}

bool dell_touchpad_hid_ready(void)
{
    return hid_ready;
}
