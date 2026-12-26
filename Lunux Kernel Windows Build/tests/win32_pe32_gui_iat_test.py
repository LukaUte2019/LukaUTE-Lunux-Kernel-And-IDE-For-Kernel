#!/usr/bin/env python3
"""Regression test for PE32 GUI demo IAT pointer arithmetic."""
from pathlib import Path
import struct
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
GENERATOR = ROOT / "tools" / "make_win32_gui_demo.py"
EXPECTED_CALLS = [
    0x00403130,  # USER32!CreateWindowExA
    0x00403134,  # USER32!GetDC
    0x00403150,  # GDI32!TextOutA
    0x00403138,  # USER32!ReleaseDC
    0x00403110,  # KERNEL32!ExitProcess
]


def main() -> None:
    with tempfile.TemporaryDirectory() as temp:
        exe = Path(temp) / "windows-gui-x86.exe"
        subprocess.run(["python3", str(GENERATOR), str(exe)],
                       cwd=ROOT, check=True, capture_output=True, text=True)
        data = exe.read_bytes()

    # This generated PE has a 0x80-byte DOS header, 24-byte NT header,
    # 224-byte PE32 optional header and three 40-byte section records.
    # The first raw .text byte therefore starts at 0x400.
    text = data[0x400:0x600]
    calls = []
    for i in range(len(text) - 6):
        if text[i:i + 2] == b"\xFF\x15":
            calls.append(struct.unpack_from("<I", text, i + 2)[0])
    assert calls == EXPECTED_CALLS, (
        f"unexpected PE32 IAT call targets: {[hex(x) for x in calls]}"
    )

    # Confirm the three USER32 IAT slots contain import-name RVAs, and
    # the fourth slot is the terminator. PE32 thunk size is four bytes.
    idata_file = 0x800
    iat_file = idata_file + (0x3130 - 0x3000)
    entries = struct.unpack_from("<4I", data, iat_file)
    assert entries == (0x3220, 0x3240, 0x3260, 0), entries

    print("PE32 GUI IAT test passed: CreateWindowExA, GetDC, ReleaseDC and ExitProcess targets are valid")


if __name__ == "__main__":
    main()
