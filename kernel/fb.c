/* Kestrel OS - linear framebuffer with a RAM back buffer
 * Everything draws into the back buffer (0x00RRGGBB per pixel); fb_flush
 * copies a rectangle to video memory, converting to the card's format. */
#include "kernel.h"

static struct {
    uint32_t *back;
    uint8_t *lfb;
    int w, h, pitch, bpp;
    int rp, gp, bp;
    bool fast, ready;
} fb;

static uint8_t font[4096];

void fb_set_font(const uint8_t *f) { memcpy(font, f, sizeof font); }

void fb_init(const struct bootinfo *bi)
{
    fb.lfb = (uint8_t *)bi->fb_addr;
    fb.w = (int)bi->fb_width;
    fb.h = (int)bi->fb_height;
    fb.pitch = (int)bi->fb_pitch;
    fb.bpp = (int)bi->fb_bpp;
    fb.rp = bi->red_pos;
    fb.gp = bi->green_pos;
    fb.bp = bi->blue_pos;
    if (fb.rp == 0 && fb.gp == 0 && fb.bp == 0) { fb.rp = 16; fb.gp = 8; }
    fb.fast = (fb.bpp == 32 && fb.rp == 16 && fb.gp == 8 && fb.bp == 0);
    fb.back = kmalloc((size_t)fb.w * fb.h * 4);
    if (!fb.back)
        panic("Not enough memory for the screen buffer");
    memset32(fb.back, 0, (size_t)fb.w * fb.h);
    fb.ready = true;
    klog("fb: %dx%dx%d pitch %d at %p (fast=%d)\n", fb.w, fb.h, fb.bpp, fb.pitch, fb.lfb, fb.fast);
}

bool fb_ready(void) { return fb.ready; }
int fb_width(void) { return fb.w; }
int fb_height(void) { return fb.h; }
uint32_t *fb_backbuffer(void) { return fb.back; }

static bool clip(int *x, int *y, int *w, int *h)
{
    if (*x < 0) { *w += *x; *x = 0; }
    if (*y < 0) { *h += *y; *y = 0; }
    if (*x + *w > fb.w) *w = fb.w - *x;
    if (*y + *h > fb.h) *h = fb.h - *y;
    return *w > 0 && *h > 0;
}

void fb_pixel(int x, int y, uint32_t c)
{
    if ((unsigned)x < (unsigned)fb.w && (unsigned)y < (unsigned)fb.h)
        fb.back[y * fb.w + x] = c;
}

void fb_fill(int x, int y, int w, int h, uint32_t c)
{
    if (!clip(&x, &y, &w, &h))
        return;
    for (int r = 0; r < h; r++)
        memset32(fb.back + (y + r) * fb.w + x, c, (size_t)w);
}

void fb_hline(int x, int y, int w, uint32_t c) { fb_fill(x, y, w, 1, c); }
void fb_vline(int x, int y, int h, uint32_t c) { fb_fill(x, y, 1, h, c); }

void fb_gradient_h(int x, int y, int w, int h, uint32_t c1, uint32_t c2)
{
    int r1 = (c1 >> 16) & 0xFF, g1 = (c1 >> 8) & 0xFF, b1 = c1 & 0xFF;
    int r2 = (c2 >> 16) & 0xFF, g2 = (c2 >> 8) & 0xFF, b2 = c2 & 0xFF;
    int span = w > 1 ? w - 1 : 1;
    for (int i = 0; i < w; i++) {
        uint32_t c = (uint32_t)((r1 + (r2 - r1) * i / span) << 16 |
                                (g1 + (g2 - g1) * i / span) << 8 |
                                (b1 + (b2 - b1) * i / span));
        fb_fill(x + i, y, 1, h, c);
    }
}

void fb_char(int x, int y, unsigned char ch, uint32_t fg, uint32_t bg, bool transparent)
{
    const uint8_t *g = font + ch * 16;
    for (int row = 0; row < 16; row++) {
        uint8_t bits = g[row];
        int py = y + row;
        if ((unsigned)py >= (unsigned)fb.h)
            continue;
        uint32_t *line = fb.back + py * fb.w;
        for (int col = 0; col < 8; col++) {
            int px = x + col;
            if ((unsigned)px >= (unsigned)fb.w)
                continue;
            if (bits & (0x80 >> col))
                line[px] = fg;
            else if (!transparent)
                line[px] = bg;
        }
    }
}

void fb_text(int x, int y, const char *s, uint32_t fg, uint32_t bg, bool transparent)
{
    for (; *s; s++, x += 8)
        fb_char(x, y, (unsigned char)*s, fg, bg, transparent);
}

void fb_flush(int x, int y, int w, int h)
{
    if (!fb.ready || !clip(&x, &y, &w, &h))
        return;
    int bytespp = fb.bpp / 8;
    for (int r = y; r < y + h; r++) {
        const uint32_t *src = fb.back + r * fb.w + x;
        uint8_t *dst = fb.lfb + r * fb.pitch + x * bytespp;
        if (fb.fast) {
            memcpy(dst, src, (size_t)w * 4);
        } else if (fb.bpp == 32) {
            uint32_t *d = (uint32_t *)dst;
            for (int i = 0; i < w; i++) {
                uint32_t c = src[i];
                d[i] = ((c >> 16) & 0xFF) << fb.rp | ((c >> 8) & 0xFF) << fb.gp | (c & 0xFF) << fb.bp;
            }
        } else if (fb.bpp == 24) {
            for (int i = 0; i < w; i++) {
                uint32_t c = src[i];
                uint32_t v = ((c >> 16) & 0xFF) << fb.rp | ((c >> 8) & 0xFF) << fb.gp | (c & 0xFF) << fb.bp;
                dst[i * 3] = v & 0xFF;
                dst[i * 3 + 1] = (v >> 8) & 0xFF;
                dst[i * 3 + 2] = (v >> 16) & 0xFF;
            }
        }
    }
}

void fb_flush_all(void) { fb_flush(0, 0, fb.w, fb.h); }
