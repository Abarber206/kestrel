# Kestrel OS build
CC      := gcc
LD      := ld
AS      := nasm
OBJCOPY := objcopy

CFLAGS := -m32 -march=i686 -std=gnu11 -O2 -Wall -Wextra -Wno-unused-parameter \
          -ffreestanding -fno-builtin -nostdlib -fno-pie -fno-pic \
          -fno-stack-protector -fcf-protection=none -fno-asynchronous-unwind-tables \
          -fno-tree-loop-distribute-patterns -fno-delete-null-pointer-checks \
          -mgeneral-regs-only -mno-red-zone -Ikernel/include
LDFLAGS := -m elf_i386 -T kernel/linker.ld -nostdlib -z noexecstack --no-warn-rwx-segments

# user programs (they go in /Programs on the disk)
PROGS   := hello guess primes bounce clock life oops calc solitaire
# programs may use floating point (the kernel saves their FPU registers)
PCFLAGS := $(filter-out -Ikernel/include -mgeneral-regs-only,$(CFLAGS)) -Iprograms/lib
PLIB    := build/prog/crt0.o build/prog/libc.o build/prog/gfx.o
PELF    := $(patsubst %,build/programs/%.elf,$(PROGS))
PSRC    := $(patsubst %,programs/%.c,$(PROGS))

CSRC := $(wildcard kernel/*.c)
COBJ := $(patsubst kernel/%.c,build/%.o,$(CSRC))
KOBJ := build/start.o build/isr.o build/switch.o build/blobs.o $(COBJ)

all: build/kestrel.img

build:
	mkdir -p build

build/mbr.bin: boot/mbr.asm | build
	$(AS) -f bin $< -o $@

build/stage2.bin: boot/stage2.asm | build
	$(AS) -f bin $< -o $@

build/start.o: kernel/start.asm | build
	$(AS) -f elf32 $< -o $@

build/isr.o: kernel/isr.asm | build
	$(AS) -f elf32 $< -o $@

build/switch.o: kernel/switch.asm | build
	$(AS) -f elf32 $< -o $@

build/realmode.bin: kernel/realmode.asm | build
	$(AS) -f bin $< -o $@

build/blobs.o: kernel/blobs.asm build/realmode.bin | build
	$(AS) -f elf32 $< -o $@

build/%.o: kernel/%.c kernel/include/kernel.h | build
	$(CC) $(CFLAGS) -c $< -o $@

build/kernel.elf: $(KOBJ) kernel/linker.ld
	$(LD) $(LDFLAGS) $(KOBJ) -o $@

build/kernel.bin: build/kernel.elf
	$(OBJCOPY) -O binary $< $@

build/prog build/programs:
	mkdir -p $@

build/prog/crt0.o: programs/lib/crt0.asm | build/prog
	$(AS) -f elf32 $< -o $@

build/prog/%.o: programs/lib/%.c programs/lib/kestrel.h | build/prog
	$(CC) $(PCFLAGS) -c $< -o $@

build/prog/%.o: programs/%.c programs/lib/kestrel.h | build/prog
	$(CC) $(PCFLAGS) -c $< -o $@

build/programs/%.elf: build/prog/%.o $(PLIB) programs/user.ld | build/programs
	$(LD) -m elf_i386 -T programs/user.ld -nostdlib -z noexecstack --no-warn-rwx-segments \
	    -o $@ build/prog/crt0.o $< build/prog/libc.o build/prog/gfx.o
	$(OBJCOPY) --strip-all $@

build/kestrel.img: build/mbr.bin build/stage2.bin build/kernel.bin tools/mkimage.py tools/music.py tools/webpages.py tools/cacert.pem $(PELF) $(PSRC)
	python3 tools/mkimage.py build/mbr.bin build/stage2.bin build/kernel.bin $@ $(PELF) $(PSRC) programs/lib/kestrel.h

run: build/kestrel.img
	qemu-system-i386 -drive file=build/kestrel.img,format=raw -m 128 -serial stdio

clean:
	rm -rf build

.PHONY: all run clean crypto-test

# Browser version: needs v86 (npm package "v86") and its BIOS files.
V86_BUILD ?= ../v86pkg/node_modules/v86/build
V86_BIOS  ?= ../v86bios
web: build/kestrel.img web/index.html
	mkdir -p build/web
	cp build/kestrel.img build/web/
	sed -e "s/@IMG_SIZE@/$$(stat -c %s build/kestrel.img)/" \
	    -e "s/@IMG_ID@/$$(sha256sum build/kestrel.img | cut -c1-12)/" web/index.html > build/web/index.html
	cp $(V86_BUILD)/libv86.js $(V86_BUILD)/v86.wasm build/web/
	cp $(V86_BIOS)/seabios.bin $(V86_BIOS)/vgabios.bin build/web/
	cp ../v86pkg/node_modules/v86/LICENSE build/web/V86-LICENSE.txt
	mkdir -p build/web/web
	cp -r web/site/* build/web/web/

.PHONY: web

# GitHub Pages copy of the browser version
pages: web
	mkdir -p docs
	cp -r build/web/* docs/
	touch docs/.nojekyll

.PHONY: pages

# check the crypto against test vectors (needs openssl for the generated ones)
crypto-test:
	tools/crypto_vectors.sh
	gcc -O2 -Wall -Ikernel/include -DVECTORS='"$(CURDIR)/build/cv/vectors.h"' -DMOZILLA='"tools/cacert.pem"' \
	    tools/crypto_test.c tools/crypto_test2.c kernel/sha2.c kernel/aes.c kernel/chacha.c kernel/bignum.c kernel/x509.c \
	    -o build/crypto_test && build/crypto_test
