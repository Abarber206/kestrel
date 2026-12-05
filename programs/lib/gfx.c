/* Kestrel programs - windows and drawing on a canvas */
#include "kestrel.h"

int win_create(const char *title, int w, int h) { return syscall3(SYS_WIN_CREATE, title, w, h); }
void win_close(int win) { syscall1(SYS_WIN_CLOSE, win); }
void win_title(int win, const char *title) { syscall2(SYS_WIN_TITLE, win, title); }
int win_event(struct event *ev, int timeout_ms) { return syscall2(SYS_WIN_EVENT, ev, (uint32_t)timeout_ms); }

struct blit { int32_t x, y, w, h, stride; uint32_t pixels; };

void win_show_rect(int win, const canvas_t *c, int x, int y, int w, int h)
{
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > c->w) w = c->w - x;
    if (y + h > c->h) h = c->h - y;
    if (w <= 0 || h <= 0) return;
    struct blit b = { x, y, w, h, c->w, (uint32_t)(c->px + y * c->w + x) };
    syscall2(SYS_WIN_BLIT, win, &b);
}

void win_show(int win, const canvas_t *c) { win_show_rect(win, c, 0, 0, c->w, c->h); }

canvas_t *canvas_new(int w, int h)
{
    canvas_t *c = malloc(sizeof *c);
    if (!c) return NULL;
    c->px = malloc((size_t)w * h * 4);
    if (!c->px) return NULL;
    c->w = w;
    c->h = h;
    cv_clear(c, 0);
    return c;
}

void cv_fill(canvas_t *c, int x, int y, int w, int h, uint32_t color)
{
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > c->w) w = c->w - x;
    if (y + h > c->h) h = c->h - y;
    for (int r = 0; r < h; r++) {
        uint32_t *p = c->px + (y + r) * c->w + x;
        for (int i = 0; i < w; i++) p[i] = color;
    }
}

void cv_clear(canvas_t *c, uint32_t color) { cv_fill(c, 0, 0, c->w, c->h, color); }

void cv_pixel(canvas_t *c, int x, int y, uint32_t color)
{
    if ((unsigned)x < (unsigned)c->w && (unsigned)y < (unsigned)c->h) c->px[y * c->w + x] = color;
}

void cv_disc(canvas_t *c, int cx, int cy, int r, uint32_t color)
{
    for (int y = -r; y <= r; y++)
        for (int x = -r; x <= r; x++)
            if (x * x + y * y <= r * r + r) cv_pixel(c, cx + x, cy + y, color);
}

void cv_ring(canvas_t *c, int cx, int cy, int r, uint32_t color)
{
    int x = r, y = 0, err = 1 - r;
    while (x >= y) {
        cv_pixel(c, cx + x, cy + y, color); cv_pixel(c, cx - x, cy + y, color);
        cv_pixel(c, cx + x, cy - y, color); cv_pixel(c, cx - x, cy - y, color);
        cv_pixel(c, cx + y, cy + x, color); cv_pixel(c, cx - y, cy + x, color);
        cv_pixel(c, cx + y, cy - x, color); cv_pixel(c, cx - y, cy - x, color);
        y++;
        if (err < 0) err += 2 * y + 1; else { x--; err += 2 * (y - x) + 1; }
    }
}

static void line_with(canvas_t *c, int x0, int y0, int x1, int y1, int r, uint32_t color)
{
    int dx = x1 > x0 ? x1 - x0 : x0 - x1, sx = x0 < x1 ? 1 : -1;
    int dy = y1 > y0 ? y0 - y1 : y1 - y0, sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    for (;;) {
        if (r) cv_disc(c, x0, y0, r, color); else cv_pixel(c, x0, y0, color);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

void cv_line(canvas_t *c, int x0, int y0, int x1, int y1, uint32_t color) { line_with(c, x0, y0, x1, y1, 0, color); }
void cv_thick_line(canvas_t *c, int x0, int y0, int x1, int y1, int r, uint32_t color) { line_with(c, x0, y0, x1, y1, r, color); }

void cv_rect(canvas_t *c, int x, int y, int w, int h, uint32_t color)
{
    cv_fill(c, x, y, w, 1, color);
    cv_fill(c, x, y + h - 1, w, 1, color);
    cv_fill(c, x, y, 1, h, color);
    cv_fill(c, x + w - 1, y, 1, h, color);
}

static uint8_t font[4096];
static bool font_loaded;

void cv_text(canvas_t *c, int x, int y, const char *s, uint32_t color)
{
    if (!font_loaded) { syscall1(SYS_FONT, font); font_loaded = true; }
    for (; *s; s++, x += 8) {
        const uint8_t *g = font + (unsigned char)*s * 16;
        for (int row = 0; row < 16; row++)
            for (int col = 0; col < 8; col++)
                if (g[row] & (0x80 >> col)) cv_pixel(c, x + col, y + row, color);
    }
}

void cv_text_big(canvas_t *c, int x, int y, const char *s, uint32_t color, int scale)
{
    if (!font_loaded) { syscall1(SYS_FONT, font); font_loaded = true; }
    for (; *s; s++, x += 8 * scale) {
        const uint8_t *g = font + (unsigned char)*s * 16;
        for (int row = 0; row < 16; row++)
            for (int col = 0; col < 8; col++)
                if (g[row] & (0x80 >> col)) cv_fill(c, x + col * scale, y + row * scale, scale, scale, color);
    }
}

void cv_text_center(canvas_t *c, int y, const char *s, uint32_t color)
{
    cv_text(c, (c->w - (int)strlen(s) * 8) / 2, y, s, color);
}

/* sin(0..90 degrees) * 1024 */
static const short sin_table[91] = {
    0, 18, 36, 54, 71, 89, 107, 125, 143, 160, 178, 195, 213, 230, 248, 265, 282, 299, 316, 333,
    350, 367, 384, 400, 416, 433, 449, 465, 481, 496, 512, 527, 543, 558, 573, 587, 602, 616, 630, 644,
    658, 672, 685, 698, 711, 724, 737, 749, 761, 773, 784, 796, 807, 818, 828, 839, 849, 859, 868, 878,
    887, 896, 904, 912, 920, 928, 935, 943, 949, 956, 962, 968, 974, 979, 984, 989, 994, 998, 1002, 1005,
    1008, 1011, 1014, 1016, 1018, 1020, 1022, 1023, 1023, 1024, 1024,
};

int isin(int deg)
{
    deg %= 360;
    if (deg < 0) deg += 360;
    if (deg <= 90) return sin_table[deg];
    if (deg <= 180) return sin_table[180 - deg];
    if (deg <= 270) return -sin_table[deg - 180];
    return -sin_table[360 - deg];
}

int icos(int deg) { return isin(deg + 90); }

int win_resizable(int win, int min_w, int min_h) { return syscall3(SYS_WIN_RESIZABLE, win, min_w, min_h); }

void win_size(int win, int *w, int *h)
{
    int r = syscall1(SYS_WIN_SIZE, win);
    if (r < 0) r = 0;
    *w = (r >> 16) & 0xFFFF;
    *h = r & 0xFFFF;
}

void canvas_free(canvas_t *c)
{
    if (c) {
        free(c->px);
        free(c);
    }
}

canvas_t *canvas_resize(canvas_t *c, int w, int h)
{
    canvas_t *n = canvas_new(w, h);
    if (!n) return c;
    canvas_free(c);
    return n;
}

void cv_blit(canvas_t *dst, int dx, int dy, const canvas_t *src, int sx, int sy, int w, int h)
{
    if (dx < 0) { w += dx; sx -= dx; dx = 0; }
    if (dy < 0) { h += dy; sy -= dy; dy = 0; }
    if (sx < 0) { w += sx; dx -= sx; sx = 0; }
    if (sy < 0) { h += sy; dy -= sy; sy = 0; }
    if (dx + w > dst->w) w = dst->w - dx;
    if (dy + h > dst->h) h = dst->h - dy;
    if (sx + w > src->w) w = src->w - sx;
    if (sy + h > src->h) h = src->h - sy;
    if (w <= 0 || h <= 0) return;
    for (int y = 0; y < h; y++)
        memcpy(dst->px + (dy + y) * dst->w + dx, src->px + (sy + y) * src->w + sx, (size_t)w * 4);
}

void cv_bevel(canvas_t *c, int x, int y, int w, int h, bool raised)
{
    uint32_t tl = raised ? 0xFFFFFF : 0x86837E, br = raised ? 0x2A2826 : 0xFFFFFF;
    uint32_t tl2 = raised ? 0xE4E2DE : 0x2A2826, br2 = raised ? 0x86837E : 0xE4E2DE;
    cv_fill(c, x, y, w, 1, tl);
    cv_fill(c, x, y, 1, h, tl);
    cv_fill(c, x, y + h - 1, w, 1, br);
    cv_fill(c, x + w - 1, y, 1, h, br);
    cv_fill(c, x + 1, y + 1, w - 2, 1, tl2);
    cv_fill(c, x + 1, y + 1, 1, h - 2, tl2);
    cv_fill(c, x + 1, y + h - 2, w - 2, 1, br2);
    cv_fill(c, x + w - 2, y + 1, 1, h - 2, br2);
}

void cv_button(canvas_t *c, int x, int y, int w, int h, const char *label, uint32_t text, bool pressed)
{
    cv_fill(c, x, y, w, h, 0xC6C3BE);
    cv_bevel(c, x, y, w, h, !pressed);
    int tw = (int)strlen(label) * 8, o = pressed ? 1 : 0;
    cv_text(c, x + (w - tw) / 2 + o, y + (h - 16) / 2 + o, label, text);
}

void play_note(int freq, int ms, int wave, int volume, int delay_ms)
{
    syscall5(SYS_SOUND, 0, (uint32_t)freq, (uint32_t)ms, (uint32_t)(wave | volume << 8), (uint32_t)delay_ms);
}
void system_sound(int which) { syscall2(SYS_SOUND, 1, which); }
void stop_sounds(void) { syscall1(SYS_SOUND, 2); }
int play_file(const char *path) { return syscall1(SYS_PLAYFILE, path); }
