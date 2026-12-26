#!/usr/bin/env python3
"""Build a PE32 CUI smoke test for GetStdHandle/GetConsoleMode/ReadFile/WriteFile."""
from __future__ import annotations
import struct
import sys
from pathlib import Path

OUT = Path(sys.argv[1]) if len(sys.argv) > 1 else Path("programs/windows-console-io-x86.exe")
IMAGE_BASE = 0x00400000
BANNER = b"LukaUTE Win32 x86 console\r\nType a line and press Enter: "


def u16(v: int) -> bytes: return struct.pack("<H", v)
def u32(v: int) -> bytes: return struct.pack("<I", v)

# IAT RVAs: GetStdHandle, GetConsoleMode, SetConsoleMode, ReadFile, WriteFile, ExitProcess.
IAT = [0x3060, 0x3064, 0x3068, 0x306C, 0x3070, 0x3074]
text = bytearray()

def emit(data: bytes) -> None: text.extend(data)
def push_imm(v: int) -> None: emit(b"\x68" + u32(v))
def call_abs(address: int) -> None: emit(b"\xFF\x15" + u32(address))

# stdin = GetStdHandle(STD_INPUT_HANDLE)
emit(b"\x6A\xF6")                 # push -10
call_abs(IMAGE_BASE + IAT[0])
emit(b"\x89\xC6")                 # mov esi,eax (stdin)
# Disable ENABLE_ECHO_INPUT while retaining cooked/line input.
push_imm(IMAGE_BASE + 0x2008)      # &console_mode
emit(b"\x56")                    # push esi
call_abs(IMAGE_BASE + IAT[1])
emit(b"\x83\x25" + u32(IMAGE_BASE + 0x2008) + b"\xFB")  # and [console_mode],~4
emit(b"\xFF\x35" + u32(IMAGE_BASE + 0x2008))           # push [console_mode]
emit(b"\x56")
call_abs(IMAGE_BASE + IAT[2])
# stdout = GetStdHandle(STD_OUTPUT_HANDLE)
emit(b"\x6A\xF5")
call_abs(IMAGE_BASE + IAT[0])
emit(b"\x89\xC7")                 # mov edi,eax (stdout)
# Show a banner before blocking for console input.
emit(b"\x6A\x00")
push_imm(IMAGE_BASE + 0x2004)      # &bytes_written
push_imm(len(BANNER))
push_imm(IMAGE_BASE + 0x2180)      # banner
emit(b"\x57")                    # push edi (stdout)
call_abs(IMAGE_BASE + IAT[4])      # WriteFile
# ReadFile(stdin, buffer, 128, &bytes_read, NULL)
emit(b"\x6A\x00")
push_imm(IMAGE_BASE + 0x2000)
push_imm(128)
push_imm(IMAGE_BASE + 0x2100)
emit(b"\x56")
call_abs(IMAGE_BASE + IAT[3])
# WriteFile(stdout, buffer, bytes_read, &bytes_written, NULL)
emit(b"\x6A\x00")
push_imm(IMAGE_BASE + 0x2004)
emit(b"\xFF\x35" + u32(IMAGE_BASE + 0x2000))           # push [bytes_read]
push_imm(IMAGE_BASE + 0x2100)
emit(b"\x57")
call_abs(IMAGE_BASE + IAT[4])
# ExitProcess(0)
emit(b"\x6A\x00")
call_abs(IMAGE_BASE + IAT[5])
emit(b"\xEB\xFE")                 # defensive loop if API returns
if len(text) > 0x200: raise SystemExit("console IO code exceeds .text raw size")

# Data: bytes_read, bytes_written, console_mode, then a 128-byte input buffer at +0x100.
data = bytearray(0x200)
data[0x180:0x180 + len(BANNER)] = BANNER

# Import data.
imports = [b"GetStdHandle", b"GetConsoleMode", b"SetConsoleMode",
           b"ReadFile", b"WriteFile", b"ExitProcess"]
idata = bytearray(0x200)
idata[0:20] = struct.pack("<IIIII", 0x3040, 0, 0, 0x3030, 0x3060)
idata[0x30:0x30 + 13] = b"KERNEL32.dll\0"
name_rvas = [0x3100, 0x3120, 0x3140, 0x3160, 0x3180, 0x31A0]
for i, rva in enumerate(name_rvas):
    name = imports[i] + b"\0"
    off = 0x100 + i * 0x20
    idata[off:off + 2] = u16(0)
    idata[off + 2:off + 2 + len(name)] = name
    idata[0x40 + i * 4:0x44 + i * 4] = u32(rva)
    idata[0x60 + i * 4:0x64 + i * 4] = u32(rva)

# DOS + PE32 headers.
dos = bytearray(0x80)
dos[:2] = b"MZ"
dos[0x3C:0x40] = u32(0x80)
coff = struct.pack("<HHIIIHH", 0x014C, 3, 0, 0, 0, 224, 0x0102)
opt = bytearray(224)
struct.pack_into("<H", opt, 0, 0x10B)
struct.pack_into("<I", opt, 4, 0x200)
struct.pack_into("<I", opt, 8, 0x400)
struct.pack_into("<I", opt, 16, 0x1000)
struct.pack_into("<I", opt, 20, 0x1000)
struct.pack_into("<I", opt, 24, 0x2000)
struct.pack_into("<I", opt, 28, IMAGE_BASE)
struct.pack_into("<II", opt, 32, 0x1000, 0x200)
struct.pack_into("<HH", opt, 40, 6, 6)
struct.pack_into("<I", opt, 56, 0x5000)
struct.pack_into("<I", opt, 60, 0x400)
struct.pack_into("<H", opt, 68, 3)             # Windows CUI
struct.pack_into("<II", opt, 72, 0x100000, 0x1000)
struct.pack_into("<II", opt, 80, 0x100000, 0x1000)
struct.pack_into("<I", opt, 92, 16)
struct.pack_into("<II", opt, 96 + 8, 0x3000, 40)

def section(name: bytes, vsize: int, rva: int, raw: int, ptr: int, flags: int) -> bytes:
    return struct.pack("<8sIIIIIIHHI", name.ljust(8, b"\0"), vsize, rva,
                       raw, ptr, 0, 0, 0, 0, flags)

sections = b"".join([
    section(b".text", 0x200, 0x1000, 0x200, 0x400, 0x60000020),
    section(b".data", 0x200, 0x2000, 0x200, 0x600, 0xC0000040),
    section(b".idata", 0x200, 0x3000, 0x200, 0x800, 0xC0000040),
])
image = bytearray(dos + b"PE\0\0" + coff + opt + sections)
image.extend(b"\0" * (0x400 - len(image)))
text_section = bytearray(0x200); text_section[:len(text)] = text
image += text_section + data + idata
OUT.parent.mkdir(parents=True, exist_ok=True)
OUT.write_bytes(image)
print(f"Wrote {OUT} ({len(image)} bytes)")
