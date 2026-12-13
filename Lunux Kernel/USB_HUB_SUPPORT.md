LukaUTE USB hub support — design notes, not implemented
=======================================================

Target topology previously investigated for the Dell G5 15 5500:

  Intel Comet Lake xHCI 00:14.0
    root port 4
      Realtek 0bda:5412 (3-port High-Speed hub)
        port 2
          Realtek 0bda:5411 (4-port High-Speed hub)
            port 1 -> PixArt 093a:2510 Low-Speed Boot Mouse
            port 2 -> LiteOn 17ef:60a1 USB combo
            port 4 -> other USB device

The hub descriptors reported in the earlier investigation:
- 0bda:5412: High-Speed, 3 downstream ports, TT-per-port capability,
  alternate interface setting 1 selects Multi-TT.
- 0bda:5411: High-Speed, 4 downstream ports, TT-per-port capability,
  alternate interface setting 1 selects Multi-TT.
- PixArt 093a:2510: Low-Speed HID Boot Mouse, EP0 max packet 8, Interrupt IN
  endpoint 0x81, max packet 8, bInterval 10.

Important source-status correction
----------------------------------
These notes describe the intended hub/Transaction Translator implementation,
not functionality present in the current C source. The current
kernel/xhci.c enumerates devices connected directly to xHCI root ports only.
It does not currently configure USB Hub Slot Contexts, read hub descriptors,
power downstream ports, append route-string nibbles, or enumerate child
ports. Therefore a USB device connected through the hub chain above will not
yet be discovered by this source revision.

Planned hub flow
----------------
1. Enumerate and configure a Hub-class device.
2. Read its configuration and Hub Descriptor.
3. Configure its xHCI Hub Slot Context and status endpoint.
4. Power and reset connected downstream ports.
5. Build route strings and recursively enumerate child devices.
6. For Low-/Full-Speed devices behind a High-Speed hub, configure the parent
   Transaction Translator fields (TT Hub Slot ID, TT Port Number and MTT).
7. Add hot-plug, disconnect and Disable Slot lifecycle handling.

Useful xHCI implementation areas include Slot Context Hub/MTT/Number-of-Ports
fields, route strings, and parent TT information. Consult the xHCI specification
before implementing those context fields; these are not currently wired into
the kernel source.
