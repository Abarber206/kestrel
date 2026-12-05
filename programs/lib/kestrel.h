/* Kestrel programs - everything a program needs, in one header.
 * Programs run in user mode and talk to the kernel through int 0x80. */
#ifndef KESTREL_H
#define KESTREL_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <stdarg.h>

/* ---- system calls ---- */
enum {
    SYS_EXIT, SYS_WRITE, SYS_READ, SYS_SLEEP, SYS_TIME, SYS_GETPID, SYS_SBRK,
    SYS_READFILE, SYS_WRITEFILE, SYS_WIN_CREATE, SYS_WIN_CLOSE, SYS_WIN_FILL,
    SYS_WIN_TEXT, SYS_WIN_BLIT, SYS_WIN_EVENT, SYS_WIN_TITLE, SYS_RANDOM,
    SYS_DATE, SYS_FONT, SYS_YIELD, SYS_WIN_RESIZABLE, SYS_WIN_SIZE,
    SYS_SOUND, SYS_PLAYFILE, SYS_NET, SYS_SETTINGS
};

static inline int syscall5(int n, uint32_t a, uint32_t b, uint32_t c, uint32_t d, uint32_t e)
{
    int r;
    __asm__ volatile ("int $0x80" : "=a"(r) : "a"(n), "b"(a), "c"(b), "d"(c), "S"(d), "D"(e) : "memory");
    return r;
}
#define syscall0(n) syscall5((n), 0, 0, 0, 0, 0)
#define syscall1(n, a) syscall5((n), (uint32_t)(a), 0, 0, 0, 0)
#define syscall2(n, a, b) syscall5((n), (uint32_t)(a), (uint32_t)(b), 0, 0, 0)
#define syscall3(n, a, b, c) syscall5((n), (uint32_t)(a), (uint32_t)(b), (uint32_t)(c), 0, 0)

void exit(int code) __attribute__((noreturn));
int write(int fd, const void *buf, int len);
int read(int fd, void *buf, int len);
void sleep_ms(int ms);
unsigned uptime_ms(void);
int getpid(void);
void *sbrk(int incr);
int read_file(const char *path, void *buf, int max);     /* returns the file's size */
int write_file(const char *path, const void *buf, int len);
int random_int(void);
int rand_range(int lo, int hi);                            /* lo..hi inclusive */
void yield(void);

struct date { int year, month, day, hour, minute, second; };
void get_date(struct date *d);

/* ---- C library ---- */
void *memset(void *d, int c, size_t n);
void *memcpy(void *d, const void *s, size_t n);
void *memmove(void *d, const void *s, size_t n);
int memcmp(const void *a, const void *b, size_t n);
size_t strlen(const char *s);
int strcmp(const char *a, const char *b);
int strncmp(const char *a, const char *b, size_t n);
char *strcpy(char *d, const char *s);
char *strncpy(char *d, const char *s, size_t n);
char *strcat(char *d, const char *s);
char *strchr(const char *s, int c);
int atoi(const char *s);
int vsnprintf(char *buf, size_t size, const char *fmt, va_list ap);
int snprintf(char *buf, size_t size, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
int printf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
int puts(const char *s);
int putchar(int c);
char *get_line(char *buf, int max);                       /* read a line, without the newline */
void *malloc(size_t n);
void *calloc(size_t n, size_t size);
void free(void *p);

/* ---- windows ---- */
enum { EV_KEY = 1, EV_MOUSE_DOWN, EV_MOUSE_UP, EV_MOUSE_MOVE, EV_CLOSE, EV_RESIZE, EV_MOUSE_DBL };
/* EV_RESIZE: x, y = the new size. EV_MOUSE_DBL comes after the second EV_MOUSE_DOWN. */
enum {
    KEY_UP = 0x100, KEY_DOWN, KEY_LEFT, KEY_RIGHT, KEY_HOME, KEY_END, KEY_PGUP, KEY_PGDN, KEY_DEL,
    KEY_F1, KEY_F2, KEY_F3, KEY_F4, KEY_F5, KEY_F6, KEY_F7, KEY_F8, KEY_F9, KEY_F10
};
struct event { int type, x, y, key, buttons; uint32_t win; };

int win_create(const char *title, int w, int h);          /* returns a window id, or -1 */
void win_close(int win);
void win_title(int win, const char *title);
int win_event(struct event *ev, int timeout_ms);          /* 1 = event; 0 = timed out. -1 waits forever */
int win_resizable(int win, int min_w, int min_h);         /* let the user resize it (EV_RESIZE) */
void win_size(int win, int *w, int *h);

typedef struct { uint32_t *px; int w, h; } canvas_t;      /* pixels are 0xRRGGBB */
canvas_t *canvas_new(int w, int h);
void canvas_free(canvas_t *c);
canvas_t *canvas_resize(canvas_t *c, int w, int h);      /* keeps nothing; returns the new canvas */
void cv_blit(canvas_t *dst, int dx, int dy, const canvas_t *src, int sx, int sy, int w, int h);
void cv_text_big(canvas_t *c, int x, int y, const char *s, uint32_t color, int scale);
void cv_bevel(canvas_t *c, int x, int y, int w, int h, bool raised);   /* 3D edge, like buttons */
void cv_button(canvas_t *c, int x, int y, int w, int h, const char *label, uint32_t text, bool pressed);
void win_show(int win, const canvas_t *c);
void win_show_rect(int win, const canvas_t *c, int x, int y, int w, int h);
void cv_fill(canvas_t *c, int x, int y, int w, int h, uint32_t color);
void cv_clear(canvas_t *c, uint32_t color);
void cv_pixel(canvas_t *c, int x, int y, uint32_t color);
void cv_line(canvas_t *c, int x0, int y0, int x1, int y1, uint32_t color);
void cv_thick_line(canvas_t *c, int x0, int y0, int x1, int y1, int r, uint32_t color);
void cv_disc(canvas_t *c, int cx, int cy, int r, uint32_t color);
void cv_ring(canvas_t *c, int cx, int cy, int r, uint32_t color);
void cv_rect(canvas_t *c, int x, int y, int w, int h, uint32_t color);
void cv_text(canvas_t *c, int x, int y, const char *s, uint32_t color);   /* 8x16 font */
void cv_text_center(canvas_t *c, int y, const char *s, uint32_t color);

/* ---- sound ---- */
enum { WAVE_SQUARE, WAVE_SINE, WAVE_TRIANGLE, WAVE_SAW, WAVE_NOISE };
enum { SND_STARTUP, SND_SHUTDOWN, SND_ERROR, SND_DING, SND_CLICK, SND_TEST, SND_DONE };
/* play a note: frequency in Hz, length in ms, volume 0-100, starting delay ms from now */
void play_note(int freq, int ms, int wave, int volume, int delay_ms);
void system_sound(int which);
int play_file(const char *path);                          /* a .wav file; returns 0 on success */
void stop_sounds(void);

/* integer trigonometry: sin/cos of degrees, scaled by 1024 */
int isin(int deg);
int icos(int deg);

#endif
