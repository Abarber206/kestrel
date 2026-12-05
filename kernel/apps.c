/* Kestrel OS - built-in apps: Sketch, About, and the shutdown screen */
#include "kernel.h"

/* ================================================================== */
/* Sketch: a tiny paint program                                        */
/* ================================================================== */
#define SK_TOOLBAR 32
static const uint32_t palette[12] = {
    0x1A1A1A, 0xFFFFFF, 0x8C8C8C, 0xD7263D, 0xF28C28, 0xF5D547,
    0x3BB273, 0x1E9AA0, 0x2E6FD8, 0x7B4FC9, 0xE86FB0, 0x8B5A2B,
};
static const int brush_radius[3] = { 1, 3, 7 };

struct sketch {
    window_t *w;
    surface_t canvas;
    int color, size;
    bool drawing, dirty;
    int lx, ly;
    int pressed;          /* toolbar button held: 0 none, 1 clear, 2 save */
    char path[256], pending[256];
};

static rect_t sk_swatch(int i) { rect_t r = { 6 + i * 22, 7, 18, 18 }; return r; }
static rect_t sk_size(int i) { rect_t r = { 6 + 12 * 22 + 12 + i * 28, 5, 26, 22 }; return r; }
static rect_t sk_clear(struct sketch *s) { rect_t r = { s->w->client.w - 70, 5, 64, 22 }; return r; }
static rect_t sk_save(struct sketch *s) { rect_t r = { s->w->client.w - 140, 5, 64, 22 }; return r; }

static void sk_toolbar(struct sketch *s)
{
    surface_t *c = &s->w->client;
    gfx_fill(c, 0, 0, c->w, SK_TOOLBAR, COL_FACE);
    for (int i = 0; i < 12; i++) {
        rect_t r = sk_swatch(i);
        if (i == s->color) {
            gfx_fill(c, r.x - 3, r.y - 3, r.w + 6, r.h + 6, COL_DARK);
            gfx_fill(c, r.x - 2, r.y - 2, r.w + 4, r.h + 4, 0xFFFFFF);
        }
        gfx_bevel(c, r.x, r.y, r.w, r.h, false);
        gfx_fill(c, r.x + 2, r.y + 2, r.w - 4, r.h - 4, palette[i]);
    }
    for (int i = 0; i < 3; i++) {
        rect_t r = sk_size(i);
        bool on = (i == s->size);
        gfx_fill(c, r.x, r.y, r.w, r.h, on ? 0xD6D3CE : COL_FACE);
        gfx_bevel(c, r.x, r.y, r.w, r.h, !on);
        gfx_disc(c, r.x + r.w / 2, r.y + r.h / 2, brush_radius[i] > 6 ? 6 : brush_radius[i], COL_DARK);
    }
    rect_t cl = sk_clear(s);
    gfx_button(c, cl.x, cl.y, cl.w, cl.h, "Clear", s->pressed == 1);
    rect_t sv = sk_save(s);
    gfx_button(c, sv.x, sv.y, sv.w, sv.h, "Save", s->pressed == 2);
    wm_invalidate_client(s->w, 0, 0, c->w, SK_TOOLBAR);
}

static void sk_clear_canvas(struct sketch *s)
{
    gfx_fill(&s->canvas, 0, 0, s->canvas.w, s->canvas.h, 0xFFFFFF);
    wm_invalidate_client(s->w, 4, SK_TOOLBAR + 4, s->canvas.w, s->canvas.h);
}

static void sk_stroke(struct sketch *s, int x0, int y0, int x1, int y1)
{
    int r = brush_radius[s->size];
    gfx_line(&s->canvas, x0, y0, x1, y1, r, palette[s->color]);
    int minx = (x0 < x1 ? x0 : x1) - r - 1, miny = (y0 < y1 ? y0 : y1) - r - 1;
    int maxx = (x0 > x1 ? x0 : x1) + r + 2, maxy = (y0 > y1 ? y0 : y1) + r + 2;
    if (minx < 0) minx = 0;
    if (miny < 0) miny = 0;
    if (maxx > s->canvas.w) maxx = s->canvas.w;
    if (maxy > s->canvas.h) maxy = s->canvas.h;
    if (maxx > minx && maxy > miny)
        wm_invalidate_client(s->w, 4 + minx, SK_TOOLBAR + 4 + miny, maxx - minx, maxy - miny);
}

static const char *sk_base(const char *p)
{
    const char *b = p;
    for (; *p; p++) if (*p == '/') b = p + 1;
    return b;
}

static void sk_title(struct sketch *s)
{
    char t[48];
    ksnprintf(t, sizeof t, "%s%s - Sketch", s->dirty ? "*" : "", s->path[0] ? sk_base(s->path) : "Untitled");
    wm_set_title(s->w, t);
}

static void sk_set_dirty(struct sketch *s, bool d)
{
    if (s->dirty != d) { s->dirty = d; sk_title(s); }
}

/* the canvas as a 24-bit BMP file */
static void sk_write(struct sketch *s, const char *path)
{
    int w = s->canvas.w, h = s->canvas.h, row = (w * 3 + 3) & ~3;
    uint32_t size = 54 + (uint32_t)(row * h);
    uint8_t *b = kzalloc(size);
    if (!b) return;
    b[0] = 'B'; b[1] = 'M';
    *(uint32_t *)(b + 2) = size;
    *(uint32_t *)(b + 10) = 54;
    *(uint32_t *)(b + 14) = 40;
    *(int32_t *)(b + 18) = w;
    *(int32_t *)(b + 22) = h;
    *(uint16_t *)(b + 26) = 1;
    *(uint16_t *)(b + 28) = 24;
    *(uint32_t *)(b + 34) = (uint32_t)(row * h);
    *(uint32_t *)(b + 38) = 2835;
    *(uint32_t *)(b + 42) = 2835;
    for (int y = 0; y < h; y++) {
        uint8_t *o = b + 54 + (h - 1 - y) * row;
        const uint32_t *src = s->canvas.px + y * s->canvas.stride;
        for (int x = 0; x < w; x++) {
            o[x * 3] = src[x] & 0xFF;
            o[x * 3 + 1] = (src[x] >> 8) & 0xFF;
            o[x * 3 + 2] = (src[x] >> 16) & 0xFF;
        }
    }
    int r = fs_write(path, b, size);
    kfree(b);
    if (r) {
        char m[160];
        ksnprintf(m, sizeof m, "Couldn't save %s: %s.", path, fs_strerror(r));
        dialog_alert("Sketch", m);
        return;
    }
    strncpy(s->path, path, sizeof s->path - 1);
    s->dirty = true;
    sk_set_dirty(s, false);
}

static bool sk_load(struct sketch *s, const char *path)
{
    void *data;
    uint32_t size;
    int r = fs_read(path, &data, &size);
    const char *why = NULL;
    if (r) why = fs_strerror(r);
    uint8_t *b = data;
    if (!why && (size < 54 || b[0] != 'B' || b[1] != 'M')) why = "not a BMP picture";
    int32_t w = 0, h = 0;
    uint16_t bpp = 0;
    uint32_t off = 0, comp = 0;
    if (!why) {
        off = *(uint32_t *)(b + 10);
        w = *(int32_t *)(b + 18);
        h = *(int32_t *)(b + 22);
        bpp = *(uint16_t *)(b + 28);
        comp = *(uint32_t *)(b + 30);
        if ((bpp != 24 && bpp != 32) || (comp != 0 && comp != 3) || w <= 0 || h == 0 || w > 4096)
            why = "only uncompressed 24- or 32-bit BMP pictures are supported";
    }
    bool topdown = h < 0;
    if (topdown) h = -h;
    int row = (w * (bpp / 8) + 3) & ~3;
    if (!why && off + (uint32_t)(row * h) > size) why = "the file is cut short";
    if (why) {
        char m[200];
        ksnprintf(m, sizeof m, "Couldn't open %s: %s.", path, why);
        dialog_alert("Sketch", m);
        if (!r) kfree(data);
        return false;
    }
    gfx_fill(&s->canvas, 0, 0, s->canvas.w, s->canvas.h, 0xFFFFFF);
    for (int y = 0; y < h && y < s->canvas.h; y++) {
        const uint8_t *src = b + off + (topdown ? y : h - 1 - y) * row;
        uint32_t *dst = s->canvas.px + y * s->canvas.stride;
        for (int x = 0; x < w && x < s->canvas.w; x++) {
            const uint8_t *p = src + x * (bpp / 8);
            dst[x] = (uint32_t)p[2] << 16 | (uint32_t)p[1] << 8 | p[0];
        }
    }
    kfree(data);
    strncpy(s->path, path, sizeof s->path - 1);
    s->dirty = true;
    sk_set_dirty(s, false);
    wm_invalidate_client(s->w, 4, SK_TOOLBAR + 4, s->canvas.w, s->canvas.h);
    return true;
}

static void sk_replace_done(window_t *w, bool ok, const char *text)
{
    struct sketch *s = w->app;
    if (ok) sk_write(s, s->pending);
}

static void sk_saveas_done(window_t *w, bool ok, const char *text)
{
    struct sketch *s = w->app;
    if (!ok || !text[0]) return;
    fs_join("/", text, s->pending);
    size_t n = strlen(s->pending);
    if (n < 4 || (s->pending[n - 4] != '.' ) || ((s->pending[n - 3] | 32) != 'b'))
        if (n + 4 < sizeof s->pending) strcpy(s->pending + n, ".bmp");
    struct fs_info info;
    if (strcmp(s->pending, s->path) && fs_stat(s->pending, &info) == 0) {
        char m[200];
        ksnprintf(m, sizeof m, "%s already exists. Replace it?", s->pending);
        dialog_confirm(w, "Save", m, sk_replace_done);
        return;
    }
    sk_write(s, s->pending);
}

static void sk_save_click(struct sketch *s)
{
    if (!fs_ready()) {
        dialog_alert("Sketch", "There's no disk to save to.");
        return;
    }
    if (s->path[0]) {
        sk_write(s, s->path);
        return;
    }
    char suggestion[64];
    struct fs_info info;
    for (int i = 1; i < 1000; i++) {
        ksnprintf(suggestion, sizeof suggestion, "/Pictures/drawing%d.bmp", i);
        if (fs_stat(suggestion, &info) != 0) break;
    }
    dialog_prompt(s->w, "Save", "Save the picture as:", suggestion, sk_saveas_done);
}

static void sk_mouse(window_t *w, int x, int y, int ev, int buttons)
{
    struct sketch *s = w->app;
    int cx = x - 4, cy = y - SK_TOOLBAR - 4;      /* canvas coordinates */
    if (ev == MOUSE_DOWN) {
        if (y < SK_TOOLBAR) {
            for (int i = 0; i < 12; i++)
                if (rect_has(sk_swatch(i), x, y)) { s->color = i; sk_toolbar(s); return; }
            for (int i = 0; i < 3; i++)
                if (rect_has(sk_size(i), x, y)) { s->size = i; sk_toolbar(s); return; }
            if (rect_has(sk_clear(s), x, y)) { s->pressed = 1; sk_toolbar(s); }
            if (rect_has(sk_save(s), x, y)) { s->pressed = 2; sk_toolbar(s); }
            return;
        }
        s->drawing = true;
        s->lx = cx;
        s->ly = cy;
        sk_stroke(s, cx, cy, cx, cy);
        sk_set_dirty(s, true);
    } else if (ev == MOUSE_MOVE) {
        if (s->drawing) {
            sk_stroke(s, s->lx, s->ly, cx, cy);
            s->lx = cx;
            s->ly = cy;
        }
    } else if (ev == MOUSE_UP) {
        s->drawing = false;
        int p = s->pressed;
        if (p) {
            s->pressed = 0;
            sk_toolbar(s);
            if (p == 1 && rect_has(sk_clear(s), x, y)) { sk_clear_canvas(s); sk_set_dirty(s, true); }
            if (p == 2 && rect_has(sk_save(s), x, y)) sk_save_click(s);
        }
    }
}

static void sk_key(window_t *w, int k)
{
    struct sketch *s = w->app;
    if (k >= '1' && k <= '9') { s->color = k - '1'; sk_toolbar(s); }
    else if (k == 'c' || k == 'C') { sk_clear_canvas(s); sk_set_dirty(s, true); }
    else if (k == 19) sk_save_click(s);                /* Ctrl+S */
}

static void sk_close(window_t *w) { kfree(w->app); }

void sketch_open(const char *path)
{
    int cw = 6 + 12 * 22 + 12 + 3 * 28 + 150;
    int ch = 380;
    if (ch > fb_height() - 120) ch = fb_height() - 120;
    window_t *w = wm_create("Sketch", cw, ch);
    if (!w)
        return;
    struct sketch *s = kzalloc(sizeof *s);
    if (!s) { wm_close(w); return; }
    s->w = w;
    s->color = 3;
    s->size = 1;
    w->app = s;
    w->on_mouse = sk_mouse;
    w->on_key = sk_key;
    w->on_close = sk_close;
    gfx_fill(&w->client, 0, 0, cw, ch, COL_FACE);
    gfx_bevel(&w->client, 2, SK_TOOLBAR + 2, cw - 4, ch - SK_TOOLBAR - 4, false);
    s->canvas = gfx_sub(&w->client, 4, SK_TOOLBAR + 4, cw - 8, ch - SK_TOOLBAR - 8);
    gfx_fill(&s->canvas, 0, 0, s->canvas.w, s->canvas.h, 0xFFFFFF);
    sk_toolbar(s);
    sk_title(s);
    if (path) sk_load(s, path);
    wm_invalidate_client(w, 0, 0, cw, ch);
}

/* ================================================================== */
/* About Kestrel                                                       */
/* ================================================================== */
struct about {
    window_t *w;
    bool btn_down, btn_hover;
    uint32_t last_sec;
};

static rect_t ab_ok(struct about *a) { rect_t r = { a->w->client.w - 98, a->w->client.h - 36, 86, 26 }; return r; }

static void ab_info(struct about *a)
{
    surface_t *c = &a->w->client;
    gfx_fill(c, 100, 64, c->w - 112, 92, COL_FACE);
    char line[64];
    uint32_t s = timer_ms() / 1000;
    ksnprintf(line, sizeof line, "Memory:   %u MB free of %u MB", pmm_free_pages() / 256, pmm_ram_kb() / 1024);
    gfx_text(c, 100, 66, line, COL_DARK, 0, true);
    ksnprintf(line, sizeof line, "Display:  %ux%u, %u-bit color", g_boot.fb_width, g_boot.fb_height, g_boot.fb_bpp);
    gfx_text(c, 100, 84, line, COL_DARK, 0, true);
    ksnprintf(line, sizeof line, "Up for:   %u:%02u:%02u", s / 3600, (s / 60) % 60, s % 60);
    gfx_text(c, 100, 102, line, COL_DARK, 0, true);
    ksnprintf(line, sizeof line, "Windows:  %d open", wm_window_count());
    gfx_text(c, 100, 120, line, COL_DARK, 0, true);
    if (fs_ready()) ksnprintf(line, sizeof line, "Disk:     %u MB free, FAT32 \"%s\"", fs_free_kb() / 1024, fs_label());
    else ksnprintf(line, sizeof line, "Disk:     none found");
    gfx_text(c, 100, 138, line, COL_DARK, 0, true);
    wm_invalidate_client(a->w, 100, 64, c->w - 112, 92);
}

static void ab_button(struct about *a)
{
    rect_t r = ab_ok(a);
    gfx_button(&a->w->client, r.x, r.y, r.w, r.h, "OK", a->btn_down && a->btn_hover);
    wm_invalidate_client(a->w, r.x, r.y, r.w, r.h);
}

static void ab_mouse(window_t *w, int x, int y, int ev, int buttons)
{
    struct about *a = w->app;
    bool over = rect_has(ab_ok(a), x, y);
    if (ev == MOUSE_DOWN && over) {
        a->btn_down = a->btn_hover = true;
        ab_button(a);
    } else if (ev == MOUSE_MOVE && a->btn_down && over != a->btn_hover) {
        a->btn_hover = over;
        ab_button(a);
    } else if (ev == MOUSE_UP && a->btn_down) {
        a->btn_down = false;
        ab_button(a);
        if (over)
            wm_close(w);
    }
}

static void ab_key(window_t *w, int k)
{
    if (k == '\n' || k == 27 || k == ' ')
        wm_close(w);
}

static void ab_tick(window_t *w, uint32_t now)
{
    struct about *a = w->app;
    if (now / 1000 != a->last_sec) {
        a->last_sec = now / 1000;
        ab_info(a);
    }
}

static void ab_close(window_t *w) { kfree(w->app); }

void about_open(void)
{
    window_t *w = wm_create("About Kestrel", 480, 222);
    if (!w)
        return;
    struct about *a = kzalloc(sizeof *a);
    if (!a) { wm_close(w); return; }
    a->w = w;
    w->app = a;
    w->on_mouse = ab_mouse;
    w->on_key = ab_key;
    w->on_tick = ab_tick;
    w->on_close = ab_close;
    surface_t *c = &w->client;
    gfx_fill(c, 0, 0, c->w, c->h, COL_FACE);
    gfx_fill(c, 14, 14, 74, 56, COL_NAVY);
    gfx_logo(c, 25, 28, COL_ACCENT, 4);
    gfx_text_bold(c, 100, 14, OS_NAME " " OS_VERSION, COL_DARK);
    gfx_text(c, 100, 34, "A hobby operating system written from scratch.", COL_DARK, 0, true);
    gfx_hline(c, 12, c->h - 46, c->w - 24, COL_SHADOW);
    gfx_hline(c, 12, c->h - 45, c->w - 24, COL_LIGHT);
    ab_info(a);
    ab_button(a);
    wm_invalidate_client(w, 0, 0, c->w, c->h);
}

/* ================================================================== */
/* shutdown                                                            */
/* ================================================================== */
void shutdown_screen(void)
{
    sound_farewell();
    cli();
    int W = fb_width(), H = fb_height();
    fb_fill(0, 0, W, H, 0x000000);
    const char *a = "Kestrel has shut down.";
    const char *b = "You can switch off your computer now.";
    gfx_logo(fb_screen(), W / 2 - 13, H / 2 - 48, COL_ACCENT, 2);
    fb_text((W - (int)strlen(a) * 8) / 2, H / 2 - 16, a, 0xF0A050, 0, true);
    fb_text((W - (int)strlen(b) * 8) / 2, H / 2 + 8, b, 0xF0A050, 0, true);
    fb_flush_all();
    serial_write("Kestrel has shut down.\n");
    halt_forever();
}
