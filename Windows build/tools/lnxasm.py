#!/usr/bin/env python3

import shlex
import struct
import sys
from pathlib import Path

OP = {
    "HALT": 0x00,
    "PRINT": 0x01,
    "PUSH": 0x02,
    "ADD": 0x03,
    "SUB": 0x04,
    "MUL": 0x05,
    "DIV": 0x06,
    "DUP": 0x07,
    "DROP": 0x08,
    "JMP": 0x09,
    "JZ": 0x0A,
    "PRINTU32": 0x0B,
    "CLEAR": 0x0C,
    "PIXEL": 0x0D,
    "RECT": 0x0E,
    "LINE": 0x0F,
    "TEXT": 0x10,
    "BUTTON": 0x11,
    "ONCLICK": 0x12,
    "RET": 0x13,
    "READCHAR": 0x14,
    "PUTCHAR": 0x15,
    "SHELL": 0x16,
}

def number(value):
    return int(value, 0)

def parse(source):
    instructions = []
    labels = {}
    offset = 0

    for line_no, raw in enumerate(source.splitlines(), 1):
        try:
            lexer = shlex.shlex(raw, posix=True)
            lexer.whitespace_split = True
            lexer.commenters = "#;"
            tokens = list(lexer)
        except ValueError as error:
            raise ValueError(f"Line {line_no}: {error}")

        if not tokens:
            continue

        command = tokens[0].upper()

        if command == "LABEL":
            if len(tokens) != 2:
                raise ValueError(f"Line {line_no}: LABEL requires a name")

            name = tokens[1]

            if name in labels:
                raise ValueError(f"Line {line_no}: duplicate label {name}")

            labels[name] = offset
            continue

        if command not in OP:
            raise ValueError(f"Line {line_no}: unknown instruction {command}")

        args = tokens[1:]

        if command in ("HALT", "RET", "ADD", "SUB", "MUL",
                       "DIV", "DUP", "DROP", "PRINTU32",
                       "READCHAR", "PUTCHAR", "SHELL"):
            if args:
                raise ValueError(f"Line {line_no}: {command} takes no arguments")
            size = 1

        elif command == "PRINT":
            if len(args) != 1:
                raise ValueError(f"Line {line_no}: PRINT requires quoted text")
            size = 3 + len(args[0].encode("utf-8"))

        elif command == "PUSH":
            if len(args) != 1:
                raise ValueError(f"Line {line_no}: PUSH requires a number")
            number(args[0])
            size = 5

        elif command in ("JMP", "JZ"):
            if len(args) != 1:
                raise ValueError(f"Line {line_no}: {command} requires a label")
            size = 5

        elif command == "CLEAR":
            if len(args) != 1:
                raise ValueError(f"Line {line_no}: CLEAR requires a color")
            number(args[0])
            size = 5

        elif command == "PIXEL":
            if len(args) != 3:
                raise ValueError(f"Line {line_no}: PIXEL x y color")
            size = 13

        elif command in ("RECT", "LINE"):
            if len(args) != 5:
                raise ValueError(f"Line {line_no}: {command} requires 5 arguments")
            size = 21

        elif command == "TEXT":
            if len(args) != 4:
                raise ValueError(f"Line {line_no}: TEXT x y color \"text\"")
            size = 15 + len(args[3].encode("utf-8"))

        elif command == "BUTTON":
            if len(args) != 7:
                raise ValueError(
                    f"Line {line_no}: BUTTON x y w h id color \"label\""
                )
            size = 27 + len(args[6].encode("utf-8"))

        elif command == "ONCLICK":
            if len(args) != 2:
                raise ValueError(f"Line {line_no}: ONCLICK id label")
            size = 9

        instructions.append((line_no, command, args, offset))
        offset += size

    return instructions, labels, offset

def assemble(source):
    instructions, labels, code_size = parse(source)
    code = bytearray()

    def require_range(value, low, high, line):
        if not low <= value <= high:
            raise ValueError(f"Line {line}: value outside allowed range")

    for line, command, args, current_offset in instructions:
        code.append(OP[command])

        try:
            if command in ("HALT", "RET", "ADD", "SUB", "MUL",
                           "DIV", "DUP", "DROP", "PRINTU32",
                           "READCHAR", "PUTCHAR", "SHELL"):
                pass

            elif command == "PRINT":
                value = args[0].encode("utf-8")
                require_range(len(value), 0, 65535, line)
                code += struct.pack("<H", len(value))
                code += value

            elif command == "PUSH":
                value = number(args[0])
                require_range(value, -(2**31), 2**31 - 1, line)
                code += struct.pack("<i", value)

            elif command in ("JMP", "JZ"):
                if args[0] not in labels:
                    raise ValueError(f"Line {line}: unknown label {args[0]}")
                code += struct.pack("<I", labels[args[0]])

            elif command == "CLEAR":
                code += struct.pack("<I", number(args[0]))

            elif command == "PIXEL":
                x, y, color = number(args[0]), number(args[1]), number(args[2])
                code += struct.pack("<iiI", x, y, color)

            elif command == "RECT":
                x, y, w, h, color = map(number, args)
                code += struct.pack("<iiiiI", x, y, w, h, color)

            elif command == "LINE":
                x1, y1, x2, y2, color = map(number, args)
                code += struct.pack("<iiiiI", x1, y1, x2, y2, color)

            elif command == "TEXT":
                x, y, color = map(number, args[:3])
                value = args[3].encode("utf-8")
                require_range(len(value), 0, 65535, line)
                code += struct.pack("<iiIH", x, y, color, len(value))
                code += value

            elif command == "BUTTON":
                x, y, w, h, button_id, color = map(number, args[:6])
                value = args[6].encode("utf-8")

                require_range(button_id, 0, 255, line)
                require_range(len(value), 0, 65535, line)

                code += struct.pack(
                    "<iiiiIIH",
                    x, y, w, h, button_id, color, len(value)
                )
                code += value

            elif command == "ONCLICK":
                button_id = number(args[0])
                target = labels.get(args[1])

                if target is None:
                    raise ValueError(
                        f"Line {line}: unknown callback label {args[1]}"
                    )

                require_range(button_id, 0, 255, line)
                code += struct.pack("<II", button_id, target)

        except (ValueError, struct.error) as error:
            raise ValueError(f"Line {line}: {error}")

    if len(code) != code_size:
        raise ValueError("Internal assembler size mismatch")

    header = struct.pack(
        "<4sBBHII",
        b"LNX1",
        1,
        16,
        0,
        len(code),
        0
    )

    return header + code

def main():
    if len(sys.argv) != 3:
        print("Usage: python3 tools/lnxasm.py input.lna output.lnx")
        return 1

    try:
        source = Path(sys.argv[1]).read_text(encoding="utf-8")
        binary = assemble(source)
        Path(sys.argv[2]).write_bytes(binary)

        print(f"Successfully assembled {sys.argv[1]}")
        print(f"Output: {sys.argv[2]} ({len(binary)} bytes)")
        return 0

    except (OSError, ValueError) as error:
        print(f"Assembler error: {error}")
        return 1

if __name__ == "__main__":
    sys.exit(main())
