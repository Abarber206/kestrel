/* Kestrel OS - terminal windows
 * A grid of 8x16 character cells drawn into a window's client area.
 * kprintf() writes to g_term_out, the terminal running the current command. */
#include "kernel.h"

term_t *g_term_out;

#define TERM_BG 0x101418u

static void mark(term_t *t, int x, int y, int w, int h)
{
    if (t->dx1 <= t->dx0 || t->dy1 <= t->dy0) {
        t->dx0 = x; t->dy0 = y; t->dx1 = x + w; t->dy1 = y + h;
        return;
    }
    if (x < t->dx0) t->dx0 = x;
    if (y < t->dy0) t->dy0 = y;
    if (x + w > t->dx1) t->dx1 = x + w;
    if (y + h > t->dy1) t->dy1 = y + h;
}

void term_flush(term_t *t)
{
    if (t->dx1 > t->dx0 && t->dy1 > t->dy0)
        wm_invalidate_client(t->win, t->dx0 + 2, t->dy0 + 2, t->dx1 - t->dx0, t->dy1 - t->dy0);
    t->dx0 = t->dx1 = t->dy0 = t->dy1 = 0;
}

static void draw_cursor(term_t *t, bool on)
{
    int px = t->cx * 8, py = t->cy * 16;
    gfx_fill(&t->text, px, py + 13, 8, 2, on ? t->fg : t->bg);
    mark(t, px, py + 13, 8, 2);
    t->cur_vis = on;
}

static void scroll(term_t *t)
{
    int lines = (t->rows - 1) * 16;
    for (int r = 0; r < lines; r++)
        memmove(t->text.px + r * t->text.stride, t->text.px + (r + 16) * t->text.stride,
                (size_t)t->cols * 8 * 4);
    gfx_fill(&t->text, 0, lines, t->cols * 8, 16, t->bg);
    mark(t, 0, 0, t->cols * 8, t->rows * 16);
}

static void newline(term_t *t)
{
    t->cx = 0;
    if (++t->cy >= t->rows) {
        scroll(t);
        t->cy = t->rows - 1;
    }
}

static void glyph(term_t *t, char c)
{
    int px = t->cx * 8, py = t->cy * 16;
    gfx_char(&t->text, px, py, (unsigned char)c, t->fg, t->bg, false);
    mark(t, px, py, 8, 16);
    if (++t->cx >= t->cols)
        newline(t);
}

void term_putc(term_t *t, char c)
{
    if (!t || t->win->closing)
        return;
    if (t->cur_vis)
        draw_cursor(t, false);
    switch (c) {
    case '\n':
        newline(t);
        break;
    case '\r':
        t->cx = 0;
        break;
    case '\b':
        if (t->cx > 0) {
            t->cx--;
        } else if (t->cy > 0) {
            t->cy--;
            t->cx = t->cols - 1;
        } else {
            break;
        }
        gfx_fill(&t->text, t->cx * 8, t->cy * 16, 8, 16, t->bg);
        mark(t, t->cx * 8, t->cy * 16, 8, 16);
        break;
    case '\t':
        do { glyph(t, ' '); } while (t->cx % 4);
        break;
    default:
        glyph(t, c);
        break;
    }
    if (wm_is_focused(t->win))
        draw_cursor(t, true);
    t->last_blink = timer_ms();
}

void term_write(term_t *t, const char *s)
{
    if (!t)
        return;
    while (*s)
        term_putc(t, *s++);
    term_flush(t);
}

void term_clear(term_t *t)
{
    gfx_fill(&t->text, 0, 0, t->cols * 8, t->rows * 16, t->bg);
    mark(t, 0, 0, t->cols * 8, t->rows * 16);
    t->cx = t->cy = 0;
    draw_cursor(t, wm_is_focused(t->win));
    term_flush(t);
}

static void on_key(window_t *w, int k)
{
    term_t *t = w->app;
    if (t->job) {                      /* a command is still running: only Ctrl+C */
        if (k == 3) t->job(t, true);
        return;
    }
    if (t->fg_pid)
        proc_stdin_key(t, k);          /* a program is reading the keyboard */
    else if (t->has_shell)
        shell_key(t, k);
}

static void on_tick(window_t *w, uint32_t now)
{
    term_t *t = w->app;
    if (t->job) t->job(t, false);
    if (!wm_is_focused(w)) {
        if (t->cur_vis) {
            draw_cursor(t, false);
            term_flush(t);
        }
        return;
    }
    if (now - t->last_blink >= 500) {
        t->last_blink = now;
        draw_cursor(t, !t->cur_vis);
        term_flush(t);
    }
}

/* keep what's on screen: copy the old text, keeping the cursor's line visible */
static void on_resize(window_t *w, surface_t *old)
{
    term_t *t = w->app;
    int cols = (w->client.w - 4) / 8, rows = (w->client.h - 4) / 16;
    if (cols < 10) cols = 10;
    if (rows < 3) rows = 3;
    surface_t oldtext = gfx_sub(old, 2, 2, t->cols * 8, t->rows * 16);
    int skip = t->cy + 1 > rows ? t->cy + 1 - rows : 0;
    gfx_bevel(&w->client, 0, 0, w->client.w, w->client.h, false);
    t->text = gfx_sub(&w->client, 2, 2, cols * 8, rows * 16);
    gfx_fill(&t->text, 0, 0, cols * 8, rows * 16, t->bg);
    int cw = (cols < t->cols ? cols : t->cols) * 8;
    int ch = ((rows < t->rows - skip) ? rows : t->rows - skip) * 16;
    gfx_blit(&t->text, 0, 0, &oldtext, 0, skip * 16, cw, ch);
    t->cy -= skip;
    t->cols = cols;
    t->rows = rows;
    if (t->cx >= cols) t->cx = cols - 1;
    t->cur_vis = false;
    wm_invalidate_client(w, 0, 0, w->client.w, w->client.h);
}

static void on_close(window_t *w)
{
    term_t *t = w->app;
    if (t->job) t->job(t, true);
    proc_term_closed(t);
    if (g_term_out == t)
        g_term_out = NULL;
    for (int i = wm_window_count() - 1; i >= 0 && !g_term_out; i--) {
        window_t *o = wm_window_at_index(i);
        if (o != w && !o->closing && o->on_key == on_key)
            g_term_out = o->app;
    }
    kfree(t);
}

term_t *term_open(bool start_shell)
{
    int sw = fb_width(), sh = fb_height();
    int cols = (sw - 120) / 8, rows = (sh - 30 - 90) / 16;
    if (cols > 80) cols = 80;
    if (rows > 24) rows = 24;
    window_t *w = wm_create("Kestrel Terminal", cols * 8 + 4, rows * 16 + 4);
    if (!w)
        return NULL;
    term_t *t = kzalloc(sizeof *t);
    if (!t) {
        wm_close(w);
        return NULL;
    }
    t->win = w;
    t->cols = cols;
    t->rows = rows;
    t->fg = t->text_color = 0xD8D8D8;
    t->bg = TERM_BG;
    strcpy(t->cwd, "/");
    t->has_shell = start_shell;
    gfx_bevel(&w->client, 0, 0, w->client.w, w->client.h, false);
    t->text = gfx_sub(&w->client, 2, 2, cols * 8, rows * 16);
    gfx_fill(&t->text, 0, 0, cols * 8, rows * 16, t->bg);
    w->app = t;
    w->on_key = on_key;
    w->on_tick = on_tick;
    w->on_close = on_close;
    w->on_resize = on_resize;
    wm_set_resizable(w, 20 * 8 + 4, 4 * 16 + 4);
    wm_invalidate_client(w, 0, 0, w->client.w, w->client.h);
    g_term_out = t;
    if (start_shell)
        shell_start(t);
    return t;
}
