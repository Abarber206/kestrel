/* Kestrel OS - drawing on surfaces
 * A surface is a block of 0x00RRGGBB pixels with a stride, so a view of
 * part of a bigger surface (a window's client area) is also a surface.
 * Every function clips to the surface it draws on. */
#include "kernel.h"

static uint8_t font[4096];

void gfx_set_font(const uint8_t *f) { memcpy(font, f, sizeof font); }
void gfx_copy_font(void *out) { memcpy(out, font, sizeof font); }

surface_t gfx_alloc(int w, int h)
{
    surface_t s = { kmalloc((size_t)w * h * 4), w, h, w };
    if (!s.px)
        s.w = s.h = 0;
    return s;
}

void gfx_free(surface_t *s)
{
    kfree(s->px);
    s->px = NULL;
    s->w = s->h = 0;
}

surface_t gfx_sub(const surface_t *s, int x, int y, int w, int h)
{
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > s->w) w = s->w - x;
    if (y + h > s->h) h = s->h - y;
    if (w < 0) w = 0;
    if (h < 0) h = 0;
    surface_t v = { s->px + y * s->stride + x, w, h, s->stride };
    return v;
}

static bool clip(const surface_t *s, int *x, int *y, int *w, int *h)
{
    if (*x < 0) { *w += *x; *x = 0; }
    if (*y < 0) { *h += *y; *y = 0; }
    if (*x + *w > s->w) *w = s->w - *x;
    if (*y + *h > s->h) *h = s->h - *y;
    return *w > 0 && *h > 0;
}

void gfx_pixel(surface_t *s, int x, int y, uint32_t c)
{
    if ((unsigned)x < (unsigned)s->w && (unsigned)y < (unsigned)s->h)
        s->px[y * s->stride + x] = c;
}

void gfx_fill(surface_t *s, int x, int y, int w, int h, uint32_t c)
{
    if (!clip(s, &x, &y, &w, &h))
        return;
    for (int r = 0; r < h; r++)
        memset32(s->px + (y + r) * s->stride + x, c, (size_t)w);
}

void gfx_hline(surface_t *s, int x, int y, int w, uint32_t c) { gfx_fill(s, x, y, w, 1, c); }
void gfx_vline(surface_t *s, int x, int y, int h, uint32_t c) { gfx_fill(s, x, y, 1, h, c); }

void gfx_gradient_h(surface_t *s, int x, int y, int w, int h, uint32_t c1, uint32_t c2)
{
    int r1 = (c1 >> 16) & 0xFF, g1 = (c1 >> 8) & 0xFF, b1 = c1 & 0xFF;
    int r2 = (c2 >> 16) & 0xFF, g2 = (c2 >> 8) & 0xFF, b2 = c2 & 0xFF;
    int span = w > 1 ? w - 1 : 1;
    for (int i = 0; i < w; i++) {
        uint32_t c = (uint32_t)((r1 + (r2 - r1) * i / span) << 16 |
                                (g1 + (g2 - g1) * i / span) << 8 |
                                (b1 + (b2 - b1) * i / span));
        gfx_fill(s, x + i, y, 1, h, c);
    }
}

void gfx_char(surface_t *s, int x, int y, unsigned char ch, uint32_t fg, uint32_t bg, bool transparent)
{
    const uint8_t *g = font + ch * 16;
    for (int row = 0; row < 16; row++) {
        int py = y + row;
        if ((unsigned)py >= (unsigned)s->h)
            continue;
        uint32_t *line = s->px + py * s->stride;
        uint8_t bits = g[row];
        for (int col = 0; col < 8; col++) {
            int px = x + col;
            if ((unsigned)px >= (unsigned)s->w)
                continue;
            if (bits & (0x80 >> col))
                line[px] = fg;
            else if (!transparent)
                line[px] = bg;
        }
    }
}

void gfx_text(surface_t *s, int x, int y, const char *str, uint32_t fg, uint32_t bg, bool transparent)
{
    for (; *str; str++, x += 8)
        gfx_char(s, x, y, (unsigned char)*str, fg, bg, transparent);
}

void gfx_text_bold(surface_t *s, int x, int y, const char *str, uint32_t fg)
{
    gfx_text(s, x, y, str, fg, 0, true);
    gfx_text(s, x + 1, y, str, fg, 0, true);
}

void gfx_bevel(surface_t *s, int x, int y, int w, int h, bool raised)
{
    uint32_t tl1 = raised ? COL_FACE_HI : COL_SHADOW;
    uint32_t br1 = raised ? COL_DARK : COL_LIGHT;
    uint32_t tl2 = raised ? COL_LIGHT : COL_DARK;
    uint32_t br2 = raised ? COL_SHADOW : COL_FACE_HI;
    gfx_hline(s, x, y, w, tl1);
    gfx_vline(s, x, y, h, tl1);
    gfx_hline(s, x, y + h - 1, w, br1);
    gfx_vline(s, x + w - 1, y, h, br1);
    gfx_hline(s, x + 1, y + 1, w - 2, tl2);
    gfx_vline(s, x + 1, y + 1, h - 2, tl2);
    gfx_hline(s, x + 1, y + h - 2, w - 2, br2);
    gfx_vline(s, x + w - 2, y + 1, h - 2, br2);
}

void gfx_button(surface_t *s, int x, int y, int w, int h, const char *label, bool pressed)
{
    gfx_fill(s, x, y, w, h, COL_FACE);
    gfx_bevel(s, x, y, w, h, !pressed);
    int tw = (int)strlen(label) * 8;
    int o = pressed ? 1 : 0;
    gfx_text(s, x + (w - tw) / 2 + o, y + (h - 16) / 2 + o, label, COL_DARK, 0, true);
}

void gfx_blit(surface_t *dst, int dx, int dy, const surface_t *src, int sx, int sy, int w, int h)
{
    if (sx < 0) { w += sx; dx -= sx; sx = 0; }
    if (sy < 0) { h += sy; dy -= sy; sy = 0; }
    if (sx + w > src->w) w = src->w - sx;
    if (sy + h > src->h) h = src->h - sy;
    if (dx < 0) { w += dx; sx -= dx; dx = 0; }
    if (dy < 0) { h += dy; sy -= dy; dy = 0; }
    if (dx + w > dst->w) w = dst->w - dx;
    if (dy + h > dst->h) h = dst->h - dy;
    if (w <= 0 || h <= 0)
        return;
    for (int r = 0; r < h; r++)
        memcpy(dst->px + (dy + r) * dst->stride + dx, src->px + (sy + r) * src->stride + sx, (size_t)w * 4);
}

void gfx_disc(surface_t *s, int cx, int cy, int r, uint32_t c)
{
    for (int y = -r; y <= r; y++)
        for (int x = -r; x <= r; x++)
            if (x * x + y * y <= r * r + r)
                gfx_pixel(s, cx + x, cy + y, c);
}

void gfx_line(surface_t *s, int x0, int y0, int x1, int y1, int r, uint32_t c)
{
    int dx = x1 > x0 ? x1 - x0 : x0 - x1, sx = x0 < x1 ? 1 : -1;
    int dy = y1 > y0 ? y0 - y1 : y1 - y0, sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    for (;;) {
        gfx_disc(s, x0, y0, r, c);
        if (x0 == x1 && y0 == y1)
            break;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

/* a tiny kestrel in flight, 13x7 */
static const char *logo[7] = {
    "#...........#",
    ".##.......##.",
    "..###...###..",
    "...#######...",
    "....#####....",
    ".....###.....",
    "......#......",
};

void gfx_logo(surface_t *s, int x, int y, uint32_t c, int scale)
{
    for (int r = 0; r < 7; r++)
        for (int col = 0; col < 13; col++)
            if (logo[r][col] == '#')
                gfx_fill(s, x + col * scale, y + r * scale, scale, scale, c);
}
