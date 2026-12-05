/* Kestrel OS - the screen
 * Everything is drawn into a RAM surface; fb_flush copies a rectangle to
 * video memory, converting to the card's pixel format. */
#include "kernel.h"

static struct {
    surface_t back;
    uint8_t *lfb;
    int pitch, bpp, rp, gp, bp;
    bool fast, ready;
} fb;

void fb_init(const struct bootinfo *bi)
{
    fb.lfb = (uint8_t *)vmm_fb_virt();         /* mapped at FB_VIRT by vmm_init */
    fb.pitch = (int)bi->fb_pitch;
    fb.bpp = (int)bi->fb_bpp;
    fb.rp = bi->red_pos;
    fb.gp = bi->green_pos;
    fb.bp = bi->blue_pos;
    if (fb.rp == 0 && fb.gp == 0 && fb.bp == 0) { fb.rp = 16; fb.gp = 8; }
    fb.fast = (fb.bpp == 32 && fb.rp == 16 && fb.gp == 8 && fb.bp == 0);
    fb.back = gfx_alloc((int)bi->fb_width, (int)bi->fb_height);
    if (!fb.back.px)
        panic("Not enough memory for the screen buffer");
    gfx_fill(&fb.back, 0, 0, fb.back.w, fb.back.h, 0);
    fb.ready = true;
    klog("fb: %dx%dx%d pitch %d at %p (fast=%d, write-combining=%d)\n", fb.back.w, fb.back.h, fb.bpp, fb.pitch, fb.lfb, fb.fast,
         cpu_has_write_combining());
}

bool fb_ready(void) { return fb.ready; }
int fb_width(void) { return fb.back.w; }
int fb_height(void) { return fb.back.h; }
surface_t *fb_screen(void) { return &fb.back; }

void fb_fill(int x, int y, int w, int h, uint32_t c) { gfx_fill(&fb.back, x, y, w, h, c); }
void fb_text(int x, int y, const char *s, uint32_t fg, uint32_t bg, bool transparent)
{
    gfx_text(&fb.back, x, y, s, fg, bg, transparent);
}

void fb_flush(int x, int y, int w, int h)
{
    if (!fb.ready)
        return;
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > fb.back.w) w = fb.back.w - x;
    if (y + h > fb.back.h) h = fb.back.h - y;
    if (w <= 0 || h <= 0)
        return;
    int bytespp = fb.bpp / 8;
    for (int r = y; r < y + h; r++) {
        const uint32_t *src = fb.back.px + r * fb.back.stride + x;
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

void fb_flush_all(void) { fb_flush(0, 0, fb.back.w, fb.back.h); }
