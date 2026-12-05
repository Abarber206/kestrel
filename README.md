# Kestrel OS 0.1

A hobby operating system written from scratch for 32-bit x86 PCs, aiming
for a late-90s desktop feel. Milestone 1: it boots with its own bootloader
into a graphical shell.

**Try it in your browser:** https://abarber206.github.io/kestrel/

## What's in milestone 1

- **Bootloader** (`boot/`): a 512-byte MBR plus a stage 2 loader that reads the
  BIOS memory map, grabs the BIOS font, loads the kernel above 1 MiB, enables
  A20, picks a VESA linear framebuffer mode (800x600 preferred, 24- or 32-bit)
  and switches to protected mode.
- **Kernel** (`kernel/`): GDT/TSS, IDT with exception handlers, 8259 PIC,
  PIT timer, PS/2 keyboard, CMOS clock, PC speaker, serial debug log,
  physical page allocator, paging (page 0 unmapped to catch NULL pointers),
  a kernel heap, and a double-buffered framebuffer.
- **Desktop + shell**: a desktop with a taskbar and clock, a shell window
  with history (Up/Down), colors, and the commands `help about clear echo mem
  mmap cpu video date uptime beep color chars history crash reboot shutdown`.
- **Crash screen**: any CPU exception shows a full-screen error report.

## Build

Needs `gcc` (with 32-bit support), `nasm`, `binutils` and `python3`.

    make            # -> build/kestrel.img (a raw disk image)
    make run        # boot it in QEMU

## Run it

- **QEMU**: `qemu-system-i386 -drive file=kestrel.img,format=raw -m 128`
- **VirtualBox/VMware**: convert first, e.g.
  `qemu-img convert -O vdi kestrel.img kestrel.vdi`, then attach it as a disk.
- **Real PC**: write `kestrel.img` to a USB stick with balenaEtcher or Rufus
  (DD mode) and boot it in legacy/BIOS (CSM) mode. This erases the stick.
- **Browser**: `make web` builds `build/web/`, which runs Kestrel in the
  [v86](https://github.com/copy/v86) emulator. Serve that folder over HTTP
  (for example GitHub Pages, or `python3 -m http.server`). It needs the v86
  npm package and v86's `seabios.bin` and `vgabios.bin` (see the Makefile).
  `make pages` copies it into `docs/`, which GitHub Pages serves.

## Disk layout

| Sectors | Contents |
|---|---|
| 0 | boot sector + partition table |
| 1-32 | stage 2 loader |
| 64+ | kernel (flat binary, loaded at 0x100000) |

## Memory layout

| Address | Use |
|---|---|
| 0x00000000 | unmapped (NULL pointer guard) |
| 0x00100000 | kernel image |
| up to 768 MiB | RAM, identity-mapped |
| 0x30000000-0x3FFFFFFF | kernel heap |
| framebuffer | identity-mapped where the video card put it |

## Testing tools

- `tools/qemu_test.py` boots the image in headless QEMU, types commands and
  takes screenshots.
- `tools/v86_test.mjs` does the same in v86 under Node.
- `tools/web_test.py` drives the browser version in headless Chrome.

## Next milestones

1. Mouse driver and a real window manager (drag, focus, close)
2. A file system on the disk and a file browser
3. Multitasking and user-mode programs
4. Apps: text editor, paint, calculator, a game
