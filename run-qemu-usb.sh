#!/usr/bin/env bash
set -euo pipefail

PROJECT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
ISO_PATH="${ISO_PATH:-$PROJECT_DIR/LukaUTE.iso}"
USB_IMG="${USB_IMG:-$HOME/Downloads/usb.img}"

if [[ ! -f "$ISO_PATH" ]]; then
    echo "ISO not found: $ISO_PATH" >&2
    echo "Build it with: make iso" >&2
    exit 1
fi

if [[ ! -f "$USB_IMG" ]]; then
    echo "USB image not found: $USB_IMG" >&2
    echo "Set USB_IMG=/path/to/usb.img or put it in ~/Downloads/usb.img" >&2
    exit 1
fi

exec qemu-system-x86_64 \
    -machine q35 \
    -m 512M \
    -cdrom "$ISO_PATH" \
    -boot order=d \
    -device qemu-xhci,id=xhci \
    -drive "if=none,id=usbdisk,format=raw,file=$USB_IMG" \
    -device usb-storage,drive=usbdisk,bus=xhci.0 \
    -serial stdio \
    -no-reboot \
    -no-shutdown
