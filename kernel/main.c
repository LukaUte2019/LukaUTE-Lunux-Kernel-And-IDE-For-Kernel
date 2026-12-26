#include <stdint.h>
#include <stddef.h>

#include "limine.h"
#include "arch.h"
#include "framebuffer.h"
#include "desktop.h"
#include "cursor.h"
#include "xhci.h"
#include "memory.h"
#include "serial.h"
#include "pci.h"
#include "intel_lpss_i2c.h"
#include "vfs.h"
#include "lnx.h"
#include "block.h"
#include "usb_msc.h"
#include "input.h"
#include "dell_touchpad.h"
#include "mouse.h"
#include "keyboard_ps2.h"
#include "usb_hid.h"

/* Dell touchpad state */

static dell_touchpad_state_t dell_touchpad;

/* Limine requests */

__attribute__((used, section(".limine_requests")))
static volatile uint64_t base_revision[] = LIMINE_BASE_REVISION(6);

__attribute__((used, section(".limine_requests")))
volatile struct limine_framebuffer_request framebuffer_request = {
    .id = LIMINE_FRAMEBUFFER_REQUEST_ID,
    .revision = 0,
    .response = NULL
};

__attribute__((used, section(".limine_requests_start"), aligned(8)))
static volatile uint64_t requests_start[] = LIMINE_REQUESTS_START_MARKER;

__attribute__((used, section(".limine_requests_end"), aligned(8)))
static volatile uint64_t requests_end[] = LIMINE_REQUESTS_END_MARKER;

/* Halt */

static __attribute__((noreturn)) void halt(void)
{
    for (;;) {
        __asm__ volatile ("cli; hlt");
    }
}

/* Kernel entry */

__attribute__((used, noreturn))
void kmain(void)
{
    serial_init();

    serial_print("\r\nLukaUTE starting...\r\n");

    /* Check Limine */

    if (!LIMINE_BASE_REVISION_SUPPORTED(base_revision)) {
        serial_print("ERROR: Limine revision unsupported.\r\n");
        halt();
    }

    /* Check framebuffer */

    if (!framebuffer_request.response ||
        framebuffer_request.response->framebuffer_count == 0) {
        serial_print("ERROR: No framebuffer.\r\n");
        halt();
    }

    /* Initialize physical memory manager */

    serial_print("Initializing memory manager...\r\n");

    memory_init();

    if (!memory_is_ready()) {
        serial_print("ERROR: Memory manager initialization failed!\r\n");
        halt();
    }

    serial_print("Memory manager ready!\r\n");

    /* Install the privilege-transition and exception infrastructure. */
    if (arch_init() != 0) {
        serial_print("ERROR: x86-64 architecture initialization failed!\r\n");
        halt();
    }

    /* Inventory GPU/display devices before initializing the boot framebuffer. */
    pci_debug_display_controllers();

    /* Inspect Intel LPSS I2C PCI controller */

    serial_print("Inspecting Intel LPSS I2C controller...\r\n");

    pci_debug_intel_lpss_i2c();
    if (!intel_lpss_i2c_init()) {
        serial_print("Dell touchpad: LPSS I2C1 transport is not available.\r\n");
    }

    /* Initialize framebuffer */

    serial_print("Initializing framebuffer...\r\n");

    framebuffer_init();

    serial_print("Framebuffer outputs exposed by firmware: ");
    serial_print_hex(framebuffer_output_count());
    serial_print("\r\n");
    for (uint32_t output = 0; output < framebuffer_output_count(); output++) {
        serial_print("Framebuffer output ");
        serial_print_hex(output);
        serial_print(" mode=");
        serial_print_hex(framebuffer_output_width(output));
        serial_print("x");
        serial_print_hex(framebuffer_output_height(output));
        serial_print(" EDID=");
        serial_print(framebuffer_output_has_edid(output) ? "yes" : "no");
        serial_print("\r\n");
    }

    if (framebuffer_backbuffer_active()) {
        serial_print("Framebuffer: backbuffer enabled.\r\n");
    } else {
        serial_print("Framebuffer WARNING: backbuffer allocation failed.\r\n");
    }

    /* Initialize GUI */

    serial_print("Initializing LukaUTE GUI...\r\n");

    desktop_init();
    desktop_draw();

    /* Initialize input */

    serial_print("Initializing input core...\r\n");

    input_init();

    dell_touchpad_init(&dell_touchpad);
    dell_touchpad_input_init(&dell_touchpad);

    /* Initialize Dell touchpad decoder */

    serial_print("Initializing Dell touchpad decoder...\r\n");
    serial_print("Dell touchpad decoder initialized!\r\n");

    /* Initialize USB HID and PS/2 mouse */

    usb_hid_init();
    mouse_ps2_init();
    keyboard_ps2_init();

    if (dell_touchpad_hid_init(&dell_touchpad)) {
        serial_print("Dell touchpad input driver ready.\r\n");
    } else {
        serial_print("Dell touchpad input driver unavailable; other pointer devices remain active.\r\n");
    }

    serial_print("Input core initialized!\r\n");

    /* Initialize VFS */
    serial_print("Initializing VFS...\r\n");

    vfs_init();

    serial_print("VFS initialized!\r\n");

    block_init();
    usb_msc_init();

    /* Execute built-in LNX program */

    serial_print("Starting /bin/hello.lnx...\r\n");

    if (lnx_run("/bin/hello.lnx") == 0) {
        serial_print("LNX program executed successfully!\r\n");
    } else {
        serial_print("LNX program execution failed!\r\n");
    }

    /* Re-enable boot console */

    framebuffer_console_set_visible(1);

    /* Initialize the USB host controller and enumerate connected devices.
     * USB mass-storage probing is performed during xHCI enumeration, so this
     * must run after block_init(), usb_msc_init(), and usb_hid_init(). */
    serial_print("Initializing USB xHCI...\r\n");

    if (!xhci_init()) {
        serial_print("USB ERROR: xHCI initialization failed; USB devices are unavailable.\r\n");
    } else {
        serial_print("USB: xHCI controller initialized.\r\n");
        serial_print("USB: powering/resetting ports and enumerating devices...\r\n");
        if (!xhci_scan_ports()) {
            serial_print("USB ERROR: xHCI port scan or device enumeration failed.\r\n");
        } else {
            serial_print("USB: initial device enumeration finished.\r\n");
        }
    }

    /* Start desktop */

    desktop_draw();

    serial_print("LukaUTE desktop started!\r\n");

    /* Main kernel loop */

    for (;;) {
        xhci_poll();
        keyboard_ps2_poll();
        mouse_ps2_poll();
        cursor_keyboard_poll();
        dell_touchpad_hid_poll();
        dell_touchpad_input_update();

        __asm__ volatile ("pause");
    }
}
