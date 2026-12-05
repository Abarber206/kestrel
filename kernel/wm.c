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
#include "kernel.h"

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
static surface_t wallpaper, taskbar, menu;

static int mx, my;                          /* cursor */
static uint8_t mbtn;

enum { DRAG_NONE, DRAG_MOVE, DRAG_CLIENT, DRAG_BUTTON, DRAG_MENU };
static int drag_mode, drag_dx, drag_dy, pressed_btn;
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
    { "Programs", APP_PROGRAMS },
    { "About", APP_ABOUT },
};
#define NICONS ((int)(sizeof icons / sizeof icons[0]))

static rect_t icon_rect(int i) { rect_t r = { 6, 8 + i * 68, 76, 62 }; return r; }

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
    case APP_ABOUT:
        gfx_disc(s, x + 16, y + 16, 13, 0x1F4E9C);
        gfx_disc(s, x + 15, y + 15, 11, 0x3A78D0);
        gfx_fill(s, x + 14, y + 8, 4, 4, 0xFFFFFF);
        gfx_fill(s, x + 14, y + 14, 4, 10, 0xFFFFFF);
        gfx_fill(s, x + 12, y + 23, 8, 2, 0xFFFFFF);
        break;
    }
}

static void render_wallpaper(void)
{
    for (int y = 0; y < sh; y++) {
        int k = y * 40 / sh;
        uint32_t c = (uint32_t)((0x1E + k / 3) << 16 | (0x6E - k / 2) << 8 | (0x73 - k / 2));
        gfx_hline(&wallpaper, 0, y, sw, c);
    }
    for (int i = 0; i < NICONS; i++) {
        rect_t r = icon_rect(i);
        icon_art(&wallpaper, icons[i].app, r.x + 22, r.y + 2);
        const char *l = icons[i].label;
        int tw = (int)strlen(l) * 8;
        int tx = r.x + (r.w - tw) / 2, ty = r.y + 36;
        if (i == icon_sel) {
            gfx_fill(&wallpaper, tx - 3, ty - 1, tw + 6, 18, COL_NAVY);
            gfx_text(&wallpaper, tx, ty, l, 0xFFFFFF, 0, true);
        } else {
            gfx_text(&wallpaper, tx + 1, ty + 1, l, 0x0B2A2C, 0, true);
            gfx_text(&wallpaper, tx, ty, l, 0xFFFFFF, 0, true);
        }
    }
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
    render_wallpaper();
    rect_t r = { 0, 0, 90, 8 + NICONS * 68 };
    mark(r);
}

/* ------------------------------------------------------------------ */
/* window frames                                                       */
/* ------------------------------------------------------------------ */
static rect_t title_button(window_t *w, int which)    /* 1 = close, 2 = minimize */
{
    rect_t r = { w->w - (which == 1 ? 24 : 42), 7, 16, 14 };
    return r;
}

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
    int maxc = (w->w - 28 - 52) / 8;
    if (maxc < 0) maxc = 0;
    if (maxc > 47) maxc = 47;
    strncpy(t, w->title, (size_t)maxc);
    t[maxc] = 0;
    gfx_text_bold(s, 28, 6, t, active ? 0xFFFFFF : 0xE8E6E2);

    for (int b = 1; b <= 2; b++) {
        rect_t r = title_button(w, b);
        bool down = drag_mode == DRAG_BUTTON && drag_win == w && pressed_btn == b && btn_hover;
        gfx_fill(s, r.x, r.y, r.w, r.h, COL_FACE);
        gfx_bevel(s, r.x, r.y, r.w, r.h, !down);
        int o = down ? 1 : 0;
        if (b == 1) {
            for (int i = 0; i < 6; i++) {
                gfx_fill(s, r.x + 5 + i + o, r.y + 4 + i + o, 2, 1, COL_DARK);
                gfx_fill(s, r.x + 10 - i + o, r.y + 4 + i + o, 2, 1, COL_DARK);
            }
        } else {
            gfx_fill(s, r.x + 4 + o, r.y + 9 + o, 7, 2, COL_DARK);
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
    clock_minute = tm.minute;
    char buf[16];
    int h12 = tm.hour % 12;
    if (h12 == 0) h12 = 12;
    ksnprintf(buf, sizeof buf, "%d:%02d %s", h12, tm.minute, tm.hour < 12 ? "AM" : "PM");
    rect_t c = clock_rect();
    gfx_bevel(s, c.x, c.y - oy, c.w, c.h, false);
    int tw = (int)strlen(buf) * 8;
    gfx_text(s, c.x + (c.w - tw) / 2, c.y - oy + 4, buf, COL_DARK, 0, true);

    rect_t whole = { 0, oy, sw, TASKBAR_H };
    mark(whole);
}

enum { ACT_TERM, ACT_FILES, ACT_NOTEPAD, ACT_SKETCH, ACT_PROGRAMS, ACT_ABOUT, ACT_SEP, ACT_RESTART, ACT_SHUTDOWN };
static const struct { const char *label; int act; } menu_items[] = {
    { "Terminal", ACT_TERM },
    { "Files", ACT_FILES },
    { "Notepad", ACT_NOTEPAD },
    { "Sketch", ACT_SKETCH },
    { "Programs", ACT_PROGRAMS },
    { "About Kestrel", ACT_ABOUT },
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
    case ACT_TERM: wm_launch(APP_TERMINAL); break;
    case ACT_FILES: wm_launch(APP_FILES); break;
    case ACT_NOTEPAD: wm_launch(APP_NOTEPAD); break;
    case ACT_SKETCH: wm_launch(APP_SKETCH); break;
    case ACT_PROGRAMS: wm_launch(APP_PROGRAMS); break;
    case ACT_ABOUT: wm_launch(APP_ABOUT); break;
    case ACT_RESTART: reboot();
    case ACT_SHUTDOWN: shutdown_screen();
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
        for (int b = 1; b <= 2; b++) {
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
            if (w->id == last_id && now - last_ms < 500 && ddx * ddx + ddy * ddy < 144) {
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
    if (ic >= 0 && ic == last_icon && now - last_click_ms < 500 && ddx * ddx + ddy * ddy < 144) {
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
        int dx = ev->x, dy = ev->y;
        if (dx > 6 || dx < -6) dx *= 2;           /* a little acceleration */
        if (dy > 6 || dy < -6) dy *= 2;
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
    }
    rect_t tr = { 0, sh - TASKBAR_H, sw, TASKBAR_H }, ir;
    if (rect_intersect(r, tr, &ir))
        gfx_blit(scr, ir.x, ir.y, &taskbar, ir.x, ir.y - tr.y, ir.w, ir.h);
    if (menu_open) {
        rect_t mr = { menu_x, menu_y, menu.w, menu.h };
        if (rect_intersect(r, mr, &ir))
            gfx_blit(scr, ir.x, ir.y, &menu, ir.x - menu_x, ir.y - menu_y, ir.w, ir.h);
    }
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
    taskbar = gfx_alloc(sw, TASKBAR_H);
    menu = gfx_alloc(MENU_W, item_y(NMENU) + 4);
    if (!wallpaper.px || !taskbar.px || !menu.px)
        panic("Not enough memory for the desktop");
    menu_x = 2;
    menu_y = sh - TASKBAR_H - menu.h + 1;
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
            if (tm.minute != clock_minute)
                render_taskbar();
        }
        proc_reap();
        wm_present();
        sched_idle(busy);          /* let programs run, or sleep until something happens */
    }
}
