CC = gcc
LD = ld

CFLAGS = -std=gnu11 -O2 -Wall -Wextra \
         -ffreestanding -fno-stack-protector \
         -fno-pic -fno-pie -m64 -mno-red-zone \
         -mcmodel=kernel \
         -fno-asynchronous-unwind-tables \
         -fno-unwind-tables -Iinclude \
         -mno-mmx -mno-sse -mno-sse2 -mno-avx

LDFLAGS = -nostdlib -z max-page-size=0x1000 -T linker.ld

SOURCES = kernel/main.c \
          kernel/memory.c \
          kernel/serial.c \
          kernel/xhci.c \
          kernel/usb_hid.c \
          kernel/input.c \
          kernel/usb_msc.c \
          kernel/block.c \
          kernel/fat32.c \
          kernel/pci.c \
          kernel/framebuffer.c \
          kernel/mouse_ps2.c \
          gui/cursor.c \
          gui/file_manager.c \
          gui/desktop.c \
          gui/window.c \
          gui/taskbar.c \
          kernel/vfs.c \
          kernel/lnx.c

OBJECTS = $(SOURCES:.c=.o)

LIMINE_DIR = build/limine/limine-binary
ISO_ROOT = build/iso_root
LIMINE = $(LIMINE_DIR)/limine
LIMINE_ARCHIVE = build/limine-binary.tar.gz

all: LukaUTE.elf

programs/hello.lnx: programs/hello.lna tools/lnxasm.py
	python3 tools/lnxasm.py $< $@

programs/calculator.lnx: programs/calculator.lna tools/lnxasm.py
	python3 tools/lnxasm.py $< $@

programs/paint.lnx: programs/paint.lna tools/lnxasm.py
	python3 tools/lnxasm.py $< $@

include/hello_lnx.h: programs/hello.lnx tools/lnxbin2header.py
	python3 tools/lnxbin2header.py $< $@

include/calculator_lnx.h: programs/calculator.lnx tools/lnxbin2header.py
	python3 tools/lnxbin2header.py $< $@ calculator

include/paint_lnx.h: programs/paint.lnx tools/lnxbin2header.py
	python3 tools/lnxbin2header.py $< $@ paint

kernel/vfs.o: include/hello_lnx.h \
              include/calculator_lnx.h \
              include/paint_lnx.h

LukaUTE.elf: $(OBJECTS) linker.ld
	$(LD) $(LDFLAGS) -o $@ $(OBJECTS)

%.o: %.c
	$(CC) $(CFLAGS) -c $< -o $@

$(LIMINE): $(LIMINE_ARCHIVE)
	mkdir -p build/limine
	tar -xzf $< -C build/limine
	$(MAKE) -C $(LIMINE_DIR)

iso: LukaUTE.elf programs/hello.lnx programs/calculator.lnx programs/paint.lnx $(LIMINE)
	mkdir -p $(ISO_ROOT)/boot
	cp LukaUTE.elf $(ISO_ROOT)/boot/
	cp programs/hello.lnx $(ISO_ROOT)/boot/hello.lnx
	cp programs/calculator.lnx $(ISO_ROOT)/boot/calculator.lnx
	cp programs/paint.lnx $(ISO_ROOT)/boot/paint.lnx
	cp boot/limine.conf $(ISO_ROOT)/boot/
	cp $(LIMINE_DIR)/limine-bios.sys $(ISO_ROOT)/
	cp $(LIMINE_DIR)/limine-bios-cd.bin $(ISO_ROOT)/
	cp $(LIMINE_DIR)/limine-uefi-cd.bin $(ISO_ROOT)/
	xorriso -as mkisofs -R -r -J \
	        -b limine-bios-cd.bin \
	        -no-emul-boot -boot-load-size 4 -boot-info-table \
	        --efi-boot limine-uefi-cd.bin \
	        -efi-boot-part --efi-boot-image \
	        --protective-msdos-label \
	        -o LukaUTE.iso $(ISO_ROOT)
	$(LIMINE) bios-install LukaUTE.iso

test-fat32:
	mkdir -p build/tests
	$(CC) -std=c11 -O2 -Wall -Wextra -Iinclude \
	    tests/fat32_host_test.c kernel/fat32.c kernel/block.c \
	    -o build/tests/fat32-host-test
	./build/tests/fat32-host-test

test-input:
	mkdir -p build/tests
	$(CC) -std=c11 -O2 -Wall -Wextra -Iinclude \
	    tests/input_host_test.c kernel/input.c \
	    -o build/tests/input-host-test
	./build/tests/input-host-test

clean:
	rm -f $(OBJECTS) LukaUTE.elf

.PHONY: all iso clean test-fat32 test-input
