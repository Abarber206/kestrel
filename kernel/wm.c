/* Kestrel OS - window manager
 *
 * Every window owns a surface holding its frame and client area. The
 * compositor repaints dirty rectangles of the screen back to front:
 * wallpaper (with desktop icons), windows in z-order, taskbar, Start menu,
 * then the mouse cursor, and flushes them to video memory.
 *
 * Kestrel has no threads yet, so wm_run() is one event loop: it reads the
 * keyboard and mouse, calls the windows' handlers, ticks timers, and
 * repaints what changed.
 */
#include "net.h"

#define MAXWIN    16
#define BORDER    4
#define TITLE_Y   4
#define TITLE_H   20
#define CLIENT_Y  26
#define TASKBAR_H 30
#define MAXDIRTY  32

static int sw, sh;                          /* screen size */
static window_t *zorder[MAXWIN];            /* bottom ... top */
static window_t *tasks[MAXWIN];             /* creation order, for the taskbar */
static int nwin;
static window_t *focused;
static surface_t wallpaper, backdrop, taskbar, menu;   /* backdrop = wallpaper minus icons */

static int mx, my;                          /* cursor */
static uint8_t mbtn;

enum { DRAG_NONE, DRAG_MOVE, DRAG_CLIENT, DRAG_BUTTON, DRAG_MENU, DRAG_RESIZE };
enum { RZ_LEFT = 1, RZ_RIGHT = 2, RZ_TOP = 4, RZ_BOTTOM = 8 };
static int drag_mode, drag_dx, drag_dy, pressed_btn;
static int rz_edges, rz_mx, rz_my;          /* resize: which edges, where it started */
static rect_t rz_start, rz_now;             /* resize: outline shown while dragging */
static uint32_t title_click_ms, title_click_id;
static bool btn_hover;
static window_t *drag_win;

static bool menu_open;
static int menu_hover = -1, menu_x, menu_y;

static int icon_sel = -1, last_icon = -1, last_cx, last_cy;
static uint32_t last_click_ms;

static rect_t dirty[MAXDIRTY];
static int ndirty;
static int clock_minute = -1;

/* ------------------------------------------------------------------ */
/* dirty rectangles                                                    */
/* ------------------------------------------------------------------ */
static void mark(rect_t r)
{
    rect_t screen = { 0, 0, sw, sh };
    if (!rect_intersect(r, screen, &r))
        return;
    for (int i = 0; i < ndirty; i++) {
        if (rect_intersect(dirty[i], r, NULL)) {
            dirty[i] = rect_union(dirty[i], r);
            return;
        }
    }
    if (ndirty == MAXDIRTY) {
        for (int i = 1; i < ndirty; i++)
            dirty[0] = rect_union(dirty[0], dirty[i]);
        ndirty = 1;
        dirty[0] = rect_union(dirty[0], r);
        return;
    }
    dirty[ndirty++] = r;
}

static void mark_outline(rect_t r);
static rect_t win_rect(window_t *w) { rect_t r = { w->x, w->y, w->w, w->h }; return r; }

void wm_invalidate_client(window_t *w, int x, int y, int cw, int ch)
{
    if (w->minimized || w->closing)
        return;
    rect_t r = { w->x + BORDER + x, w->y + CLIENT_Y + y, cw, ch };
    mark(r);
}

void wm_screen_lost(void)
{
    rect_t r = { 0, 0, sw, sh };
    mark(r);
}

/* ------------------------------------------------------------------ */
/* the cursor                                                          */
/* ------------------------------------------------------------------ */
static const char *cursor_img[19] = {
    "X           ", "XX          ", "X.X         ", "X..X        ",
    "X...X       ", "X....X      ", "X.....X     ", "X......X    ",
    "X.......X   ", "X........X  ", "X.........X ", "X......XXXXX",
    "X...X..X    ", "X..XX..X    ", "X.X  X..X   ", "XX   X..X   ",
    "X     X..X  ", "      X..X  ", "       XX   ",
};

static rect_t cursor_rect(void) { rect_t r = { mx, my, 12, 19 }; return r; }

static void draw_cursor(surface_t *scr, rect_t clip)
{
    for (int y = 0; y < 19; y++) {
        int py = my + y;
        if (py < clip.y || py >= clip.y + clip.h)
            continue;
        for (int x = 0; x < 12; x++) {
            int px = mx + x;
            if (px < clip.x || px >= clip.x + clip.w)
                continue;
            char c = cursor_img[y][x];
            if (c == 'X') gfx_pixel(scr, px, py, 0x000000);
            else if (c == '.') gfx_pixel(scr, px, py, 0xFFFFFF);
        }
    }
}

/* ------------------------------------------------------------------ */
/* desktop icons                                                       */
/* ------------------------------------------------------------------ */
static const struct { const char *label; int app; } icons[] = {
    { "Terminal", APP_TERMINAL },
    { "Files", APP_FILES },
    { "Notepad", APP_NOTEPAD },
    { "Sketch", APP_SKETCH },
    { "Calculator", APP_CALC },
    { "Solitaire", APP_SOLITAIRE },
    { "Web", APP_WEB },
    { "Media", APP_MEDIA },
    { "Programs", APP_PROGRAMS },
    { "JavaScript", APP_JS },
    { "Settings", APP_SETTINGS },
};
#define NICONS ((int)(sizeof icons / sizeof icons[0]))
#define ICON_W 84
#define ICON_H 51                    /* 11 fit in one column at 800x600 */

static int icons_per_col(void)
{
    int n = (sh - TASKBAR_H - 8) / ICON_H;
    return n < 1 ? 1 : n;
}

static rect_t icon_rect(int i)
{
    int per = icons_per_col();
    rect_t r = { 4 + (i / per) * ICON_W, 8 + (i % per) * ICON_H, ICON_W - 6, ICON_H - 4 };
    return r;
}

static rect_t icons_area(void)
{
    rect_t a = { 0, 0, 0, 0 };
    for (int i = 0; i < NICONS; i++)
        a = i ? rect_union(a, icon_rect(i)) : icon_rect(i);
    a.x = 0; a.w += 8; a.h += 4;
    return a;
}

static void icon_art(surface_t *s, int app, int x, int y)
{
    switch (app) {
    case APP_TERMINAL:
        gfx_fill(s, x + 2, y + 2, 28, 22, COL_FACE);
        gfx_bevel(s, x + 2, y + 2, 28, 22, true);
        gfx_fill(s, x + 5, y + 5, 22, 16, 0x101418);
        for (int i = 0; i < 4; i++) {
            gfx_fill(s, x + 8 + i, y + 8 + i, 2, 1, 0x7FD67F);
            gfx_fill(s, x + 8 + i, y + 14 - i, 2, 1, 0x7FD67F);
        }
        gfx_fill(s, x + 15, y + 16, 7, 2, 0x7FD67F);
        gfx_fill(s, x + 12, y + 24, 8, 3, COL_SHADOW);
        gfx_fill(s, x + 7, y + 27, 18, 3, COL_FACE);
        gfx_hline(s, x + 7, y + 29, 18, COL_DARK);
        break;
    case APP_SKETCH:
        gfx_fill(s, x + 2, y + 3, 28, 24, 0xFFFFFF);
        gfx_bevel(s, x + 2, y + 3, 28, 24, false);
        gfx_disc(s, x + 11, y + 12, 4, 0xD7263D);
        gfx_disc(s, x + 20, y + 10, 3, 0xF5D547);
        gfx_disc(s, x + 19, y + 20, 3, 0x2E6FD8);
        gfx_line(s, x + 7, y + 29, x + 27, y + 9, 1, COL_ACCENT);
        gfx_disc(s, x + 7, y + 29, 1, COL_DARK);
        break;
    case APP_PROGRAMS:
        gfx_fill(s, x + 2, y + 6, 12, 4, 0xC8962E);
        gfx_fill(s, x + 2, y + 9, 28, 19, 0xE8B84A);
        gfx_fill(s, x + 2, y + 9, 28, 2, 0xF6D77E);
        gfx_hline(s, x + 2, y + 27, 28, 0x8A6418);
        gfx_vline(s, x + 29, y + 9, 19, 0x8A6418);
        gfx_disc(s, x + 16, y + 18, 6, 0x5A6470);           /* a gear */
        gfx_disc(s, x + 16, y + 18, 2, 0xE8B84A);
        for (int i = 0; i < 4; i++) {
            static const int dx[] = { 0, 7, 0, -7 }, dy[] = { -7, 0, 7, 0 };
            gfx_fill(s, x + 15 + dx[i], y + 17 + dy[i], 3, 3, 0x5A6470);
        }
        break;
    case APP_FILES:
        gfx_fill(s, x + 2, y + 6, 12, 4, 0xC8962E);
        gfx_fill(s, x + 2, y + 9, 28, 19, 0xE8B84A);
        gfx_fill(s, x + 2, y + 9, 28, 2, 0xF6D77E);
        gfx_hline(s, x + 2, y + 27, 28, 0x8A6418);
        gfx_vline(s, x + 29, y + 9, 19, 0x8A6418);
        gfx_fill(s, x + 6, y + 13, 20, 12, 0xF3C95C);
        break;
    case APP_NOTEPAD:
        gfx_fill(s, x + 5, y + 2, 22, 28, 0xFFFFFF);
        gfx_bevel(s, x + 5, y + 2, 22, 28, false);
        for (int i = 0; i < 6; i++)
            gfx_hline(s, x + 9, y + 8 + i * 3, i == 5 ? 8 : 14, 0x5577AA);
        gfx_fill(s, x + 5, y + 2, 22, 3, 0x4B86C7);
        break;
    case APP_SETTINGS:
        gfx_fill(s, x + 3, y + 3, 26, 20, 0x3A3F46);              /* a little monitor */
        gfx_fill(s, x + 5, y + 5, 22, 16, 0x2E8C8C);
        gfx_fill(s, x + 12, y + 23, 8, 3, 0x5A6470);
        gfx_fill(s, x + 8, y + 26, 16, 2, 0x3A3F46);
        gfx_disc(s, x + 22, y + 21, 7, 0x8A9098);                /* and a gear */
        for (int i = 0; i < 8; i++) {
            static const int dx[] = { 0, 6, 8, 6, 0, -6, -8, -6 }, dy[] = { -8, -6, 0, 6, 8, 6, 0, -6 };
            gfx_fill(s, x + 21 + dx[i], y + 20 + dy[i], 3, 3, 0x8A9098);
        }
        gfx_disc(s, x + 22, y + 21, 3, 0x2E8C8C);
        break;
    case APP_CALC:
        gfx_fill(s, x + 6, y + 1, 21, 29, 0x5A6470);
        gfx_bevel(s, x + 6, y + 1, 21, 29, true);
        gfx_fill(s, x + 9, y + 4, 15, 6, 0xB8D8A8);
        for (int r = 0; r < 4; r++)
            for (int c = 0; c < 3; c++)
                gfx_fill(s, x + 9 + c * 5, y + 13 + r * 4, 4, 3, (r == 3 && c == 2) ? COL_ACCENT : 0xE4E2DE);
        break;
    case APP_SOLITAIRE:
        gfx_fill(s, x + 3, y + 6, 16, 22, 0xFFFFFF);
        gfx_bevel(s, x + 3, y + 6, 16, 22, false);
        gfx_fill(s, x + 5, y + 8, 12, 18, 0x2050A0);
        gfx_fill(s, x + 13, y + 2, 16, 22, 0xFFFFFF);
        gfx_hline(s, x + 13, y + 2, 16, COL_SHADOW);
        gfx_hline(s, x + 13, y + 23, 16, COL_DARK);
        gfx_vline(s, x + 13, y + 2, 22, COL_SHADOW);
        gfx_vline(s, x + 28, y + 2, 22, COL_DARK);
        gfx_disc(s, x + 19, y + 11, 3, 0xD02030);                /* a heart */
        gfx_disc(s, x + 24, y + 11, 3, 0xD02030);
        for (int i = 0; i < 6; i++)
            gfx_hline(s, x + 16 + i, y + 13 + i, 11 - 2 * i, 0xD02030);
        break;
    case APP_WEB:
        gfx_disc(s, x + 16, y + 16, 13, 0x2A64B8);
        gfx_disc(s, x + 16, y + 16, 12, 0x3E86D8);
        gfx_disc(s, x + 11, y + 11, 5, 0x5CB85C);                 /* continents */
        gfx_disc(s, x + 20, y + 19, 6, 0x5CB85C);
        gfx_disc(s, x + 13, y + 23, 3, 0x5CB85C);
        gfx_hline(s, x + 4, y + 16, 25, 0xBFE0FF);
        gfx_vline(s, x + 16, y + 4, 25, 0xBFE0FF);
        break;
    case APP_MEDIA:
        gfx_fill(s, x + 2, y + 6, 28, 20, 0x30343A);
        gfx_bevel(s, x + 2, y + 6, 28, 20, true);
        gfx_disc(s, x + 10, y + 16, 6, 0x101214);
        gfx_disc(s, x + 10, y + 16, 2, 0x8A9098);
        gfx_disc(s, x + 22, y + 16, 6, 0x101214);
        gfx_disc(s, x + 22, y + 16, 2, 0x8A9098);
        for (int i = 0; i < 5; i++)                               /* a musical note */
            gfx_vline(s, x + 25, y + 1 + i, 1, 0);
        gfx_fill(s, x + 24, y + 0, 2, 9, COL_ACCENT);
        gfx_disc(s, x + 22, y + 9, 2, COL_ACCENT);
        gfx_fill(s, x + 26, y + 0, 4, 2, COL_ACCENT);
        break;
    case APP_JS:                                              /* a yellow page of code */
        gfx_fill(s, x + 4, y + 2, 24, 28, 0xF0DB4F);
        gfx_bevel(s, x + 4, y + 2, 24, 28, true);
        gfx_text(s, x + 8, y + 12, "JS", 0x323330, 0, true);
        gfx_hline(s, x + 8, y + 7, 12, 0xB8A230);
        gfx_hline(s, x + 8, y + 26, 16, 0xB8A230);
        break;
    case APP_ABOUT:
        gfx_disc(s, x + 16, y + 16, 13, 0x1F4E9C);
        gfx_disc(s, x + 15, y + 15, 11, 0x3A78D0);
        gfx_fill(s, x + 14, y + 8, 4, 4, 0xFFFFFF);
        gfx_fill(s, x + 14, y + 14, 4, 10, 0xFFFFFF);
        gfx_fill(s, x + 12, y + 23, 8, 2, 0xFFFFFF);
        break;
    }
}

static uint32_t mix(uint32_t a, uint32_t b, int k, int n)    /* a..b, k/n of the way */
{
    int r = (int)(a >> 16 & 255) + ((int)(b >> 16 & 255) - (int)(a >> 16 & 255)) * k / n;
    int g = (int)(a >> 8 & 255) + ((int)(b >> 8 & 255) - (int)(a >> 8 & 255)) * k / n;
    int bl = (int)(a & 255) + ((int)(b & 255) - (int)(a & 255)) * k / n;
    return (uint32_t)(r << 16 | g << 8 | bl);
}

static uint32_t shade(uint32_t c, int pct)          /* pct < 100 darker, > 100 lighter */
{
    if (pct <= 100) return mix(0, c, pct, 100);
    return mix(c, 0xFFFFFF, pct - 100, 100);
}

static void paint_background(void)
{
    uint32_t c = g_set.wall_color;
    if (g_set.wall_style == WALL_PICTURE && g_set.wall_picture[0]) {
        void *data;
        uint32_t size;
        surface_t pic = { 0 };
        const char *why;
        if (fs_read(g_set.wall_picture, &data, &size) == 0) {
            bmp_decode(data, size, &pic, &why);
            kfree(data);
        }
        if (pic.px) {
            /* fill the screen, keeping the picture's shape (crop what overflows) */
            int sx = sw * 256 / pic.w, sy = sh * 256 / pic.h;
            int sc = sx > sy ? sx : sy;
            if (sc < 1) sc = 1;
            int dw = pic.w * sc / 256, dh = pic.h * sc / 256;
            int ox = (dw - sw) / 2, oy = (dh - sh) / 2;
            for (int y = 0; y < sh; y++) {
                int py = (y + oy) * 256 / sc;
                if (py >= pic.h) py = pic.h - 1;
                uint32_t *row = backdrop.px + y * backdrop.stride;
                const uint32_t *src = pic.px + py * pic.stride;
                for (int x = 0; x < sw; x++) {
                    int px = (x + ox) * 256 / sc;
                    row[x] = src[px < pic.w ? px : pic.w - 1];
                }
            }
            gfx_free(&pic);
            return;
        }
    }
    switch (g_set.wall_style) {
    case WALL_SOLID:
        gfx_fill(&backdrop, 0, 0, sw, sh, c);
        break;
    case WALL_CHECKS: {
        uint32_t a = shade(c, 112), b = shade(c, 92);
        for (int y = 0; y < sh; y++)
            for (int x = 0; x < sw; x += 16)
                gfx_hline(&backdrop, x, y, 16, ((x / 16 + y / 16) & 1) ? a : b);
        break;
    }
    default:
        for (int y = 0; y < sh; y++)
            gfx_hline(&backdrop, 0, y, sw, mix(shade(c, 110), shade(c, 62), y, sh));
        break;
    }
}

static void draw_icons(void)
{
    for (int i = 0; i < NICONS; i++) {
        rect_t r = icon_rect(i);
        icon_art(&wallpaper, icons[i].app, r.x + (r.w - 32) / 2, r.y + 2);
        const char *l = icons[i].label;
        int tw = (int)strlen(l) * 8;
        int tx = r.x + (r.w - tw) / 2, ty = r.y + 35;
        if (i == icon_sel) {
            gfx_fill(&wallpaper, tx - 3, ty - 1, tw + 6, 18, COL_NAVY);
            gfx_text(&wallpaper, tx, ty, l, 0xFFFFFF, 0, true);
        } else {
            gfx_text(&wallpaper, tx + 1, ty + 1, l, 0x101010, 0, true);
            gfx_text(&wallpaper, tx, ty, l, 0xFFFFFF, 0, true);
        }
    }
}

static void render_wallpaper(void)
{
    paint_background();
    gfx_blit(&wallpaper, 0, 0, &backdrop, 0, 0, sw, sh);
    draw_icons();
}

/* when only the selection moves, repaint just the icon area */
static void repaint_icons(void)
{
    rect_t a = icons_area();
    gfx_blit(&wallpaper, a.x, a.y, &backdrop, a.x, a.y, a.w, a.h);
    draw_icons();
}

static int icon_at(int x, int y)
{
    for (int i = 0; i < NICONS; i++)
        if (rect_has(icon_rect(i), x, y))
            return i;
    return -1;
}

static void select_icon(int i)
{
    if (icon_sel == i)
        return;
    icon_sel = i;
    repaint_icons();
    mark(icons_area());
}

/* ------------------------------------------------------------------ */
/* window frames                                                       */
/* ------------------------------------------------------------------ */
/* 1 = close, 2 = minimize, 3 = maximize (resizable windows only) */
static rect_t title_button(window_t *w, int which)
{
    int x = w->w - 24;
    if (which == 3) x = w->w - 42;
    if (which == 2) x = w->w - (w->resizable ? 60 : 42);
    rect_t r = { x, 7, 16, 14 };
    if (which == 3 && !w->resizable) r.w = 0;
    return r;
}

static int nbuttons(window_t *w) { return w->resizable ? 3 : 2; }

static void draw_frame(window_t *w)
{
    surface_t *s = &w->surf;
    bool active = (w == focused);
    gfx_fill(s, 0, 0, w->w, CLIENT_Y, COL_FACE);
    gfx_fill(s, 0, 0, BORDER, w->h, COL_FACE);
    gfx_fill(s, w->w - BORDER, 0, BORDER, w->h, COL_FACE);
    gfx_fill(s, 0, w->h - BORDER, w->w, BORDER, COL_FACE);
    gfx_bevel(s, 0, 0, w->w, w->h, true);

    if (active)
        gfx_gradient_h(s, BORDER, TITLE_Y, w->w - 2 * BORDER, TITLE_H, COL_NAVY, COL_SKY);
    else
        gfx_gradient_h(s, BORDER, TITLE_Y, w->w - 2 * BORDER, TITLE_H, 0x7A7874, 0xB4B1AC);
    gfx_logo(s, 9, 11, active ? COL_ACCENT : 0xDDDAD4, 1);

    char t[48];
    int maxc = (w->w - 28 - 10 - 18 * nbuttons(w)) / 8;
    if (maxc < 0) maxc = 0;
    if (maxc > 47) maxc = 47;
    strncpy(t, w->title, (size_t)maxc);
    t[maxc] = 0;
    gfx_text_bold(s, 28, 6, t, active ? 0xFFFFFF : 0xE8E6E2);

    for (int b = 1; b <= nbuttons(w); b++) {
        rect_t r = title_button(w, b);
        bool down = drag_mode == DRAG_BUTTON && drag_win == w && pressed_btn == b && btn_hover;
        gfx_fill(s, r.x, r.y, r.w, r.h, COL_FACE);
        gfx_bevel(s, r.x, r.y, r.w, r.h, !down);
        int o = down ? 1 : 0, bx = r.x + o, by = r.y + o;
        if (b == 1) {
            for (int i = 0; i < 6; i++) {
                gfx_fill(s, bx + 5 + i, by + 4 + i, 2, 1, COL_DARK);
                gfx_fill(s, bx + 10 - i, by + 4 + i, 2, 1, COL_DARK);
            }
        } else if (b == 2) {
            gfx_fill(s, bx + 4, by + 9, 7, 2, COL_DARK);
        } else if (!w->maximized) {
            gfx_fill(s, bx + 3, by + 2, 9, 2, COL_DARK);          /* one big box */
            gfx_vline(s, bx + 3, by + 2, 9, COL_DARK);
            gfx_vline(s, bx + 11, by + 2, 9, COL_DARK);
            gfx_hline(s, bx + 3, by + 10, 9, COL_DARK);
        } else {
            gfx_fill(s, bx + 5, by + 1, 7, 2, COL_DARK);          /* two boxes: restore */
            gfx_vline(s, bx + 11, by + 1, 6, COL_DARK);
            gfx_hline(s, bx + 9, by + 6, 3, COL_DARK);
            gfx_vline(s, bx + 5, by + 1, 3, COL_DARK);
            gfx_fill(s, bx + 2, by + 4, 7, 2, COL_DARK);
            gfx_vline(s, bx + 2, by + 4, 7, COL_DARK);
            gfx_vline(s, bx + 8, by + 4, 7, COL_DARK);
            gfx_hline(s, bx + 2, by + 10, 7, COL_DARK);
        }
    }
}

static void redraw_frame(window_t *w)
{
    draw_frame(w);
    if (!w->minimized) {
        rect_t r = { w->x, w->y, w->w, CLIENT_Y };
        mark(r);
    }
}

/* ------------------------------------------------------------------ */
/* taskbar and Start menu                                              */
/* ------------------------------------------------------------------ */
static rect_t start_rect(void) { rect_t r = { 3, sh - TASKBAR_H + 4, 92, 23 }; return r; }
static rect_t clock_rect(void) { rect_t r = { sw - 78, sh - TASKBAR_H + 4, 74, 23 }; return r; }

static rect_t task_rect(int i)
{
    int avail = sw - 100 - 84;
    int bw = nwin ? avail / nwin - 4 : 0;
    if (bw > 160) bw = 160;
    rect_t r = { 100 + i * (bw + 4), sh - TASKBAR_H + 4, bw, 23 };
    return r;
}

static void render_taskbar(void)
{
    surface_t *s = &taskbar;
    int oy = sh - TASKBAR_H;                       /* rects are in screen coords */
    gfx_fill(s, 0, 0, sw, TASKBAR_H, COL_FACE);
    gfx_hline(s, 0, 0, sw, COL_FACE_HI);
    gfx_hline(s, 0, 1, sw, COL_LIGHT);

    rect_t r = start_rect();
    gfx_fill(s, r.x, r.y - oy, r.w, r.h, menu_open ? 0xD6D3CE : COL_FACE);
    gfx_bevel(s, r.x, r.y - oy, r.w, r.h, !menu_open);
    int o = menu_open ? 1 : 0;
    gfx_logo(s, r.x + 7 + o, r.y - oy + 8 + o, COL_ACCENT, 1);
    gfx_text_bold(s, r.x + 25 + o, r.y - oy + 4 + o, "Kestrel", COL_DARK);

    for (int i = 0; i < nwin; i++) {
        window_t *w = tasks[i];
        rect_t b = task_rect(i);
        if (b.w < 24)
            continue;
        bool down = (w == focused && !w->minimized);
        gfx_fill(s, b.x, b.y - oy, b.w, b.h, down ? 0xD6D3CE : COL_FACE);
        gfx_bevel(s, b.x, b.y - oy, b.w, b.h, !down);
        gfx_logo(s, b.x + 6, b.y - oy + 8, down ? COL_NAVY : COL_SHADOW, 1);
        char t[32];
        int maxc = (b.w - 28) / 8;
        if (maxc > 31) maxc = 31;
        if (maxc < 0) maxc = 0;
        strncpy(t, w->title, (size_t)maxc);
        t[maxc] = 0;
        if (down) gfx_text_bold(s, b.x + 24, b.y - oy + 4, t, COL_DARK);
        else gfx_text(s, b.x + 24, b.y - oy + 4, t, COL_DARK, 0, true);
    }

    struct rtc_time tm;
    rtc_read(&tm);
    clock_minute = g_set.clock_seconds ? tm.second : tm.minute;
    char buf[16];
    int h12 = tm.hour % 12;
    if (h12 == 0) h12 = 12;
    if (g_set.clock24 && g_set.clock_seconds)
        ksnprintf(buf, sizeof buf, "%02d:%02d:%02d", tm.hour, tm.minute, tm.second);
    else if (g_set.clock24)
        ksnprintf(buf, sizeof buf, "%02d:%02d", tm.hour, tm.minute);
    else if (g_set.clock_seconds)
        ksnprintf(buf, sizeof buf, "%d:%02d:%02d%s", h12, tm.minute, tm.second, tm.hour < 12 ? "a" : "p");
    else
        ksnprintf(buf, sizeof buf, "%d:%02d %s", h12, tm.minute, tm.hour < 12 ? "AM" : "PM");
    rect_t c = clock_rect();
    gfx_bevel(s, c.x, c.y - oy, c.w, c.h, false);
    int tw = (int)strlen(buf) * 8;
    gfx_text(s, c.x + (c.w - tw) / 2, c.y - oy + 4, buf, COL_DARK, 0, true);

    rect_t whole = { 0, oy, sw, TASKBAR_H };
    mark(whole);
}

enum { ACT_SEP = -1, ACT_RESTART = -2, ACT_SHUTDOWN = -3 };
static const struct { const char *label; int act; } menu_items[] = {
    { "Terminal", APP_TERMINAL },
    { "Files", APP_FILES },
    { "Notepad", APP_NOTEPAD },
    { "Sketch", APP_SKETCH },
    { "Calculator", APP_CALC },
    { "Solitaire", APP_SOLITAIRE },
    { "Web Browser", APP_WEB },
    { "Media Player", APP_MEDIA },
    { "Programs", APP_PROGRAMS },
    { "JavaScript", APP_JS },
    { "", ACT_SEP },
    { "Settings", APP_SETTINGS },
    { "About Kestrel", APP_ABOUT },
    { "", ACT_SEP },
    { "Restart", ACT_RESTART },
    { "Shut Down", ACT_SHUTDOWN },
};
#define NMENU ((int)(sizeof menu_items / sizeof menu_items[0]))
#define MENU_W 184
#define MENU_HEAD 30
#define ITEM_H 24

static int item_y(int i)
{
    int y = MENU_HEAD + 3;
    for (int k = 0; k < i; k++)
        y += menu_items[k].act == ACT_SEP ? 8 : ITEM_H;
    return y;
}

static void render_menu(void)
{
    surface_t *s = &menu;
    gfx_fill(s, 0, 0, s->w, s->h, COL_FACE);
    gfx_bevel(s, 0, 0, s->w, s->h, true);
    gfx_gradient_h(s, 3, 3, s->w - 6, MENU_HEAD - 4, COL_NAVY, COL_SKY);
    gfx_logo(s, 10, 12, COL_ACCENT, 1);
    gfx_text_bold(s, 30, 8, "Kestrel " OS_VERSION, 0xFFFFFF);
    for (int i = 0; i < NMENU; i++) {
        int y = item_y(i);
        if (menu_items[i].act == ACT_SEP) {
            gfx_hline(s, 6, y + 3, s->w - 12, COL_SHADOW);
            gfx_hline(s, 6, y + 4, s->w - 12, COL_LIGHT);
            continue;
        }
        bool hot = (i == menu_hover);
        if (hot)
            gfx_fill(s, 3, y, s->w - 6, ITEM_H, COL_NAVY);
        gfx_text(s, 16, y + 4, menu_items[i].label, hot ? 0xFFFFFF : COL_DARK, 0, true);
    }
    rect_t r = { menu_x, menu_y, s->w, s->h };
    mark(r);
}

static int menu_hit(int x, int y)
{
    if (!menu_open)
        return -1;
    int lx = x - menu_x, ly = y - menu_y;
    if (lx < 3 || lx >= menu.w - 3)
        return -1;
    for (int i = 0; i < NMENU; i++) {
        int iy = item_y(i), ih = menu_items[i].act == ACT_SEP ? 8 : ITEM_H;
        if (ly >= iy && ly < iy + ih)
            return menu_items[i].act == ACT_SEP ? -1 : i;
    }
    return -1;
}

static void set_menu(bool open)
{
    if (menu_open == open)
        return;
    rect_t r = { menu_x, menu_y, menu.w, menu.h };
    menu_open = open;
    menu_hover = -1;
    if (open) render_menu(); else mark(r);
    render_taskbar();
}

static void menu_action(int i)
{
    switch (menu_items[i].act) {
    case ACT_RESTART: sound_farewell(); reboot();
    case ACT_SHUTDOWN: shutdown_screen();
    default: wm_launch(menu_items[i].act); break;
    }
}

/* ------------------------------------------------------------------ */
/* windows                                                             */
/* ------------------------------------------------------------------ */
int wm_window_count(void) { return nwin; }
window_t *wm_window_at_index(int i) { return (i >= 0 && i < nwin) ? tasks[i] : NULL; }
bool wm_is_focused(window_t *w) { return w == focused; }

static void top_visible_focus(void)
{
    window_t *old = focused;
    focused = NULL;
    for (int i = nwin - 1; i >= 0; i--) {
        if (!zorder[i]->minimized && !zorder[i]->closing) {
            focused = zorder[i];
            break;
        }
    }
    if (old && old != focused && !old->closing) redraw_frame(old);
    if (focused && focused != old) redraw_frame(focused);
    render_taskbar();
}

void wm_focus(window_t *w)
{
    if (!w || w->closing)
        return;
    int i = 0;
    while (i < nwin && zorder[i] != w) i++;
    if (i == nwin)
        return;
    bool was_min = w->minimized;
    w->minimized = false;
    for (; i < nwin - 1; i++)
        zorder[i] = zorder[i + 1];
    zorder[nwin - 1] = w;
    window_t *old = focused;
    focused = w;
    if (old && old != w && !old->closing) redraw_frame(old);
    draw_frame(w);
    mark(win_rect(w));
    if (was_min || old != w) render_taskbar();
}

window_t *wm_create(const char *title, int cw, int ch)
{
    static int cascade;
    static uint32_t next_id = 1;
    if (nwin >= MAXWIN)
        return NULL;
    window_t *w = kzalloc(sizeof *w);
    if (!w)
        return NULL;
    w->w = cw + 2 * BORDER;
    w->h = ch + CLIENT_Y + BORDER;
    w->surf = gfx_alloc(w->w, w->h);
    if (!w->surf.px) {
        kfree(w);
        return NULL;
    }
    w->client = gfx_sub(&w->surf, BORDER, CLIENT_Y, cw, ch);
    gfx_fill(&w->client, 0, 0, cw, ch, COL_FACE);
    strncpy(w->title, title, sizeof w->title - 1);
    w->id = next_id++;

    int step = cascade++ % 8;
    w->x = 96 + step * 26;
    w->y = 20 + step * 24;
    if (w->x + w->w > sw) w->x = sw - w->w > 0 ? sw - w->w : 0;
    if (w->y + w->h > sh - TASKBAR_H) w->y = sh - TASKBAR_H - w->h > 0 ? sh - TASKBAR_H - w->h : 0;

    zorder[nwin] = w;
    tasks[nwin] = w;
    nwin++;
    wm_focus(w);
    render_taskbar();
    return w;
}

void wm_close(window_t *w)
{
    if (!w || w->closing)
        return;
    w->closing = true;                 /* freed after the current event */
    mark(win_rect(w));
    if (drag_win == w && drag_mode == DRAG_RESIZE)
        mark_outline(rz_now);
    if (drag_win == w) {
        drag_win = NULL;
        drag_mode = DRAG_NONE;
    }
    if (focused == w)
        top_visible_focus();
}

static void reap(void)
{
    for (int i = 0; i < nwin; i++) {
        window_t *w = zorder[i];
        if (!w->closing)
            continue;
        if (w->on_close)
            w->on_close(w);
        for (int k = i; k < nwin - 1; k++) zorder[k] = zorder[k + 1];
        int t = 0;
        while (t < nwin && tasks[t] != w) t++;
        for (; t < nwin - 1; t++) tasks[t] = tasks[t + 1];
        nwin--;
        gfx_free(&w->surf);
        kfree(w);
        i--;
        render_taskbar();
    }
}

static void minimize(window_t *w)
{
    w->minimized = true;
    mark(win_rect(w));
    if (focused == w)
        top_visible_focus();
    else
        render_taskbar();
}

static window_t *window_at(int x, int y)
{
    for (int i = nwin - 1; i >= 0; i--) {
        window_t *w = zorder[i];
        if (!w->minimized && !w->closing && rect_has(win_rect(w), x, y))
            return w;
    }
    return NULL;
}

void wm_launch(int app)
{
    switch (app) {
    case APP_TERMINAL: term_open(true); break;
    case APP_FILES: files_open("/"); break;
    case APP_NOTEPAD: notepad_open(NULL); break;
    case APP_SKETCH: sketch_open(NULL); break;
    case APP_PROGRAMS: files_open("/Programs"); break;
    case APP_ABOUT: about_open(); break;
    case APP_SETTINGS: settings_open(); break;
    case APP_CALC: wm_launch_program("/Programs/calc.elf"); break;
    case APP_SOLITAIRE: wm_launch_program("/Programs/solitaire.elf"); break;
    case APP_WEB: web_open(NULL); break;
    case APP_MEDIA: media_open(NULL); break;
    case APP_JS: {                         /* a terminal with the JavaScript prompt */
        term_t *t = term_open(true);
        if (t) shell_type(t, "js");
        break;
    }
    }
}

void wm_launch_program(const char *path)
{
    char *argv[1] = { (char *)path };
    const char *why = NULL;
    if (proc_spawn(path, 1, argv, NULL, &why) < 0) {
        char m[200];
        ksnprintf(m, sizeof m, "Couldn't start %s: %s.", path, why ? why : "unknown error");
        dialog_alert("Kestrel", m);
    }
}

window_t *wm_find(uint32_t id)
{
    for (int i = 0; i < nwin; i++)
        if (zorder[i]->id == id && !zorder[i]->closing)
            return zorder[i];
    return NULL;
}

void wm_move(window_t *w, int x, int y)
{
    if (!w->minimized && !w->closing) mark(win_rect(w));
    w->x = x;
    w->y = y;
    if (!w->minimized && !w->closing) mark(win_rect(w));
}

void wm_center(window_t *w)
{
    int x = (sw - w->w) / 2, y = (sh - TASKBAR_H - w->h) / 2;
    wm_move(w, x < 0 ? 0 : x, y < 0 ? 0 : y);
}

void wm_set_title(window_t *w, const char *title)
{
    strncpy(w->title, title, sizeof w->title - 1);
    w->title[sizeof w->title - 1] = 0;
    redraw_frame(w);
    render_taskbar();
}

const surface_t *wm_backdrop(void) { return &backdrop; }

void wm_set_resizable(window_t *w, int min_cw, int min_ch)
{
    w->resizable = true;
    w->min_cw = min_cw;
    w->min_ch = min_ch;
    redraw_frame(w);
}

static int max_cw(void) { return sw - 2 * BORDER; }
static int max_ch(void) { return sh - TASKBAR_H - CLIENT_Y - BORDER; }

void wm_resize(window_t *w, int cw, int ch)
{
    if (cw < w->min_cw) cw = w->min_cw;
    if (ch < w->min_ch) ch = w->min_ch;
    if (cw > max_cw()) cw = max_cw();
    if (ch > max_ch()) ch = max_ch();
    if (cw == w->client.w && ch == w->client.h)
        return;
    surface_t ns = gfx_alloc(cw + 2 * BORDER, ch + CLIENT_Y + BORDER);
    if (!ns.px)
        return;                        /* not enough memory: keep the old size */
    if (!w->minimized && !w->closing) mark(win_rect(w));
    surface_t old = w->surf, old_client = w->client;
    w->surf = ns;
    w->w = ns.w;
    w->h = ns.h;
    w->client = gfx_sub(&w->surf, BORDER, CLIENT_Y, cw, ch);
    gfx_fill(&w->client, 0, 0, cw, ch, COL_FACE);
    draw_frame(w);
    if (w->on_resize)
        w->on_resize(w, &old_client);
    gfx_free(&old);
    if (!w->minimized && !w->closing) mark(win_rect(w));
}

static void toggle_maximize(window_t *w)
{
    if (!w->resizable)
        return;
    if (!w->maximized) {
        w->rx = w->x; w->ry = w->y;
        w->rw = w->client.w; w->rh = w->client.h;
        w->maximized = true;
        wm_move(w, 0, 0);
        wm_resize(w, max_cw(), max_ch());
    } else {
        w->maximized = false;
        wm_resize(w, w->rw, w->rh);
        wm_move(w, w->rx, w->ry);
    }
    redraw_frame(w);
}

/* which edges of a resizable window are under (lx, ly), window coordinates */
static int resize_zone(window_t *w, int lx, int ly)
{
    if (!w->resizable || w->maximized)
        return 0;
    if (lx >= w->w - 16 && ly >= w->h - 16)
        return RZ_RIGHT | RZ_BOTTOM;               /* the grip: easy to hit with a finger */
    int z = 0;
    if (lx < BORDER + 1) z |= RZ_LEFT;
    if (lx >= w->w - BORDER - 1) z |= RZ_RIGHT;
    if (ly < 3) z |= RZ_TOP;
    if (ly >= w->h - BORDER - 1) z |= RZ_BOTTOM;
    return z;
}

static void mark_outline(rect_t r)
{
    rect_t e[4] = {
        { r.x, r.y, r.w, 3 }, { r.x, r.y + r.h - 3, r.w, 3 },
        { r.x, r.y, 3, r.h }, { r.x + r.w - 3, r.y, 3, r.h },
    };
    for (int i = 0; i < 4; i++) mark(e[i]);
}

static void resize_track(void)
{
    window_t *w = drag_win;
    int dx = mx - rz_mx, dy = my - rz_my;
    rect_t r = rz_start;
    int minw = w->min_cw + 2 * BORDER, minh = w->min_ch + CLIENT_Y + BORDER;
    int maxw = sw, maxh = sh - TASKBAR_H;
    if (rz_edges & RZ_RIGHT) r.w += dx;
    if (rz_edges & RZ_BOTTOM) r.h += dy;
    if (rz_edges & RZ_LEFT) { r.x += dx; r.w -= dx; }
    if (rz_edges & RZ_TOP) { r.y += dy; r.h -= dy; }
    if (r.w < minw) { if (rz_edges & RZ_LEFT) r.x -= minw - r.w; r.w = minw; }
    if (r.h < minh) { if (rz_edges & RZ_TOP) r.y -= minh - r.h; r.h = minh; }
    if (r.w > maxw) { if (rz_edges & RZ_LEFT) r.x += r.w - maxw; r.w = maxw; }
    if (r.h > maxh) { if (rz_edges & RZ_TOP) r.y += r.h - maxh; r.h = maxh; }
    if (r.y < 0) { r.h += r.y; r.y = 0; }
    if (r.x == rz_now.x && r.y == rz_now.y && r.w == rz_now.w && r.h == rz_now.h)
        return;
    mark_outline(rz_now);
    rz_now = r;
    mark_outline(rz_now);
}

static void draw_outline(surface_t *scr, rect_t clip)
{
    rect_t r = rz_now;
    for (int t = 0; t < 3; t++) {
        rect_t e[4] = {
            { r.x, r.y + t, r.w, 1 }, { r.x, r.y + r.h - 1 - t, r.w, 1 },
            { r.x + t, r.y, 1, r.h }, { r.x + r.w - 1 - t, r.y, 1, r.h },
        };
        for (int i = 0; i < 4; i++) {
            rect_t ir;
            if (!rect_intersect(e[i], clip, &ir))
                continue;
            for (int y = ir.y; y < ir.y + ir.h; y++)
                for (int x = ir.x; x < ir.x + ir.w; x++)
                    if ((x + y) & 1)
                        scr->px[y * scr->stride + x] ^= 0xFFFFFF;
        }
    }
}

static void draw_grip(surface_t *scr, window_t *w, rect_t clip)
{
    int x0 = w->x + w->w - BORDER - 13, y0 = w->y + w->h - BORDER - 13;
    for (int i = 0; i < 3; i++) {
        for (int k = 0; k < 12 - i * 4; k++) {
            int px = x0 + i * 4 + k + 1, py = y0 + 12 - k;
            uint32_t c = (k & 1) ? COL_SHADOW : COL_LIGHT;
            if (px >= clip.x && px < clip.x + clip.w && py >= clip.y && py < clip.y + clip.h)
                scr->px[py * scr->stride + px] = c;
            if (px + 1 >= clip.x && px + 1 < clip.x + clip.w && py >= clip.y && py < clip.y + clip.h)
                scr->px[py * scr->stride + px + 1] = COL_SHADOW;
        }
    }
}

void wm_settings_changed(void)
{
    settings_apply_theme();
    render_wallpaper();
    for (int i = 0; i < nwin; i++)
        if (!zorder[i]->closing) draw_frame(zorder[i]);
    render_taskbar();
    if (menu_open) render_menu();
    wm_screen_lost();
}

/* ------------------------------------------------------------------ */
/* input                                                               */
/* ------------------------------------------------------------------ */
static void client_event(window_t *w, int ev)
{
    if (w && w->on_mouse && !w->closing)
        w->on_mouse(w, mx - w->x - BORDER, my - w->y - CLIENT_Y, ev, mbtn);
}

static void mouse_down(void)
{
    if (menu_open) {
        if (menu_hit(mx, my) >= 0) {
            drag_mode = DRAG_MENU;
            return;
        }
        set_menu(false);               /* a click elsewhere just closes the menu */
        return;
    }

    if (my >= sh - TASKBAR_H) {
        if (rect_has(start_rect(), mx, my)) {
            set_menu(true);
            return;
        }
        for (int i = 0; i < nwin; i++) {
            if (rect_has(task_rect(i), mx, my)) {
                window_t *w = tasks[i];
                if (w == focused && !w->minimized) minimize(w);
                else wm_focus(w);
                return;
            }
        }
        return;
    }

    window_t *w = window_at(mx, my);
    if (w) {
        if (w != focused || zorder[nwin - 1] != w)
            wm_focus(w);
        int lx = mx - w->x, ly = my - w->y;
        int z = resize_zone(w, lx, ly);
        if (z) {
            drag_mode = DRAG_RESIZE;
            drag_win = w;
            rz_edges = z;
            rz_mx = mx;
            rz_my = my;
            rz_start = rz_now = win_rect(w);
            mark_outline(rz_now);
            return;
        }
        for (int b = 1; b <= nbuttons(w); b++) {
            if (rect_has(title_button(w, b), lx, ly)) {
                drag_mode = DRAG_BUTTON;
                drag_win = w;
                pressed_btn = b;
                btn_hover = true;
                redraw_frame(w);
                return;
            }
        }
        if (ly < CLIENT_Y) {
            uint32_t now = timer_ms();
            if (w->resizable && title_click_id == w->id && now - title_click_ms < (uint32_t)g_set.dbl_ms) {
                title_click_id = 0;
                toggle_maximize(w);    /* double-click the title bar */
                return;
            }
            title_click_id = w->id;
            title_click_ms = now;
            if (w->maximized)
                return;                /* maximized windows stay put */
            drag_mode = DRAG_MOVE;
            drag_win = w;
            drag_dx = lx;
            drag_dy = ly;
            return;
        }
        drag_mode = DRAG_CLIENT;
        drag_win = w;
        client_event(w, MOUSE_DOWN);
        {
            static uint32_t last_ms, last_id;
            static int lx0, ly0;
            uint32_t now = timer_ms();
            int ddx = mx - lx0, ddy = my - ly0;
            if (w->id == last_id && now - last_ms < (uint32_t)g_set.dbl_ms && ddx * ddx + ddy * ddy < 144) {
                client_event(w, MOUSE_DBL);
                last_id = 0;
            } else {
                last_id = w->id;
                last_ms = now;
                lx0 = mx;
                ly0 = my;
            }
        }
        return;
    }

    /* desktop: single click selects an icon, double click opens it */
    int ic = icon_at(mx, my);
    uint32_t now = timer_ms();
    int ddx = mx - last_cx, ddy = my - last_cy;
    if (ic >= 0 && ic == last_icon && now - last_click_ms < (uint32_t)g_set.dbl_ms && ddx * ddx + ddy * ddy < 144) {
        last_icon = -1;
        select_icon(ic);
        wm_launch(icons[ic].app);
        return;
    }
    last_icon = ic;
    last_click_ms = now;
    last_cx = mx;
    last_cy = my;
    select_icon(ic);
}

static void mouse_move(void)
{
    if (menu_open) {
        int h = menu_hit(mx, my);
        if (h != menu_hover) {
            menu_hover = h;
            render_menu();
        }
    }
    window_t *w = drag_win;
    switch (drag_mode) {
    case DRAG_MOVE: {
        int nx = mx - drag_dx, ny = my - drag_dy;
        if (ny < 0) ny = 0;
        if (ny > sh - TASKBAR_H - 24) ny = sh - TASKBAR_H - 24;
        if (nx < 60 - w->w) nx = 60 - w->w;
        if (nx > sw - 60) nx = sw - 60;
        if (nx != w->x || ny != w->y) {
            mark(win_rect(w));
            w->x = nx;
            w->y = ny;
            mark(win_rect(w));
        }
        break;
    }
    case DRAG_CLIENT:
        client_event(w, MOUSE_MOVE);
        break;
    case DRAG_NONE: {
        /* programs also hear about the mouse passing over their focused window */
        window_t *h = window_at(mx, my);
        if (h && h == focused && h->hover_moves && !h->minimized) {
            int lx = mx - h->x - BORDER, ly = my - h->y - CLIENT_Y;
            if (lx >= 0 && ly >= 0 && lx < h->client.w && ly < h->client.h)
                client_event(h, MOUSE_MOVE);
        }
        break;
    }
    case DRAG_RESIZE:
        resize_track();
        break;
    case DRAG_BUTTON: {
        bool h = rect_has(title_button(w, pressed_btn), mx - w->x, my - w->y);
        if (h != btn_hover) {
            btn_hover = h;
            redraw_frame(w);
        }
        break;
    }
    }
}

static void mouse_up(void)
{
    window_t *w = drag_win;
    int mode = drag_mode;
    drag_mode = DRAG_NONE;
    drag_win = NULL;
    switch (mode) {
    case DRAG_MENU: {
        int i = menu_hit(mx, my);
        set_menu(false);
        if (i >= 0)
            menu_action(i);
        break;
    }
    case DRAG_CLIENT:
        client_event(w, MOUSE_UP);
        break;
    case DRAG_BUTTON: {
        bool hit = btn_hover;
        redraw_frame(w);
        if (hit && pressed_btn == 1) wm_close(w);
        else if (hit && pressed_btn == 2) minimize(w);
        else if (hit && pressed_btn == 3) toggle_maximize(w);
        break;
    }
    case DRAG_RESIZE: {
        mark_outline(rz_now);
        rect_t r = rz_now;
        if (r.w != w->w || r.h != w->h) {
            wm_move(w, r.x, r.y);
            wm_resize(w, r.w - 2 * BORDER, r.h - CLIENT_Y - BORDER);
        } else if (r.x != w->x || r.y != w->y) {
            wm_move(w, r.x, r.y);
        }
        break;
    }
    }
}

static void handle_mouse(const struct mouse_event *ev)
{
    int ox = mx, oy = my;
    if (ev->absolute) {
        mx = (int)((uint32_t)ev->x * (uint32_t)sw / 65536u);
        my = (int)((uint32_t)ev->y * (uint32_t)sh / 65536u);
    } else {
        /* Pointer speed, in 1/256 pixel per count: the Settings speed (1..5), times
         * the screen size (bigger screens need more), times a gentle acceleration
         * from how fast the hand moves: counts per 10 ms, not per report, because
         * BIOS mouse emulation may send few reports carrying a lot of motion each.
         * Leftover fractions carry over. */
        static const int speed[] = { 160, 224, 288, 384, 512 };
        static int remx, remy;
        static uint32_t last_ms;
        uint32_t now = timer_ms();
        uint32_t dt = now - last_ms;
        last_ms = now;
        if (dt < 10) dt = 10;
        if (dt > 100) dt = 100;
        int sp = g_set.mouse_speed < 1 ? 3 : g_set.mouse_speed > 5 ? 5 : g_set.mouse_speed;
        int screen = sw > 1024 ? sw * 256 / 1024 : 256;
        int m = (ev->x < 0 ? -ev->x : ev->x) + (ev->y < 0 ? -ev->y : ev->y);
        int v = m * 10 / (int)dt;                      /* counts per 10 ms */
        int accel = 256 + (v > 4 ? (v - 4) * 24 : 0);
        if (accel > 640) accel = 640;
        int64_t gain = (int64_t)speed[sp - 1] * screen / 256 * accel / 256;   /* x256 */
        int64_t fx = (int64_t)ev->x * gain + remx, fy = (int64_t)ev->y * gain + remy;
        int dx = (int)(fx / 256), dy = (int)(fy / 256);
        remx = (int)(fx - (int64_t)dx * 256);
        remy = (int)(fy - (int64_t)dy * 256);
        mx += dx;
        my += dy;
    }
    if (mx < 0) mx = 0;
    if (my < 0) my = 0;
    if (mx >= sw) mx = sw - 1;
    if (my >= sh) my = sh - 1;
    bool moved = (mx != ox || my != oy);
    if (moved) {
        rect_t old = { ox, oy, 12, 19 };
        mark(old);
        mark(cursor_rect());
        mouse_move();
    }
    uint8_t pressed = ev->buttons & ~mbtn, released = mbtn & ~ev->buttons;
    mbtn = ev->buttons;
    if (pressed & MB_LEFT) mouse_down();
    if (released & MB_LEFT) mouse_up();
}

static void handle_key(int k)
{
    if (menu_open) {
        if (k == 27) {
            set_menu(false);
        } else if (k == KEY_UP || k == KEY_DOWN) {
            int i = menu_hover;
            do {
                i = (k == KEY_DOWN) ? (i + 1) % NMENU : (i <= 0 ? NMENU - 1 : i - 1);
            } while (menu_items[i].act == ACT_SEP);
            menu_hover = i;
            render_menu();
        } else if (k == '\n' && menu_hover >= 0) {
            int i = menu_hover;
            set_menu(false);
            menu_action(i);
        }
        return;
    }
    if (k == KEY_F1) {                 /* F1 opens the Start menu from the keyboard */
        set_menu(true);
        return;
    }
    if (focused && focused->on_key && !focused->closing)
        focused->on_key(focused, k);
}

/* ------------------------------------------------------------------ */
/* painting and the main loop                                          */
/* ------------------------------------------------------------------ */
static void compose(rect_t r)
{
    surface_t *scr = fb_screen();
    gfx_blit(scr, r.x, r.y, &wallpaper, r.x, r.y, r.w, r.h);
    for (int i = 0; i < nwin; i++) {
        window_t *w = zorder[i];
        rect_t ir;
        if (w->minimized || w->closing || !rect_intersect(r, win_rect(w), &ir))
            continue;
        gfx_blit(scr, ir.x, ir.y, &w->surf, ir.x - w->x, ir.y - w->y, ir.w, ir.h);
        if (w->resizable && !w->maximized)
            draw_grip(scr, w, ir);
    }
    rect_t tr = { 0, sh - TASKBAR_H, sw, TASKBAR_H }, ir;
    if (rect_intersect(r, tr, &ir))
        gfx_blit(scr, ir.x, ir.y, &taskbar, ir.x, ir.y - tr.y, ir.w, ir.h);
    if (menu_open) {
        rect_t mr = { menu_x, menu_y, menu.w, menu.h };
        if (rect_intersect(r, mr, &ir))
            gfx_blit(scr, ir.x, ir.y, &menu, ir.x - menu_x, ir.y - menu_y, ir.w, ir.h);
    }
    if (drag_mode == DRAG_RESIZE)
        draw_outline(scr, r);
    if (rect_intersect(r, cursor_rect(), NULL))
        draw_cursor(scr, r);
    fb_flush(r.x, r.y, r.w, r.h);
}

void wm_present(void)
{
    reap();
    int n = ndirty;
    rect_t todo[MAXDIRTY];
    memcpy(todo, dirty, sizeof(rect_t) * (size_t)n);
    ndirty = 0;
    for (int i = 0; i < n; i++)
        compose(todo[i]);
}

void wm_init(void)
{
    sw = fb_width();
    sh = fb_height();
    mx = sw / 2;
    my = sh / 2;
    wallpaper = gfx_alloc(sw, sh);
    backdrop = gfx_alloc(sw, sh);
    taskbar = gfx_alloc(sw, TASKBAR_H);
    menu = gfx_alloc(MENU_W, item_y(NMENU) + 4);
    if (!wallpaper.px || !backdrop.px || !taskbar.px || !menu.px)
        panic("Not enough memory for the desktop");
    menu_x = 2;
    menu_y = sh - TASKBAR_H - menu.h + 1;
    settings_apply_theme();
    render_wallpaper();
    render_taskbar();
    wm_screen_lost();
    wm_present();
}

void wm_run(void)
{
    uint32_t last_tick = 0, last_clock = 0;
    for (;;) {
        bool busy = false;
        int k;
        while ((k = keyboard_get()) >= 0) {
            handle_key(k);
            busy = true;
        }
        mouse_poll();
        ps2_poll();
        struct mouse_event ev;
        while (mouse_get(&ev)) {
            handle_mouse(&ev);
            busy = true;
        }
        uint32_t now = timer_ms();
        if (now - last_tick >= 100) {
            last_tick = now;
            for (int i = 0; i < nwin; i++)
                if (zorder[i]->on_tick && !zorder[i]->closing)
                    zorder[i]->on_tick(zorder[i], now);
        }
        if (now - last_clock >= 1000) {
            last_clock = now;
            struct rtc_time tm;
            rtc_read(&tm);
            if ((g_set.clock_seconds ? tm.second : tm.minute) != clock_minute)
                render_taskbar();
        }
        net_poll();
        proc_reap();
        wm_present();
        sched_idle(busy);          /* let programs run, or sleep until something happens */
    }
}
