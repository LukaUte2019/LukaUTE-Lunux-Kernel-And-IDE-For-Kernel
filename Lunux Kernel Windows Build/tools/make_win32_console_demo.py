#!/usr/bin/env python3
"""Build a small PE32 x86 console EXE for LukaUTE's Win32 compatibility tests."""
from __future__ import annotations

import struct
import sys
from pathlib import Path

OUT = Path(sys.argv[1]) if len(sys.argv) > 1 else Path("programs/windows-hello-x86.exe")
FILE_ALIGN = 0x200
SECTION_ALIGN = 0x1000
IMAGE_BASE = 0x00400000


def u16(value: int) -> bytes:
    return struct.pack("<H", value)


def u32(value: int) -> bytes:
    return struct.pack("<I", value)


def pad_to(data: bytearray, size: int) -> None:
    if len(data) > size:
        raise ValueError("section payload exceeds raw size")
    data.extend(b"\0" * (size - len(data)))


message = b"Hello from a 32-bit Windows PE program on LukaUTE!\r\n"
text = bytearray()
text += b"\x6A\xF5"                                      # push STD_OUTPUT_HANDLE (-11)
text += b"\xFF\x15" + u32(IMAGE_BASE + 0x3060)          # call [GetStdHandle IAT]
text += b"\x6A\x00"                                    # push lpOverlapped = NULL
text += b"\x68" + u32(IMAGE_BASE + 0x2080)             # push &bytesWritten
text += b"\x68" + u32(len(message))                   # push byte count
text += b"\x68" + u32(IMAGE_BASE + 0x2000)             # push message buffer
text += b"\x50"                                       # push hFile (EAX)
text += b"\xFF\x15" + u32(IMAGE_BASE + 0x3064)          # call [WriteFile IAT]
text += b"\x6A\x00"                                    # push exit code 0
text += b"\xFF\x15" + u32(IMAGE_BASE + 0x3068)          # call [ExitProcess IAT]
text += b"\xEB\xFE"                                    # should never return
text_section = bytearray(0x200)
text_section[:len(text)] = text

data_section = bytearray(0x200)
data_section[:len(message)] = message
# bytesWritten remains zero in the zero-filled .data section.

idata = bytearray(0x200)
idata[0x00:0x14] = struct.pack("<IIIII", 0x3040, 0, 0, 0x3030, 0x3060)
idata[0x30:0x30 + len(b"KERNEL32.dll\0")] = b"KERNEL32.dll\0"
idata[0x40:0x50] = u32(0x3100) + u32(0x3120) + u32(0x3140) + u32(0)
idata[0x60:0x70] = u32(0x3100) + u32(0x3120) + u32(0x3140) + u32(0)
for offset, name in ((0x100, b"GetStdHandle\0"),
                     (0x120, b"WriteFile\0"),
                     (0x140, b"ExitProcess\0")):
    idata[offset:offset + 2] = u16(0)
    idata[offset + 2:offset + 2 + len(name)] = name

# Standard 0x80-byte DOS stub with the PE signature at 0x80.
dos = bytearray(0x80)
dos[:2] = b"MZ"
dos[0x3C:0x40] = u32(0x80)
coff = struct.pack("<HHIIIHH", 0x014C, 3, 0, 0, 0, 224, 0x0102)
opt = bytearray(224)
struct.pack_into("<H", opt, 0, 0x10B)       # PE32
opt[2] = 14
struct.pack_into("<I", opt, 4, 0x200)      # SizeOfCode
struct.pack_into("<I", opt, 8, 0x400)      # initialized data
struct.pack_into("<I", opt, 16, 0x1000)    # entry RVA
struct.pack_into("<I", opt, 20, 0x1000)    # BaseOfCode
struct.pack_into("<I", opt, 24, 0x2000)    # BaseOfData
struct.pack_into("<I", opt, 28, IMAGE_BASE)
struct.pack_into("<I", opt, 32, SECTION_ALIGN)
struct.pack_into("<I", opt, 36, FILE_ALIGN)
struct.pack_into("<H", opt, 40, 6)
struct.pack_into("<H", opt, 48, 6)
struct.pack_into("<I", opt, 56, 0x4000)    # SizeOfImage
struct.pack_into("<I", opt, 60, 0x400)     # SizeOfHeaders
struct.pack_into("<H", opt, 68, 3)         # Windows CUI
struct.pack_into("<I", opt, 72, 0x100000)  # Stack reserve
struct.pack_into("<I", opt, 76, 0x1000)    # Stack commit
struct.pack_into("<I", opt, 80, 0x100000)  # Heap reserve
struct.pack_into("<I", opt, 84, 0x1000)    # Heap commit
struct.pack_into("<I", opt, 92, 16)        # NumberOfRvaAndSizes
struct.pack_into("<II", opt, 96 + 8, 0x3000, 40)  # Import directory


def section(name: bytes, virtual_size: int, rva: int, raw_size: int,
            raw_ptr: int, characteristics: int) -> bytes:
    return struct.pack("<8sIIIIIIHHI", name[:8].ljust(8, b"\0"),
                       virtual_size, rva, raw_size, raw_ptr,
                       0, 0, 0, 0, characteristics)

sections = b"".join([
    section(b".text", 0x100, 0x1000, 0x200, 0x400, 0x60000020),
    section(b".data", 0x100, 0x2000, 0x200, 0x600, 0xC0000040),
    section(b".idata", 0x200, 0x3000, 0x200, 0x800, 0xC0000040),
])

image = bytearray(dos + b"PE\0\0" + coff + opt + sections)
pad_to(image, 0x400)
image += text_section + data_section + idata
OUT.parent.mkdir(parents=True, exist_ok=True)
OUT.write_bytes(image)
print(f"Wrote {OUT} ({len(image)} bytes)")
