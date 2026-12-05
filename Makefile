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
PROGS   := hello guess primes bounce clock life oops calc solitaire js
# programs may use floating point (the kernel saves their FPU registers).
# They build against Kestrel's own C library headers, not the host's.
GCCINC  := $(shell $(CC) -m32 -print-file-name=include)
PCFLAGS := $(filter-out -Ikernel/include -mgeneral-regs-only,$(CFLAGS)) -nostdinc -isystem $(GCCINC) \
           -Iprograms/lib/include -Iprograms/lib -fexcess-precision=standard -ffunction-sections -fdata-sections
PLIBOBJ := $(patsubst %,build/prog/%.o,libc stdio malloc math time gfx setjmp)
PLIB    := build/prog/libk.a
PELF    := $(patsubst %,build/programs/%.elf,$(PROGS))
PSRC    := $(patsubst %,programs/%.c,$(PROGS))
PJS     := $(wildcard programs/js/*.js) programs/js/README.txt

# QuickJS, the JavaScript engine behind the js command (third_party/quickjs, MIT license)
QJSSRC  := quickjs libregexp libunicode cutils dtoa
QJSOBJ  := $(patsubst %,build/qjs/%.o,$(QJSSRC))
QJSFLAGS := $(filter-out -fno-builtin -Wall -Wextra,$(PCFLAGS)) -w -fno-math-errno \
           -U__linux__ -U__linux -Ulinux -U__gnu_linux__ -D__kestrel__ \
           -D_GNU_SOURCE -DCONFIG_VERSION=\"$(shell cat third_party/quickjs/VERSION)\"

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

build/prog build/programs build/qjs:
	mkdir -p $@

build/prog/crt0.o: programs/lib/crt0.asm | build/prog
	$(AS) -f elf32 $< -o $@

build/prog/setjmp.o: programs/lib/setjmp.asm | build/prog
	$(AS) -f elf32 $< -o $@

build/prog/%.o: programs/lib/%.c programs/lib/kestrel.h $(wildcard programs/lib/include/*.h) | build/prog
	$(CC) $(PCFLAGS) -c $< -o $@

build/prog/%.o: programs/%.c programs/lib/kestrel.h | build/prog
	$(CC) $(PCFLAGS) -c $< -o $@

$(PLIB): $(PLIBOBJ)
	rm -f $@
	ar rcs $@ $^

build/qjs/%.o: third_party/quickjs/%.c $(wildcard third_party/quickjs/*.h) | build/qjs
	$(CC) $(QJSFLAGS) -c $< -o $@

build/prog/js_prelude.h: programs/js_prelude.js tools/embed.py | build/prog
	python3 tools/embed.py js_prelude $< $@

build/prog/js.o: programs/js.c build/prog/js_prelude.h programs/lib/kestrel.h third_party/quickjs/quickjs.h | build/prog
	$(CC) $(PCFLAGS) -Ithird_party/quickjs -Ibuild/prog -DQJS_VERSION=\"$(shell cat third_party/quickjs/VERSION)\" -c $< -o $@

PLINK := $(LD) -m elf_i386 -T programs/user.ld -nostdlib -z noexecstack --no-warn-rwx-segments --gc-sections

build/programs/js.elf: build/prog/js.o build/prog/crt0.o $(QJSOBJ) $(PLIB) programs/user.ld | build/programs
	$(PLINK) -o $@ build/prog/crt0.o $< $(QJSOBJ) $(PLIB)
	$(OBJCOPY) --strip-all $@

build/programs/%.elf: build/prog/%.o build/prog/crt0.o $(PLIB) programs/user.ld | build/programs
	$(PLINK) -o $@ build/prog/crt0.o $< $(PLIB)
	$(OBJCOPY) --strip-all $@

build/kestrel.img: build/mbr.bin build/stage2.bin build/kernel.bin tools/mkimage.py tools/music.py tools/webpages.py tools/cacert.pem $(PELF) $(PSRC) $(PJS)
	python3 tools/mkimage.py build/mbr.bin build/stage2.bin build/kernel.bin $@ $(PELF) $(PSRC) programs/lib/kestrel.h $(PJS)

run: build/kestrel.img
	qemu-system-i386 -drive file=build/kestrel.img,format=raw -m 128 -serial stdio

clean:
	rm -rf build

.PHONY: all run clean crypto-test libk-test

# host test of the programs' C library: printf, math and malloc against glibc
libk-test: $(PLIBOBJ) tools/libk_test.c
	mkdir -p build/libk-test
	for o in libc stdio malloc math time; do objcopy --prefix-symbols=k_ build/prog/$$o.o build/libk-test/$$o.o; done
	objcopy $(patsubst %,-W k_%,exit write read uptime_ms sbrk get_date) build/libk-test/libc.o
	$(CC) -m32 -O1 -fno-builtin -no-pie -o build/libk-test/run tools/libk_test.c build/libk-test/*.o -lm
	build/libk-test/run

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
	cp third_party/quickjs/LICENSE build/web/QUICKJS-LICENSE.txt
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
