#include <stdint.h>
#include <stddef.h>

#include "limine.h"
#include "framebuffer.h"
#include "desktop.h"
#include "xhci.h"
#include "memory.h"
#include "serial.h"
#include "vfs.h"
#include "lnx.h"
#include "block.h"
#include "usb_msc.h"
#include "input.h"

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

static __attribute__((noreturn)) void halt(void) {
    for (;;) {
        __asm__ volatile ("cli; hlt");
    }
}

/* Kernel entry */

__attribute__((used, noreturn))
void kmain(void) {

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

    /* Initialize the physical memory manager first. The framebuffer
       backbuffer allocates pages from this manager. */

    serial_print("Initializing memory manager...\r\n");
    memory_init();

    if (!memory_is_ready()) {
        serial_print("ERROR: Memory manager initialization failed!\r\n");
        halt();
    }

    serial_print("Memory manager ready!\r\n");

    /* Initialize framebuffer after memory is ready. */

    serial_print("Initializing framebuffer...\r\n");
    framebuffer_init();

    if (framebuffer_backbuffer_active()) {
        serial_print("Framebuffer: backbuffer enabled.\r\n");
    } else {
        serial_print("Framebuffer WARNING: backbuffer allocation failed.\r\n");
    }


    /* Initialize GUI */

    serial_print("Initializing LukaUTE GUI...\r\n");
    desktop_init();
    desktop_draw();


    /* Initialize the normalized keyboard/mouse input event core. */
    input_init();
    serial_print("Input core initialized!\r\n");

    /* Initialize virtual filesystem */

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

    /* Initialize xHCI exactly once */

    serial_print("Initializing USB xHCI...\r\n");

    if (xhci_init()) {

        serial_print("xHCI controller detected!\r\n");
        serial_print("USB xHCI initialized successfully.\r\n");

        /* Detect, reset and enumerate connected USB devices. */
            xhci_scan_ports();

    } else {

        serial_print("ERROR: xHCI initialization failed.\r\n");

    }

    /* Start desktop */

    desktop_draw();

    serial_print("LukaUTE desktop started!\r\n");

    /*
     * Main kernel loop.
     * xHCI polling processes mouse Interrupt IN reports.
     */

    for (;;) {
        xhci_poll();
        __asm__ volatile ("pause");
    }
}
