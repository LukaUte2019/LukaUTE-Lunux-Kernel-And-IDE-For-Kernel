# LukaUTE Kernel (Lunux)

**LukaUTE** is an experimental x86-64 operating system kernel built from scratch using C, with a custom graphical interface and an experimental C++-like programming language.

The project includes a freestanding kernel, Limine bootloader integration, framebuffer graphics, GUI components, and a custom compiler that generates LNX bytecode.



## Current Development

This project is actively developed and tested using QEMU.

## 🛠️ Build Tools

LukaUTE uses:

| Tool | Purpose |
|---|---|
| GCC | Compiling kernel C source |
| GNU LD | Linking the kernel |
| GNU Make | Build automation |
| Limine | Bootloader |
| NASM | Assembly development |
| xorriso | Creating ISO images |
| Python 3 | LNX program compilation |
| QEMU | Testing the operating system |

### 1. Install Dependencies

Ubuntu / Linux Mint:

```bash
sudo apt update

sudo apt install build-essential gcc binutils make \
    nasm xorriso mtools python3 qemu-system-x86 git
```

### 2. Clone the Repository

```bash
git clone YOUR_GITHUB_REPOSITORY_URL
cd LukaUTE
```

### 3. Prepare Limine

The Makefile expects the Limine archive at:

```text
build/limine-binary.tar.gz
```

Make sure this archive is present before building.

### 4. Build the Kernel

To compile the kernel ELF:

```bash
make
```

This produces:

```text
LukaUTE.elf
```

### 5. Build the Bootable ISO

Run:

```bash
make iso
```

The `iso` target automatically:

1. Compiles the kernel.
2. Assembles the LNX programs:
   - `hello.lnx`
   - `calculator.lnx`
   - `paint.lnx`
3. Generates the LNX program headers.
4. Builds Limine if necessary.
5. Creates the ISO directory structure.
6. Copies the kernel, LNX programs and Limine boot files.
7. Creates `LukaUTE.iso` using xorriso.
8. Installs Limine BIOS boot support using `bios-install`.

**You do not need to run `bios-install` manually** because the Makefile already does it.

### 6. Fix Limine Permission Errors

If you get `Permission denied`, run:

```bash
chmod +x build/limine/limine-binary/limine
```

Then retry:

```bash
make iso
```

### 7. Test the ISO

Check that the ISO exists:

```bash
ls -lh LukaUTE.iso
file LukaUTE.iso
```

### 8. Run LukaUTE in QEMU

```bash
qemu-system-x86_64 \
    -M q35 \
    -m 512M \
    -cdrom LukaUTE.iso \
    -boot d \
    -display sdl \
    -serial stdio
```

### 9. Run Tests

FAT32 filesystem test:

```bash
make test-fat32
```

Input handling test:

```bash
make test-input
```

### 10. Clean Build Files

```bash
make clean
```

This removes compiled object files and `LukaUTE.elf`. It does not remove `LukaUTE.iso`.

## 📦 Build Output

| File | Description |
|---|---|
| `LukaUTE.elf` | Compiled kernel |
| `LukaUTE.iso` | Bootable ISO image |
| `programs/hello.lnx` | Hello program bytecode |
| `programs/calculator.lnx` | Calculator bytecode |
| `programs/paint.lnx` | Paint program bytecode |
| `build/iso_root/` | ISO filesystem staging directory |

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
