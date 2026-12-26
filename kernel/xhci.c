#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#include "pci.h"
#include "xhci.h"
#include "memory.h"
#include "serial.h"
#include "usb_hid.h"
#include "input.h"
#include "usb_msc.h"

#define XHCI_BAR_SIZE       0x100000

#define CAP_CAPLENGTH       0x00
#define CAP_HCIVERSION      0x02
#define CAP_HCSPARAMS1      0x04
#define CAP_HCSPARAMS2      0x08
#define CAP_HCCPARAMS1      0x10
#define CAP_DBOFF           0x14
#define CAP_RTSOFF          0x18

#define OP_USBCMD           0x00
#define OP_USBSTS           0x04
#define OP_PAGESIZE         0x08
#define OP_DNCTRL           0x14
#define OP_CRCR             0x18
#define OP_DCBAAP           0x30
#define OP_CONFIG           0x38

#define USBCMD_RUN          (1U << 0)
#define USBCMD_RESET        (1U << 1)

#define USBSTS_HALTED       (1U << 0)
#define USBSTS_CNR          (1U << 11)

#define PTE_PAGE_SIZE       4096
#define TRB_COUNT           256

#define TRB_TYPE_LINK       6

#define TRB_CYCLE           (1U << 0)
#define TRB_TOGGLE_CYCLE    (1U << 1)

#define RUNTIME_MFINDEX     0x00U
#define RUNTIME_INTR0       0x20U

#define XHCI_MFINDEX_MASK            0x3FFFU
#define XHCI_MFINDEX_TICKS_PER_MS    8U
#define XHCI_MFINDEX_MAX_DELAY_MS    2047U
#define XHCI_MFINDEX_POLL_LIMIT      20000000U

#define IMAN                0x00
#define IMOD                0x04
#define ERSTSZ              0x08
#define ERSTBA              0x10
#define ERDP                0x18

typedef struct {
    uint64_t parameter;
    uint32_t status;
    uint32_t control;
} xhci_trb_t;

typedef struct {
    uint64_t address;
    uint32_t size;
    uint32_t reserved;
} xhci_erst_entry_t;

static volatile uint8_t *xhci_mmio = NULL;

static uint16_t controller_version = 0;
static uint8_t controller_slots = 0;
static uint8_t controller_ports = 0;
static bool controller_has_ppc = false;

static uint32_t capability_length = 0;
static uint32_t doorbell_offset = 0;
static uint32_t runtime_offset = 0;

static uint64_t dcbaa_physical = 0;
static uint64_t command_ring_physical = 0;
static uint64_t event_ring_physical = 0;
static uint64_t erst_physical = 0;

static volatile uint32_t *operational = NULL;

static bool controller_available = false;

static void serial_print_number(uint32_t value);
static void xhci_print_hex16(uint16_t value);
static void xhci_debug_hex32(uint32_t value);

static uint16_t ep0_enqueue_index[256];
static uint8_t ep0_cycle_state[256];

#define XHCI_HID_MAX_ENDPOINTS 8U

typedef enum {
    XHCI_HID_KEYBOARD = 1,
    XHCI_HID_MOUSE = 2
} xhci_hid_kind_t;

typedef struct {
    bool active;
    bool transfer_pending;
    uint8_t kind;
    bool pixart_093a_2510_report;
    uint8_t slot;
    uint8_t dci;
    uint8_t endpoint_address;
    uint16_t packet_size;
    uint64_t ring_physical;
    volatile xhci_trb_t *ring_virtual;
    uint16_t ring_index;
    uint8_t ring_cycle;
    uint64_t report_physical;
    volatile uint8_t *report_virtual;
    uint32_t debug_events;
} xhci_hid_endpoint_t;

static xhci_hid_endpoint_t hid_endpoints[XHCI_HID_MAX_ENDPOINTS];
static uint8_t hid_endpoint_count = 0;

typedef struct {
    uint64_t ring_physical;
    volatile xhci_trb_t *ring_virtual;
    uint16_t enqueue_index;
    uint8_t cycle_state;
    uint8_t endpoint_address;
    uint16_t max_packet_size;
    bool configured;
} xhci_bulk_endpoint_t;

/* One bulk IN and one bulk OUT endpoint per USB slot. */
static xhci_bulk_endpoint_t bulk_endpoints[256][2];


static void xhci_print_number(uint32_t value)
{
    char buffer[11];
    unsigned int count = 0;

    if (value == 0) {
        __asm__ volatile ("outb %0, %1" : : "a"((uint8_t)'0'), "Nd"((uint16_t)0x3F8));
        return;
    }

    while (value != 0 && count < sizeof(buffer)) {
        buffer[count++] = (char)('0' + (value % 10));
        value /= 10;
    }

    while (count > 0) {
        __asm__ volatile ("outb %0, %1" : : "a"((uint8_t)buffer[--count]), "Nd"((uint16_t)0x3F8));
    }
}

static volatile xhci_trb_t *command_ring_virtual = NULL;
static volatile xhci_trb_t *event_ring_virtual = NULL;

static uint16_t command_enqueue_index = 0;
static uint8_t command_cycle_state = 1;

static uint16_t event_dequeue_index = 0;
static uint8_t event_cycle_state = 1;
static uint8_t enabled_slots = 0;

static volatile uint64_t *dcbaa_virtual = NULL;
static uint8_t controller_context_size = 32;

static uint64_t device_context_physical[256];
static uint64_t ep0_ring_physical[256];
static volatile xhci_trb_t *ep0_ring_virtual[256];

static uint8_t device_class_by_slot[256];
static uint8_t device_subclass_by_slot[256];
static uint8_t device_protocol_by_slot[256];




/* MMIO access */

static uint32_t mmio_read32(uint32_t offset)
{
    return *(volatile uint32_t *)(xhci_mmio + offset);
}


static void mmio_write32(uint32_t offset, uint32_t value)
{
    *(volatile uint32_t *)(xhci_mmio + offset) = value;
}

static void mmio_write64(uint32_t offset, uint64_t value)
{
    *(volatile uint64_t *)(xhci_mmio + offset) = value;
}

static uint32_t op_read32(uint32_t offset)
{
    return operational[offset / 4];
}

static void op_write32(uint32_t offset, uint32_t value)
{
    operational[offset / 4] = value;
}

/* Wait for a register bit to reach the requested state. */

static bool wait_register(uint32_t offset,
                          uint32_t mask,
                          bool set)
{
    for (uint32_t i = 0; i < 10000000; i++) {
        bool current =
            (op_read32(offset) & mask) != 0;

        if (current == set)
            return true;

        __asm__ volatile ("pause");
    }

    return false;
}

/* Allocate one page for DMA. */

static void *dma_alloc_page(uint64_t *physical)
{
    uint64_t address = physical_alloc_page();

    if (address == 0)
        return NULL;

    *physical = address;

    return (void *)(uintptr_t)
        (memory_get_hhdm_offset() + address);
}

/* Initialize the command ring. */

static bool command_ring_init(void)
{
    xhci_trb_t *ring =
        dma_alloc_page(&command_ring_physical);

    if (ring == NULL)
        return false;

    command_ring_virtual = ring;

    /* Last entry is a Link TRB. */

    ring[TRB_COUNT - 1].parameter =
        command_ring_physical;

    ring[TRB_COUNT - 1].status = 0;

    ring[TRB_COUNT - 1].control =
        (TRB_TYPE_LINK << 10) |
        TRB_TOGGLE_CYCLE |
        TRB_CYCLE;

    return true;
}

/* Initialize the event ring and ERST. */

static bool event_ring_init(void)
{
    xhci_trb_t *ring =
        dma_alloc_page(&event_ring_physical);

    if (ring == NULL)
        return false;

    event_ring_virtual = ring;

    xhci_erst_entry_t *erst =
        dma_alloc_page(&erst_physical);

    if (erst == NULL)
        return false;

    erst[0].address = event_ring_physical;
    erst[0].size = TRB_COUNT;
    erst[0].reserved = 0;

    return true;
}

/* Initialize the Device Context Base Address Array. */

static bool dcbaa_init(uint32_t scratchpad_count)
{
    uint64_t *dcbaa =
        dma_alloc_page(&dcbaa_physical);

    if (dcbaa == NULL)
        return false;

    dcbaa_virtual = dcbaa;

    if (scratchpad_count == 0)
        return true;

    /*
     * This initial implementation supports up to
     * 512 scratchpad buffers in one pointer-array page.
     */

    if (scratchpad_count > 512)
        return false;

    uint64_t scratchpad_array_physical;

    uint64_t *scratchpad_array =
        dma_alloc_page(&scratchpad_array_physical);

    if (scratchpad_array == NULL)
        return false;

    for (uint32_t i = 0; i < scratchpad_count; i++) {
        uint64_t buffer_physical;

        if (dma_alloc_page(&buffer_physical) == NULL)
            return false;

        scratchpad_array[i] = buffer_physical;
    }

    dcbaa[0] = scratchpad_array_physical;

    return true;
}

/* Stop and reset the controller. */

static bool controller_reset(void)
{
    serial_print("xHCI: Stopping controller...\r\n");

    uint32_t command = op_read32(OP_USBCMD);

    command &= ~USBCMD_RUN;

    op_write32(OP_USBCMD, command);

    if (!wait_register(OP_USBSTS, USBSTS_HALTED, true)) {
        serial_print("xHCI ERROR: Controller did not halt!\r\n");
        return false;
    }

    serial_print("xHCI: Controller halted.\r\n");

    serial_print("xHCI: Resetting controller...\r\n");

    command = op_read32(OP_USBCMD);

    command |= USBCMD_RESET;

    op_write32(OP_USBCMD, command);

    if (!wait_register(OP_USBCMD, USBCMD_RESET, false)) {
        serial_print("xHCI ERROR: Controller reset timeout!\r\n");
        return false;
    }

    if (!wait_register(OP_USBSTS, USBSTS_CNR, false)) {
        serial_print("xHCI ERROR: Controller not ready!\r\n");
        return false;
    }

    serial_print("xHCI: Controller reset complete.\r\n");

    return true;
}

/* Initialize runtime registers and start controller. */

static bool controller_start(void)
{
    uint32_t runtime_base = runtime_offset + RUNTIME_INTR0;

    /* Disable interrupt delivery; initially use polling. */

    mmio_write32(runtime_base + IMAN, 1);
    mmio_write32(runtime_base + IMOD, 0);

    mmio_write32(runtime_base + ERSTSZ, 1);

    mmio_write64(runtime_base + ERSTBA, erst_physical);

    mmio_write64(runtime_base + ERDP, event_ring_physical);

    /* Set command ring pointer and initial cycle state. */

    op_write32(OP_CRCR + 0,
        (uint32_t)(command_ring_physical | 1ULL));

    op_write32(OP_CRCR + 4,
        (uint32_t)(command_ring_physical >> 32));

    /* Set Device Context Base Address Array. */

    op_write32(OP_DCBAAP,
        (uint32_t)dcbaa_physical);

    op_write32(OP_DCBAAP + 4,
        (uint32_t)(dcbaa_physical >> 32));

    /* Enable all supported device slots. */

    op_write32(OP_CONFIG, controller_slots);

    serial_print("xHCI: Starting controller...\r\n");

    uint32_t command = op_read32(OP_USBCMD);

    command |= USBCMD_RUN;

    op_write32(OP_USBCMD, command);

    if (!wait_register(OP_USBSTS, USBSTS_HALTED, false)) {
        serial_print("xHCI ERROR: Controller failed to start!\r\n");
        return false;
    }

    serial_print("xHCI: Controller is running.\r\n");

    return true;
}

/* Main xHCI initialization. */

static bool xhci_firmware_handoff(uint32_t hccparams1)
{
    uint32_t offset = ((hccparams1 >> 16) & 0xFFFFU) * 4U;

    if (offset == 0) {
        serial_print("xHCI: No extended capability chain.\r\n");
        return true;
    }

    serial_print("xHCI: Checking firmware ownership...\r\n");

    for (uint32_t count = 0; count < 256 && offset != 0; count++) {
        if (offset < 0x20U || offset > XHCI_BAR_SIZE - 8U) {
            serial_print("xHCI ERROR: Invalid extended capability offset.\r\n");
            return false;
        }

        uint32_t capability = mmio_read32(offset);
        uint32_t id = capability & 0xFFU;
        uint32_t next = (capability >> 8) & 0xFFU;

        if (id == 1U) {
            serial_print("xHCI: USB Legacy Support capability found.\r\n");

            /* USBLEGSUP OS Owned is in byte 3; use byte access to avoid
               racing firmware's independently writable BIOS Owned byte. */
            volatile uint8_t *os_owned =
                (volatile uint8_t *)(xhci_mmio + offset + 3U);
            *os_owned |= 1U;
            __asm__ volatile ("mfence" ::: "memory");

            uint32_t current = mmio_read32(offset);
            bool released = false;

            for (uint32_t wait = 0; wait < 100000000U; wait++) {
                current = mmio_read32(offset);
                if ((current & (1U << 16)) == 0) {
                    released = true;
                    break;
                }
                __asm__ volatile ("pause");
            }

            serial_print("xHCI: BIOS Owned = ");
            serial_print((current & (1U << 16)) ? "1\r\n" : "0\r\n");
            serial_print("xHCI: OS Owned = ");
            serial_print((current & (1U << 24)) ? "1\r\n" : "0\r\n");

            if (!released) {
                serial_print("xHCI ERROR: Firmware did not release controller ownership.\r\n");
                return false;
            }

            /* Disable enabled SMI sources and clear legacy SMI event flags. */
            uint32_t legacy = mmio_read32(offset + 4U);
            const uint32_t preserve_rw =
                (0x7U << 1) | (0xFFU << 5) | (0x7U << 17);
            const uint32_t clear_events = 0x7U << 29;
            legacy &= preserve_rw;
            legacy |= clear_events;
            mmio_write32(offset + 4U, legacy);

            serial_print("xHCI: Legacy SMI controls disabled.\r\n");
            return true;
        }

        if (next == 0)
            break;

        uint32_t next_offset = offset + (next * 4U);
        if (next_offset <= offset || next_offset > XHCI_BAR_SIZE - 8U) {
            serial_print("xHCI ERROR: Invalid extended capability chain.\r\n");
            return false;
        }
        offset = next_offset;
    }

    serial_print("xHCI: USB Legacy Support capability not present.\r\n");
    return true;
}

bool xhci_init(void)
{
    if (controller_available)
        return true;

    controller_available = false;

    if (!memory_is_ready()) {
        serial_print("xHCI ERROR: Memory manager unavailable!\r\n");
        return false;
    }

    serial_print("xHCI: Memory manager ready.\r\n");

    pci_device_t device;

    if (!pci_find_xhci(&device)) {
        serial_print("xHCI ERROR: Controller not found!\r\n");
        return false;
    }

    serial_print("xHCI: Selected PCI controller BDF ");
    serial_print_number(device.bus);
    serial_print(":");
    serial_print_number(device.device);
    serial_print(".");
    serial_print_number(device.function);
    serial_print(" VID=0x");
    xhci_print_hex16(device.vendor_id);
    serial_print(" DID=0x");
    xhci_print_hex16(device.device_id);
    serial_print(".\r\n");

    uint32_t bar0 = device.bar[0];

    if (bar0 & 1) {
        serial_print("xHCI ERROR: BAR0 is I/O space!\r\n");
        return false;
    }

    uint32_t bar_type = (bar0 >> 1) & 3;

    uint64_t physical_base =
        (uint64_t)(bar0 & 0xFFFFFFF0);

    if (bar_type == 2) {
        physical_base |=
            ((uint64_t)device.bar[1] << 32);

        serial_print("xHCI: 64-bit BAR detected.\r\n");
    } else if (bar_type != 0) {
        serial_print("xHCI ERROR: Unsupported BAR type!\r\n");
        return false;
    }

    if (physical_base == 0) {
        serial_print("xHCI ERROR: Invalid BAR address!\r\n");
        return false;
    }

    pci_enable_bus_master(&device);

    serial_print("xHCI: PCI memory decoding and bus mastering enabled.\r\n");
    serial_print("xHCI: MMIO physical BAR base = 0x");
    xhci_debug_hex32((uint32_t)(physical_base >> 32));
    xhci_debug_hex32((uint32_t)physical_base);
    serial_print("\r\n");

    xhci_mmio = memory_map_mmio(
        physical_base,
        XHCI_BAR_SIZE
    );

    if (xhci_mmio == NULL) {
        serial_print("xHCI ERROR: MMIO mapping failed!\r\n");
        return false;
    }

    serial_print("xHCI: MMIO mapping successful.\r\n");

    capability_length = xhci_mmio[CAP_CAPLENGTH];

    if (capability_length < 0x20) {
        serial_print("xHCI ERROR: Invalid capability length!\r\n");
        return false;
    }

    controller_version =
        *(volatile uint16_t *)(xhci_mmio + CAP_HCIVERSION);

    uint32_t hcsparams1 =
        mmio_read32(CAP_HCSPARAMS1);

    uint32_t hcsparams2 =
        mmio_read32(CAP_HCSPARAMS2);

    uint32_t hccparams1 =
        mmio_read32(CAP_HCCPARAMS1);

    /* HCCPARAMS1.PPC (bit 3): root-port power is software controlled. */
    controller_has_ppc = (hccparams1 & (1U << 3)) != 0;
    serial_print("xHCI: HCCPARAMS1=0x");
    {
        static const char hex[] = "0123456789ABCDEF";
        for (int shift = 28; shift >= 0; shift -= 4) {
            char out[2] = { hex[(hccparams1 >> shift) & 0xF], 0 };
            serial_print(out);
        }
    }
    serial_print("\r\n");

    serial_print(controller_has_ppc
        ? "xHCI: Root-port power control supported.\r\n"
        : "xHCI: Root ports are permanently powered.\r\n");

    controller_context_size =
        (hccparams1 & (1U << 2)) ? 64 : 32;

    serial_print("xHCI: Context size: ");
    xhci_print_number(controller_context_size);
    serial_print(" bytes\r\n");

    doorbell_offset =
        mmio_read32(CAP_DBOFF) & ~3U;

    runtime_offset =
        mmio_read32(CAP_RTSOFF) & ~0x1FU;

    controller_slots = hcsparams1 & 0xFF;
    controller_ports = (hcsparams1 >> 24) & 0xFF;

    if (controller_slots == 0 || controller_ports == 0) {
        serial_print("xHCI ERROR: Invalid controller parameters!\r\n");
        return false;
    }

    serial_print("xHCI: HCIVERSION=0x");
    xhci_print_hex16(controller_version);
    serial_print(" MaxSlots=");
    serial_print_number(controller_slots);
    serial_print(" MaxPorts=");
    serial_print_number(controller_ports);
    serial_print(".\r\n");

    if (doorbell_offset == 0 || runtime_offset == 0 ||
        doorbell_offset >= XHCI_BAR_SIZE ||
        runtime_offset >= XHCI_BAR_SIZE) {
        serial_print("xHCI ERROR: Invalid register offsets!\r\n");
        return false;
    }

    /* Check 4 KiB page support. */

    if ((mmio_read32(capability_length + OP_PAGESIZE) & 1) == 0) {
        serial_print("xHCI ERROR: 4 KiB pages unsupported!\r\n");
        return false;
    }

    /* Check 64-bit DMA support. */

    if ((hccparams1 & 1) == 0) {
        serial_print("xHCI ERROR: 64-bit DMA unsupported by this initial driver!\r\n");
        return false;
    }

    operational =
        (volatile uint32_t *)(xhci_mmio + capability_length);

    serial_print("xHCI: Capability registers read.\r\n");

    if (!xhci_firmware_handoff(hccparams1))
        return false;

    if (!controller_reset())
        return false;

    uint32_t scratchpad_count =
        (((hcsparams2 >> 27) & 0x1F) << 5) |
        ((hcsparams2 >> 21) & 0x1F);

    serial_print("xHCI: Initializing DMA structures...\r\n");

    if (!dcbaa_init(scratchpad_count)) {
        serial_print("xHCI ERROR: DCBAA initialization failed!\r\n");
        return false;
    }

    if (!command_ring_init()) {
        serial_print("xHCI ERROR: Command ring initialization failed!\r\n");
        return false;
    }

    if (!event_ring_init()) {
        serial_print("xHCI ERROR: Event ring initialization failed!\r\n");
        return false;
    }

    /* Configure controller page size. */

    op_write32(OP_DNCTRL, 0);

    if (!controller_start())
        return false;

    controller_available = true;

    serial_print("xHCI: Initialization successful.\r\n");

    return true;
}

static void serial_print_number(uint32_t value)
{
    char buffer[11];
    int i = 0;

    if (value == 0) {
        serial_print("0");
        return;
    }

    while (value > 0 && i < 10) {
        buffer[i++] = '0' + (value % 10);
        value /= 10;
    }

    while (i > 0) {
        char c[2] = { buffer[--i], '\0' };
        serial_print(c);
    }
}


/* ---------------- USB enumeration support ---------------- */

#define TRB_TYPE_ENABLE_SLOT       9U
#define TRB_TYPE_DISABLE_SLOT      10U
#define TRB_TYPE_ADDRESS_DEVICE    11U
#define TRB_TYPE_SETUP_STAGE       2U
#define TRB_TYPE_DATA_STAGE        3U
#define TRB_TYPE_STATUS_STAGE      4U
#define TRB_TYPE_NORMAL            1U
#define TRB_TYPE_CONFIGURE_ENDPOINT 12U
#define TRB_TYPE_COMMAND_COMPLETION 33U
#define TRB_TYPE_TRANSFER_EVENT    32U

#define TRB_CHAIN                  (1U << 4)
#define TRB_IOC                    (1U << 5)
#define TRB_IDT                    (1U << 6)
#define TRB_DIR_IN                 (1U << 16)
#define TRB_TYPE_MASK              (0x3FU << 10)

#define PORTSC_CCS                 (1U << 0)
#define PORTSC_PED                 (1U << 1)
#define PORTSC_SPEED_MASK          (0xFU << 10)
#define PORTSC_PP                  (1U << 9)
#define PORTSC_PR                  (1U << 4)
#define PORTSC_WPR                 (1U << 31)
#define PORTSC_CSC                 (1U << 17)
#define PORTSC_PEC                 (1U << 18)
#define PORTSC_WRC                 (1U << 19)
#define PORTSC_OCC                 (1U << 20)
#define PORTSC_PRC                 (1U << 21)
#define PORTSC_PLC                 (1U << 22)
#define PORTSC_CEC                 (1U << 23)
#define PORTSC_CHANGE_MASK         (PORTSC_CSC | PORTSC_PEC | PORTSC_WRC | \
                                    PORTSC_OCC | PORTSC_PRC | PORTSC_PLC | \
                                    PORTSC_CEC)
#define PORTSC_RW_PRESERVE_MASK    ((0xFU << 5) | PORTSC_PP | (3U << 14) | \
                                    (7U << 25))

static uint8_t slot_for_port[256];
static uint8_t slot_speed[256];
static bool slot_has_address[256];
static uint8_t device_descriptor[256][18];

/* USB topology recorded per xHCI Slot ID.  A Route String contains one
 * four-bit downstream-port number per external hub, starting at bit 0. */
static uint8_t slot_root_port[256];
static uint32_t slot_route_string[256];
static uint8_t slot_parent_hub[256];
static uint8_t slot_parent_port[256];
static uint8_t slot_tt_hub[256];
static uint8_t *control_dma_buffer;
static uint64_t control_dma_physical;
static uint8_t hub_configuration_buffer[4096];
static uint8_t slot_tt_port[256];
static bool slot_is_hub[256];
static bool hub_mtt_enabled[256];
static uint8_t hub_port_count[256];
static uint8_t hub_speed[256];
static uint8_t hub_descriptor_type[256];
static bool hub_configured[256];

#define XHCI_MAX_HUB_DEPTH 5U
#define USB_HUB_CLASS 9U
#define USB_HUB_DESC_USB2 0x29U
#define USB_HUB_DESC_USB3 0x2AU
#define USB_REQ_GET_STATUS 0U
#define USB_REQ_CLEAR_FEATURE 1U
#define USB_REQ_SET_FEATURE 3U
#define USB_FEATURE_PORT_RESET 4U
#define USB_FEATURE_PORT_POWER 8U
#define USB_FEATURE_C_PORT_CONNECTION 16U
#define USB_FEATURE_C_PORT_ENABLE 17U
#define USB_FEATURE_C_PORT_OVER_CURRENT 19U
#define USB_FEATURE_C_PORT_RESET 20U
#define USB_FEATURE_BH_PORT_RESET 28U
#define USB_FEATURE_C_BH_PORT_RESET 29U

static inline void xhci_dma_barrier(void)
{
    __asm__ volatile ("mfence" ::: "memory");
}

static void xhci_update_erdp(void)
{
    uint32_t runtime_base = runtime_offset + RUNTIME_INTR0;
    uint64_t dequeue =
        event_ring_physical +
        (uint64_t)event_dequeue_index * sizeof(xhci_trb_t);

    /* EHB is write-one-to-clear. */
    mmio_write64(runtime_base + ERDP, dequeue | (1ULL << 3));
}

static bool xhci_event_pop(xhci_trb_t *out)
{
    if (!event_ring_virtual || !out)
        return false;

    volatile xhci_trb_t *source =
        &event_ring_virtual[event_dequeue_index];

    uint32_t control = source->control;

    if ((control & TRB_CYCLE) != event_cycle_state)
        return false;

    xhci_dma_barrier();

    out->parameter = source->parameter;
    out->status = source->status;
    out->control = control;

    event_dequeue_index++;

    if (event_dequeue_index >= TRB_COUNT) {
        event_dequeue_index = 0;
        event_cycle_state ^= 1U;
    }

    xhci_update_erdp();
    return true;
}


static void xhci_debug_hex32(uint32_t value)
{
    static const char hex[] = "0123456789ABCDEF";
    char out[9];

    for (int i = 7; i >= 0; i--) {
        out[i] = hex[value & 0xF];
        value >>= 4;
    }
    out[8] = 0;
    serial_print("0x");
    serial_print(out);
}

static void xhci_debug_register(const char *name, uint32_t value)
{
    serial_print("xHCI DEBUG: ");
    serial_print(name);
    serial_print(" = ");
    xhci_debug_hex32(value);
    serial_print("\r\n");
}

static void xhci_handle_hid_transfer_event(const xhci_trb_t *event);

static bool xhci_wait_event(uint8_t wanted_type,
                            uint8_t wanted_slot,
                            uint8_t wanted_endpoint,
                            xhci_trb_t *result)
{
#ifdef XHCI_TRACE_TRANSFERS
    serial_print("xHCI DEBUG: Waiting for event type ");
    serial_print_number(wanted_type);
    serial_print(" slot ");
    serial_print_number(wanted_slot);
    serial_print(" endpoint ");
    serial_print_number(wanted_endpoint);
    serial_print(".\r\n");
#endif

    for (uint32_t wait = 0; wait < 30000000U; wait++) {
        xhci_trb_t event;

        if (!xhci_event_pop(&event)) {
            __asm__ volatile ("pause");
            continue;
        }

        uint8_t type = (uint8_t)((event.control >> 10) & 0x3FU);
        uint8_t slot = (uint8_t)(event.control >> 24);
        uint8_t endpoint = (uint8_t)((event.control >> 16) & 0x1FU);

        if (type == wanted_type &&
            (wanted_slot == 0xFFU || slot == wanted_slot) &&
            (wanted_endpoint == 0xFFU || endpoint == wanted_endpoint)) {
            if (result)
                *result = event;
            return true;
        }

        /*
         * Synchronous control/bulk operations can overlap an armed HID
         * interrupt-IN transfer. Dispatch unrelated HID completions instead
         * of consuming and losing keyboard or mouse input reports.
         */
        if (type == TRB_TYPE_TRANSFER_EVENT) {
            xhci_handle_hid_transfer_event(&event);
            continue;
        }

        if (type == 34U)
            serial_print("xHCI: Port Status Change Event received.\r\n");
    }

    serial_print("xHCI ERROR: Timed out waiting for controller event.\r\n");

    xhci_debug_register("USBSTS", op_read32(OP_USBSTS));
    xhci_debug_register("USBCMD", op_read32(OP_USBCMD));
    xhci_debug_register("CRCR low", op_read32(OP_CRCR));
    xhci_debug_register("CRCR high", op_read32(OP_CRCR + 4));
    xhci_debug_register("ERSTSZ", mmio_read32(runtime_offset + RUNTIME_INTR0 + ERSTSZ));
    xhci_debug_register("ERSTBA low", mmio_read32(runtime_offset + RUNTIME_INTR0 + ERSTBA));
    xhci_debug_register("ERSTBA high", mmio_read32(runtime_offset + RUNTIME_INTR0 + ERSTBA + 4));
    xhci_debug_register("ERDP low", mmio_read32(runtime_offset + RUNTIME_INTR0 + ERDP));
    xhci_debug_register("ERDP high", mmio_read32(runtime_offset + RUNTIME_INTR0 + ERDP + 4));
    xhci_debug_register("Doorbell 0", mmio_read32(doorbell_offset));

    xhci_debug_register("Command TRB control", command_ring_virtual[0].control);
    xhci_debug_register("Event TRB control", event_ring_virtual[0].control);

    return false;
}

static bool xhci_ring_command(uint64_t parameter,
                              uint32_t status,
                              uint32_t control,
                              xhci_trb_t *completion)
{
    if (!command_ring_virtual)
        return false;

    uint16_t index = command_enqueue_index;
    volatile xhci_trb_t *trb = &command_ring_virtual[index];

    trb->parameter = parameter;
    trb->status = status;
    trb->control = control & ~TRB_CYCLE;

    xhci_dma_barrier();
    trb->control = (control & ~TRB_CYCLE) |
                   (command_cycle_state ? TRB_CYCLE : 0U);
    xhci_dma_barrier();

    command_enqueue_index++;

    if (command_enqueue_index >= TRB_COUNT - 1) {
        volatile xhci_trb_t *link =
            &command_ring_virtual[TRB_COUNT - 1];

        link->parameter = command_ring_physical;
        link->status = 0;
        link->control = (TRB_TYPE_LINK << 10) |
                        TRB_TOGGLE_CYCLE |
                        (command_cycle_state ? TRB_CYCLE : 0U);

        xhci_dma_barrier();
        command_enqueue_index = 0;
        command_cycle_state ^= 1U;
    }

    serial_print("xHCI DEBUG: Command TRB queued at index ");
    serial_print_number(index);
    serial_print(".\r\n");

    serial_print("xHCI DEBUG: Ringing command doorbell.\r\n");
    mmio_write32(doorbell_offset, 0);
    serial_print("xHCI DEBUG: Command doorbell rung.\r\n");

    return xhci_wait_event(TRB_TYPE_COMMAND_COMPLETION,
                           0xFFU, 0xFFU, completion);
}

static bool xhci_enable_slot(uint8_t *slot_id)
{
    xhci_trb_t event;

    serial_print("xHCI DEBUG: Enable Slot starting.\r\n");

    if (!xhci_ring_command(0, 0,
            (TRB_TYPE_ENABLE_SLOT << 10), &event)) {
        serial_print("xHCI DEBUG: Enable Slot command did not complete.\r\n");
        return false;
    }

    serial_print("xHCI DEBUG: Enable Slot completion received.\r\n");

    uint8_t completion_code = (uint8_t)(event.status >> 24);
    uint8_t slot = (uint8_t)(event.control >> 24);

    if (completion_code != 1U || slot == 0) {
        serial_print("xHCI ERROR: Enable Slot failed, completion code ");
        serial_print_number(completion_code);
        serial_print(".\r\n");
        return false;
    }

    *slot_id = slot;
    enabled_slots++;
    return true;
}

static bool xhci_disable_slot(uint8_t slot)
{
    if (slot == 0U || slot > controller_slots)
        return false;

    xhci_trb_t event;
    uint32_t control =
        (TRB_TYPE_DISABLE_SLOT << 10) |
        ((uint32_t)slot << 24);

    serial_print("xHCI: Releasing failed device slot ");
    serial_print_number(slot);
    serial_print(".\r\n");

    if (!xhci_ring_command(0, 0, control, &event)) {
        serial_print("xHCI ERROR: Disable Slot command timed out.\r\n");
        return false;
    }

    uint8_t completion_code = (uint8_t)(event.status >> 24);
    if (completion_code != 1U) {
        serial_print("xHCI ERROR: Disable Slot failed, code ");
        serial_print_number(completion_code);
        serial_print(".\r\n");
        return false;
    }

    /*
     * The controller has released the slot. Remove the DCBAA entry only
     * after the Disable Slot completion event has been received.
     */
    xhci_dma_barrier();

    if (dcbaa_virtual)
        dcbaa_virtual[slot] = 0;

    device_context_physical[slot] = 0;
    ep0_ring_physical[slot] = 0;
    ep0_ring_virtual[slot] = NULL;
    ep0_enqueue_index[slot] = 0;
    ep0_cycle_state[slot] = 0;
    slot_has_address[slot] = false;
    slot_speed[slot] = 0;
    slot_root_port[slot] = 0;
    slot_route_string[slot] = 0;
    slot_parent_hub[slot] = 0;
    slot_parent_port[slot] = 0;
    slot_tt_hub[slot] = 0;
    slot_tt_port[slot] = 0;
    slot_is_hub[slot] = false;
    hub_mtt_enabled[slot] = false;
    hub_port_count[slot] = 0;
    hub_speed[slot] = 0;
    hub_descriptor_type[slot] = 0;
    hub_configured[slot] = false;
    device_class_by_slot[slot] = 0;
    device_subclass_by_slot[slot] = 0;
    device_protocol_by_slot[slot] = 0;

    for (uint32_t child = 1; child <= controller_slots; child++) {
        if (slot_parent_hub[child] == slot) {
            /* Descendants are no longer reachable. Their Slots are released
             * by the normal disconnect path when it is implemented. */
            slot_parent_hub[child] = 0;
            slot_parent_port[child] = 0;
        }
    }

    for (uint32_t port = 1; port <= controller_ports; port++) {
        if (slot_for_port[port] == slot)
            slot_for_port[port] = 0;
    }

    if (enabled_slots != 0U)
        enabled_slots--;

    serial_print("xHCI: Failed device slot released.\r\n");
    return true;
}

static bool xhci_address_device(uint8_t slot,
                                uint8_t root_port,
                                uint8_t speed,
                                uint32_t route_string,
                                uint8_t tt_hub_slot,
                                uint8_t tt_port)
{
    uint64_t input_physical = 0;
    uint64_t device_physical = 0;
    uint64_t ep0_physical = 0;

    uint8_t *input = dma_alloc_page(&input_physical);
    uint8_t *device = dma_alloc_page(&device_physical);
    xhci_trb_t *ep0 = dma_alloc_page(&ep0_physical);

    serial_print("xHCI DEBUG: Allocating Address Device contexts.\r\n");

    if (!input || !device || !ep0) {
        serial_print("xHCI ERROR: Context allocation failed.\r\n");
        return false;
    }

    serial_print("xHCI DEBUG: Context allocation successful.\r\n");

    /* Each context is 32 or 64 bytes according to HCCPARAMS1.CSZ. */
    uint32_t cs = controller_context_size;
    volatile uint32_t *input_control = (volatile uint32_t *)input;
    volatile uint32_t *input_slot =
        (volatile uint32_t *)(input + cs);
    volatile uint32_t *input_ep0 =
        (volatile uint32_t *)(input + (2U * cs));

    /* Input Control Context: add Slot Context and EP0 Context. */
    input_control[1] = (1U << 0) | (1U << 1);

    /* Slot Context: topology Route String, speed, Context Entries=1,
     * and the root-hub port through which this complete path is reached. */
    input_slot[0] = (route_string & 0xFFFFFU) |
                    ((uint32_t)(speed & 0xFU) << 20) |
                    (1U << 27);
    input_slot[1] = (uint32_t)root_port << 16;

    /* Split transactions for LS/FS children of an HS hub use the nearest
     * upstream HS hub's Slot ID and its downstream port number. */
    if ((speed == 1U || speed == 2U) && tt_hub_slot != 0U && tt_port != 0U) {
        input_slot[2] = (uint32_t)tt_hub_slot |
                        ((uint32_t)tt_port << 8);
        if (hub_mtt_enabled[tt_hub_slot])
            input_slot[0] |= 1U << 25;
    }

    /* EP0 default max packet size depends on negotiated USB speed. */
    uint16_t max_packet;
    if (speed == 3U)
        max_packet = 64;       /* High speed */
    else if (speed >= 4U)
        max_packet = 512;      /* SuperSpeed */
    else
        max_packet = 8;        /* Low/full speed default control pipe */

    /* Endpoint Context: Control EP, CErr=3, dequeue pointer and DCS=1. */
    input_ep0[1] = (3U << 1) | (4U << 3) |
                  ((uint32_t)max_packet << 16);
    input_ep0[2] = (uint32_t)ep0_physical | 1U;
    input_ep0[3] = (uint32_t)(ep0_physical >> 32);
    input_ep0[4] = 8U;         /* Average TRB Length */

    /* EP0 transfer ring Link TRB. */
    ep0[TRB_COUNT - 1].parameter = ep0_physical;
    ep0[TRB_COUNT - 1].status = 0;
    ep0[TRB_COUNT - 1].control =
        (TRB_TYPE_LINK << 10) | TRB_TOGGLE_CYCLE | TRB_CYCLE;

    /* Install the Device Context in DCBAA[slot]. */
    dcbaa_virtual[slot] = device_physical;
    device_context_physical[slot] = device_physical;
    ep0_ring_physical[slot] = ep0_physical;
    ep0_ring_virtual[slot] = ep0;
    ep0_enqueue_index[slot] = 0;
    ep0_cycle_state[slot] = 1;
    slot_speed[slot] = speed;

    xhci_dma_barrier();

    xhci_trb_t event;
    uint32_t control = (TRB_TYPE_ADDRESS_DEVICE << 10) |
                       ((uint32_t)slot << 24);

    if (!xhci_ring_command(input_physical, 0, control, &event)) {
        serial_print("xHCI ERROR: Address Device command timed out.\r\n");
        return false;
    }

    uint8_t completion_code = (uint8_t)(event.status >> 24);
    if (completion_code != 1U) {
        serial_print("xHCI ERROR: Address Device failed, code ");
        serial_print_number(completion_code);
        serial_print(".\r\n");
        return false;
    }

    slot_has_address[slot] = true;
    slot_root_port[slot] = root_port;
    slot_route_string[slot] = route_string & 0xFFFFFU;
    slot_tt_hub[slot] = tt_hub_slot;
    slot_tt_port[slot] = tt_port;
    slot_speed[slot] = speed;
    return true;
}

static bool xhci_ep0_push(uint8_t slot,
                          uint64_t parameter,
                          uint32_t status,
                          uint32_t control)
{
    volatile xhci_trb_t *ring = ep0_ring_virtual[slot];
    if (!ring)
        return false;

    uint16_t index = ep0_enqueue_index[slot];
    uint8_t cycle = ep0_cycle_state[slot];
    volatile xhci_trb_t *trb = &ring[index];

    trb->parameter = parameter;
    trb->status = status;
    trb->control = control & ~TRB_CYCLE;

    xhci_dma_barrier();
    trb->control = (control & ~TRB_CYCLE) |
                   (cycle ? TRB_CYCLE : 0U);
    xhci_dma_barrier();

    index++;
    if (index >= TRB_COUNT - 1) {
        volatile xhci_trb_t *link = &ring[TRB_COUNT - 1];
        link->parameter = ep0_ring_physical[slot];
        link->status = 0;
        link->control = (TRB_TYPE_LINK << 10) |
                        TRB_TOGGLE_CYCLE |
                        (cycle ? TRB_CYCLE : 0U);
        xhci_dma_barrier();
        index = 0;
        cycle ^= 1U;
    }

    ep0_enqueue_index[slot] = index;
    ep0_cycle_state[slot] = cycle;
    return true;
}

static bool xhci_control_get_device_descriptor(uint8_t slot,
                                                uint8_t *descriptor,
                                                uint16_t length)
{
    uint64_t buffer_physical = 0;
    uint8_t *buffer = dma_alloc_page(&buffer_physical);

    if (!buffer)
        return false;

    /* USB GET_DESCRIPTOR(Device), bmRequestType=0x80, bRequest=6. */
    uint64_t setup =
        0x80ULL |
        (6ULL << 8) |
        (0x0100ULL << 16) |
        ((uint64_t)length << 48);

    uint32_t setup_control =
        (TRB_TYPE_SETUP_STAGE << 10) |
        TRB_IDT | TRB_CHAIN |
        (3U << 16); /* IN data stage */

    uint32_t data_control =
        (TRB_TYPE_DATA_STAGE << 10) |
        TRB_CHAIN | TRB_DIR_IN;

    uint32_t status_control =
        (TRB_TYPE_STATUS_STAGE << 10) |
        TRB_IOC; /* Status stage is OUT after an IN data stage. */

    if (!xhci_ep0_push(slot, setup, 8U, setup_control) ||
        !xhci_ep0_push(slot, buffer_physical, length, data_control) ||
        !xhci_ep0_push(slot, 0, 0, status_control))
        return false;

    xhci_dma_barrier();

    /* Doorbell for this slot, target DCI=1 (Endpoint 0). */
    mmio_write32(doorbell_offset + ((uint32_t)slot * 4U), 1U);

    xhci_trb_t event;
    if (!xhci_wait_event(TRB_TYPE_TRANSFER_EVENT,
                         slot, 1U, &event)) {
        serial_print("xHCI ERROR: Device descriptor transfer timed out.\r\n");
        return false;
    }

    uint8_t completion_code = (uint8_t)(event.status >> 24);
    uint32_t residual = event.status & 0x00FFFFFFU;

    if (completion_code != 1U || residual > length) {
        serial_print("xHCI ERROR: GET_DESCRIPTOR failed, code ");
        serial_print_number(completion_code);
        serial_print(".\r\n");
        return false;
    }

    uint32_t actual = length - residual;
    if (actual < length) {
        serial_print("xHCI ERROR: Short device descriptor (");
        serial_print_number(actual);
        serial_print(" bytes).\r\n");
        return false;
    }

    for (uint16_t i = 0; i < length; i++)
        descriptor[i] = buffer[i];

    return true;
}

/* ---------------- HID boot-mouse support ---------------- */

#define USB_DESC_CONFIGURATION  2U
#define USB_DESC_INTERFACE      4U
#define USB_DESC_ENDPOINT       5U
#define USB_CLASS_HID           3U
#define USB_HID_BOOT_SUBCLASS   1U
#define USB_HID_MOUSE_PROTOCOL  2U
#define USB_ENDPOINT_INTERRUPT  3U
#define HID_DCI_INTERRUPT_IN    3U


bool xhci_usb_control_transfer(uint8_t slot,
                                  uint8_t request_type,
                                  uint8_t request,
                                  uint16_t value,
                                  uint16_t index,
                                  uint8_t *data,
                                  uint16_t length,
                                  bool data_in)
{
    uint8_t *buffer = NULL;

    if (length > 4096U || (length != 0U && data == NULL && !data_in))
        return false;

    /* Control transfers are synchronous in this driver, so one page can be
     * safely reused. Hub polling would otherwise permanently leak a page per
     * GET_STATUS request because this kernel has no page-free path yet. */
    if (length != 0U) {
        if (!control_dma_buffer) {
            control_dma_buffer = dma_alloc_page(&control_dma_physical);
            if (!control_dma_buffer)
                return false;
        }
        buffer = control_dma_buffer;
        if (!data_in && data) {
            for (uint16_t i = 0; i < length; i++)
                buffer[i] = data[i];
        }
    }

    uint64_t setup = (uint64_t)request_type |
                     ((uint64_t)request << 8) |
                     ((uint64_t)value << 16) |
                     ((uint64_t)index << 32) |
                     ((uint64_t)length << 48);

    uint32_t trt = length == 0 ? 0U : (data_in ? 3U : 2U);
    uint32_t setup_control = (TRB_TYPE_SETUP_STAGE << 10) |
                             TRB_IDT | TRB_CHAIN | (trt << 16);

    if (!xhci_ep0_push(slot, setup, 8U, setup_control))
        return false;

    if (length != 0) {
        uint32_t data_control = (TRB_TYPE_DATA_STAGE << 10) |
                               TRB_CHAIN |
                               (data_in ? TRB_DIR_IN : 0U);
        if (!xhci_ep0_push(slot, control_dma_physical, length, data_control))
            return false;
    }

    /* Status stage is IN for no-data requests and OUT after an IN data stage. */
    bool status_in = (length == 0) || !data_in;
    uint32_t status_control = (TRB_TYPE_STATUS_STAGE << 10) | TRB_IOC |
                              (status_in ? TRB_DIR_IN : 0U);
    if (!xhci_ep0_push(slot, 0, 0, status_control))
        return false;

    xhci_dma_barrier();
    mmio_write32(doorbell_offset + ((uint32_t)slot * 4U), 1U);

    xhci_trb_t event;
    if (!xhci_wait_event(TRB_TYPE_TRANSFER_EVENT, slot, 1U, &event))
        return false;

    uint8_t completion = (uint8_t)(event.status >> 24);
    uint32_t residual = event.status & 0x00FFFFFFU;
    if ((completion != 1U && completion != 13U) || residual > length)
        return false;

    uint16_t actual = (uint16_t)(length - residual);
    if (data_in && data) {
        for (uint16_t i = 0; i < actual; i++)
            data[i] = buffer[i];
    }
    return true;
}

bool xhci_usb_read_configuration(uint8_t slot, uint8_t *configuration,
                                 uint16_t capacity, uint16_t *actual_length)
{
    uint8_t header[9] = {0};
    if (!configuration || capacity < sizeof(header) || !actual_length)
        return false;
    if (!xhci_usb_control_transfer(slot, 0x80U, 6U, 0x0200U, 0,
                                   header, sizeof(header), true))
        return false;
    if (header[0] < 9U || header[1] != 2U)
        return false;
    uint16_t total = (uint16_t)header[2] | ((uint16_t)header[3] << 8);
    if (total < 9U || total > capacity || total > 4096U)
        return false;
    if (!xhci_usb_control_transfer(slot, 0x80U, 6U, 0x0200U, 0,
                                   configuration, total, true))
        return false;
    *actual_length = total;
    return true;
}

static uint8_t xhci_endpoint_dci(uint8_t endpoint_address)
{
    uint8_t number = endpoint_address & 0x0FU;
    uint8_t direction_in = (endpoint_address & 0x80U) ? 1U : 0U;
    return (uint8_t)(number * 2U + direction_in);
}

static bool xhci_configure_one_bulk_endpoint(uint8_t endpoint_address,
                                              uint16_t packet_size,
                                              uint8_t *input,
                                              uint64_t *ring_physical_out,
                                              volatile xhci_trb_t **ring_virtual_out)
{
    uint64_t ring_physical = 0;
    xhci_trb_t *ring = dma_alloc_page(&ring_physical);
    if (!ring || packet_size == 0)
        return false;

    ring[TRB_COUNT - 1].parameter = ring_physical;
    ring[TRB_COUNT - 1].status = 0;
    ring[TRB_COUNT - 1].control = (TRB_TYPE_LINK << 10) |
                                  TRB_TOGGLE_CYCLE | TRB_CYCLE;

    uint8_t dci = xhci_endpoint_dci(endpoint_address);
    uint8_t direction_in = (endpoint_address & 0x80U) ? 1U : 0U;
    uint8_t endpoint_type = direction_in ? 6U : 2U; /* Bulk IN / Bulk OUT */
    uint32_t cs = controller_context_size;
    volatile uint32_t *context =
        (volatile uint32_t *)(input + ((uint32_t)dci + 1U) * cs);

    context[0] = 0; /* Bulk endpoints have no periodic interval. */
    context[1] = (3U << 1) | ((uint32_t)endpoint_type << 3) |
                 ((uint32_t)packet_size << 16);
    context[2] = (uint32_t)ring_physical | 1U;
    context[3] = (uint32_t)(ring_physical >> 32);
    context[4] = packet_size; /* Average TRB length. */

    *ring_physical_out = ring_physical;
    *ring_virtual_out = ring;
    return true;
}

bool xhci_bulk_configure(uint8_t slot, uint8_t endpoint_in,
                         uint16_t packet_in, uint8_t endpoint_out,
                         uint16_t packet_out)
{
    if (!controller_available || slot == 0 || !slot_has_address[slot] ||
        !(endpoint_in & 0x80U) || (endpoint_out & 0x80U) ||
        (endpoint_in & 0x0FU) == 0 || (endpoint_out & 0x0FU) == 0)
        return false;

    uint8_t dci_in = xhci_endpoint_dci(endpoint_in);
    uint8_t dci_out = xhci_endpoint_dci(endpoint_out);
    if (dci_in <= 2U || dci_out <= 2U || dci_in > 31U || dci_out > 31U ||
        dci_in == dci_out)
        return false;

    uint64_t input_physical = 0;
    uint8_t *input = dma_alloc_page(&input_physical);
    if (!input)
        return false;

    uint32_t cs = controller_context_size;
    uint8_t *device = (uint8_t *)(uintptr_t)
        (memory_get_hhdm_offset() + device_context_physical[slot]);
    for (uint32_t i = 0; i < cs; i++) {
        input[cs + i] = device[i];
        input[2U * cs + i] = device[cs + i];
    }

    volatile uint32_t *control = (volatile uint32_t *)input;
    volatile uint32_t *slot_context = (volatile uint32_t *)(input + cs);
    uint8_t max_dci = dci_in > dci_out ? dci_in : dci_out;
    control[1] = (1U << 0) | (1U << dci_in) | (1U << dci_out);
    slot_context[0] = (slot_context[0] & ~(0x1FU << 27)) |
                      ((uint32_t)max_dci << 27);

    uint64_t in_ring_physical = 0;
    uint64_t out_ring_physical = 0;
    volatile xhci_trb_t *in_ring = NULL;
    volatile xhci_trb_t *out_ring = NULL;
    if (!xhci_configure_one_bulk_endpoint(endpoint_in, packet_in,
                                           input, &in_ring_physical, &in_ring) ||
        !xhci_configure_one_bulk_endpoint(endpoint_out, packet_out,
                                           input, &out_ring_physical, &out_ring))
        return false;

    xhci_dma_barrier();
    xhci_trb_t event;
    uint32_t command = (TRB_TYPE_CONFIGURE_ENDPOINT << 10) |
                       ((uint32_t)slot << 24);
    if (!xhci_ring_command(input_physical, 0, command, &event))
        return false;
    if ((uint8_t)(event.status >> 24) != 1U) {
        serial_print("USB MSC: Configure Endpoint failed, code ");
        serial_print_number((uint8_t)(event.status >> 24));
        serial_print(".\r\n");
        return false;
    }

    xhci_bulk_endpoint_t *in_state = &bulk_endpoints[slot][1];
    in_state->ring_physical = in_ring_physical;
    in_state->ring_virtual = in_ring;
    in_state->enqueue_index = 0;
    in_state->cycle_state = 1;
    in_state->endpoint_address = endpoint_in;
    in_state->max_packet_size = packet_in;
    in_state->configured = true;

    xhci_bulk_endpoint_t *out_state = &bulk_endpoints[slot][0];
    out_state->ring_physical = out_ring_physical;
    out_state->ring_virtual = out_ring;
    out_state->enqueue_index = 0;
    out_state->cycle_state = 1;
    out_state->endpoint_address = endpoint_out;
    out_state->max_packet_size = packet_out;
    out_state->configured = true;

    serial_print("USB MSC: Bulk IN/OUT endpoints configured.\r\n");
    return true;
}

bool xhci_bulk_transfer(uint8_t slot, uint8_t endpoint_address,
                        uint64_t buffer_physical, uint32_t length,
                        uint32_t *actual_length)
{
    if (!controller_available || slot == 0 || buffer_physical == 0 ||
        length == 0 || length > 65536U)
        return false;

    uint8_t direction = (endpoint_address & 0x80U) ? 1U : 0U;
    xhci_bulk_endpoint_t *state = &bulk_endpoints[slot][direction];
    if (!state->configured || state->endpoint_address != endpoint_address ||
        !state->ring_virtual)
        return false;

    volatile xhci_trb_t *trb = &state->ring_virtual[state->enqueue_index];
    trb->parameter = buffer_physical;
    trb->status = length & 0x1FFFFU;
    trb->control = (TRB_TYPE_NORMAL << 10) | TRB_IOC |
                   (state->cycle_state ? TRB_CYCLE : 0U);
    xhci_dma_barrier();

    state->enqueue_index++;
    if (state->enqueue_index >= TRB_COUNT - 1U) {
        volatile xhci_trb_t *link = &state->ring_virtual[TRB_COUNT - 1U];
        link->parameter = state->ring_physical;
        link->status = 0;
        link->control = (TRB_TYPE_LINK << 10) | TRB_TOGGLE_CYCLE |
                        (state->cycle_state ? TRB_CYCLE : 0U);
        xhci_dma_barrier();
        state->enqueue_index = 0;
        state->cycle_state ^= 1U;
    }

    mmio_write32(doorbell_offset + ((uint32_t)slot * 4U),
                 xhci_endpoint_dci(endpoint_address));

    xhci_trb_t event;
    uint8_t dci = xhci_endpoint_dci(endpoint_address);
    if (!xhci_wait_event(TRB_TYPE_TRANSFER_EVENT, slot, dci, &event))
        return false;

    uint8_t completion = (uint8_t)(event.status >> 24);
    uint32_t residual = event.status & 0x00FFFFFFU;
    if ((completion != 1U && completion != 13U) || residual > length) {
        serial_print("USB MSC: Bulk transfer failed, completion code ");
        serial_print_number(completion);
        serial_print(".\r\n");
        return false;
    }

    if (actual_length)
        *actual_length = length - residual;
    return true;
}

static uint8_t xhci_interval_encoding(uint8_t speed, uint8_t interval)
{
    if (interval == 0)
        interval = 1;

    if (speed >= 3U) {
        /* High/SuperSpeed bInterval is an exponent in microframes. */
        return (interval > 16U) ? 15U : (uint8_t)(interval - 1U);
    }

    /* Low/Full-Speed bInterval is in frames; one frame is 8 microframes. */
    uint32_t microframes = (uint32_t)interval * 8U;
    uint8_t encoded = 0;
    while (microframes > 1U) {
        microframes >>= 1;
        encoded++;
    }
    return encoded;
}

static bool xhci_hid_read_configuration(uint8_t slot,
                                        uint8_t *configuration,
                                        uint16_t *configuration_length)
{
    uint8_t header[9] = {0};
    if (!xhci_usb_control_transfer(slot, 0x80U, 6U, 0x0200U, 0,
                               header, sizeof(header), true))
        return false;

    if (header[0] < 9U || header[1] != USB_DESC_CONFIGURATION)
        return false;

    uint16_t total = (uint16_t)header[2] | ((uint16_t)header[3] << 8);
    if (total < 9U || total > 4096U)
        return false;

    if (!xhci_usb_control_transfer(slot, 0x80U, 6U, 0x0200U, 0,
                               configuration, total, true))
        return false;

    *configuration_length = total;
    return true;
}

typedef struct {
    uint8_t interface_number;
    uint8_t configuration_value;
    uint8_t endpoint_address;
    uint16_t packet_size;
    uint8_t interval;
    uint8_t protocol;
    bool boot_protocol;
} xhci_hid_interface_t;

/*
 * Find one HID Boot interface. As with Linux's usbhid + hid-input split,
 * transport discovery is kept separate from normalized input processing.
 * This small kernel currently uses the standardized Boot Protocol reports;
 * it does not yet parse arbitrary HID report descriptors.
 */
static bool xhci_hid_find_boot_interface(const uint8_t *configuration,
                                         uint16_t length,
                                         uint8_t wanted_protocol,
                                         xhci_hid_interface_t *found)
{
    bool matching_interface = false;
    uint8_t current_interface = 0;

    if (!configuration || !found || length < 9U ||
        (wanted_protocol != 1U && wanted_protocol != 2U))
        return false;

    for (uint16_t offset = 0; offset + 2U <= length;) {
        uint8_t descriptor_length = configuration[offset];
        uint8_t descriptor_type = configuration[offset + 1U];
        if (descriptor_length < 2U || offset + descriptor_length > length)
            return false;

        if (descriptor_type == USB_DESC_INTERFACE && descriptor_length >= 9U) {
            current_interface = configuration[offset + 2U];
            uint8_t alternate_setting = configuration[offset + 3U];
            matching_interface =
                alternate_setting == 0U &&
                configuration[offset + 5U] == USB_CLASS_HID &&
                configuration[offset + 6U] == USB_HID_BOOT_SUBCLASS &&
                configuration[offset + 7U] == wanted_protocol;
            if (matching_interface) {
                found->interface_number = current_interface;
                found->configuration_value = configuration[5];
                found->protocol = wanted_protocol;
                found->boot_protocol = true;
            }
        } else if (descriptor_type == USB_DESC_ENDPOINT &&
                   descriptor_length >= 7U && matching_interface) {
            uint8_t address = configuration[offset + 2U];
            uint8_t attributes = configuration[offset + 3U];
            uint16_t max_packet = (uint16_t)configuration[offset + 4U] |
                                  ((uint16_t)configuration[offset + 5U] << 8);
            max_packet &= 0x07FFU;
            uint16_t minimum = wanted_protocol == 1U ? 8U : 3U;
            if ((address & 0x80U) &&
                (attributes & 0x03U) == USB_ENDPOINT_INTERRUPT &&
                max_packet >= minimum && max_packet <= 64U) {
                found->endpoint_address = address;
                found->packet_size = max_packet;
                found->interval = configuration[offset + 6U];
                return true;
            }
        }
        offset = (uint16_t)(offset + descriptor_length);
    }
    return false;
}

/* The supplied HID report descriptor for PixArt 093A:2510 declares an
 * 8-byte Report-Protocol packet: buttons/padding, two vendor bytes, signed
 * wheel, then signed 16-bit relative X and Y. Keep Report Protocol active. */
static bool xhci_hid_find_pixart_report_interface(
    const uint8_t *configuration, uint16_t length,
    xhci_hid_interface_t *found)
{
    if (!configuration || !found || length < 9U)
        return false;

    bool matching_interface = false;
    uint8_t current_interface = 0;
    for (uint16_t offset = 0; offset + 2U <= length;) {
        uint8_t descriptor_length = configuration[offset];
        uint8_t descriptor_type = configuration[offset + 1U];
        if (descriptor_length < 2U || offset + descriptor_length > length)
            return false;

        if (descriptor_type == USB_DESC_INTERFACE && descriptor_length >= 9U) {
            current_interface = configuration[offset + 2U];
            uint8_t alternate = configuration[offset + 3U];
            matching_interface = alternate == 0U &&
                                 configuration[offset + 5U] == USB_CLASS_HID;
            if (matching_interface) {
                found->interface_number = current_interface;
                found->configuration_value = configuration[5];
                found->protocol = 0U;
                found->boot_protocol = false;
            }
        } else if (descriptor_type == USB_DESC_ENDPOINT &&
                   descriptor_length >= 7U && matching_interface) {
            uint8_t address = configuration[offset + 2U];
            uint8_t attributes = configuration[offset + 3U];
            uint16_t max_packet = (uint16_t)configuration[offset + 4U] |
                                  ((uint16_t)configuration[offset + 5U] << 8);
            max_packet &= 0x07FFU;
            if ((address & 0x80U) != 0U &&
                (attributes & 0x03U) == USB_ENDPOINT_INTERRUPT &&
                max_packet >= 8U && max_packet <= 64U) {
                found->endpoint_address = address;
                found->packet_size = max_packet;
                found->interval = configuration[offset + 6U];
                return true;
            }
        }
        offset = (uint16_t)(offset + descriptor_length);
    }
    return false;
}

static bool xhci_hid_configure_endpoint(uint8_t slot,
                                        uint8_t speed,
                                        uint8_t endpoint_address,
                                        uint16_t packet_size,
                                        uint8_t interval,
                                        uint8_t kind,
                                        xhci_hid_endpoint_t *state)
{
    if (!state || packet_size == 0U || packet_size > 64U)
        return false;

    uint8_t dci = xhci_endpoint_dci(endpoint_address);
    if (dci < 2U || dci > 31U)
        return false;

    uint64_t input_physical = 0;
    uint64_t ring_physical = 0;
    uint64_t report_physical = 0;
    uint8_t *input = dma_alloc_page(&input_physical);
    xhci_trb_t *ring = dma_alloc_page(&ring_physical);
    uint8_t *report = dma_alloc_page(&report_physical);
    if (!input || !ring || !report)
        return false;

    uint32_t cs = controller_context_size;
    uint8_t *device = (uint8_t *)(uintptr_t)
        (memory_get_hhdm_offset() + device_context_physical[slot]);

    /* Copy the current output Slot and EP0 contexts into the Input Context. */
    for (uint32_t i = 0; i < cs; i++) {
        input[cs + i] = device[i];
        input[(2U * cs) + i] = device[cs + i];
    }

    volatile uint32_t *control = (volatile uint32_t *)input;
    volatile uint32_t *slot_context = (volatile uint32_t *)(input + cs);
    volatile uint32_t *endpoint =
        (volatile uint32_t *)(input + ((uint32_t)(dci + 1U) * cs));

    control[1] = (1U << 0) | (1U << dci);
    uint32_t last_context = (slot_context[0] >> 27) & 0x1FU;
    if (last_context < dci)
        slot_context[0] = (slot_context[0] & ~(0x1FU << 27)) |
                          ((uint32_t)dci << 27);

    ring[TRB_COUNT - 1U].parameter = ring_physical;
    ring[TRB_COUNT - 1U].status = 0;
    ring[TRB_COUNT - 1U].control = (TRB_TYPE_LINK << 10) |
                                   TRB_TOGGLE_CYCLE | TRB_CYCLE;

    uint8_t interval_field = xhci_interval_encoding(speed, interval);
    endpoint[0] = ((uint32_t)interval_field << 16);
    endpoint[1] = (3U << 1) | (7U << 3) |
                  ((uint32_t)packet_size << 16); /* Interrupt IN */
    endpoint[2] = (uint32_t)ring_physical | 1U;
    endpoint[3] = (uint32_t)(ring_physical >> 32);
    endpoint[4] = packet_size | ((uint32_t)packet_size << 16);

    xhci_dma_barrier();

    xhci_trb_t event;
    uint32_t command = (TRB_TYPE_CONFIGURE_ENDPOINT << 10) |
                       ((uint32_t)slot << 24);
    if (!xhci_ring_command(input_physical, 0, command, &event))
        return false;

    uint8_t completion = (uint8_t)(event.status >> 24);
    if (completion != 1U) {
        serial_print("USB HID: Configure Endpoint failed, code ");
        serial_print_number(completion);
        serial_print(".\r\n");
        return false;
    }

    state->active = true;
    state->transfer_pending = false;
    state->kind = kind;
    state->slot = slot;
    state->dci = dci;
    state->endpoint_address = endpoint_address;
    state->packet_size = packet_size;
    state->ring_physical = ring_physical;
    state->ring_virtual = ring;
    state->ring_index = 0;
    state->ring_cycle = 1;
    state->report_physical = report_physical;
    state->report_virtual = report;
    state->debug_events = 0;

    serial_print("USB HID: Interrupt IN endpoint configured for ");
    serial_print(kind == XHCI_HID_KEYBOARD ? "keyboard.\r\n" : "mouse.\r\n");
    return true;
}

static bool xhci_hid_submit_interrupt(xhci_hid_endpoint_t *state)
{
    if (!state || !state->active || state->transfer_pending ||
        !state->ring_virtual)
        return false;

    volatile xhci_trb_t *trb = &state->ring_virtual[state->ring_index];
    trb->parameter = state->report_physical;
    trb->status = state->packet_size;
    trb->control = (TRB_TYPE_NORMAL << 10) | TRB_IOC |
                   (state->ring_cycle ? TRB_CYCLE : 0U);
    xhci_dma_barrier();

    state->ring_index++;
    if (state->ring_index >= TRB_COUNT - 1U) {
        volatile xhci_trb_t *link = &state->ring_virtual[TRB_COUNT - 1U];
        link->parameter = state->ring_physical;
        link->status = 0;
        link->control = (TRB_TYPE_LINK << 10) | TRB_TOGGLE_CYCLE |
                        (state->ring_cycle ? TRB_CYCLE : 0U);
        xhci_dma_barrier();
        state->ring_index = 0;
        state->ring_cycle ^= 1U;
    }

    state->transfer_pending = true;
    mmio_write32(doorbell_offset + ((uint32_t)state->slot * 4U), state->dci);
    return true;
}

static void xhci_handle_hid_transfer_event(const xhci_trb_t *event)
{
    if (!event)
        return;

    uint8_t slot = (uint8_t)(event->control >> 24);
    uint8_t endpoint = (uint8_t)((event->control >> 16) & 0x1FU);

    for (uint32_t i = 0; i < hid_endpoint_count; i++) {
        xhci_hid_endpoint_t *state = &hid_endpoints[i];
        if (!state->active || slot != state->slot || endpoint != state->dci)
            continue;

        uint8_t completion = (uint8_t)(event->status >> 24);
        uint32_t residual = event->status & 0x00FFFFFFU;
        state->transfer_pending = false;

        if ((completion == 1U || completion == 13U) &&
            residual <= state->packet_size) {
            uint16_t actual = (uint16_t)(state->packet_size - residual);
            if (state->kind == XHCI_HID_KEYBOARD && actual >= 8U) {
                input_keyboard_boot_report(
                    (const uint8_t *)state->report_virtual, actual);
            } else if (state->kind == XHCI_HID_MOUSE && actual >= 3U) {
                /* Print only the first few packets to make real-hardware
                 * transfer completion and report layout easy to diagnose. */
                if (state->debug_events < 8U) {
                    static const char hex[] = "0123456789ABCDEF";
                    serial_print("USB HID: Mouse report bytes=");
                    serial_print_number(actual);
                    serial_print(" data=");
                    for (uint16_t b = 0; b < actual && b < 8U; b++) {
                        uint8_t value = state->report_virtual[b];
                        char out[3] = { hex[value >> 4], hex[value & 0x0FU], 0 };
                        if (b != 0U)
                            serial_print(" ");
                        serial_print(out);
                    }
                    serial_print("\r\n");
                    state->debug_events++;
                }
                if (state->pixart_093a_2510_report) {
                    if (actual >= 8U) {
                        (void)usb_hid_pixart_093a_2510_report(
                            (const uint8_t *)state->report_virtual, actual);
                    } else if (state->debug_events < 8U) {
                        serial_print("USB HID: PixArt short report; expected 8 bytes, got ");
                        serial_print_number(actual);
                        serial_print(".\r\n");
                        state->debug_events++;
                    }
                } else {
                    (void)usb_hid_mouse_report(
                        (const uint8_t *)state->report_virtual, actual);
                }
            }
        } else if (state->debug_events < 8U) {
            serial_print("USB HID: Interrupt transfer completion code ");
            serial_print_number(completion);
            serial_print(".\r\n");
            state->debug_events++;
        }

        if (!xhci_hid_submit_interrupt(state)) {
            serial_print("USB HID ERROR: Failed to resubmit interrupt transfer.\r\n");
            state->active = false;
        }
        return;
    }
}

static bool xhci_try_configure_hid_devices(uint8_t slot, uint8_t speed)
{
    if (hid_endpoint_count >= XHCI_HID_MAX_ENDPOINTS)
        return false;

    uint64_t config_physical = 0;
    uint8_t *configuration = dma_alloc_page(&config_physical);
    if (!configuration)
        return false;

    uint16_t config_length = 0;
    if (!xhci_hid_read_configuration(slot, configuration, &config_length)) {
        serial_print("USB HID: Could not read configuration descriptor.\r\n");
        return false;
    }

    xhci_hid_interface_t interfaces[2] = {0};
    bool found_keyboard = xhci_hid_find_boot_interface(
        configuration, config_length, 1U, &interfaces[0]);
    bool found_mouse = xhci_hid_find_boot_interface(
        configuration, config_length, 2U, &interfaces[1]);

    uint16_t vendor_id = (uint16_t)device_descriptor[slot][8] |
                         ((uint16_t)device_descriptor[slot][9] << 8);
    uint16_t product_id = (uint16_t)device_descriptor[slot][10] |
                          ((uint16_t)device_descriptor[slot][11] << 8);
    if (!found_mouse && vendor_id == 0x093AU && product_id == 0x2510U) {
        found_mouse = xhci_hid_find_pixart_report_interface(
            configuration, config_length, &interfaces[1]);
        if (found_mouse)
            serial_print("USB HID: PixArt 093A:2510 generic Report Protocol interface detected.\r\n");
    }

    if (!found_keyboard && !found_mouse)
        return false;

    uint8_t config_value = found_keyboard ? interfaces[0].configuration_value
                                          : interfaces[1].configuration_value;
    serial_print("USB HID: Interface(s) found; setting configuration.\r\n");
    if (!xhci_usb_control_transfer(slot, 0x00U, 9U,
                                   config_value, 0, NULL, 0, false)) {
        serial_print("USB HID ERROR: SET_CONFIGURATION failed.\r\n");
        return false;
    }

    bool started_any = false;
    for (uint32_t i = 0; i < 2U; i++) {
        bool found = i == 0U ? found_keyboard : found_mouse;
        if (!found || hid_endpoint_count >= XHCI_HID_MAX_ENDPOINTS)
            continue;

        xhci_hid_interface_t *interface = &interfaces[i];
        uint8_t kind = i == 0U ? XHCI_HID_KEYBOARD : XHCI_HID_MOUSE;

        serial_print("USB HID: ");
        serial_print(kind == XHCI_HID_MOUSE ? "Mouse" : "Keyboard");
        serial_print(" interface=");
        serial_print_number(interface->interface_number);
        serial_print(" endpoint=0x");
        {
            static const char hex[] = "0123456789ABCDEF";
            char out[3] = { hex[(interface->endpoint_address >> 4) & 0xFU],
                            hex[interface->endpoint_address & 0xFU], 0 };
            serial_print(out);
        }
        serial_print(interface->boot_protocol ? " protocol=Boot packet="
                                              : " protocol=Report packet=");
        serial_print_number(interface->packet_size);
        serial_print(" interval=");
        serial_print_number(interface->interval);
        serial_print(".\r\n");

        /* Boot interfaces explicitly select Boot Protocol. The PixArt
         * fallback deliberately remains in the default Report Protocol. */
        if (interface->boot_protocol &&
            !xhci_usb_control_transfer(slot, 0x21U, 11U, 0,
                                       interface->interface_number,
                                       NULL, 0, false)) {
            serial_print("USB HID: SET_PROTOCOL(Boot) failed.\r\n");
            continue;
        }
        (void)xhci_usb_control_transfer(slot, 0x21U, 10U, 0,
                                        interface->interface_number,
                                        NULL, 0, false);

        xhci_hid_endpoint_t *state = &hid_endpoints[hid_endpoint_count];
        if (!xhci_hid_configure_endpoint(slot, speed,
                                         interface->endpoint_address,
                                         interface->packet_size,
                                         interface->interval,
                                         kind, state))
            continue;

        state->pixart_093a_2510_report =
            kind == XHCI_HID_MOUSE && !interface->boot_protocol &&
            vendor_id == 0x093AU && product_id == 0x2510U;

        if (state->pixart_093a_2510_report) {
            serial_print("USB HID: PixArt report format enabled (8-byte, 16-bit X/Y).\r\n");
        }

        if (kind == XHCI_HID_MOUSE)
            usb_hid_init();

        if (!xhci_hid_submit_interrupt(state)) {
            state->active = false;
            serial_print("USB HID: Initial Interrupt IN submission failed.\r\n");
            continue;
        }

        hid_endpoint_count++;
        started_any = true;
        serial_print(kind == XHCI_HID_KEYBOARD
                     ? "USB HID: Keyboard polling started.\r\n"
                     : "USB HID: Mouse polling started. Move the mouse!\r\n");
    }
    return started_any;
}

static void xhci_print_hex16(uint16_t value)
{
    static const char hex[] = "0123456789ABCDEF";
    char out[2];
    for (int shift = 12; shift >= 0; shift -= 4) {
        out[0] = hex[(value >> shift) & 0xFU];
        out[1] = '\0';
        serial_print(out);
    }
}

static bool xhci_delay_ms(uint32_t milliseconds)
{
    /*
     * Use the xHC's own Microframe Index as the clock source. MFINDEX is
     * incremented once every 125 us while USBCMD.RS is set, so eight ticks
     * are exactly one millisecond. This avoids CPU-speed-dependent spin
     * loops and does not require PIT, HPET, APIC, or a calibrated TSC.
     *
     * MFINDEX is 14 bits wide and wraps every 2048 ms. Split longer waits
     * into chunks shorter than one complete wrap so unsigned modular
     * subtraction remains unambiguous.
     */
    if (milliseconds == 0U)
        return true;

    if (!controller_available || runtime_offset == 0U ||
        runtime_offset > XHCI_BAR_SIZE - sizeof(uint32_t)) {
        serial_print("xHCI ERROR: Cannot delay; MFINDEX is unavailable.\r\n");
        return false;
    }

    while (milliseconds != 0U) {
        uint32_t chunk_ms = milliseconds;
        if (chunk_ms > XHCI_MFINDEX_MAX_DELAY_MS)
            chunk_ms = XHCI_MFINDEX_MAX_DELAY_MS;

        uint32_t required_ticks =
            chunk_ms * XHCI_MFINDEX_TICKS_PER_MS;
        uint32_t start = mmio_read32(runtime_offset + RUNTIME_MFINDEX) &
                         XHCI_MFINDEX_MASK;
        bool elapsed = false;

        for (uint32_t poll = 0; poll < XHCI_MFINDEX_POLL_LIMIT; poll++) {
            uint32_t current =
                mmio_read32(runtime_offset + RUNTIME_MFINDEX) &
                XHCI_MFINDEX_MASK;
            uint32_t ticks = (current - start) & XHCI_MFINDEX_MASK;

            if (ticks >= required_ticks) {
                elapsed = true;
                break;
            }

            __asm__ volatile ("pause");
        }

        if (!elapsed) {
            serial_print("xHCI ERROR: MFINDEX did not advance during delay.\r\n");
            return false;
        }

        milliseconds -= chunk_ms;
    }

    return true;
}

static bool xhci_hub_get_port_status(uint8_t hub_slot, uint8_t port,
                                     uint16_t *status, uint16_t *change)
{
    uint8_t raw[4] = {0};
    if (!status || !change || port == 0U ||
        !xhci_usb_control_transfer(hub_slot, 0xA3U, USB_REQ_GET_STATUS,
                                   0, port, raw, sizeof(raw), true))
        return false;

    *status = (uint16_t)raw[0] | ((uint16_t)raw[1] << 8);
    *change = (uint16_t)raw[2] | ((uint16_t)raw[3] << 8);
    return true;
}

static void xhci_hub_clear_port_changes(uint8_t hub_slot, uint8_t port,
                                        uint16_t change)
{
    if (change & (1U << 0))
        (void)xhci_usb_control_transfer(hub_slot, 0x23U,
            USB_REQ_CLEAR_FEATURE, USB_FEATURE_C_PORT_CONNECTION,
            port, NULL, 0, false);
    if (change & (1U << 1))
        (void)xhci_usb_control_transfer(hub_slot, 0x23U,
            USB_REQ_CLEAR_FEATURE, USB_FEATURE_C_PORT_ENABLE,
            port, NULL, 0, false);
    if (change & (1U << 3))
        (void)xhci_usb_control_transfer(hub_slot, 0x23U,
            USB_REQ_CLEAR_FEATURE, USB_FEATURE_C_PORT_OVER_CURRENT,
            port, NULL, 0, false);
    if (change & (1U << 4))
        (void)xhci_usb_control_transfer(hub_slot, 0x23U,
            USB_REQ_CLEAR_FEATURE, USB_FEATURE_C_PORT_RESET,
            port, NULL, 0, false);
    if (change & (1U << 5))
        (void)xhci_usb_control_transfer(hub_slot, 0x23U,
            USB_REQ_CLEAR_FEATURE, USB_FEATURE_C_BH_PORT_RESET,
            port, NULL, 0, false);
}

static bool xhci_configure_hub_slot(uint8_t slot, uint8_t ports,
                                    uint8_t think_time, bool mtt_enabled)
{
    uint64_t input_physical = 0;
    uint8_t *input = dma_alloc_page(&input_physical);
    if (!input)
        return false;

    uint32_t cs = controller_context_size;
    uint8_t *device = (uint8_t *)(uintptr_t)
        (memory_get_hhdm_offset() + device_context_physical[slot]);
    for (uint32_t i = 0; i < cs; i++) {
        input[cs + i] = device[i];
        input[(2U * cs) + i] = device[cs + i];
    }

    volatile uint32_t *control = (volatile uint32_t *)input;
    volatile uint32_t *slot_context = (volatile uint32_t *)(input + cs);

    /* Configure Endpoint with only the Slot Context marked as changed. */
    control[1] = 1U << 0;
    slot_context[0] |= (1U << 26); /* Hub = 1. */
    slot_context[0] &= ~(1U << 25);
    if (mtt_enabled)
        slot_context[0] |= 1U << 25;
    slot_context[1] = (slot_context[1] & 0x00FFFFFFU) |
                      ((uint32_t)ports << 24);
    slot_context[2] = (slot_context[2] & ~(3U << 16)) |
                      (((uint32_t)think_time & 3U) << 16);

    xhci_dma_barrier();
    xhci_trb_t event;
    uint32_t command = (TRB_TYPE_CONFIGURE_ENDPOINT << 10) |
                       ((uint32_t)slot << 24);
    if (!xhci_ring_command(input_physical, 0, command, &event))
        return false;

    uint8_t completion = (uint8_t)(event.status >> 24);
    if (completion != 1U) {
        serial_print("USB HUB: Configure Endpoint for hub context failed, code ");
        serial_print_number(completion);
        serial_print(".\r\n");
        return false;
    }

    hub_configured[slot] = true;
    return true;
}

static bool xhci_hub_initialize(uint8_t slot, uint8_t speed)
{
    uint8_t *configuration = hub_configuration_buffer;
    uint16_t config_length = 0;
    if (!xhci_usb_read_configuration(slot, configuration, 4096U,
                                     &config_length) || config_length < 9U)
        return false;

    bool hub_interface = device_class_by_slot[slot] == USB_HUB_CLASS;
    bool hub_alt0_found = false;
    bool hub_alt1_found = false;
    uint8_t hub_interface_number = 0;
    for (uint16_t offset = 0; offset + 2U <= config_length;) {
        uint8_t length = configuration[offset];
        uint8_t type = configuration[offset + 1U];
        if (length < 2U || offset + length > config_length)
            return false;
        if (type == USB_DESC_INTERFACE && length >= 9U &&
            configuration[offset + 5U] == USB_HUB_CLASS) {
            hub_interface = true;
            uint8_t number = configuration[offset + 2U];
            uint8_t alternate = configuration[offset + 3U];
            if (alternate == 0U) {
                hub_alt0_found = true;
                hub_interface_number = number;
            } else if (alternate == 1U &&
                       (!hub_alt0_found || number == hub_interface_number)) {
                hub_alt1_found = true;
                hub_interface_number = number;
            }
        }
        offset = (uint16_t)(offset + length);
    }
    if (!hub_interface)
        return false;

    uint8_t configuration_value = configuration[5];
    if (configuration_value == 0U ||
        !xhci_usb_control_transfer(slot, 0x00U, 9U,
                                   configuration_value, 0, NULL, 0, false)) {
        serial_print("USB HUB: SET_CONFIGURATION failed.\r\n");
        return false;
    }

    bool mtt_enabled = false;
    if (speed == 3U && device_protocol_by_slot[slot] == 2U) {
        if (hub_alt1_found) {
            /* USB2 hub protocol 2 advertises Multi-TT. Alternate setting 1
             * enables its per-port Transaction Translators. */
            if (!xhci_usb_control_transfer(slot, 0x01U, 11U, 1U,
                                           hub_interface_number,
                                           NULL, 0, false)) {
                serial_print("USB HUB: SET_INTERFACE(Multi-TT) failed; using single-TT mode.\r\n");
            } else {
                mtt_enabled = true;
                serial_print("USB HUB: Multi-TT alternate setting enabled.\r\n");
            }
        } else {
            serial_print("USB HUB: Multi-TT advertised but alternate setting 1 was not found; using single-TT mode.\r\n");
        }
    }

    uint8_t descriptor_type = speed >= 4U
        ? USB_HUB_DESC_USB3 : USB_HUB_DESC_USB2;
    uint8_t descriptor[7] = {0};
    if (!xhci_usb_control_transfer(slot, 0xA0U, 6U,
                                   (uint16_t)descriptor_type << 8,
                                   0, descriptor, sizeof(descriptor), true) ||
        descriptor[0] < 7U || descriptor[1] != descriptor_type ||
        descriptor[2] == 0U) {
        serial_print("USB HUB: Could not read a valid hub descriptor.\r\n");
        return false;
    }

    uint8_t ports = descriptor[2];
    uint16_t characteristics = (uint16_t)descriptor[3] |
                               ((uint16_t)descriptor[4] << 8);
    uint8_t power_switching = (uint8_t)(characteristics & 3U);
    uint8_t think_time = speed == 3U
        ? (uint8_t)((characteristics >> 5) & 3U) : 0U;

    if (!xhci_configure_hub_slot(slot, ports, think_time, mtt_enabled))
        return false;

    slot_is_hub[slot] = true;
    hub_mtt_enabled[slot] = mtt_enabled;
    hub_port_count[slot] = ports;
    hub_speed[slot] = speed;
    hub_descriptor_type[slot] = descriptor_type;

    serial_print("USB HUB: Configured hub in Slot ");
    serial_print_number(slot);
    serial_print(" with ");
    serial_print_number(ports);
    serial_print(" downstream ports.");
    serial_print("\r\n");

    /* Power switched ports before querying their connection state. Values
     * 0/1 mean ganged/individual switching; 2 means no power switching. */
    if (power_switching != 2U) {
        for (uint16_t port = 1; port <= ports; port++) {
            if (!xhci_usb_control_transfer(slot, 0x23U,
                    USB_REQ_SET_FEATURE, USB_FEATURE_PORT_POWER,
                    port, NULL, 0, false)) {
                serial_print("USB HUB: Port power request failed on port ");
                serial_print_number(port);
                serial_print(".\r\n");
            }
        }
        uint32_t power_good_ms = (uint32_t)descriptor[5] * 2U;
        if (power_good_ms < 20U)
            power_good_ms = 20U;
        if (!xhci_delay_ms(power_good_ms)) {
            serial_print("USB HUB ERROR: Cannot verify port power-good delay.\r\n");
            return false;
        }
    }

    return true;
}

static bool xhci_hub_reset_port(uint8_t hub_slot, uint8_t port,
                                uint16_t *final_status)
{
    uint16_t status = 0;
    uint16_t change = 0;
    bool superspeed = hub_speed[hub_slot] >= 4U;
    uint16_t feature = superspeed
        ? USB_FEATURE_BH_PORT_RESET : USB_FEATURE_PORT_RESET;
    uint16_t reset_change = superspeed
        ? (1U << 5) : (1U << 4);

    if (!xhci_usb_control_transfer(hub_slot, 0x23U,
            USB_REQ_SET_FEATURE, feature, port, NULL, 0, false))
        return false;

    /* A USB2 hub reset normally completes in <= 50 ms. SuperSpeed hubs
     * report completion through C_BH_PORT_RESET. Allow a generous timeout. */
    for (uint32_t attempt = 0; attempt < 100U; attempt++) {
        if (!xhci_delay_ms(5U)) {
            serial_print("USB HUB ERROR: xHCI microframe timer stopped during reset wait.\r\n");
            return false;
        }
        if (!xhci_hub_get_port_status(hub_slot, port, &status, &change))
            return false;

        if (superspeed) {
            if ((change & reset_change) != 0U) {
                (void)xhci_usb_control_transfer(hub_slot, 0x23U,
                    USB_REQ_CLEAR_FEATURE, USB_FEATURE_C_BH_PORT_RESET,
                    port, NULL, 0, false);
                if (final_status)
                    *final_status = status;
                return (status & 1U) != 0U;
            }
            if ((status & 3U) == 3U) {
                if (final_status)
                    *final_status = status;
                return true;
            }
        } else if ((status & (1U << 4)) == 0U &&
                   (status & (1U << 1)) != 0U) {
            if (change & reset_change) {
                (void)xhci_usb_control_transfer(hub_slot, 0x23U,
                    USB_REQ_CLEAR_FEATURE, USB_FEATURE_C_PORT_RESET,
                    port, NULL, 0, false);
            }
            if (final_status)
                *final_status = status;
            return true;
        }
    }

    serial_print("USB HUB: Port reset timed out on hub slot ");
    serial_print_number(hub_slot);
    serial_print(", port ");
    serial_print_number(port);
    serial_print(".\r\n");
    return false;
}

static uint8_t xhci_find_hub_child(uint8_t hub_slot, uint8_t port)
{
    for (uint16_t slot = 1; slot <= controller_slots; slot++) {
        if (slot_has_address[slot] &&
            slot_parent_hub[slot] == hub_slot &&
            slot_parent_port[slot] == port)
            return (uint8_t)slot;
    }
    return 0;
}

static bool xhci_device_has_hub_interface(uint8_t slot)
{
    if (device_class_by_slot[slot] == USB_HUB_CLASS)
        return true;
    if (device_class_by_slot[slot] != 0U)
        return false;

    uint16_t length = 0;
    if (!xhci_usb_read_configuration(slot, hub_configuration_buffer,
                                     sizeof(hub_configuration_buffer), &length))
        return false;

    for (uint16_t offset = 0; offset + 2U <= length;) {
        uint8_t descriptor_length = hub_configuration_buffer[offset];
        uint8_t descriptor_type = hub_configuration_buffer[offset + 1U];
        if (descriptor_length < 2U || offset + descriptor_length > length)
            return false;
        if (descriptor_type == USB_DESC_INTERFACE && descriptor_length >= 9U &&
            hub_configuration_buffer[offset + 5U] == USB_HUB_CLASS)
            return true;
        offset = (uint16_t)(offset + descriptor_length);
    }
    return false;
}

static bool xhci_enumerate_device(uint8_t root_port, uint8_t speed,
                                 uint32_t route_string,
                                 uint8_t parent_hub, uint8_t parent_port,
                                 uint8_t tt_hub, uint8_t tt_port,
                                 uint8_t hub_depth);

static void xhci_scan_hub_ports(uint8_t hub_slot, uint8_t hub_depth)
{
    if (!slot_is_hub[hub_slot] || !hub_configured[hub_slot] ||
        hub_depth >= XHCI_MAX_HUB_DEPTH)
        return;

    for (uint16_t port = 1; port <= hub_port_count[hub_slot]; port++) {
        uint16_t status = 0;
        uint16_t change = 0;
        if (!xhci_hub_get_port_status(hub_slot, (uint8_t)port,
                                      &status, &change)) {
            serial_print("USB HUB: GET_STATUS failed for hub slot ");
            serial_print_number(hub_slot);
            serial_print(", port ");
            serial_print_number(port);
            serial_print(".\r\n");
            continue;
        }

        xhci_hub_clear_port_changes(hub_slot, (uint8_t)port, change);
        if ((status & 1U) == 0U ||
            xhci_find_hub_child(hub_slot, (uint8_t)port) != 0U)
            continue;

        /* Reset even if the hub reports the port enabled; it may be a
         * freshly connected port whose status change was already latched. */
        uint16_t final_status = status;
        if ((status & (1U << 1)) == 0U) {
            if (!xhci_hub_reset_port(hub_slot, (uint8_t)port,
                                     &final_status))
                continue;
        }

        uint8_t child_speed;
        if (hub_speed[hub_slot] >= 4U) {
            child_speed = (uint8_t)((final_status >> 10) & 0x0FU);
        } else if (final_status & (1U << 9)) {
            child_speed = 1U; /* Low-speed on a USB2 hub. */
        } else if (final_status & (1U << 10)) {
            child_speed = 3U; /* High-speed on a USB2 hub. */
        } else {
            child_speed = 2U; /* Full-speed is the USB2 default. */
        }
        if (child_speed == 0U) {
            serial_print("USB HUB: Connected port has an undefined speed.\r\n");
            continue;
        }

        /* Four bits are allocated to each hub in the xHCI Route String.
         * Port numbers above 14 use the specified 15 encoding. */
        uint8_t route_port = port > 14U ? 15U : (uint8_t)port;
        uint32_t child_route = slot_route_string[hub_slot] |
            ((uint32_t)route_port << (4U * hub_depth));

        uint8_t child_tt_hub = slot_tt_hub[hub_slot];
        uint8_t child_tt_port = slot_tt_port[hub_slot];
        if (hub_speed[hub_slot] == 3U) {
            child_tt_hub = hub_slot;
            child_tt_port = (uint8_t)port;
        }

        serial_print("USB HUB: Device on hub slot ");
        serial_print_number(hub_slot);
        serial_print(", port ");
        serial_print_number(port);
        serial_print(", speed ");
        serial_print_number(child_speed);
        serial_print(".\r\n");

        (void)xhci_enumerate_device(slot_root_port[hub_slot], child_speed,
                                    child_route, hub_slot, (uint8_t)port,
                                    child_tt_hub, child_tt_port,
                                    (uint8_t)(hub_depth + 1U));
    }
}

static bool xhci_enumerate_device(uint8_t root_port, uint8_t speed,
                                 uint32_t route_string,
                                 uint8_t parent_hub, uint8_t parent_port,
                                 uint8_t tt_hub, uint8_t tt_port,
                                 uint8_t hub_depth)
{
    uint8_t slot = 0;
    if (!xhci_enable_slot(&slot) || slot == 0U || slot > controller_slots) {
        serial_print("xHCI: Could not allocate a slot for a USB device.\r\n");
        return false;
    }

    slot_parent_hub[slot] = parent_hub;
    slot_parent_port[slot] = parent_port;
    if (parent_hub == 0U && root_port <= controller_ports)
        slot_for_port[root_port] = slot;

    if (!xhci_address_device(slot, root_port, speed, route_string,
                             tt_hub, tt_port)) {
        serial_print("xHCI: Address Device failed for slot ");
        serial_print_number(slot);
        serial_print(".\r\n");
        (void)xhci_disable_slot(slot);
        return false;
    }

    if (!xhci_control_get_device_descriptor(slot, device_descriptor[slot], 18U)) {
        serial_print("xHCI: Device descriptor failed for slot ");
        serial_print_number(slot);
        serial_print(".\r\n");
        (void)xhci_disable_slot(slot);
        return false;
    }

    uint8_t *d = device_descriptor[slot];
    if (d[0] < 18U || d[1] != 1U) {
        serial_print("xHCI: Invalid USB device descriptor.\r\n");
        (void)xhci_disable_slot(slot);
        return false;
    }

    device_class_by_slot[slot] = d[4];
    device_subclass_by_slot[slot] = d[5];
    device_protocol_by_slot[slot] = d[6];

    uint16_t vid = (uint16_t)d[8] | ((uint16_t)d[9] << 8);
    uint16_t pid = (uint16_t)d[10] | ((uint16_t)d[11] << 8);
    serial_print("USB device found: VID=0x");
    xhci_print_hex16(vid);
    serial_print(" PID=0x");
    xhci_print_hex16(pid);
    serial_print(" Class=");
    serial_print_number(d[4]);
    serial_print(" RootPort=");
    serial_print_number(root_port);
    serial_print(" Route=");
    serial_print_number(route_string);
    serial_print(" Slot=");
    serial_print_number(slot);
    serial_print("\r\n");

    bool is_hub = xhci_device_has_hub_interface(slot);
    if (is_hub) {
        if (!xhci_hub_initialize(slot, speed)) {
            serial_print("USB HUB: Initialization failed for slot ");
            serial_print_number(slot);
            serial_print(".\r\n");
            (void)xhci_disable_slot(slot);
            return false;
        }
        xhci_scan_hub_ports(slot, hub_depth);
        return true;
    }

    /* Probe class-08 mass-storage interfaces. Composite devices use device
     * class 00h, so inspect those as well as class 08h. */
    if (d[4] == 0U || d[4] == 8U) {
        if (!usb_msc_probe(slot, speed)) {
            serial_print("USB MSC: No usable mass-storage interface on slot ");
            serial_print_number(slot);
            serial_print(".\r\n");
        }
    }

    if ((d[4] == 0U || d[4] == 3U) &&
        hid_endpoint_count < XHCI_HID_MAX_ENDPOINTS)
        (void)xhci_try_configure_hid_devices(slot, speed);

    return true;
}

bool xhci_enumerate_ports(void)
{
    if (!controller_available || !dcbaa_virtual)
        return false;

    serial_print("xHCI: Beginning root-port device enumeration.\r\n");
    uint32_t enumerated = 0;
    uint32_t failed = 0;
    uint32_t attempted = 0;

    for (uint32_t port = 1; port <= controller_ports; port++) {
        uint32_t port_offset = capability_length + 0x400U +
                               ((port - 1U) * 0x10U);
        if (port_offset > XHCI_BAR_SIZE - 4U)
            break;

        uint32_t portsc = mmio_read32(port_offset);
        if (!(portsc & PORTSC_CCS) || !(portsc & PORTSC_PED) ||
            slot_for_port[port] != 0U)
            continue;

        attempted++;
        uint8_t speed = (uint8_t)((portsc & PORTSC_SPEED_MASK) >> 10);
        serial_print("xHCI: Enumerating root port ");
        serial_print_number(port);
        serial_print(", speed ");
        serial_print_number(speed);
        serial_print(".\r\n");

        if (xhci_enumerate_device((uint8_t)port, speed, 0, 0, 0,
                                  0, 0, 0))
            enumerated++;
        else
            failed++;
    }

    serial_print("xHCI: Root ports attempted: ");
    serial_print_number(attempted);
    serial_print(".\r\n");
    serial_print("xHCI: Root-port devices enumerated: ");
    serial_print_number(enumerated);
    serial_print(".\r\n");
    serial_print("xHCI: Root-port enumeration failures: ");
    serial_print_number(failed);
    serial_print(".\r\n");
    return true;
}

/* Drain asynchronous xHCI events from the polling kernel loop. */
void xhci_poll(void)
{
    static uint32_t hub_scan_ticks = 0;
    if (!controller_available || !event_ring_virtual)
        return;

    xhci_trb_t event;
    while (xhci_event_pop(&event)) {
        uint8_t type = (uint8_t)((event.control >> 10) & 0x3FU);
        if (type == 34U) {
            serial_print("xHCI: Asynchronous Port Status Change Event.\r\n");
            continue;
        }

        if (type == TRB_TYPE_TRANSFER_EVENT)
            xhci_handle_hid_transfer_event(&event);
    }

    /* Poll hub port status at a low frequency for newly attached devices.
     * The current version deliberately does not reclaim disconnected child
     * slots yet; avoiding unsafe teardown keeps active HID/bulk rings intact. */
    hub_scan_ticks++;
    if (hub_scan_ticks >= 10000000U) {
        hub_scan_ticks = 0;
        for (uint16_t slot = 1; slot <= controller_slots; slot++) {
            if (slot_is_hub[slot] && hub_configured[slot]) {
                uint8_t depth = 0;
                uint8_t parent = slot_parent_hub[slot];
                while (parent != 0U && depth < XHCI_MAX_HUB_DEPTH) {
                    depth++;
                    parent = slot_parent_hub[parent];
                }
                xhci_scan_hub_ports((uint8_t)slot, depth);
            }
        }
    }
}

/* PORTSC contains RW fields mixed with RW1C change bits. Never echo the
 * complete register value back: doing so can accidentally clear change flags
 * or issue unrelated commands. Preserve only stable software-writable fields. */
static uint32_t xhci_portsc_preserved(uint32_t portsc)
{
    return portsc & PORTSC_RW_PRESERVE_MASK;
}

static void xhci_portsc_clear_changes(uint32_t offset, uint32_t portsc)
{
    uint32_t clear = portsc & PORTSC_CHANGE_MASK;
    if (clear != 0U)
        mmio_write32(offset, xhci_portsc_preserved(portsc) | clear);
}

static bool xhci_reset_root_port(uint32_t port, uint32_t offset,
                                 uint32_t initial_portsc, uint8_t initial_speed)
{
    bool superspeed = initial_speed >= 4U;
    uint32_t reset_bit = superspeed ? PORTSC_WPR : PORTSC_PR;
    uint32_t completion_bit = superspeed ? PORTSC_WRC : PORTSC_PRC;

    /* Clear stale RW1C bits first so the completion we observe belongs to
     * this reset operation, not an earlier firmware/connection event. */
    xhci_portsc_clear_changes(offset, initial_portsc);
    uint32_t current = mmio_read32(offset);

    serial_print("xHCI: Resetting root port ");
    serial_print_number(port);
    serial_print(superspeed ? " with Warm Reset.\r\n" : " with USB2 Port Reset.\r\n");

    mmio_write32(offset, xhci_portsc_preserved(current) | reset_bit);
    xhci_dma_barrier();

    /* The xHC reports completion via PRC (USB2) or WRC (USB3). Give real
     * controllers a generous bounded polling window; QEMU completes quickly. */
    bool completed = false;
    uint32_t final_portsc = 0;
    for (volatile uint32_t wait = 0; wait < 100000000U; wait++) {
        current = mmio_read32(offset);
        if ((current & completion_bit) != 0U &&
            (current & reset_bit) == 0U) {
            final_portsc = current;
            completed = true;
            break;
        }
        __asm__ volatile ("pause");
    }

    if (!completed) {
        final_portsc = mmio_read32(offset);
        serial_print("xHCI ERROR: Port reset timed out; PORTSC=");
        xhci_debug_hex32(final_portsc);
        serial_print("\r\n");
        return false;
    }

    /* Clear only the change bits observed after reset. */
    xhci_portsc_clear_changes(offset, final_portsc);

    uint8_t detected_speed =
        (uint8_t)((final_portsc & PORTSC_SPEED_MASK) >> 10);
    serial_print("xHCI: Reset complete; CCS=");
    serial_print_number((final_portsc & PORTSC_CCS) ? 1U : 0U);
    serial_print(" PED=");
    serial_print_number((final_portsc & PORTSC_PED) ? 1U : 0U);
    serial_print(" speed=");
    serial_print_number(detected_speed);
    serial_print(" PRC/WRC observed.\r\n");

    return (final_portsc & PORTSC_CCS) != 0U &&
           (final_portsc & PORTSC_PED) != 0U &&
           detected_speed != 0U;
}

bool xhci_scan_ports(void)
{
    if (!controller_available) {
        serial_print("xHCI: Controller unavailable.\r\n");
        return false;
    }

    serial_print("xHCI: Scanning root ports on selected controller...\r\n");
    uint32_t connected = 0;
    uint32_t reset_ok = 0;
    uint32_t reset_failed = 0;

    /*
     * If PPC is set, a port with PP=0 is powered off and must not be relied
     * on to report CCS/attach state. Therefore power the root ports first,
     * before looking for connected devices. After all PP writes have been
     * read back, wait once for at least 20 ms before changing any port state.
     * Waiting once after the last PP assertion satisfies the minimum delay
     * for every port powered in this pass.
     */
    if (controller_has_ppc) {
        uint32_t power_enabled = 0;
        uint32_t power_failed = 0;
        bool power_transition_issued = false;

        serial_print("xHCI: Enabling software-controlled root-port power...\r\n");

        for (uint32_t port = 1; port <= controller_ports; port++) {
            uint32_t offset = capability_length + 0x400U +
                              ((port - 1U) * 0x10U);
            if (offset > XHCI_BAR_SIZE - 4U)
                break;

            uint32_t portsc = mmio_read32(offset);
            if (portsc & PORTSC_PP) {
                power_enabled++;
                continue;
            }

            serial_print("xHCI: Setting PP on root port ");
            serial_print_number(port);
            serial_print(".\r\n");

            /* PORTSC mixes RW fields and RW1C bits: do not echo change bits. */
            mmio_write32(offset, xhci_portsc_preserved(portsc) | PORTSC_PP);
            xhci_dma_barrier();
            power_transition_issued = true;

            bool readback_ok = false;
            for (uint32_t wait = 0; wait < 20000000U; wait++) {
                portsc = mmio_read32(offset);
                if (portsc & PORTSC_PP) {
                    readback_ok = true;
                    break;
                }
                __asm__ volatile ("pause");
            }

            if (readback_ok) {
                power_enabled++;
                serial_print("xHCI: Root port PP readback confirmed.\r\n");
            } else {
                power_failed++;
                serial_print("xHCI ERROR: Root-port PP did not read back as set.\r\n");
            }
        }

        serial_print("xHCI: Powered root ports: ");
        serial_print_number(power_enabled);
        serial_print("; power-control failures: ");
        serial_print_number(power_failed);
        serial_print(".\r\n");

        /*
         * The xHCI specification requires at least 20 ms after software
         * asserts PP (when HCCPARAMS1.PPC=1) before software changes that
         * port's state. MFINDEX advances every 125 us while USBCMD.RS=1;
         * 160 ticks therefore provide at least 20 ms. Start the timer only
         * after all PP writes/readbacks, so every changed port gets the full
         * interval. If no PP transition was needed, no power-on delay applies.
         * Never reset a port if the timer cannot verify the required delay.
         */
        if (power_transition_issued) {
            serial_print("xHCI: Waiting at least 20 ms after root-port power enable...\r\n");
            if (!xhci_delay_ms(20U)) {
                serial_print("xHCI ERROR: Required 20 ms port power-good delay could not be timed; aborting port scan.\r\n");
                return false;
            }
            serial_print("xHCI: Root-port power stabilization interval complete.\r\n");
        } else {
            serial_print("xHCI: Root-port power was already enabled; no PP transition delay required.\r\n");
        }
    }

    /* Inspect ports only after software-controlled power has stabilized. */
    for (uint32_t port = 1; port <= controller_ports; port++) {
        uint32_t offset = capability_length + 0x400U +
                          ((port - 1U) * 0x10U);
        if (offset > XHCI_BAR_SIZE - 4U)
            break;

        uint32_t portsc = mmio_read32(offset);
        serial_print("xHCI: Port ");
        serial_print_number(port);
        serial_print(" PORTSC=");
        xhci_debug_hex32(portsc);

        if (controller_has_ppc && (portsc & PORTSC_PP) == 0U) {
            serial_print(" power unavailable after stabilization\r\n");
            reset_failed++;
            continue;
        }

        if ((portsc & PORTSC_CCS) == 0U) {
            serial_print(" disconnected\r\n");
            continue;
        }

        connected++;
        uint8_t speed = (uint8_t)((portsc & PORTSC_SPEED_MASK) >> 10);
        serial_print(" connected; initial speed=");
        serial_print_number(speed);
        serial_print(" PED=");
        serial_print_number((portsc & PORTSC_PED) ? 1U : 0U);
        serial_print(" PP=");
        serial_print_number((portsc & PORTSC_PP) ? 1U : 0U);
        serial_print("\r\n");

        if (speed == 0U) {
            serial_print("xHCI WARNING: Connected port has undefined speed; waiting for port state.\r\n");
            continue;
        }

        /* Always reset a connected port before assigning a fresh xHCI Slot.
         * PED may have been left set by firmware; that does not prove the
         * attached USB device is still in the USB Default state after HCRST. */
        if (xhci_reset_root_port(port, offset, mmio_read32(offset), speed))
            reset_ok++;
        else
            reset_failed++;
    }

    serial_print("xHCI: Connected root ports: ");
    serial_print_number(connected);
    serial_print("\r\n");
    serial_print("xHCI: Root-port resets successful: ");
    serial_print_number(reset_ok);
    serial_print("\r\n");
    serial_print("xHCI: Root-port resets failed: ");
    serial_print_number(reset_failed);
    serial_print("\r\n");

    if (connected != 0U)
        return xhci_enumerate_ports();

    return true;
}

bool xhci_is_available(void)
{
    return controller_available;
}

uint16_t xhci_get_version(void)
{
    return controller_version;
}

uint8_t xhci_get_max_slots(void)
{
    return controller_slots;
}

uint8_t xhci_get_max_ports(void)
{
    return controller_ports;
}
