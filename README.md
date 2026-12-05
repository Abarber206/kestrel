# Kestrel OS 0.7

A hobby operating system written from scratch for 32-bit x86 PCs, aiming
for a late-90s desktop feel. It boots with its own bootloader into a
windowed desktop with a mouse, a taskbar, resizable windows, terminals, a
file browser, a text editor, a paint app, a calculator, Solitaire, a media
player and a web browser. It saves files to a FAT32 disk, runs real programs
from the disk side by side in protected user mode, plays sound, and talks
to the network with its own TCP/IP stack and its own TLS, so it can open
secure (https) web sites. And it runs JavaScript: games, demos and your own
programs, with windows, drawing and sound.

**Try it in your browser:** https://abarber206.github.io/kestrel/

## Milestone 7: JavaScript

- **QuickJS** (`third_party/quickjs`, MIT license), Fabrice Bellard's full
  modern JavaScript engine (ES2023: classes, modules, async/await, BigInt,
  regular expressions, typed arrays...), runs as an ordinary Kestrel program,
  `js`. The engine files are unchanged copies of upstream.
- **`js`** (`programs/js.c`): a prompt (`js`), programs (`js game.js`,
  or just the file name: the shell hands `.js` files to `js`), one-liners
  (`js -e "..."`) and `import` between files. An event loop runs timers,
  promises and window events, and stops when the last window closes.
- **The Kestrel API** (`programs/js_prelude.js`, plain JavaScript over a few
  native functions): `print`/`console.log`, `input`, `readFile`/`writeFile`,
  `setTimeout`/`setInterval`/`requestAnimationFrame`, a `Window` class
  (shapes, lines, polygons, text, buttons, direct `pixels` access, key and
  mouse events, resizing), `Image`/`loadImage` for .bmp sprites with a
  see-through colour, and `playNote("C4")`/`systemSound`/`playFile`.
- **Examples** in `/Programs/JS`: snake, breakout, mandelbrot (click to
  zoom), paint (saves .bmp files), sprites, clock, stars and a tune. Files
  shows `.js` files with their own icon, runs them on double-click and has
  an Edit button for Notepad. JavaScript is on the desktop and Start menu.
- **A real C library for programs** (`programs/lib`), because QuickJS needs
  one: Kestrel's own headers, a boundary-tag allocator with binned free
  lists, `printf` with exact `%f`/`%e`/`%g`, a math library on the x87's own
  instructions (`fsin`, `fyl2x`, `f2xm1`...) computed in 64-bit precision,
  `setjmp`, time and string functions. Programs run with the FPU rounding to
  double precision, so arithmetic matches other machines.
  `make libk-test` checks it against glibc: printf matches exactly and every
  math function is within 1 ulp on 200,000 random arguments each.
- **Kernel**: user stacks grow on demand up to 4 MB; program windows get
  mouse moves without a button held (for games); command lines can be 256
  characters.
- **Real PCs**: the screen is mapped write-combining through the PAT (video
  memory is uncached otherwise, which made drawing crawl); the PS/2 mouse
  is reset and asked for its wheel mode, so 4-byte packets from BIOS USB
  emulation are read in step, and runs at 8 counts/mm and 200 reports/s
  with acceleration scaled to the screen size (`mouse` shows its counters); the RTL8111/8168 driver takes newer chips (8111G and later)
  back from wake-on-LAN mode and ungates their receiver, and `net card`
  shows what the card reports.

## Milestone 6: TLS, secure web sites

All written from scratch, in plain C with no kernel dependencies so the same
files build on a normal computer for testing:

- **Hashes and keys** (`sha2.c`): SHA-256/384/512, HMAC, HKDF, the TLS 1.2 PRF.
- **Ciphers**: AES-128/256 with GCM (`aes.c`, T-tables and 4-bit GHASH
  tables), ChaCha20-Poly1305 (`chacha.c`).
- **Public keys** (`bignum.c`): Montgomery big-number arithmetic, X25519,
  NIST P-256 and P-384 (ECDH, ECDSA), RSA PKCS#1 v1.5 and PSS signatures.
- **Certificates** (`x509.c`): DER/X.509 parsing, chains to Mozilla's 112
  trusted roots (`/System/Certificates`, plus any other `.pem` there), host
  names (with wildcards and IP addresses), dates.
- **TLS** (`tls.c`): TLS 1.3 and 1.2 clients. X25519 or P-256 key shares,
  three cipher suites, ECDSA/RSA/RSA-PSS server signatures, extended master
  secret, and a transport-agnostic core driven through two callbacks.
- **Random numbers** (`rng.c`): a SHA-256 pool stirred with cycle-counter
  timing of timer ticks, keys, mouse and network packets, plus RDRAND.
- `http.c` fetches `https://` through TLS; `wget` reports the connection;
  Kestrel Web shows a padlock, explains certificate errors, follows
  `#section` links and skips hidden elements. `/System/hosts` works like
  `/etc/hosts`.
- In the browser version, https is handed to v86's fetch() network instead
  (it can only carry plain http, and the browser does the TLS).

Testing: `make crypto-test` checks every primitive against published test
vectors (FIPS 180-4/197, NIST GCM, RFC 4231/5869/7748/8439) and OpenSSL-made
keys, signatures and certificate chains. `tools/tls_test.c` runs the TLS
core against `openssl s_server` (TLS 1.3 and 1.2, every suite, both key
exchanges, ECDSA/RSA/PSS certificates, bad certificates). In QEMU, Kestrel
loaded the real en.wikipedia.org over TLS 1.3 through `tools/tls_relay.py`.

This is a hobby implementation, written for clarity rather than hardened
against timing attacks: fine for reading the web, not for passwords.

## Milestone 5: windows, apps, sound and networking

- **Windows**: drag an edge or the corner grip to resize (an outline follows
  the pointer, like Windows 95); a maximize button and title-bar
  double-click fill the screen. Terminal, Files, Notepad, Web and Solitaire
  re-lay themselves out; programs get an `EV_RESIZE` event.
- **Settings** (`kernel/settings.c`): wallpaper (gradient, solid, checks or a
  BMP from Pictures), eight window color themes, mouse speed, double-click
  speed, 12/24-hour clock, volume and system sounds. Saved to
  `/System/Settings.ini`.
- **Floating point for programs**: the kernel enables the FPU/SSE and saves
  each program's FPU registers (`fxsave`/`fxrstor`) when it switches.
- **Calculator** and **Solitaire** (Klondike: drag or tap-to-move,
  double-click to the foundations, draw 1 or 3, undo, the bouncing-card win)
  are ordinary programs in `programs/`.
- **Sound** (`kernel/sound.c`): a software mixer (tones with envelopes, PCM
  with resampling) feeding Intel HD Audio (`hda.c`: CORB/RIRB, codec graph
  walk to every output pin, a 48 kHz DMA stream) or a Sound Blaster 16
  (`sb16.c`: auto-init 16-bit DMA). Falls back to the PC speaker. System
  sounds, `play`, `beep` and a Media Player with an oscilloscope. The Music
  folder has three tunes synthesized by `tools/music.py`.
- **PCI** (`kernel/pci.c`) and a `pci` command that lists devices.
- **Network cards**: Intel PRO/1000 family incl. 82574 and I21x (`e1000.c`),
  Realtek RTL8139 (`rtl8139.c`), Realtek RTL8111/8168 (`rtl8168.c`, untested:
  no emulator has it) and NE2000 (`ne2k.c`). All polled, no interrupts.
- **TCP/IP** (`kernel/net.c`): Ethernet, ARP, IPv4, ICMP (ping, both ways),
  UDP, DHCP, DNS and TCP (retransmission, fast retransmit, flow control).
  HTTP client (`http.c`) with redirects and chunked encoding. Commands:
  `net`, `ping`, `host`, `wget`. Long commands run as terminal jobs, so the
  desktop never freezes; Ctrl+C stops them.
- **Kestrel Web** (`kernel/web.c`): a small browser. HTML layout with
  headings, bold, lists, links, rules, simple search forms; drag to scroll;
  back/forward; non-page files go to `/Downloads`. In the browser version
  the network runs through v86's fetch() backend, so Kestrel can reach
  sites that allow cross-origin requests (and its own site, `docs/web/`).
  Not yet: Wi-Fi.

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
| 0xE0000000 | device registers (PCI memory BARs), 16 MiB |

## Testing tools

- `tools/qemu_test.py` boots the image in headless QEMU, types commands,
  drives the mouse and takes screenshots. `QEMU_DISK=ahci` or `QEMU_DISK=usb`
  boots from an AHCI disk or a USB stick, like a real PC. `QEMU_EXTRA` adds
  devices, e.g. `-device intel-hda -device hda-output,audiodev=a
  -audiodev wav,id=a,path=out.wav` to record what Kestrel plays, or
  `-nic user,model=rtl8139` to try another network card.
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

Or write it in JavaScript, right inside Kestrel (see `/Programs/JS/README.txt`):

    const w = new Window("Hello", 300, 200);
    w.circle(150, 100, 50, "orange");
    w.onkey = key => print("You pressed " + key);

## Next milestones

1. Scripts in Kestrel Web pages (a small DOM for QuickJS)
2. USB keyboard and mouse drivers (for PCs without PS/2 emulation)
3. A network API for programs (and for JavaScript: fetch), and more apps
