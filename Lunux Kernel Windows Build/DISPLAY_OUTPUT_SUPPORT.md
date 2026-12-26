> **Current build instructions:** this document contains historical GNU Make commands. The Linux Makefile has been removed. Use `README-WINDOWS.md` and run ` .\build.ps1 ` to build the ISO, ` .\test.ps1 ` for host tests, or ` .\clean.ps1 ` to clean outputs.

# LukaUTE external display output: HDMI / Thunderbolt 3 USB-C

## What this change implements

LukaUTE now keeps every valid 32-bit RGB framebuffer that Limine reports (up to
8). Drawing is performed against the first framebuffer as the desktop's logical
surface. Full-screen and dirty-rectangle presents are copied to every other
firmware-provided framebuffer, with nearest-neighbour scaling for different
resolutions and per-output RGB mask packing. Low-memory direct drawing also
fans pixels out to the listed surfaces.

At boot, the kernel inventories PCI display-class functions and logs the
framebuffers supplied by Limine, including dimensions and whether EDID data was
provided. This makes it possible to distinguish a display that firmware exposed
from a physical connector that the kernel has not initialized.

## Dell G5 15 5500 GTX 1660 Ti configuration

Dell's published specifications list these external video paths for the
relevant G5 5500 configurations:

- HDMI 2.0
- Thunderbolt 3 over USB Type-C with DisplayPort 1.4
- Mini DisplayPort 1.4b on the GTX 1660 Ti and higher graphics configurations

The USB-C port is not ordinary USB graphics: video travels as DisplayPort over
Thunderbolt/Type-C. A USB-C-to-DisplayPort adapter is the expected direct DP
path; a suitable active USB-C-to-HDMI adapter can convert that DP signal.

## Important limitation

This patch is a **firmware-framebuffer mirroring layer**, not a native GPU driver.
It can mirror to an output only when the UEFI/bootloader exposes that output as
a framebuffer. It does not yet:

- program the NVIDIA GTX 1660 Ti display engine or modeset a connector;
- implement NVIDIA display firmware initialization;
- enumerate HDMI/DP connectors through the GPU's AUX channel;
- perform DisplayPort link training or EDID hot-plug detection;
- initialize the Thunderbolt 3 controller or negotiate a DP tunnel;
- detect monitors plugged in after kernel startup.

If Limine reports exactly one framebuffer, this build still renders on that one
surface. The logged PCI GPU IDs and framebuffer count will identify the next
hardware-driver step. For the first test, connect the external monitor before
powering on and check whether UEFI itself displays on it; then inspect the
`Framebuffer outputs exposed by firmware` lines on serial.

## Test

Build with:

```sh
make clean
make -j2
make test-all
make iso
```

Boot with an HDMI display or Thunderbolt-3 USB-C DisplayPort adapter connected
before power-on. Compare the PCI display-controller lines and framebuffer count
in the serial log. No native hot-plug or connector initialization is claimed by
this patch.
