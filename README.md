# Kestrel OS 0.4

A hobby operating system written from scratch for 32-bit x86 PCs, aiming
for a late-90s desktop feel. It boots with its own bootloader into a
windowed desktop with a mouse, a taskbar, terminals, a file browser, a
text editor and a paint app, saves files to a FAT32 disk, and runs real
programs from the disk side by side in protected user mode.

**Try it in your browser:** https://abarber206.github.io/kestrel/

## Milestone 4: multitasking and programs

- **Processes** (`kernel/proc.c`): each program is an ELF file loaded from
  the disk into its own address space (0x40000000 and up) and run in ring 3.
  The kernel's page tables are shared, so every address space has the
  kernel mapped but protected from the program.
- **Scheduler**: programs are preempted by the timer every 10 ms. Kernel
  code is never preempted (it only gives up the CPU on purpose), so the
  kernel needs no locks on one CPU. After any program runs, the desktop
  runs next, which keeps the mouse and windows smooth under load.
- **Protection**: if a program crashes (bad pointer, bad instruction), only
  that program is stopped and its terminal says why. Every pointer passed
  to a system call is checked against the program's own memory.
- **System calls** (`kernel/syscall.c`, `int 0x80`): exit, write, read,
  sleep, time, sbrk, read/write files, windows (create, blit, fill, text,
  title, events), random, date, font, yield.
- **Programs** (`programs/`, on the disk in `/Programs` with their source):
  `hello`, `guess` (saves your best score), `primes`, `bounce`, `clock`,
  `life` and `oops`. A small C library (`programs/lib`) gives them printf,
  malloc, strings, windows and drawing.
- **Terminal**: run a program by name; `&` runs it in the background,
  Ctrl+C stops the one in front, `ps` lists programs, `kill <pid>` stops one.
  Double-clicking a program in Files runs it; console programs get their
  own terminal window.
- **Browser**: your files are kept between visits (only the changed disk
  sectors are stored in the browser), with a Reset disk button.

## Milestone 3: disks and files

- **Disk drivers**: an IDE/ATA PIO driver for emulators and older PCs, and
  a real-mode BIOS thunk (`kernel/realmode.asm`) that calls INT 13h from
  protected mode. That reaches USB sticks, AHCI/SATA and NVMe disks on real
  PCs. Kestrel only ever touches the disk it booted from: the ATA driver is
  used only if its first sectors match what the BIOS returns for the boot
  drive.
- **FAT32 file system** (`kernel/fat.c`): long file names, folders, read,
  write, copy, move/rename, delete, free space, with a write-back sector
  cache flushed after every operation. The disk image has a 48 MiB FAT32
  partition, so a Kestrel USB stick also opens on Windows, macOS and Linux.
- **Terminal file commands**: `ls cd pwd cat mkdir rm cp mv write df`, plus
  `files` and `notepad`. Put names with spaces in "quotes".
- **Files**: a file browser with Up, New Folder, Rename and Delete,
  double-click to open folders, text files (Notepad) and BMP pictures
  (Sketch). It refreshes when anything changes the disk.
- **Notepad**: a text editor with New, Open, Save, Save As (Ctrl+S, Ctrl+O).
- **Sketch** saves and opens 24-bit BMP pictures.
- **Dialogs**: text prompts, Yes/No confirmations and messages.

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

Needs `gcc` (with 32-bit support), `nasm`, `binutils`, `python3`, and
`dosfstools` + `mtools` to build the FAT32 partition.

    make            # -> build/kestrel.img (a raw disk image)
    make run        # boot it in QEMU

## Run it

- **QEMU**: `qemu-system-i386 -drive file=kestrel.img,format=raw -m 128`
- **VirtualBox/VMware**: convert first, e.g.
  `qemu-img convert -O vdi kestrel.img kestrel.vdi`, then attach it as a disk.
- **Real PC**: write `kestrel.img` to a USB stick with balenaEtcher or Rufus
  (DD mode) and boot it in legacy/BIOS (CSM) mode. This erases the stick.
  Files you save in Kestrel stay on the stick, and the stick's KESTREL
  partition opens on other computers too.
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
| 64-2047 | kernel (flat binary, loaded at 0x100000) |
| 2048+ | FAT32 partition "KESTREL", 48 MiB |

## Memory layout

| Address | Use |
|---|---|
| 0x00000000 | unmapped (NULL pointer guard) |
| 0x00100000 | kernel image |
| up to 768 MiB | RAM, identity-mapped |
| 0x30000000-0x3FFFFFFF | kernel heap |
| 0x40000000-0xBFFFFFFF | user programs (one address space each) |
| 0xD0000000 | framebuffer window |

## Testing tools

- `tools/qemu_test.py` boots the image in headless QEMU, types commands,
  drives the mouse and takes screenshots. `QEMU_DISK=ahci` or `QEMU_DISK=usb`
  boots from an AHCI disk or a USB stick, like a real PC.
- `tools/v86_test.mjs` does the same in v86 under Node.
- `tools/web_test.py` drives the browser version in headless Chrome, as a
  touchscreen phone and as a desktop with a mouse.

## Writing a program

    #include "kestrel.h"
    int main(int argc, char **argv) {
        printf("Hello from PID %d\n", getpid());
        return 0;
    }

Put it in `programs/`, add its name to `PROGS` in the Makefile, and `make`.

## Next milestones

1. Resizable and maximizable windows, wallpaper and color settings
2. More apps: calculator, a card game, an image viewer
3. Sound (Sound Blaster 16 / AC'97) and networking
