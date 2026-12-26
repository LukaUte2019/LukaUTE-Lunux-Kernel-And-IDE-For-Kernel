#!/usr/bin/env python3
"""Create a tiny PE32+ GUI executable using LukaUTE's user32/gdi32 subset."""
from __future__ import annotations
import struct
import sys
from pathlib import Path

OUT = Path(sys.argv[1]) if len(sys.argv) > 1 else Path("programs/windows-gui-x64.exe")
IMAGE_BASE = 0x140000000
FILE_ALIGN = 0x200
SECTION_ALIGN = 0x1000


def u16(v: int) -> bytes: return struct.pack("<H", v)
def u32(v: int) -> bytes: return struct.pack("<I", v)
def u64(v: int) -> bytes: return struct.pack("<Q", v)
def rel32(target: int, next_rva: int) -> bytes: return struct.pack("<i", target-next_rva)

# .rdata constants
RVA_CLASS = 0x2000
RVA_TITLE = 0x2020
RVA_TEXT = 0x2060
class_name = b"STATIC\0"
title = b"LukaUTE Win32 GUI (64-bit)\0"
message = b"Hello from a PE32+ GUI application!\0"

# .idata layout: KERNEL32, USER32, GDI32 and SHELL32 descriptors + terminator,
# DLL names, lookup tables, IATs and IMAGE_IMPORT_BY_NAME records.
RVA_KNAME, RVA_UNAME, RVA_GNAME, RVA_SHNAME = 0x3070, 0x3080, 0x3090, 0x30A0
RVA_KOFT, RVA_KIAT = 0x30B0, 0x3110
RVA_UOFT, RVA_UIAT = 0x30D0, 0x3130
RVA_GOFT, RVA_GIAT = 0x30F0, 0x3150
RVA_SHOFT, RVA_SHIAT = 0x3100, 0x3160
RVA_EXIT = 0x3200
RVA_CREATE = 0x3220
RVA_GETDC = 0x3240
RVA_RELEASEDC = 0x3260
RVA_TEXTOUT = 0x3280
RVA_SHGETFOLDER = 0x32A0

# Build the x64 code with RIP-relative references to .rdata and IAT entries.
code = bytearray()
def emit(data: bytes) -> None: code.extend(data)
def lea_rdx(target: int) -> None:
    next_rva = 0x1000 + len(code) + 7
    emit(b"\x48\x8D\x15" + rel32(target, next_rva))
def lea_r8(target: int) -> None:
    next_rva = 0x1000 + len(code) + 7
    emit(b"\x4C\x8D\x05" + rel32(target, next_rva))
def lea_r9(target: int) -> None:
    next_rva = 0x1000 + len(code) + 7
    emit(b"\x4C\x8D\x0D" + rel32(target, next_rva))
def call_iat(target: int) -> None:
    next_rva = 0x1000 + len(code) + 6
    emit(b"\xFF\x15" + rel32(target, next_rva))
def mov_qword_rsp(disp: int, value: int) -> None:
    emit(b"\x48\xC7\x44\x24" + bytes([disp]) + u32(value))

# CreateWindowExA(dwExStyle, class, title, style, x, y, w, h,
#                 parent, menu, instance, param).
emit(b"\x48\x83\xEC\x68")             # sub rsp, 0x68 (align + home/stack args)
emit(b"\x31\xC9")                     # xor ecx, ecx
lea_rdx(RVA_CLASS)
lea_r8(RVA_TITLE)
emit(b"\x41\xB9" + u32(0x10CF0000))    # mov r9d, WS_OVERLAPPEDWINDOW|...
for disp, value in ((0x20, 100), (0x28, 90), (0x30, 480), (0x38, 300),
                    (0x40, 0), (0x48, 0), (0x50, 0), (0x58, 0)):
    mov_qword_rsp(disp, value)
call_iat(RVA_UIAT)                         # CreateWindowExA
emit(b"\x48\x83\xC4\x68")             # add rsp, 0x68
emit(b"\x48\x89\xC3")                 # mov rbx, rax (HWND)
emit(b"\x48\x89\xD9")                 # mov rcx, rbx
emit(b"\x48\x83\xEC\x28")             # Win64 shadow space + alignment
call_iat(RVA_UIAT + 8)                     # GetDC (second USER32 IAT slot)
emit(b"\x48\x83\xC4\x28")             # release shadow space
emit(b"\x49\x89\xC4")                 # mov r12, rax (HDC)

# TextOutA(hdc, 18, 26, text, byte_count)
emit(b"\x48\x83\xEC\x28")             # shadow space + fifth argument, aligned
emit(b"\x4C\x89\xE1")                 # mov rcx, r12
emit(b"\xBA\x12\x00\x00\x00")       # mov edx, 18
emit(b"\x41\xB8\x1A\x00\x00\x00") # mov r8d, 26
lea_r9(RVA_TEXT)
mov_qword_rsp(0x20, len(message) - 1)
call_iat(RVA_GIAT)                         # TextOutA
emit(b"\x48\x83\xC4\x28")

# ReleaseDC(hwnd, hdc), then ExitProcess(0).
emit(b"\x48\x83\xEC\x28")             # shadow space + call alignment
emit(b"\x48\x89\xD9")                 # mov rcx, rbx
emit(b"\x4C\x89\xE2")                 # mov rdx, r12
call_iat(RVA_UIAT + 16)                    # ReleaseDC (third USER32 IAT slot)
emit(b"\x48\x83\xC4\x28")
emit(b"\x48\x83\xEC\x28")             # shadow space + call alignment
emit(b"\x31\xC9")
call_iat(RVA_KIAT)                         # ExitProcess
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
# DLL names (kept clear of the now-five-entry descriptor area).
for offset, name in ((0x70, b"KERNEL32.dll\0"),
                     (0x80, b"USER32.dll\0"),
                     (0x90, b"GDI32.dll\0"),
                     (0xA0, b"SHELL32.dll\0")):
    idata[offset:offset+len(name)] = name
# Original lookup tables and IATs. They are separate and each has a null thunk.
idata[0xB0:0xC0] = u64(RVA_EXIT) + u64(0)
idata[0xD0:0xF0] = u64(RVA_CREATE) + u64(RVA_GETDC) + u64(RVA_RELEASEDC) + u64(0)
idata[0xF0:0x100] = u64(RVA_TEXTOUT) + u64(0)
idata[0x100:0x110] = u64(RVA_SHGETFOLDER) + u64(0)
idata[0x110:0x120] = u64(RVA_EXIT) + u64(0)
idata[0x130:0x150] = u64(RVA_CREATE) + u64(RVA_GETDC) + u64(RVA_RELEASEDC) + u64(0)
idata[0x150:0x160] = u64(RVA_TEXTOUT) + u64(0)
idata[0x160:0x170] = u64(RVA_SHGETFOLDER) + u64(0)
for offset, name in ((0x200, b"ExitProcess\0"),
                     (0x220, b"CreateWindowExA\0"),
                     (0x240, b"GetDC\0"),
                     (0x260, b"ReleaseDC\0"),
                     (0x280, b"TextOutA\0"),
                     (0x2A0, b"SHGetFolderPathA\0")):
    idata[offset:offset+2] = u16(0)
    idata[offset+2:offset+2+len(name)] = name

# PE32+ headers, Windows GUI subsystem (2).
dos = bytearray(0x80)
dos[:2] = b"MZ"
dos[0x3C:0x40] = u32(0x80)
coff = struct.pack("<HHIIIHH", 0x8664, 3, 0, 0, 0, 240, 0x0022)
opt = bytearray(240)
struct.pack_into("<H", opt, 0, 0x20B)
struct.pack_into("<I", opt, 4, 0x200)
struct.pack_into("<I", opt, 8, 0x600)
struct.pack_into("<I", opt, 16, 0x1000)
struct.pack_into("<I", opt, 20, 0x1000)
struct.pack_into("<Q", opt, 24, IMAGE_BASE)
struct.pack_into("<I", opt, 32, SECTION_ALIGN)
struct.pack_into("<I", opt, 36, FILE_ALIGN)
struct.pack_into("<H", opt, 40, 6)
struct.pack_into("<H", opt, 48, 6)
struct.pack_into("<I", opt, 56, 0x5000)
struct.pack_into("<I", opt, 60, 0x400)
struct.pack_into("<H", opt, 68, 2)          # IMAGE_SUBSYSTEM_WINDOWS_GUI
struct.pack_into("<H", opt, 70, 0x8160)
struct.pack_into("<Q", opt, 72, 0x100000)
struct.pack_into("<Q", opt, 80, 0x1000)
struct.pack_into("<Q", opt, 88, 0x100000)
struct.pack_into("<Q", opt, 96, 0x1000)
struct.pack_into("<I", opt, 108, 16)
struct.pack_into("<II", opt, 112 + 8, 0x3000, 0x64)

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
print(f"Wrote {OUT} ({len(image)} bytes), PE32+ GUI, imports KERNEL32/USER32/GDI32/SHELL32")
