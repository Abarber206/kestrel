/* Kestrel OS - shared kernel declarations */
#ifndef KESTREL_KERNEL_H
#define KESTREL_KERNEL_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <stdarg.h>

#define OS_NAME    "Kestrel"
#define OS_VERSION "0.1"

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

/* panic.c */
void panic(const char *msg) __attribute__((noreturn));
void panic_exception(struct regs *r) __attribute__((noreturn));
void reboot(void) __attribute__((noreturn));
void halt_forever(void) __attribute__((noreturn));

/* timer.c */
void timer_init(uint32_t hz);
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
void vmm_init(uint32_t fb_addr, uint32_t fb_size);
void vmm_map(uint32_t virt, uint32_t phys, uint32_t flags);
uint32_t vmm_identity_limit(void);

/* heap.c */
void heap_init(void);
void *kmalloc(size_t n);
void *kzalloc(size_t n);
void kfree(void *p);
void heap_stats(uint32_t *mapped, uint32_t *used, uint32_t *free_bytes);

/* fb.c - framebuffer with a RAM back buffer (colours are 0xRRGGBB) */
void fb_init(const struct bootinfo *bi);
bool fb_ready(void);
int fb_width(void);
int fb_height(void);
uint32_t *fb_backbuffer(void);
void fb_set_font(const uint8_t *font8x16);
void fb_pixel(int x, int y, uint32_t c);
void fb_fill(int x, int y, int w, int h, uint32_t c);
void fb_hline(int x, int y, int w, uint32_t c);
void fb_vline(int x, int y, int h, uint32_t c);
void fb_gradient_h(int x, int y, int w, int h, uint32_t c1, uint32_t c2);
void fb_char(int x, int y, unsigned char ch, uint32_t fg, uint32_t bg, bool transparent);
void fb_text(int x, int y, const char *s, uint32_t fg, uint32_t bg, bool transparent);
void fb_flush(int x, int y, int w, int h);
void fb_flush_all(void);

/* gui.c */
#define COL_FACE    0xC6C3BEu
#define COL_LIGHT   0xFFFFFFu
#define COL_SHADOW  0x86837Eu
#define COL_DARK    0x2A2826u
#define COL_ACCENT  0xE07A2Eu
void gui_bevel(int x, int y, int w, int h, bool raised);
void gui_desktop(void);
void gui_clock_tick(void);
void gui_draw_logo(int x, int y, uint32_t c);

/* console.c - text console inside the shell window */
void console_init(int x, int y, int cols, int rows);
bool console_ready(void);
void console_putc(char c);
void console_write(const char *s);
void console_clear(void);
void console_set_color(uint32_t fg, uint32_t bg);
void console_get_color(uint32_t *fg, uint32_t *bg);
void console_flush(void);
void console_blink(void);
int console_cols(void);

/* rtc.c */
struct rtc_time { int year, month, day, hour, minute, second; };
void rtc_read(struct rtc_time *t);

/* cpu.c */
void cpu_identify(char vendor[13], char brand[49], uint32_t *features_edx);

/* shell.c */
void shell_run(void) __attribute__((noreturn));

/* kmain.c globals */
extern struct bootinfo g_boot;
extern struct e820_entry g_mmap[64];
extern uint32_t g_mmap_count;
extern char __kernel_start[], __kernel_end[];

#endif
