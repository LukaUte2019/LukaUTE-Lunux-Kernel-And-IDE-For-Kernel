#!/usr/bin/env python3
"""Create a tiny PE32 GUI executable using LukaUTE's user32/gdi32 subset."""
from __future__ import annotations
import struct
import sys
from pathlib import Path

OUT = Path(sys.argv[1]) if len(sys.argv) > 1 else Path("programs/windows-gui-x86.exe")
IMAGE_BASE = 0x00400000
FILE_ALIGN = 0x200
SECTION_ALIGN = 0x1000

def u16(v: int) -> bytes: return struct.pack("<H", v)
def u32(v: int) -> bytes: return struct.pack("<I", v)
def rel32(target: int, next_rva: int) -> bytes: return struct.pack("<i", target-next_rva)

RVA_CLASS, RVA_TITLE, RVA_TEXT = 0x2000, 0x2020, 0x2060
class_name = b"STATIC\0"
title = b"LukaUTE Win32 GUI (32-bit)\0"
message = b"Hello from a PE32 GUI application!\0"
RVA_KNAME, RVA_UNAME, RVA_GNAME, RVA_SHNAME = 0x3070, 0x3080, 0x3090, 0x30A0
RVA_KOFT, RVA_KIAT = 0x30B0, 0x3110
RVA_UOFT, RVA_UIAT = 0x30D0, 0x3130
RVA_GOFT, RVA_GIAT = 0x30F0, 0x3150
RVA_SHOFT, RVA_SHIAT = 0x3100, 0x3160
RVA_EXIT, RVA_CREATE, RVA_GETDC, RVA_RELEASEDC, RVA_TEXTOUT = 0x3200, 0x3220, 0x3240, 0x3260, 0x3280
RVA_SHGETFOLDER = 0x32A0

# The x86 stdcall arguments are pushed from right to left.
code = bytearray()
def emit(b: bytes) -> None: code.extend(b)
def push_imm(v: int) -> None: emit(b"\x68" + u32(v))
def push_byte(v: int) -> None: emit(b"\x6A" + bytes([v & 0xFF]))
def call_iat(va: int) -> None: emit(b"\xFF\x15" + u32(va))

# CreateWindowExA: 12 stdcall arguments.
push_byte(0)                           # lpParam
push_byte(0)                           # hInstance
push_byte(0)                           # hMenu
push_byte(0)                           # hwndParent
push_imm(300)                          # height
push_imm(480)                          # width
push_imm(90)                           # y
push_imm(100)                          # x
push_imm(0x10CF0000)                   # style
push_imm(IMAGE_BASE + RVA_TITLE)       # lpWindowName
push_imm(IMAGE_BASE + RVA_CLASS)       # lpClassName
push_byte(0)                           # dwExStyle
call_iat(IMAGE_BASE + RVA_UIAT)
emit(b"\x89\xC3")                      # mov ebx,eax (HWND)

emit(b"\x53")                           # push ebx (HWND)
call_iat(IMAGE_BASE + RVA_UIAT + 4)    # GetDC (PE32 IAT entries are 4 bytes)
emit(b"\x89\xC6")                      # mov esi,eax (HDC)

# TextOutA(hdc,18,26,text,len): stdcall pushes count, string, y, x, hdc.
push_imm(len(message) - 1)
push_imm(IMAGE_BASE + RVA_TEXT)
push_byte(26)
push_byte(18)
emit(b"\x56")                           # push esi
call_iat(IMAGE_BASE + RVA_GIAT)        # TextOutA

# ReleaseDC(hwnd,hdc).
emit(b"\x56")                           # push esi
emit(b"\x53")                           # push ebx
call_iat(IMAGE_BASE + RVA_UIAT + 8)   # ReleaseDC (third 32-bit IAT entry)
push_byte(0)
call_iat(IMAGE_BASE + RVA_KIAT)        # ExitProcess
emit(b"\xEB\xFE")
if len(code) > 0x200:
    raise SystemExit(f".text too large: {len(code)} bytes")
text_section = bytearray(0x200)
text_section[:len(code)] = code

rdata = bytearray(0x200)
rdata[0:len(class_name)] = class_name
rdata[0x20:0x20+len(title)] = title
rdata[0x60:0x60+len(message)] = message

idata = bytearray(0x400)
# IMAGE_IMPORT_DESCRIPTOR table: KERNEL32, USER32, GDI32, SHELL32, terminator.
idata[0x00:0x14] = struct.pack("<IIIII", RVA_KOFT, 0, 0, RVA_KNAME, RVA_KIAT)
idata[0x14:0x28] = struct.pack("<IIIII", RVA_UOFT, 0, 0, RVA_UNAME, RVA_UIAT)
idata[0x28:0x3C] = struct.pack("<IIIII", RVA_GOFT, 0, 0, RVA_GNAME, RVA_GIAT)
idata[0x3C:0x50] = struct.pack("<IIIII", RVA_SHOFT, 0, 0, RVA_SHNAME, RVA_SHIAT)
for offset, name in ((0x70, b"KERNEL32.dll\0"),
                     (0x80, b"USER32.dll\0"),
                     (0x90, b"GDI32.dll\0"),
                     (0xA0, b"SHELL32.dll\0")):
    idata[offset:offset+len(name)] = name
# Four independent lookup/IAT tables. The table entries remain pointer-sized.
idata[0xB0:0xB8] = u32(RVA_EXIT) + u32(0)
idata[0xD0:0xE0] = u32(RVA_CREATE) + u32(RVA_GETDC) + u32(RVA_RELEASEDC) + u32(0)
idata[0xF0:0xF8] = u32(RVA_TEXTOUT) + u32(0)
idata[0x100:0x108] = u32(RVA_SHGETFOLDER) + u32(0)
idata[0x110:0x118] = u32(RVA_EXIT) + u32(0)
idata[0x130:0x140] = u32(RVA_CREATE) + u32(RVA_GETDC) + u32(RVA_RELEASEDC) + u32(0)
idata[0x150:0x158] = u32(RVA_TEXTOUT) + u32(0)
idata[0x160:0x168] = u32(RVA_SHGETFOLDER) + u32(0)
for offset, name in ((0x200, b"ExitProcess\0"),
                     (0x220, b"CreateWindowExA\0"),
                     (0x240, b"GetDC\0"),
                     (0x260, b"ReleaseDC\0"),
                     (0x280, b"TextOutA\0"),
                     (0x2A0, b"SHGetFolderPathA\0")):
    idata[offset:offset+2] = u16(0)
    idata[offset+2:offset+2+len(name)] = name

dos = bytearray(0x80)
dos[:2] = b"MZ"
dos[0x3C:0x40] = u32(0x80)
coff = struct.pack("<HHIIIHH", 0x014C, 3, 0, 0, 0, 224, 0x0102)
opt = bytearray(224)
struct.pack_into("<H", opt, 0, 0x10B)
struct.pack_into("<I", opt, 4, 0x200)
struct.pack_into("<I", opt, 8, 0x600)
struct.pack_into("<I", opt, 16, 0x1000)
struct.pack_into("<I", opt, 20, 0x1000)
struct.pack_into("<I", opt, 24, 0x2000)
struct.pack_into("<I", opt, 28, IMAGE_BASE)
struct.pack_into("<I", opt, 32, SECTION_ALIGN)
struct.pack_into("<I", opt, 36, FILE_ALIGN)
struct.pack_into("<H", opt, 40, 6)
struct.pack_into("<H", opt, 48, 6)
struct.pack_into("<I", opt, 56, 0x5000)
struct.pack_into("<I", opt, 60, 0x400)
struct.pack_into("<H", opt, 68, 2)  # WINDOWS_GUI
struct.pack_into("<I", opt, 72, 0x100000)
struct.pack_into("<I", opt, 76, 0x1000)
struct.pack_into("<I", opt, 80, 0x100000)
struct.pack_into("<I", opt, 84, 0x1000)
struct.pack_into("<I", opt, 92, 16)
struct.pack_into("<II", opt, 96 + 8, 0x3000, 0x64)

def section(name: bytes, vs: int, va: int, raw: int, ptr: int, flags: int) -> bytes:
    return struct.pack("<8sIIIIIIHHI", name[:8].ljust(8, b"\0"), vs, va,
                       raw, ptr, 0, 0, 0, 0, flags)
sections = b"".join([
    section(b".text", 0x200, 0x1000, 0x200, 0x400, 0x60000020),
    section(b".rdata", 0x200, 0x2000, 0x200, 0x600, 0x40000040),
    section(b".idata", 0x400, 0x3000, 0x400, 0x800, 0xC0000040),
])
image = bytearray(dos + b"PE\0\0" + coff + opt + sections)
image.extend(b"\0" * (0x400 - len(image)))
image += text_section + rdata + idata
OUT.parent.mkdir(parents=True, exist_ok=True)
OUT.write_bytes(image)
print(f"Wrote {OUT} ({len(image)} bytes), PE32 GUI, imports KERNEL32/USER32/GDI32/SHELL32")
