/* Kestrel OS - shared kernel declarations */
#ifndef KESTREL_KERNEL_H
#define KESTREL_KERNEL_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <stdarg.h>

struct fs_info;

#define OS_NAME    "Kestrel"
#define OS_VERSION "0.7"

/* ------------------------------------------------------------------ */
/* Boot info written by stage 2 at 0x5000                              */
/* ------------------------------------------------------------------ */
#define BOOTINFO_MAGIC 0x4C54534Bu

struct bootinfo {
    uint32_t magic;
    uint32_t fb_addr, fb_pitch, fb_width, fb_height, fb_bpp;
    uint32_t mmap_count, mmap_addr;
    uint32_t boot_drive, kernel_sectors;
    uint32_t font_addr, vbe_mode;
    uint8_t  red_pos, green_pos, blue_pos, reserved;
} __attribute__((packed));

struct e820_entry {
    uint64_t base, length;
    uint32_t type, acpi;
} __attribute__((packed));

/* Register frame built by isr.asm */
struct regs {
    uint32_t gs, fs, es, ds;
    uint32_t edi, esi, ebp, esp_pusha, ebx, edx, ecx, eax;
    uint32_t int_no, err_code;
    uint32_t eip, cs, eflags, useresp, ss;
};

/* ------------------------------------------------------------------ */
/* Port I/O and CPU helpers                                            */
/* ------------------------------------------------------------------ */
static inline void outb(uint16_t port, uint8_t v) { __asm__ volatile ("outb %0, %1" : : "a"(v), "Nd"(port)); }
static inline uint8_t inb(uint16_t port) { uint8_t v; __asm__ volatile ("inb %1, %0" : "=a"(v) : "Nd"(port)); return v; }
static inline void outw(uint16_t port, uint16_t v) { __asm__ volatile ("outw %0, %1" : : "a"(v), "Nd"(port)); }
static inline uint16_t inw(uint16_t port) { uint16_t v; __asm__ volatile ("inw %1, %0" : "=a"(v) : "Nd"(port)); return v; }
static inline void outl(uint16_t port, uint32_t v) { __asm__ volatile ("outl %0, %1" : : "a"(v), "Nd"(port)); }
static inline uint32_t inl(uint16_t port) { uint32_t v; __asm__ volatile ("inl %1, %0" : "=a"(v) : "Nd"(port)); return v; }
/* a * b / c with a 64-bit middle step (the quotient must fit in 32 bits) */
static inline uint32_t muldiv(uint32_t a, uint32_t b, uint32_t c)
{
    uint32_t q, r;
    __asm__ ("mull %3\n\tdivl %4" : "=a"(q), "=&d"(r) : "a"(a), "r"(b), "r"(c) : "cc");
    (void)r;
    return q;
}
static inline void io_wait(void) { outb(0x80, 0); }
static inline void cli(void) { __asm__ volatile ("cli" ::: "memory"); }
static inline void sti(void) { __asm__ volatile ("sti" ::: "memory"); }
static inline void hlt(void) { __asm__ volatile ("hlt" ::: "memory"); }
static inline uint32_t irq_save(void) {
    uint32_t f;
    __asm__ volatile ("pushfl; popl %0; cli" : "=r"(f) :: "memory");
    return f;
}
static inline void irq_restore(uint32_t f) { if (f & 0x200) sti(); }

/* string.c */
void *memset(void *d, int c, size_t n);
void *memcpy(void *d, const void *s, size_t n);
void *memmove(void *d, const void *s, size_t n);
int memcmp(const void *a, const void *b, size_t n);
void memset32(uint32_t *d, uint32_t v, size_t count);
size_t strlen(const char *s);
int strcmp(const char *a, const char *b);
int strncmp(const char *a, const char *b, size_t n);
char *strrchr(const char *s, int c);
char *strstr(const char *h, const char *n);
char *strcat(char *d, const char *s);
char *strcpy(char *d, const char *s);
char *strncpy(char *d, const char *s, size_t n);
char *strchr(const char *s, int c);
int atoi(const char *s);

/* printf.c */
int kvsnprintf(char *buf, size_t size, const char *fmt, va_list ap);
int ksnprintf(char *buf, size_t size, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
void kprintf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void klog(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

/* serial.c */
void serial_init(void);
void serial_putc(char c);
void serial_write(const char *s);

/* gdt.c, idt.c */
void gdt_init(void);
void tss_set_kernel_stack(uint32_t esp0);
void idt_init(void);
typedef void (*irq_handler_t)(struct regs *r);
void irq_install(int irq, irq_handler_t h);
void pic_init(void);
void pic_unmask(int irq);
void pic_mask(int irq);
void pic_bios_mode(void);
void pic_kernel_mode(void);

/* bios.c - real-mode BIOS calls */
struct bios_regs {
    uint32_t eax, ebx, ecx, edx, esi, edi, ebp;
    uint16_t ds, es;
    uint32_t eflags;
} __attribute__((packed));
#define BIOS_BOUNCE 0x10000u            /* 64 KiB low-memory transfer buffer */
#define BIOS_SCRATCH 0x7E00u            /* 512 bytes for small BIOS structures */
void bios_init(void);
void bios_int(uint8_t n, struct bios_regs *r);

/* ata.c - IDE disk, PIO mode */
bool ata_init(void);
uint32_t ata_sectors(void);
bool ata_read(uint32_t lba, uint32_t count, void *buf);
bool ata_write(uint32_t lba, uint32_t count, const void *buf);

/* disk.c - the boot disk, through ATA or the BIOS */
bool disk_init(void);
bool disk_read(uint32_t lba, uint32_t count, void *buf);
bool disk_write(uint32_t lba, uint32_t count, const void *buf);
const char *disk_driver(void);
uint32_t disk_sectors(void);

/* panic.c */
void panic(const char *msg) __attribute__((noreturn));
void panic_exception(struct regs *r) __attribute__((noreturn));
void reboot(void) __attribute__((noreturn));
void halt_forever(void) __attribute__((noreturn));

/* timer.c */
void timer_init(uint32_t hz);
void timer_restore_rate(void);
uint32_t timer_ticks(void);
uint32_t timer_hz(void);
uint32_t timer_ms(void);
void sleep_ms(uint32_t ms);
void speaker_beep(uint32_t freq, uint32_t ms);

/* keyboard.c */
enum {
    KEY_UP = 0x100, KEY_DOWN, KEY_LEFT, KEY_RIGHT,
    KEY_HOME, KEY_END, KEY_PGUP, KEY_PGDN, KEY_DEL,
    KEY_F1, KEY_F2, KEY_F3, KEY_F4, KEY_F5, KEY_F6, KEY_F7, KEY_F8, KEY_F9, KEY_F10
};
void keyboard_init(void);
int keyboard_get(void);            /* next key, or -1 if none waiting */

/* pmm.c - physical page frames */
#define PAGE_SIZE 4096u
void pmm_init(const struct e820_entry *map, uint32_t count);
uint32_t pmm_alloc(void);          /* returns physical address, 0 if out */
void pmm_free(uint32_t addr);
uint32_t pmm_free_pages(void);
uint32_t pmm_usable_pages(void);
uint32_t pmm_ram_kb(void);
uint32_t pmm_mem_top(void);

/* vmm.c - paging */
#define PG_PRESENT      0x001
#define PG_WRITE        0x002
#define PG_USER         0x004
#define PG_WRITETHROUGH 0x008
#define PG_NOCACHE      0x010
#define HEAP_START 0x30000000u
#define HEAP_LIMIT 0x40000000u
#define USER_BASE  0x40000000u
#define USER_TOP   0xC0000000u
#define FB_VIRT    0xD0000000u
#define MMIO_VIRT  0xE0000000u
#define MMIO_SIZE  (16u << 20)
void vmm_init(uint32_t fb_addr, uint32_t fb_size);
void vmm_map(uint32_t virt, uint32_t phys, uint32_t flags);
uint32_t vmm_identity_limit(void);
void *vmm_map_mmio(uint32_t phys, uint32_t size);

/* pci.c - the PCI bus */
struct pci_dev {
    uint8_t bus, dev, fn;
    uint16_t vendor, device;
    uint8_t cls, subcls, progif, irq;
    uint32_t bar[6];
};
void pci_init(void);
int pci_count(void);
struct pci_dev *pci_get(int i);
struct pci_dev *pci_find_class(uint8_t cls, uint8_t subcls, int nth);
uint32_t pci_read(struct pci_dev *d, uint8_t off);
void pci_write(struct pci_dev *d, uint8_t off, uint32_t v);
uint16_t pci_read16(struct pci_dev *d, uint8_t off);
void pci_write16(struct pci_dev *d, uint8_t off, uint16_t v);
void pci_enable(struct pci_dev *d, bool mmio, bool io, bool master);
uint32_t pci_bar_addr(struct pci_dev *d, int i, bool *is_io);
const char *pci_class_name(uint8_t cls, uint8_t sub);
uint32_t vmm_fb_virt(void);
uint32_t vmm_kernel_space(void);
void vmm_switch(uint32_t pd);
uint32_t vmm_new_space(void);
bool vmm_map_user(uint32_t pd, uint32_t virt, uint32_t phys);
uint32_t vmm_lookup(uint32_t pd, uint32_t virt);
void vmm_free_space(uint32_t pd);

/* heap.c */
void heap_init(void);
void *kmalloc(size_t n);
void *kzalloc(size_t n);
void kfree(void *p);
void heap_stats(uint32_t *mapped, uint32_t *used, uint32_t *free_bytes);

/* gfx.c - drawing on surfaces (pixels are 0x00RRGGBB) */
typedef struct { uint32_t *px; int w, h, stride; } surface_t;
typedef struct { int x, y, w, h; } rect_t;

static inline bool rect_intersect(rect_t a, rect_t b, rect_t *out)
{
    int x0 = a.x > b.x ? a.x : b.x, y0 = a.y > b.y ? a.y : b.y;
    int x1 = a.x + a.w < b.x + b.w ? a.x + a.w : b.x + b.w;
    int y1 = a.y + a.h < b.y + b.h ? a.y + a.h : b.y + b.h;
    if (x1 <= x0 || y1 <= y0) return false;
    if (out) { out->x = x0; out->y = y0; out->w = x1 - x0; out->h = y1 - y0; }
    return true;
}
static inline rect_t rect_union(rect_t a, rect_t b)
{
    int x0 = a.x < b.x ? a.x : b.x, y0 = a.y < b.y ? a.y : b.y;
    int x1 = a.x + a.w > b.x + b.w ? a.x + a.w : b.x + b.w;
    int y1 = a.y + a.h > b.y + b.h ? a.y + a.h : b.y + b.h;
    rect_t r = { x0, y0, x1 - x0, y1 - y0 };
    return r;
}
static inline bool rect_has(rect_t r, int x, int y)
{
    return x >= r.x && y >= r.y && x < r.x + r.w && y < r.y + r.h;
}

#define COL_FACE    0xC6C3BEu
#define COL_FACE_HI 0xE4E2DEu
#define COL_LIGHT   0xFFFFFFu
#define COL_SHADOW  0x86837Eu
#define COL_DARK    0x2A2826u
#define COL_ACCENT  0xE07A2Eu
/* title bar and selection colors come from the current theme */
extern uint32_t g_col_navy, g_col_sky;
#define COL_NAVY    g_col_navy
#define COL_SKY     g_col_sky

surface_t gfx_alloc(int w, int h);
void gfx_free(surface_t *s);
surface_t gfx_sub(const surface_t *s, int x, int y, int w, int h);
void gfx_set_font(const uint8_t *font8x16);
void gfx_copy_font(void *out);
void gfx_pixel(surface_t *s, int x, int y, uint32_t c);
void gfx_fill(surface_t *s, int x, int y, int w, int h, uint32_t c);
void gfx_hline(surface_t *s, int x, int y, int w, uint32_t c);
void gfx_vline(surface_t *s, int x, int y, int h, uint32_t c);
void gfx_gradient_h(surface_t *s, int x, int y, int w, int h, uint32_t c1, uint32_t c2);
void gfx_char(surface_t *s, int x, int y, unsigned char ch, uint32_t fg, uint32_t bg, bool transparent);
void gfx_text(surface_t *s, int x, int y, const char *str, uint32_t fg, uint32_t bg, bool transparent);
void gfx_text_bold(surface_t *s, int x, int y, const char *str, uint32_t fg);
void gfx_bevel(surface_t *s, int x, int y, int w, int h, bool raised);
void gfx_button(surface_t *s, int x, int y, int w, int h, const char *label, bool pressed);
void gfx_blit(surface_t *dst, int dx, int dy, const surface_t *src, int sx, int sy, int w, int h);
void gfx_disc(surface_t *s, int cx, int cy, int r, uint32_t c);
void gfx_line(surface_t *s, int x0, int y0, int x1, int y1, int r, uint32_t c);
void gfx_logo(surface_t *s, int x, int y, uint32_t c, int scale);

/* fb.c - the screen: a RAM back buffer copied to video memory on flush */
void fb_init(const struct bootinfo *bi);
bool fb_ready(void);
int fb_width(void);
int fb_height(void);
surface_t *fb_screen(void);
void fb_fill(int x, int y, int w, int h, uint32_t c);
void fb_text(int x, int y, const char *s, uint32_t fg, uint32_t bg, bool transparent);
void fb_flush(int x, int y, int w, int h);
void fb_flush_all(void);

/* mouse.c - PS/2 mouse plus the VMware absolute pointer */
#define MB_LEFT   1
#define MB_RIGHT  2
#define MB_MIDDLE 4
struct mouse_event {
    int32_t x, y;          /* relative: dx/dy (y grows down); absolute: 0-65535 */
    uint8_t buttons;
    bool absolute;
};
void mouse_init(void);
void mouse_poll(void);
bool mouse_get(struct mouse_event *ev);
void mouse_ps2_byte(uint8_t b);
const char *mouse_kind(void);
void mouse_report(void);
void ps2_poll(void);
void keyboard_byte(uint8_t sc);

/* wm.c - window manager */
enum { MOUSE_DOWN, MOUSE_MOVE, MOUSE_UP, MOUSE_DBL };
typedef struct window window_t;
struct window {
    int x, y, w, h;                /* outer rectangle, screen coordinates */
    char title[48];
    surface_t surf;                /* the whole window, frame included */
    surface_t client;              /* view of the client area inside surf */
    bool minimized, closing;
    bool resizable, maximized;
    bool hover_moves;              /* wants mouse moves with no button held (programs) */
    int min_cw, min_ch;            /* smallest client size when resizable */
    int rx, ry, rw, rh;            /* where to go back to after maximize */
    uint32_t id;
    void *app;
    /* the client area changed size; old is the previous client (still valid) */
    void (*on_resize)(window_t *w, surface_t *old);
    void (*on_key)(window_t *w, int key);
    void (*on_mouse)(window_t *w, int x, int y, int event, int buttons);
    void (*on_tick)(window_t *w, uint32_t now_ms);
    void (*on_close)(window_t *w);
};
enum { APP_TERMINAL, APP_FILES, APP_NOTEPAD, APP_SKETCH, APP_PROGRAMS, APP_ABOUT,
       APP_SETTINGS, APP_CALC, APP_SOLITAIRE, APP_WEB, APP_MEDIA, APP_JS };
void wm_init(void);
void wm_run(void) __attribute__((noreturn));
window_t *wm_create(const char *title, int client_w, int client_h);
void wm_close(window_t *w);
void wm_focus(window_t *w);
bool wm_is_focused(window_t *w);
void wm_invalidate_client(window_t *w, int x, int y, int cw, int ch);
void wm_present(void);
int wm_window_count(void);
window_t *wm_window_at_index(int i);
void wm_launch(int app);
window_t *wm_find(uint32_t id);
void wm_set_title(window_t *w, const char *title);
void wm_move(window_t *w, int x, int y);
void wm_center(window_t *w);
void wm_screen_lost(void);
void wm_set_resizable(window_t *w, int min_cw, int min_ch);
void wm_resize(window_t *w, int cw, int ch);
void wm_settings_changed(void);    /* theme, wallpaper or clock style changed */
void wm_launch_program(const char *path);

/* settings.c - preferences, kept in /System/Settings.ini */
enum { WALL_GRADIENT, WALL_SOLID, WALL_CHECKS, WALL_PICTURE };
struct settings {
    int wall_style;
    uint32_t wall_color;
    char wall_picture[128];
    int theme;
    bool clock24, clock_seconds;
    int mouse_speed;               /* 1 (slow) .. 5 (fast) */
    int dbl_ms;                    /* double-click time */
    int volume;                    /* 0 .. 100 */
    bool sounds;                   /* system sounds */
    char home_page[128];
};
extern struct settings g_set;
struct theme { const char *name; uint32_t title1, title2; };
extern const struct theme themes[];
extern const int ntheme;
void settings_load(void);
void settings_save(void);
void settings_apply_theme(void);
void settings_open(void);

/* sound.c - sound cards, the mixer and system sounds */
enum { SND_STARTUP, SND_SHUTDOWN, SND_ERROR, SND_DING, SND_CLICK, SND_TEST, SND_DONE };
enum { WAVE_SQUARE, WAVE_SINE, WAVE_TRIANGLE, WAVE_SAW, WAVE_NOISE };
void sound_init(void);
const char *sound_device(void);
bool sound_has_card(void);
void sound_poll(void);                         /* keeps the card fed; called often */
void sound_event(int which);
void sound_note(int freq, int ms, int wave, int vol, int delay_ms);
int sound_play_pcm(const int16_t *samples, uint32_t frames, int rate, int channels, bool owned);
void sound_stop_pcm(int id);
bool sound_pcm_playing(int id);
uint32_t sound_pcm_position(int id);           /* frames played so far */
int sound_play_wav(const void *data, uint32_t size, const char **why);
int16_t *wav_decode(const void *data, uint32_t size, uint32_t *frames, int *rate, int *channels, const char **why);
void sound_stop_all(void);
void sound_farewell(void);

/* web.c, media.c */
void web_open(const char *url);
void media_open(const char *path);

/* image.c */
bool bmp_decode(const void *data, uint32_t size, surface_t *out, const char **why);

/* term.c - a terminal in a window */
typedef struct term term_t;
struct term {
    window_t *win;
    surface_t text;
    int cols, rows, cx, cy;
    uint32_t fg, bg, text_color;
    bool cur_vis;
    uint32_t last_blink;
    char line[256];
    int len, hpos;
    int dx0, dy0, dx1, dy1;
    char cwd[256];
    int fg_pid;                    /* program that owns the keyboard, 0 = shell */
    bool has_shell;
    void (*job)(term_t *t, bool cancel);   /* a command still at work (ping, wget) */
    void *job_data;
};
extern term_t *g_term_out;
void shell_type(term_t *t, const char *cmd);
term_t *term_open(bool start_shell);
void term_putc(term_t *t, char c);
void term_write(term_t *t, const char *s);
void term_clear(term_t *t);
void term_flush(term_t *t);

/* shell.c */
void shell_start(term_t *t);
void shell_key(term_t *t, int key);
void shell_prompt(term_t *t);

/* proc.c - processes and the scheduler */
#define MAXPROC 16
#define EVQ 64
enum { P_FREE, P_READY, P_RUNNING, P_BLOCKED, P_ZOMBIE };
enum { W_NONE, W_SLEEP, W_STDIN, W_EVENT };
enum { EV_KEY = 1, EV_MOUSE_DOWN, EV_MOUSE_UP, EV_MOUSE_MOVE, EV_CLOSE, EV_RESIZE, EV_MOUSE_DBL };
struct uevent { int32_t type, x, y, key, buttons; uint32_t win; };
struct ublit { int32_t x, y, w, h, stride; uint32_t pixels; };
struct proc {
    int pid, state, wait;
    uint32_t wake_ms;
    char name[32];
    uint32_t esp;                  /* saved kernel stack pointer */
    uint8_t *kstack;
    uint32_t pagedir;
    uint32_t brk, brk_base;
    term_t *term;
    char inbuf[256];
    int inlen;
    bool inready;
    struct uevent evq[EVQ];
    int evhead, evtail;
    uint32_t wins[8];
    int exit_code;
    char exit_msg[120];
    uint32_t cpu_ticks;
    uint8_t fpu[512 + 16];         /* saved FPU/SSE registers */
};
extern struct proc procs[MAXPROC];
extern struct proc *current;
void sched_init(void);
void schedule(void);
void sched_idle(bool busy);
void sched_tick(struct regs *r);
bool sched_user_ready(void);
struct proc *proc_by_pid(int pid);
bool proc_grow_stack(uint32_t addr);
int proc_spawn(const char *path, int argc, char **argv, term_t *term, const char **why);
void proc_exit(int code, const char *msg) __attribute__((noreturn));
void proc_kill(struct proc *p, const char *msg);
void proc_reap(void);
void proc_block(int wait, uint32_t timeout_ms);
void proc_wake(struct proc *p);
void proc_term_closed(term_t *t);
void proc_stdin_key(term_t *t, int key);
void proc_push_event(struct proc *p, const struct uevent *ev);

/* syscall.c */
enum {
    SYS_EXIT, SYS_WRITE, SYS_READ, SYS_SLEEP, SYS_TIME, SYS_GETPID, SYS_SBRK,
    SYS_READFILE, SYS_WRITEFILE, SYS_WIN_CREATE, SYS_WIN_CLOSE, SYS_WIN_FILL,
    SYS_WIN_TEXT, SYS_WIN_BLIT, SYS_WIN_EVENT, SYS_WIN_TITLE, SYS_RANDOM,
    SYS_DATE, SYS_FONT, SYS_YIELD, SYS_WIN_RESIZABLE, SYS_WIN_SIZE,
    SYS_SOUND, SYS_PLAYFILE, SYS_NET, SYS_SETTINGS
};
void syscall_dispatch(struct regs *r);

/* apps */
void sketch_open(const char *path);
void about_open(void);
void files_open(const char *path);
void notepad_open(const char *path);
void fs_sort_entries(struct fs_info *a, int n);
void fs_format_size(uint32_t bytes, char *out, size_t n);
typedef void (*dialog_cb)(window_t *owner, bool ok, const char *text);
void dialog_prompt(window_t *owner, const char *title, const char *msg, const char *initial, dialog_cb cb);
void dialog_confirm(window_t *owner, const char *title, const char *msg, dialog_cb cb);
void dialog_alert(const char *title, const char *msg);
void shutdown_screen(void) __attribute__((noreturn));

/* fat.c - FAT32 file system on the boot disk (paths are absolute) */
#define FS_ENOENT    -1
#define FS_EEXIST    -2
#define FS_ENOTDIR   -3
#define FS_EISDIR    -4
#define FS_ENOSPC    -5
#define FS_EIO       -6
#define FS_EINVAL    -7
#define FS_ENOTEMPTY -8
#define FS_ENOFS     -9
struct fs_info {
    char name[256];
    uint32_t size;
    bool is_dir;
    uint16_t date, time;           /* FAT format */
};
bool fs_mount(void);
bool fs_ready(void);
const char *fs_label(void);
uint32_t fs_total_kb(void);
uint32_t fs_free_kb(void);
void fs_join(const char *cwd, const char *path, char *out);   /* out: 256 bytes */
int fs_stat(const char *path, struct fs_info *out);
int fs_list(const char *path, struct fs_info *out, int max);
int fs_read(const char *path, void **data, uint32_t *size);  /* kmalloc'd, NUL-terminated */
int fs_write(const char *path, const void *data, uint32_t size);
int fs_mkdir(const char *path);
int fs_remove(const char *path);
int fs_rename(const char *from, const char *to);
const char *fs_strerror(int err);
uint32_t fs_generation(void);                 /* bumps whenever the disk changes */

/* rtc.c */
struct rtc_time { int year, month, day, hour, minute, second; };
void rtc_read(struct rtc_time *t);

/* rng.c */
void rng_stir(uint32_t x);                     /* add some unpredictability */

/* cpu.c */
void cpu_identify(char vendor[13], char brand[49], uint32_t *features_edx);
void fpu_init(void);
void cpu_write_combining(void);
bool cpu_has_write_combining(void);
void fpu_save(uint8_t *raw);                  /* raw: 528 bytes, any alignment */
void fpu_restore(uint8_t *raw);
void fpu_reset_state(uint8_t *raw);

/* kmain.c globals */
extern struct bootinfo g_boot;
extern struct e820_entry g_mmap[64];
extern uint32_t g_mmap_count;
extern char __kernel_start[], __kernel_end[];

#endif
