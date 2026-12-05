#!/usr/bin/env python3
"""Assemble the Kestrel disk image.

Layout (512-byte sectors):
  LBA 0          boot sector + partition table
  LBA 1-32       stage 2 loader
  LBA 64-2047    kernel (flat binary, loaded at 1 MiB)
  LBA 2048+      FAT32 partition "KESTREL" (48 MiB), with starter files

The FAT32 partition is made with mkfs.fat and filled with mtools, so it is
exactly what Windows, macOS and Linux expect on a USB stick.
"""
import os
import struct
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import music  # noqa: E402
import webpages  # noqa: E402

KERNEL_LBA = 64
PART_LBA = 2048
PART_MB = 48

WELCOME = """Welcome to Kestrel!

This file lives on Kestrel's FAT32 disk. If Kestrel is on a USB stick,
you can also open this file on Windows, macOS, Linux or a phone.

Things to try:
  - Double-click "Files" on the desktop to browse the disk.
  - Open this file in Notepad, change it, and press Save.
  - Draw something in Sketch and save it to the Pictures folder.
  - Play Solitaire, or open Settings and change the wallpaper.
  - Play a tune from the Music folder in the Media Player.
  - Open Web. On a PC with an Ethernet cable, try frogfind.com.
  - In a terminal: ls, cd Documents, cat notes.txt, net, ping, wget.
  - JavaScript! Type snake, breakout or mandelbrot in a terminal, or js for
    a prompt. The programs are in /Programs/JS: change them in Notepad.

Have fun!
"""

NOTES = """Kestrel notes
=============

Milestone 1: bootloader, kernel, memory, keyboard, shell
Milestone 2: mouse, windows, taskbar, Sketch
Milestone 3: disk drivers, FAT32, Files, Notepad
Milestone 4: multitasking, programs in user mode
Milestone 5: resizable windows, Settings, Calculator, Solitaire, sound, networking, Web
Milestone 6: TLS 1.3 and secure (https) web sites
Milestone 7: JavaScript (QuickJS) with windows, drawing, sound and files
"""


PROGRAMS_README = """Kestrel programs
================

These are real programs: each one is loaded from this folder into its own
protected memory and runs in user mode, side by side with the others.

Double-click one here, or type its name in a terminal:

  hello            says hello (try: hello one two three)
  guess            a number guessing game
  primes &         counts primes in the background (run two!)
  bounce           balls bouncing in a window (click to add more)
  clock            an analog clock
  life             Conway's Game of Life (click cells, space, R, C)
  oops             crashes on purpose: only it is stopped
  calc             a calculator (also on the desktop)
  solitaire        Klondike solitaire (also on the desktop)
  js               JavaScript: a prompt, or "js file.js" to run a program

The JS folder has JavaScript programs (games, Mandelbrot, Paint...) and a
README about writing your own.

In a terminal, add & to run in the background, use "ps" to list running
programs and "kill <pid>" to stop one. The C source of each program is in
the Source folder.
"""


CERTS_README = """Trusted certificates
====================

Kestrel Web checks that secure (https) sites really are who they say they
are. A site proves it with a certificate signed by an authority, and these
files list the authorities Kestrel trusts.

mozilla-roots.pem is Mozilla's list (the one Firefox uses), from the
"certifi" package, under the Mozilla Public License 2.0.

Any other .pem file you put in this folder is trusted too, which is handy
for testing your own servers.
"""


def bmp(width, height, pixel):
    """24-bit uncompressed BMP; pixel(x, y) -> (r, g, b) with y=0 at the top."""
    row = (width * 3 + 3) & ~3
    data = bytearray()
    for y in range(height - 1, -1, -1):
        line = bytearray()
        for x in range(width):
            r, g, b = pixel(x, y)
            line += bytes((b, g, r))
        line += b"\0" * (row - len(line))
        data += line
    header = struct.pack("<2sIHHI", b"BM", 54 + len(data), 0, 0, 54)
    info = struct.pack("<IiiHHIIiiII", 40, width, height, 1, 24, 0, len(data), 2835, 2835, 0, 0)
    return header + info + bytes(data)


LOGO = ["#...........#", ".##.......##.", "..###...###..", "...#######...",
        "....#####....", ".....###.....", "......#......"]


def sample_picture():
    w, h, scale = 320, 200, 8
    ox, oy = (w - 13 * scale) // 2, 60

    def px(x, y):
        k = y / h
        sky = (int(40 + 120 * k), int(90 + 90 * k), int(160 + 60 * k))
        if y > 160:
            return (60, 110 - (y - 160), 70)
        lx, ly = (x - ox) // scale, (y - oy) // scale
        if 0 <= lx < 13 and 0 <= ly < 7 and LOGO[ly][lx] == "#" and x >= ox and y >= oy:
            return (224, 122, 46)
        return sky
    return bmp(w, h, px)


def make_partition(path, extras):
    sectors = PART_MB * 2048
    subprocess.run(["mkfs.fat", "-C", "-F", "32", "-s", "1", "-S", "512", "-n", "KESTREL",
                    "-h", str(PART_LBA), "-i", "4B53544C", path, str(sectors // 2)],
                   check=True, stdout=subprocess.DEVNULL)
    env = dict(os.environ, MTOOLS_SKIP_CHECK="1")
    with tempfile.TemporaryDirectory() as tmp:
        def put(name, data, dest):
            src = os.path.join(tmp, name)
            with open(src, "wb") as f:
                f.write(data)
            subprocess.run(["mcopy", "-i", path, src, dest], check=True, env=env)
        subprocess.run(["mmd", "-i", path, "::/Documents", "::/Pictures", "::/Music", "::/System"], check=True, env=env)
        put("Welcome to Kestrel.txt", WELCOME.replace("\n", "\r\n").encode(), "::/")
        put("notes.txt", NOTES.replace("\n", "\r\n").encode(), "::/Documents/")
        put("Kestrel at dusk.bmp", sample_picture(), "::/Pictures/")
        for name, data in music.all_sounds().items():
            put(name, data, "::/Music/")
        subprocess.run(["mmd", "-i", path, "::/System/Web", "::/System/Certificates"], check=True, env=env)
        here = os.path.dirname(os.path.abspath(__file__))
        roots = open(os.path.join(here, "cacert.pem"), "rb").read()
        put("mozilla-roots.pem", roots, "::/System/Certificates/")
        put("README.txt", CERTS_README.replace("\n", "\r\n").encode(), "::/System/Certificates/")
        for name, html in webpages.PAGES.items():
            put(name, html.replace("\n", "\r\n").encode(), "::/System/Web/")
        progs = [f for f in extras if f.endswith(".elf")]
        scripts = [f for f in extras if os.path.basename(os.path.dirname(f)) == "js"]   # programs/js/*
        sources = [f for f in extras if not f.endswith(".elf") and f not in scripts]
        if progs:
            subprocess.run(["mmd", "-i", path, "::/Programs", "::/Programs/Source"], check=True, env=env)
            for f in progs:
                subprocess.run(["mcopy", "-i", path, f, "::/Programs/"], check=True, env=env)
            for f in sources:
                data = open(f, "rb").read().replace(b"\r\n", b"\n").replace(b"\n", b"\r\n")
                put(os.path.basename(f), data, "::/Programs/Source/")
            put("README.txt", PROGRAMS_README.replace("\n", "\r\n").encode(), "::/Programs/")
        if scripts:
            subprocess.run(["mmd", "-i", path, "::/Programs/JS"], check=True, env=env)
            for f in scripts:
                data = open(f, "rb").read().replace(b"\r\n", b"\n").replace(b"\n", b"\r\n")
                put(os.path.basename(f), data, "::/Programs/JS/")
            lic = os.path.join(here, "..", "third_party", "quickjs", "LICENSE")
            put("QuickJS-LICENSE.txt", open(lic, "rb").read().replace(b"\n", b"\r\n"), "::/Programs/JS/")
    return sectors


def main():
    mbr_path, s2_path, kernel_path, out_path = sys.argv[1:5]
    extras = sys.argv[5:]
    mbr = bytearray(open(mbr_path, "rb").read())
    s2 = bytearray(open(s2_path, "rb").read())
    kernel = open(kernel_path, "rb").read()

    assert len(mbr) == 512, "boot sector must be 512 bytes"
    assert len(s2) <= 32 * 512, f"stage 2 too big ({len(s2)} bytes)"
    ksec = (len(kernel) + 511) // 512
    assert KERNEL_LBA + ksec <= PART_LBA, f"kernel too big ({ksec} sectors)"
    struct.pack_into("<I", s2, 4, ksec)
    struct.pack_into("<I", s2, 8, KERNEL_LBA)

    with tempfile.TemporaryDirectory() as tmp:
        part = os.path.join(tmp, "part.img")
        psec = make_partition(part, extras)
        pdata = open(part, "rb").read()

    # partition entry 1: active FAT32 (LBA)
    entry = struct.pack("<B3sB3sII", 0x80, b"\xfe\xff\xff", 0x0C, b"\xfe\xff\xff", PART_LBA, psec)
    mbr[446:462] = entry
    mbr[462:510] = bytes(48)

    img = bytearray(PART_LBA * 512)
    img[0:512] = mbr
    img[512:512 + len(s2)] = s2
    img[KERNEL_LBA * 512:KERNEL_LBA * 512 + len(kernel)] = kernel
    with open(out_path, "wb") as f:
        f.write(img)
        f.write(pdata)
    total = len(img) + len(pdata)
    print(f"{out_path}: {total // (1024 * 1024)} MiB, kernel {len(kernel)} bytes ({ksec} sectors), "
          f"FAT32 partition {PART_MB} MiB")


if __name__ == "__main__":
    main()
