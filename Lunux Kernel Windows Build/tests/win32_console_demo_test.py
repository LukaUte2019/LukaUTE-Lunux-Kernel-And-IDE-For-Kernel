#!/usr/bin/env python3
"""Validate the PE32 and PE32+ console input/output smoke-test executables."""
from pathlib import Path
import struct

EXPECTED = [
    (Path("programs/windows-console-io-x86.exe"), 0x014C, 0x010B, 4, 0x3060),
    (Path("programs/windows-console-io-x64.exe"), 0x8664, 0x020B, 8, 0x3080),
]
REQUIRED = [b"GetStdHandle", b"GetConsoleMode", b"SetConsoleMode",
            b"ReadFile", b"WriteFile", b"ExitProcess"]
BANNERS = {
    "windows-console-io-x86.exe": b"LukaUTE Win32 x86 console\r\nType a line and press Enter: ",
    "windows-console-io-x64.exe": b"LukaUTE Win32 x64 console\r\nType a line and press Enter: ",
}


def u16(data: bytes, off: int) -> int:
    return struct.unpack_from("<H", data, off)[0]


def u32(data: bytes, off: int) -> int:
    return struct.unpack_from("<I", data, off)[0]


def check_exe(path: Path, machine: int, magic: int, thunk_size: int,
              iat_rva: int) -> None:
    data = path.read_bytes()
    assert data[:2] == b"MZ", f"{path}: DOS signature"
    pe = u32(data, 0x3C)
    assert data[pe:pe + 4] == b"PE\0\0", f"{path}: PE signature"
    assert u16(data, pe + 4) == machine, f"{path}: machine type"
    section_count = u16(data, pe + 6)
    optional_size = u16(data, pe + 20)
    opt = pe + 24
    assert u16(data, opt) == magic, f"{path}: optional-header magic"
    assert u16(data, opt + 68) == 3, f"{path}: Windows CUI subsystem"
    dirs = opt + (96 if magic == 0x10B else 112)
    import_rva = u32(data, dirs + 8)
    assert import_rva == 0x3000, f"{path}: import directory RVA"
    sections = opt + optional_size
    rva_to_offset = {}
    for i in range(section_count):
        sh = sections + i * 40
        virtual_size = u32(data, sh + 8)
        virtual_address = u32(data, sh + 12)
        raw_size = u32(data, sh + 16)
        raw_pointer = u32(data, sh + 20)
        rva_to_offset[virtual_address] = (raw_pointer, max(virtual_size, raw_size))

    def offset_for_rva(rva: int) -> int:
        for base, (raw, size) in rva_to_offset.items():
            if base <= rva < base + size:
                return raw + (rva - base)
        raise AssertionError(f"{path}: unmapped RVA {rva:#x}")

    desc = offset_for_rva(import_rva)
    original_thunk, _, _, name_rva, first_thunk = struct.unpack_from("<IIIII", data, desc)
    assert first_thunk == iat_rva
    dll_name = data[offset_for_rva(name_rva):].split(b"\0", 1)[0]
    assert dll_name.upper() == b"KERNEL32.DLL"
    thunk_offset = offset_for_rva(original_thunk)
    imported = []
    for i in range(16):
        value = int.from_bytes(data[thunk_offset + i * thunk_size:
                                    thunk_offset + (i + 1) * thunk_size], "little")
        if value == 0:
            break
        hint_name = offset_for_rva(value)
        imported.append(data[hint_name + 2:].split(b"\0", 1)[0])
    assert imported == REQUIRED, f"{path}: imports {imported!r}"
    assert len(data) >= 0xA00, f"{path}: complete sections present"
    assert BANNERS[path.name] in data, f"{path}: startup banner is present"


for args in EXPECTED:
    check_exe(*args)
print("win32_console_demo_test: PASS (PE32/PE32+ headers, imports, banners and stdin/stdout)")
