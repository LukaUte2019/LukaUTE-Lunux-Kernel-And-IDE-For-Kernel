#!/usr/bin/env python3
"""Build a PE32+ CUI smoke test for Win64 console input and output."""
from __future__ import annotations
import struct
import sys
from pathlib import Path

OUT = Path(sys.argv[1]) if len(sys.argv) > 1 else Path("programs/windows-console-io-x64.exe")
IMAGE_BASE = 0x140000000
BANNER = b"LukaUTE Win32 x64 console\r\nType a line and press Enter: "
IAT = [0x3080, 0x3088, 0x3090, 0x3098, 0x30A0, 0x30A8]
code = bytearray()

def emit(data: bytes) -> None: code.extend(data)
def rel32(target_rva: int, next_rva: int) -> bytes:
    return struct.pack("<i", target_rva - next_rva)
def call_iat(rva: int) -> None:
    next_rva = 0x1000 + len(code) + 6
    emit(b"\xFF\x15" + rel32(rva, next_rva))
def lea_rip(prefix: bytes, target_rva: int) -> None:
    next_rva = 0x1000 + len(code) + len(prefix) + 4
    emit(prefix + rel32(target_rva, next_rva))

# Win64 entry RSP is 8 mod 16. Allocate shadow space and align before calls.
emit(b"\x48\x83\xEC\x28")           # sub rsp, 28h
# stdin
emit(b"\xB9\xF6\xFF\xFF\xFF")      # mov ecx,-10
call_iat(IAT[0])
emit(b"\x49\x89\xC4")              # mov r12,rax
# GetConsoleMode(stdin, &mode)
emit(b"\x4C\x89\xE1")              # mov rcx,r12
lea_rip(b"\x48\x8D\x15", 0x2008)  # lea rdx,[mode]
call_iat(IAT[1])
# Disable ENABLE_ECHO_INPUT, retaining line input.
# RIP displacement is relative to the end of the full 7-byte instruction.
next_rva = 0x1000 + len(code) + 7
emit(b"\x83\x25" + rel32(0x2008, next_rva) + b"\xFB")
# SetConsoleMode(stdin, mode)
emit(b"\x4C\x89\xE1")              # mov rcx,r12
lea_rip(b"\x8B\x15", 0x2008)       # mov edx,[rip+mode]
call_iat(IAT[2])
# stdout
emit(b"\xB9\xF5\xFF\xFF\xFF")      # mov ecx,-11
call_iat(IAT[0])
emit(b"\x49\x89\xC5")              # mov r13,rax
# Show a banner before blocking for console input.
emit(b"\x4C\x89\xE9")              # mov rcx,r13
lea_rip(b"\x48\x8D\x15", 0x2180)   # lea rdx,[banner]
emit(b"\x41\xB8" + struct.pack("<I", len(BANNER)))
lea_rip(b"\x4C\x8D\x0D", 0x2004)   # lea r9,[bytesWritten]
emit(b"\x48\xC7\x44\x24\x20\x00\x00\x00\x00")
call_iat(IAT[4])                       # WriteFile
# ReadFile(stdin, buffer, 128, &bytesRead, NULL)
emit(b"\x4C\x89\xE1")              # mov rcx,r12
lea_rip(b"\x48\x8D\x15", 0x2100)  # lea rdx,[buffer]
emit(b"\x41\xB8\x80\x00\x00\x00") # mov r8d,128
lea_rip(b"\x4C\x8D\x0D", 0x2000)  # lea r9,[bytesRead]
emit(b"\x48\xC7\x44\x24\x20\x00\x00\x00\x00") # [rsp+20h]=NULL
call_iat(IAT[3])
# WriteFile(stdout, buffer, bytesRead, &bytesWritten, NULL)
emit(b"\x4C\x89\xE9")              # mov rcx,r13
lea_rip(b"\x48\x8D\x15", 0x2100)  # lea rdx,[buffer]
lea_rip(b"\x44\x8B\x05", 0x2000)  # mov r8d,[bytesRead]
lea_rip(b"\x4C\x8D\x0D", 0x2004)  # lea r9,[bytesWritten]
emit(b"\x48\xC7\x44\x24\x20\x00\x00\x00\x00")
call_iat(IAT[4])
# ExitProcess(0)
emit(b"\x31\xC9")
call_iat(IAT[5])
emit(b"\xEB\xFE")
if len(code) > 0x200: raise SystemExit("console IO code exceeds .text raw size")

data = bytearray(0x200)
data[0x180:0x180 + len(BANNER)] = BANNER
imports = [b"GetStdHandle", b"GetConsoleMode", b"SetConsoleMode",
           b"ReadFile", b"WriteFile", b"ExitProcess"]
idata = bytearray(0x200)
data[0x180:0x180 + len(BANNER)] = BANNER
idata[0:20] = struct.pack("<IIIII", 0x3040, 0, 0, 0x3030, 0x3080)
idata[0x30:0x30 + 13] = b"KERNEL32.dll\0"
name_rvas = [0x3100, 0x3120, 0x3140, 0x3160, 0x3180, 0x31A0]
for i, (rva, name) in enumerate(zip(name_rvas, imports)):
    raw_name = name + b"\0"
    off = 0x100 + i * 0x20
    idata[off:off + 2] = struct.pack("<H", 0)
    idata[off + 2:off + 2 + len(raw_name)] = raw_name
    idata[0x40 + i * 8:0x48 + i * 8] = struct.pack("<Q", rva)
    idata[0x80 + i * 8:0x88 + i * 8] = struct.pack("<Q", rva)

dos = bytearray(0x80); dos[:2] = b"MZ"; dos[0x3C:0x40] = struct.pack("<I", 0x80)
coff = struct.pack("<HHIIIHH", 0x8664, 3, 0, 0, 0, 240, 0x0022)
opt = bytearray(240)
struct.pack_into("<H", opt, 0, 0x20B)
struct.pack_into("<I", opt, 4, 0x200)
struct.pack_into("<I", opt, 8, 0x400)
struct.pack_into("<I", opt, 16, 0x1000)
struct.pack_into("<I", opt, 20, 0x1000)
struct.pack_into("<Q", opt, 24, IMAGE_BASE)
struct.pack_into("<II", opt, 32, 0x1000, 0x200)
struct.pack_into("<HH", opt, 40, 6, 6)
struct.pack_into("<I", opt, 56, 0x5000)
struct.pack_into("<I", opt, 60, 0x400)
struct.pack_into("<H", opt, 68, 3)
struct.pack_into("<H", opt, 70, 0x8160)
struct.pack_into("<QQQQ", opt, 72, 0x100000, 0x1000, 0x100000, 0x1000)
struct.pack_into("<I", opt, 108, 16)
struct.pack_into("<II", opt, 112 + 8, 0x3000, 40)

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
text = bytearray(0x200); text[:len(code)] = code
image += text + data + idata
OUT.parent.mkdir(parents=True, exist_ok=True)
OUT.write_bytes(image)
print(f"Wrote {OUT} ({len(image)} bytes)")
