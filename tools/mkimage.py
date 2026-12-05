#!/usr/bin/env python3
"""Assemble the Kestrel disk image.

Layout (512-byte sectors):
  LBA 0        boot sector (mbr.bin)
  LBA 1-32     stage 2 loader
  LBA 64+      kernel.bin (flat binary, loaded at 1 MiB)
"""
import struct
import sys

KERNEL_LBA = 64
MIN_SIZE = 2 * 1024 * 1024


def main():
    mbr_path, s2_path, kernel_path, out_path = sys.argv[1:5]
    mbr = bytearray(open(mbr_path, "rb").read())
    s2 = bytearray(open(s2_path, "rb").read())
    kernel = open(kernel_path, "rb").read()

    assert len(mbr) == 512, "boot sector must be 512 bytes"
    assert len(s2) <= 32 * 512, f"stage 2 too big ({len(s2)} bytes)"

    ksec = (len(kernel) + 511) // 512
    struct.pack_into("<I", s2, 4, ksec)
    struct.pack_into("<I", s2, 8, KERNEL_LBA)

    size = max(MIN_SIZE, (KERNEL_LBA + ksec) * 512)
    size = (size + 0xFFFFF) & ~0xFFFFF          # round up to 1 MiB
    total_sectors = size // 512
    struct.pack_into("<I", mbr, 446 + 12, total_sectors - KERNEL_LBA)

    img = bytearray(size)
    img[0:512] = mbr
    img[512:512 + len(s2)] = s2
    img[KERNEL_LBA * 512:KERNEL_LBA * 512 + len(kernel)] = kernel
    with open(out_path, "wb") as f:
        f.write(img)
    print(f"{out_path}: {size // 1024} KiB, kernel {len(kernel)} bytes ({ksec} sectors)")


if __name__ == "__main__":
    main()
