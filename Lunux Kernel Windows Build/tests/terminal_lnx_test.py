#!/usr/bin/env python3
"""Host-level sanity test for the built-in LNX terminal program."""
from pathlib import Path
import struct
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import lnxasm  # noqa: E402

source = (ROOT / "programs" / "terminal.lna").read_text(encoding="utf-8")
binary = lnxasm.assemble(source)
magic, version, header_size, flags, code_size, reserved = struct.unpack(
    "<4sBBHII", binary[:16]
)
assert magic == b"LNX1"
assert version == 1 and header_size == 16
assert code_size == len(binary) - 16 and code_size > 0
assert reserved == 0
code = binary[16:]
# The LNX bytecode delegates interactive shell handling to the kernel.
assert bytes([lnxasm.OP["SHELL"]]) in code
assert b"LukaUTE shell" in (ROOT / "kernel" / "terminal.c").read_bytes()
print(f"terminal_lnx_test: PASS ({len(binary)} bytes)")

# Runtime regression guards: terminal windows render scrollback and PRINT
# refreshes the desktop before READCHAR blocks.
window_source = (ROOT / "gui" / "window.c").read_text(encoding="utf-8")
lnx_source = (ROOT / "kernel" / "lnx.c").read_text(encoding="utf-8")
assert "draw_terminal_output" in window_source
assert "window_set_terminal_mode" in window_source
assert "desktop_draw();" in lnx_source[lnx_source.index("static void output_text"):lnx_source.index("static void print_u32")]
assert "window_set_terminal_mode(app_window, 1)" in lnx_source
assert "if (!is_terminal)" in lnx_source
assert "cursor_keyboard_poll();" in lnx_source
terminal_source = (ROOT / "kernel" / "terminal.c").read_text(encoding="utf-8")
for command in ("help", "ls", "cd", "pwd", "run", "apps", "clear", "exit"):
    assert f'"{command}"' in terminal_source
assert "exec_launch(path, -1)" in terminal_source
assert "exec_set_output_window(terminal_window)" in terminal_source
assert 'term_write("$ ")' in terminal_source
assert 'shell_running' in terminal_source
print("terminal shell prompt, command dispatch and executable launch checks: PASS")
