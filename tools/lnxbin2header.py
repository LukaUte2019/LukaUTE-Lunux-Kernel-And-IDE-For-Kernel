#!/usr/bin/env python3

import sys
from pathlib import Path

if len(sys.argv) not in (3, 4):
    print("Usage: lnxbin2header.py input.lnx output.h [name]")
    sys.exit(1)

source = Path(sys.argv[1])
destination = Path(sys.argv[2])
name = sys.argv[3] if len(sys.argv) == 4 else "hello"

data = source.read_bytes()

if len(data) < 16 or data[:4] != b"LNX1":
    print("Error: invalid LNX executable")
    sys.exit(1)

if not name.isidentifier():
    print("Error: invalid program name")
    sys.exit(1)

if name == "hello":
    symbol = "lnx_program"
else:
    symbol = name + "_lnx_program"

guard = (name + "_LNX_H").upper()

lines = [
    f"#ifndef {guard}",
    f"#define {guard}",
    "",
    f"static const unsigned char {symbol}[] = {{"
]

for i in range(0, len(data), 12):
    chunk = data[i:i + 12]
    values = ", ".join(f"0x{byte:02X}" for byte in chunk)
    lines.append("    " + values + ",")

lines.extend([
    "};",
    "",
    f"static const unsigned int {symbol}_len = sizeof({symbol});",
    "",
    "#endif",
    ""
])

destination.write_text("\n".join(lines))
print(f"Generated {destination} ({len(data)} bytes)")
