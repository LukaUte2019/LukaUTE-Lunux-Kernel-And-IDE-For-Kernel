SUPERSEDED: This file documents the original single-mouse implementation.
The current keyboard + mouse input stack is described in
USB_HID_INPUT_SUPPORT.md. The old limitations below no longer describe the
current source; the current implementation supports Boot Keyboard and Boot
Mouse interfaces with separate xHCI interrupt transfer rings.

LukaUTE USB HID Boot Mouse Stage
================================

Implemented in this stage
-------------------------
- Reads the USB Configuration Descriptor.
- Locates an interface with HID class 3, Boot subclass 1, Mouse protocol 2.
- Locates an Interrupt IN endpoint and currently accepts EP1 IN (0x81).
- Sends SET_CONFIGURATION, HID SET_PROTOCOL(Boot), and SET_IDLE.
- Builds an xHCI Interrupt IN endpoint context using a dedicated transfer ring.
- Submits one Normal TRB, processes its Transfer Event, decodes the 3-byte
  Boot Mouse report, and rearms the transfer from xhci_poll().
- Updates the GUI cursor through usb_hid_mouse_report().
- Initializes the cursor at the center of the framebuffer during desktop_init().

Expected QEMU test
------------------
Run from the project directory after installing xorriso:

  make clean
  make
  make iso

Then launch:

  qemu-system-x86_64 \
    -machine q35 -m 2G \
    -cdrom LukaUTE.iso -boot d -vga std \
    -device qemu-xhci,id=xhci \
    -device usb-mouse,bus=xhci.0 \
    -serial stdio -no-reboot -no-shutdown

Expected serial messages after the device descriptor:

  USB HID: Boot Mouse interface found.
  USB HID: Setting device configuration.
  USB HID: Interrupt IN endpoint configured.
  USB HID: Mouse polling started. Move the mouse!

Moving the host pointer over the QEMU window should produce USB HID mouse
report messages and move the white cursor on the LukaUTE desktop.

Current limitations
-------------------
- This stage supports one directly attached HID Boot Mouse on an xHCI root port.
- It currently expects endpoint address 0x81 (EP1 IN).
- The Dell G5 15 5500's internal Realtek USB hubs and downstream PixArt mouse
  require USB hub enumeration, route-string handling, and Transaction Translator
  support. Those are not implemented by this source tree yet. This stage alone
  therefore does not claim support for that internal hub topology.
- No keyboard, generic HID report descriptor parser, multiple mice, hot-plug,
  or mouse-button window interaction is included.

Build status
------------
The source compiled and linked with the project's freestanding GCC/LD build.
The generated ELF was checked for XMM/YMM/ZMM register instructions. Runtime
QEMU testing still needs to be performed on the user's machine.
