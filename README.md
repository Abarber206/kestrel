# Kestrel OS 0.2

A hobby operating system written from scratch for 32-bit x86 PCs, aiming
for a late-90s desktop feel. It boots with its own bootloader into a
windowed desktop with a mouse, a taskbar, terminals and a paint app.

**Try it in your browser:** https://abarber206.github.io/kestrel/

## Milestone 2: mouse and windows

- **Mouse drivers**: PS/2 mouse (IRQ 12) for real PCs, plus the VMware
  absolute pointer protocol (port 0x5658) used by VMware, QEMU and v86, so
  the cursor follows the host pointer or a finger exactly.
- **Window manager**: windows with their own surfaces, a compositor that
  repaints only dirty rectangles, drag by the title bar, click to focus and
  raise, minimize and close buttons, a taskbar with a button per window,
  a Start menu (click **Kestrel** or press F1), and desktop icons
  (double-click to open). Kestrel draws its own cursor.
- **Terminal windows**: each runs its own shell; open more with `term`,
  close with `exit`. New commands: `windows`, `term`, `sketch`, `info`.
- **Sketch**: a small paint program with 12 colors and 3 brush sizes.
- **About Kestrel**: live memory, display and uptime info.

## Milestone 1: boot and shell

- **Bootloader** (`boot/`): a 512-byte MBR plus a stage 2 loader that reads the
  BIOS memory map, grabs the BIOS font, loads the kernel above 1 MiB, enables
  A20, picks a VESA linear framebuffer mode (800x600 preferred, 24- or 32-bit)
  and switches to protected mode.
- **Kernel** (`kernel/`): GDT/TSS, IDT with exception handlers, 8259 PIC,
  PIT timer, PS/2 keyboard, CMOS clock, PC speaker, serial debug log,
  physical page allocator, paging (page 0 unmapped to catch NULL pointers),
  a kernel heap, and a double-buffered framebuffer.
- **Shell**: history (Up/Down), colors, and the commands `help about clear
  echo mem mmap cpu video date uptime beep color chars history crash reboot
  shutdown`.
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
- `tools/web_test.py` drives the browser version in headless Chrome, as a
  touchscreen phone and as a desktop with a mouse.

## Next milestones

1. A file system on the disk and a file browser
2. Multitasking and user-mode programs
3. Apps: text editor, calculator, a game; resizable windows
