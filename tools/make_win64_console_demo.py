#!/usr/bin/env python3
"""Build a tiny PE32+ console EXE importing GetStdHandle, WriteFile, ExitProcess."""
from __future__ import annotations

import struct
import sys
from pathlib import Path

OUT = Path(sys.argv[1]) if len(sys.argv) > 1 else Path("programs/windows-hello.exe")
FILE_ALIGN = 0x200
SECTION_ALIGN = 0x1000
IMAGE_BASE = 0x140000000


def u16(v: int) -> bytes:
    return struct.pack("<H", v)


def u32(v: int) -> bytes:
    return struct.pack("<I", v)


def u64(v: int) -> bytes:
    return struct.pack("<Q", v)


def pad_to(data: bytearray, size: int) -> None:
    if len(data) > size:
        raise ValueError("section payload exceeds its raw size")
    data.extend(b"\0" * (size - len(data)))


def rel32(target_rva: int, next_rva: int) -> bytes:
    value = target_rva - next_rva
    return struct.pack("<i", value)

# --- .text ---
msg = b"Hello from a Windows PE32+ program on LukaUTE!\r\n"
code = bytearray()
code += b"\xB9" + struct.pack("<i", -11)               # mov ecx, STD_OUTPUT_HANDLE
call1_next = 0x1000 + len(code) + 6
code += b"\xFF\x15" + rel32(0x3060, call1_next)      # call [GetStdHandle IAT]
code += b"\x48\x89\xC1"                            # mov rcx, rax
lea_msg_next = 0x1000 + len(code) + 7
code += b"\x48\x8D\x15" + rel32(0x2000, lea_msg_next) # lea rdx, [message]
code += b"\x41\xB8" + u32(len(msg))                  # mov r8d, len
lea_written_next = 0x1000 + len(code) + 7
code += b"\x4C\x8D\x0D" + rel32(0x2080, lea_written_next) # lea r9, [written]
call2_next = 0x1000 + len(code) + 6
code += b"\xFF\x15" + rel32(0x3068, call2_next)      # call [WriteFile IAT]
code += b"\x31\xC9"                                 # xor ecx, ecx
call3_next = 0x1000 + len(code) + 6
code += b"\xFF\x15" + rel32(0x3070, call3_next)      # call [ExitProcess IAT]
code += b"\xEB\xFE"                                 # safety loop if ExitProcess returns
text = bytearray(0x200)
text[:len(code)] = code

# --- .rdata ---
rdata = bytearray(0x200)
rdata[:len(msg)] = msg

# --- .idata ---
idata = bytearray(0x200)
# Import descriptor: OriginalFirstThunk, timestamp, forwarder, DLL name, FirstThunk.
idata[0x00:0x14] = struct.pack("<IIIII", 0x3040, 0, 0, 0x3030, 0x3060)
# DLL name.
idata[0x30:0x30 + len(b"KERNEL32.dll\0")] = b"KERNEL32.dll\0"
# Import lookup table and IAT (the loader overwrites the IAT with built-in stubs).
idata[0x40:0x60] = u64(0x3100) + u64(0x3120) + u64(0x3140) + u64(0)
idata[0x60:0x80] = u64(0x3100) + u64(0x3120) + u64(0x3140) + u64(0)
for offset, name in ((0x100, b"GetStdHandle\0"),
                     (0x120, b"WriteFile\0"),
                     (0x140, b"ExitProcess\0")):
    idata[offset:offset + 2] = u16(0)  # Hint
    idata[offset + 2:offset + 2 + len(name)] = name

# --- DOS + PE headers ---
dos = bytearray(0x80)
dos[0:2] = b"MZ"
dos[0x3C:0x40] = u32(0x80)

coff = struct.pack("<HHIIIHH",
                   0x8664, 3, 0, 0, 0, 240, 0x0022)
opt = bytearray(240)
struct.pack_into("<H", opt, 0, 0x20B)        # PE32+
opt[2] = 14
struct.pack_into("<I", opt, 4, 0x200)       # SizeOfCode
struct.pack_into("<I", opt, 8, 0x400)       # initialized data
struct.pack_into("<I", opt, 16, 0x1000)     # entry RVA
struct.pack_into("<I", opt, 20, 0x1000)     # BaseOfCode
struct.pack_into("<Q", opt, 24, IMAGE_BASE)
struct.pack_into("<I", opt, 32, SECTION_ALIGN)
struct.pack_into("<I", opt, 36, FILE_ALIGN)
struct.pack_into("<H", opt, 40, 6)          # OS version
struct.pack_into("<H", opt, 48, 6)          # subsystem version
struct.pack_into("<I", opt, 56, 0x4000)     # SizeOfImage
struct.pack_into("<I", opt, 60, 0x400)      # SizeOfHeaders
struct.pack_into("<H", opt, 68, 3)          # Windows CUI
struct.pack_into("<H", opt, 70, 0x8160)     # DLL characteristics
struct.pack_into("<Q", opt, 72, 0x100000)   # Stack reserve
struct.pack_into("<Q", opt, 80, 0x1000)     # Stack commit
struct.pack_into("<Q", opt, 88, 0x100000)   # Heap reserve
struct.pack_into("<Q", opt, 96, 0x1000)     # Heap commit
struct.pack_into("<I", opt, 108, 16)       # NumberOfRvaAndSizes
# Import directory #1.
struct.pack_into("<II", opt, 112 + 8, 0x3000, 40)


def section(name: bytes, virtual_size: int, rva: int,
            raw_size: int, raw_ptr: int, characteristics: int) -> bytes:
    name = name[:8].ljust(8, b"\0")
    return struct.pack("<8sIIIIIIHHI", name, virtual_size, rva,
                       raw_size, raw_ptr, 0, 0, 0, 0, characteristics)

sections = b"".join([
    section(b".text", 0x100, 0x1000, 0x200, 0x400, 0x60000020),
    section(b".rdata", 0x100, 0x2000, 0x200, 0x600, 0x40000040),
    section(b".idata", 0x200, 0x3000, 0x200, 0x800, 0xC0000040),
])

image = bytearray(dos + b"PE\0\0" + coff + opt + sections)
pad_to(image, 0x400)
image += text + rdata + idata
OUT.parent.mkdir(parents=True, exist_ok=True)
OUT.write_bytes(image)
print(f"Wrote {OUT} ({len(image)} bytes)")
