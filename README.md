# LukaUTE Kernel (Lunux)

**LukaUTE** is an experimental x86-64 operating system kernel built from scratch using C, with a custom graphical interface and an experimental C++-like programming language.

The project includes a freestanding kernel, Limine bootloader integration, framebuffer graphics, GUI components, and a custom compiler that generates LNX bytecode.

## 🛠️ Build Tools

LukaUTE uses the following development tools:

| Tool | Purpose |
|---|---|
| GCC | Compiles C kernel source files |
| GNU Binutils | Provides linker and binary utilities |
| GNU Make | Automates the build process |
| Limine | Bootloader |
| NASM | Assembly development |
| xorriso | Creates bootable ISO images |
| QEMU | Runs and tests the operating system |
| Python 3 | Runs the custom LNX compiler and IDE |
| Tkinter | Provides the graphical IDE interface |

### Installing Build Tools (Ubuntu / Linux Mint)

```bash
sudo apt update

sudo apt install build-essential gcc g++ binutils make \
    nasm xorriso qemu-system-x86 python3 python3-tk git
```

### Building LukaUTE

1. Clone the repository:

```bash
git clone YOUR_GITHUB_REPOSITORY_URL
```

2. Enter the project directory:

```bash
cd LukaUTE
```

3. Build the kernel using the project's Makefile:

```bash
make
```

The exact build target depends on the Makefile included in the repository.

### Running in QEMU

If the build produces `LukaUTE.iso`, run:

```bash
qemu-system-x86_64 \
    -M q35 \
    -m 512M \
    -cdrom LukaUTE.iso \
    -boot d \
    -display sdl \
    -serial stdio
```

### Build Output

The build is intended to produce:

- Kernel ELF executable
- Bootable ISO image
- Compiled object files
- LNX bytecode files for custom-language programs

**Note:** Build instructions and output filenames may change as development progresses.

## Current Development

This project is actively developed and tested using QEMU.

### Implemented

- [x] x86-64 freestanding kernel
- [x] Limine bootloader integration
- [x] Limine framebuffer request
- [x] Framebuffer initialization
- [x] Pixel drawing
- [x] Rectangle drawing
- [x] Basic graphical desktop components
- [x] Window component
- [x] Mouse cursor graphics component
- [x] Taskbar component
- [x] Desktop component
- [x] Serial output through COM1
- [x] Bootable ISO generation
- [x] QEMU testing
- [x] Custom Python-based compiler
- [x] LNX1 bytecode file format
- [x] Basic arithmetic and control-flow bytecode instructions
- [x] Experimental GUI programming syntax
- [x] IDE prototype using Python and Tkinter

- [ ] ## ❌ Not Implemented Yet

The following features are planned but have not been implemented:

- [ ] USB keyboard driver
- [ ] USB mouse driver (Works on QEMU not on real hardware)
- [ ] USB controller support (xHCI)
- [ ] PS/2 keyboard and mouse support
- [ ] Memory management
- [ ] Physical memory manager
- [ ] Virtual memory management
- [ ] Interrupt Descriptor Table (IDT)
- [ ] Hardware interrupt handling
- [ ] Programmable Interrupt Controller (PIC/APIC)
- [ ] Process management
- [ ] Multitasking and thread scheduling
- [ ] User mode (Ring 3)
- [ ] System calls
- [ ] Filesystem support
- [ ] USB storage support
- [ ] Keyboard input handling
- [ ] Window dragging and resizing
- [ ] Complete window manager
- [ ] Window focus and task switching
- [ ] Mouse cursor integration with USB input
- [ ] Audio driver
- [ ] Network driver
- [ ] Hardware detection
- [ ] Native application loading
- [ ] Complete LNX Virtual Machine integration
- [ ] Full C++ language compatibility
- [ ] Standard library for the custom language
- [ ] Installer
- [ ] Real hardware compatibility testing

These features are planned for future development. They should not be considered functional until implemented and tested.

## Kernel Architecture

LukaUTE uses the Limine boot protocol to start its x86-64 kernel.

The kernel is written as freestanding code and does not depend on a normal operating-system runtime.

### Graphics

The kernel uses the framebuffer provided during boot.

Implemented graphics operations include:

- Pixel drawing
- Rectangle drawing
- Basic graphical elements
- Desktop rendering components

### GUI Components

The project contains separate GUI source files:

```text
gui/
├── cursor.c
├── desktop.c
├── window.c
└── taskbar.c
```

These components form the foundation of the LukaUTE graphical desktop.

### Kernel Source

```text
kernel/
├── main.c
└── framebuffer.c
```

The kernel entry point initializes the system and framebuffer graphics.

## Lunux Programming Language

LukaUTE includes an experimental programming language with syntax inspired by C++.

It is designed for creating applications with graphical elements.

Example of the intended syntax:

```cpp
int main() {
    Window window;

    window.setPosition(100, 100);
    window.setSize(800, 600);
    window.setBackground(30, 30, 30);

    Label title;
    title.text("Welcome to LukaUTE!");

    Button button;
    button.text("Click me");

    button.onClick([] {
        print("Hello from Lunux!");
    });

    return 0;
}
```

The compiler currently supports a subset of this syntax. It is not yet a complete C++ compiler.

## LNX Compiler

The project includes a custom Python compiler:

```text
compiler/
└── llnx.py
```

The compiler translates supported source code into LNX1 bytecode.

Implemented bytecode instructions include:

- HALT
- PRINT
- PUSH32
- Arithmetic operations
- JMP
- JZ
- CLEAR
- PIXEL
- RECT
- LINE
- TEXT
- BUTTON
- ONCLICK
- RET

### Compilation Test

A test application named `desktop.cpp` was successfully compiled.

Example build output:

```text
Building LukaUTE application...

Compiled desktop.cpp -> desktop.lnx

LNX code: 98 bytes
File: 114 bytes

Build finished.
Exit code: 0
```

This confirms that the compiler successfully generated an LNX bytecode file for the tested application.

## Development Tools

| Tool | Purpose |
|---|---|
| C | Kernel development |
| Python | Compiler and IDE |
| GCC | Kernel compilation |
| GNU Binutils | Linking and binary tools |
| Limine | Bootloader |
| QEMU | Virtual machine testing |
| Make | Build automation |
| Tkinter | IDE graphical interface |

## Running in QEMU

Example QEMU configuration:

```bash
qemu-system-x86_64 \
  -M q35 \
  -m 512M \
  -cdrom LukaUTE.iso \
  -boot d \
  -display sdl \
  -serial stdio
```

## Project Structure

```text
LukaUTE/
├── kernel/
│   ├── main.c
│   └── framebuffer.c
│
├── gui/
│   ├── cursor.c
│   ├── desktop.c
│   ├── window.c
│   └── taskbar.c
│
├── compiler/
│   └── llnx.py
│
├── vm/
│   └── lnx.c
│
├── include/
├── Makefile
├── limine.conf
└── README.md
```

*Some directories and files shown above represent the intended project organization; the exact repository structure may differ.*

## Work in Progress

The following areas are still being developed:

- USB keyboard and mouse drivers
- USB controller support
- Memory management
- Interrupt handling
- Process management
- Hardware device management
- More complete GUI window management
- LNX Virtual Machine integration
- Expanded programming language support
- Native application execution

## Project Vision

The goal of LukaUTE is to develop an independent operating system with:

- Its own x86-64 kernel
- A graphical desktop environment
- Hardware drivers
- A custom programming language
- A compiler and virtual machine
- Native applications

**LukaUTE – Building an operating system from scratch.**
