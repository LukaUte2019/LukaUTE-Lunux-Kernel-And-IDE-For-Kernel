from pathlib import Path

path = Path("llnx.py")
source = path.read_text()

# Fix Button.setSize() being mistaken for Window.setSize()
old = '''        m = re.fullmatch(r"(\\w+)\\.setSize\\s*\\((.*)\\)", stmt, re.S)
        if m:
            warnings.append("Window.setSize() is currently ignored: lnx.c creates a fixed-size window.")
            continue
'''

new = '''        m = re.fullmatch(r"(\\w+)\\.setSize\\s*\\((.*)\\)", stmt, re.S)
        if m and m.group(1) in windows:
            warnings.append("Window.setSize() is currently ignored: lnx.c creates a fixed-size window.")
            continue
'''

if old not in source:
    raise SystemExit("ERROR: Window.setSize section not found")

source = source.replace(old, new, 1)

# Register callbacks before HALT
old = '''    # Main must stop before callback code. ONCLICK points into the callback section.
    emitter.emit("HALT")
'''

new = '''    # Register callbacks before the main program halts.
    for button_id in button_callbacks:
        emitter.emit_onclick(button_id)

    # Main must stop before callback code.
    emitter.emit("HALT")
'''

if old not in source:
    raise SystemExit("ERROR: HALT section not found")

source = source.replace(old, new, 1)

path.write_text(source)
print("LukaUTE GUI compiler fixed!")
