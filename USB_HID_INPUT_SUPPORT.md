LukaUTE USB HID Keyboard and Mouse Support
===========================================

Architecture
------------

Linux keeps USB transport separate from the input event interface. The USB
host-controller driver transfers reports, the HID layer interprets them, and
the input core publishes normalized key and pointer events to consumers.
LukaUTE now follows that division in a deliberately smaller form:

  xHCI interrupt endpoint -> USB HID Boot Protocol decoder -> input core
                                                   |        -> desktop mouse
                                                   +--------> keyboard APIs

Linux architecture references:
- https://docs.kernel.org/input/input.html
- https://docs.kernel.org/hid/hiddev.html
- https://github.com/torvalds/linux/blob/master/drivers/hid/usbhid/hid-core.c

Implemented
-----------

- Finds HID Boot Keyboard interfaces (class 3, subclass 1, protocol 1).
- Finds HID Boot Mouse interfaces (class 3, subclass 1, protocol 2).
- Selects an Interrupt IN endpoint from each matching interface descriptor.
- Uses the endpoint address to calculate its xHCI Device Context Index (DCI).
- Configures a separate transfer ring and DMA report buffer for each HID
  interface, allowing keyboard and mouse to run concurrently.
- Issues SET_CONFIGURATION, SET_PROTOCOL(Boot), and SET_IDLE.
- Decodes the 8-byte Boot Keyboard report: modifier byte, reserved byte, and
  six simultaneous key usages.
- Converts common USB HID keyboard usages into Linux-compatible key codes.
- Emits EV_KEY, EV_REL, and EV_SYN-style normalized input events.
- Maintains key state and a small translated ASCII queue.
- Publishes mouse X/Y and button events to the input core while retaining the
  existing desktop cursor/window handling.

Kernel API
----------

  input_init();
  input_event_t ev;
  while (input_read_event(&ev)) {
      /* ev.type, ev.code, ev.value */
  }

  if (input_key_down(30)) { /* Linux KEY_A */ }
  int ch = input_keyboard_getchar(); /* -1 if no translated character */

`input_keyboard_getchar()` supports basic US keyboard punctuation, digits,
letters, Shift and Caps Lock. The event API is the more general interface;
ASCII retrieval is a convenience for a simple kernel shell.

Build and host tests
--------------------

  make clean
  make
  make test-input
  make test-fat32

QEMU test
---------

  qemu-system-x86_64 \
    -M q35 \
    -m 512M \
    -cdrom LukaUTE.iso \
    -boot d \
    -display sdl \
    -serial stdio \
    -device qemu-xhci,id=xhci \
    -device usb-mouse,bus=xhci.0,pcap=mouse.pcap \
    -device usb-kbd,bus=xhci.0

Expected startup messages after successful enumeration include:

  USB HID: Keyboard polling started.
  USB HID: Mouse polling started. Move the mouse!

Limitations
-----------

- Boot Protocol only; no general HID report-descriptor parser yet.
- Boot keyboard's standard six-key array; no NKRO support.
- Common US ASCII mapping only; no locale/layout switching, dead keys, or
  compose support yet.
- At most eight HID interrupt endpoints are tracked.
- Only the first Boot Keyboard and first Boot Mouse interface per USB device
  are selected.
- No USB hub enumeration, hot-plug, disconnect cleanup, or HID output-report
  support yet.
- The xHCI event loop and DMA behavior still require runtime verification in
  QEMU and on physical hardware.
