/* Kestrel OS - Notepad: a plain text editor */
#include "kernel.h"

#define NP_MAX  (64 * 1024)
#define TB_H    32
#define STAT_H  22

struct notepad {
    window_t *w;
    char *buf;
    int len, cur;
    int top, left;                 /* first visible line and column */
    int want_col;
    char path[256];
    char pending[256];
    bool dirty, cur_on;
    uint32_t last_blink;
    int pressed;
    bool hover;
};

enum { NB_NEW = 1, NB_OPEN, NB_SAVE, NB_SAVEAS };

static rect_t nbutton(int b)
{
    static const int xs[] = { 0, 6, 64, 124, 184 }, ws[] = { 0, 54, 56, 56, 78 };
    rect_t r = { xs[b], 4, ws[b], 24 };
    return r;
}

static rect_t text_rect(struct notepad *n)
{
    rect_t r = { 4, TB_H + 2, n->w->client.w - 8, n->w->client.h - TB_H - STAT_H - 4 };
    return r;
}

static int ncols(struct notepad *n) { return (text_rect(n).w - 8) / 8; }
static int nrows(struct notepad *n) { return (text_rect(n).h - 6) / 16; }

static int line_of(struct notepad *n, int pos, int *col)
{
    int line = 0, start = 0;
    for (int i = 0; i < pos; i++)
        if (n->buf[i] == '\n') { line++; start = i + 1; }
    if (col) *col = pos - start;
    return line;
}

static int pos_of(struct notepad *n, int line, int col)
{
    int i = 0;
    for (int l = 0; l < line && i < n->len; i++)
        if (n->buf[i] == '\n') l++;
    int c = 0;
    while (i < n->len && n->buf[i] != '\n' && c < col) { i++; c++; }
    return i;
}

static const char *base_name(const char *p)
{
    const char *b = p;
    for (; *p; p++) if (*p == '/') b = p + 1;
    return b;
}

static void update_title(struct notepad *n)
{
    char t[48];
    ksnprintf(t, sizeof t, "%s%s - Notepad", n->dirty ? "*" : "", n->path[0] ? base_name(n->path) : "Untitled");
    wm_set_title(n->w, t);
}

static void draw_status(struct notepad *n, const char *msg)
{
    surface_t *c = &n->w->client;
    int y = c->h - STAT_H;
    gfx_fill(c, 0, y, c->w, STAT_H, COL_FACE);
    gfx_bevel(c, 4, y + 1, c->w - 8, STAT_H - 3, false);
    char buf[96];
    int col, line = line_of(n, n->cur, &col);
    if (msg) ksnprintf(buf, sizeof buf, "%s", msg);
    else ksnprintf(buf, sizeof buf, "Line %d, Col %d    %d characters    %s", line + 1, col + 1, n->len,
                   n->path[0] ? n->path : "not saved yet");
    gfx_text(c, 10, y + 3, buf, COL_DARK, 0, true);
    wm_invalidate_client(n->w, 0, y, c->w, STAT_H);
}

static void draw_toolbar(struct notepad *n)
{
    surface_t *c = &n->w->client;
    static const char *labels[] = { "", "New", "Open", "Save", "Save As" };
    gfx_fill(c, 0, 0, c->w, TB_H, COL_FACE);
    for (int b = NB_NEW; b <= NB_SAVEAS; b++) {
        rect_t r = nbutton(b);
        gfx_button(c, r.x, r.y, r.w, r.h, labels[b], n->pressed == b && n->hover);
    }
    wm_invalidate_client(n->w, 0, 0, c->w, TB_H);
}

static void keep_cursor_visible(struct notepad *n)
{
    int col, line = line_of(n, n->cur, &col);
    int rows = nrows(n), cols = ncols(n);
    if (line < n->top) n->top = line;
    if (line >= n->top + rows) n->top = line - rows + 1;
    if (col < n->left) n->left = col;
    if (col >= n->left + cols) n->left = col - cols + 1;
}

static void draw_text(struct notepad *n)
{
    surface_t *c = &n->w->client;
    rect_t r = text_rect(n);
    gfx_fill(c, r.x, r.y, r.w, r.h, 0xFFFFFF);
    gfx_bevel(c, r.x, r.y, r.w, r.h, false);
    surface_t t = gfx_sub(c, r.x + 4, r.y + 3, r.w - 8, r.h - 6);
    int rows = nrows(n), cols = ncols(n);
    int i = pos_of(n, n->top, 0);
    int ccol, cline = line_of(n, n->cur, &ccol);
    for (int row = 0; row < rows && i <= n->len; row++) {
        int col = 0;
        while (i < n->len && n->buf[i] != '\n') {
            if (col >= n->left && col < n->left + cols)
                gfx_char(&t, (col - n->left) * 8, row * 16, (unsigned char)n->buf[i], COL_DARK, 0, true);
            col++;
            i++;
        }
        if (n->top + row == cline && n->cur_on && wm_is_focused(n->w))
            gfx_fill(&t, (ccol - n->left) * 8, row * 16, 2, 16, COL_DARK);
        if (i >= n->len) break;
        i++;                                   /* skip the newline */
    }
    wm_invalidate_client(n->w, r.x, r.y, r.w, r.h);
}

static void refresh(struct notepad *n)
{
    keep_cursor_visible(n);
    n->cur_on = true;
    n->last_blink = timer_ms();
    draw_text(n);
    draw_status(n, NULL);
}

static void set_dirty(struct notepad *n, bool d)
{
    if (n->dirty != d) { n->dirty = d; update_title(n); }
}

static void insert(struct notepad *n, const char *s, int count)
{
    if (n->len + count >= NP_MAX) return;
    memmove(n->buf + n->cur + count, n->buf + n->cur, (size_t)(n->len - n->cur));
    memcpy(n->buf + n->cur, s, (size_t)count);
    n->len += count;
    n->cur += count;
    set_dirty(n, true);
}

static void erase(struct notepad *n, int at, int count)
{
    if (at < 0 || at + count > n->len || count <= 0) return;
    memmove(n->buf + at, n->buf + at + count, (size_t)(n->len - at - count));
    n->len -= count;
    set_dirty(n, true);
}

static bool load(struct notepad *n, const char *path)
{
    void *data;
    uint32_t size;
    int r = fs_read(path, &data, &size);
    if (r) {
        char m[160];
        ksnprintf(m, sizeof m, "Couldn't open %s: %s.", path, fs_strerror(r));
        dialog_alert("Notepad", m);
        return false;
    }
    const char *s = data;
    n->len = 0;
    for (uint32_t i = 0; i < size && n->len < NP_MAX - 1; i++)
        if (s[i] != '\r' && s[i] != 0) n->buf[n->len++] = s[i];
    kfree(data);
    strncpy(n->path, path, sizeof n->path - 1);
    n->cur = n->top = n->left = 0;
    n->dirty = false;
    update_title(n);
    refresh(n);
    return true;
}

static void save_to(struct notepad *n, const char *path)
{
    int crs = 0;
    for (int i = 0; i < n->len; i++) if (n->buf[i] == '\n') crs++;
    char *out = kmalloc((size_t)(n->len + crs + 1));
    if (!out) return;
    int o = 0;
    for (int i = 0; i < n->len; i++) {
        if (n->buf[i] == '\n') out[o++] = '\r';
        out[o++] = n->buf[i];
    }
    int r = fs_write(path, out, (uint32_t)o);
    kfree(out);
    if (r) {
        char m[160];
        ksnprintf(m, sizeof m, "Couldn't save %s: %s.", path, fs_strerror(r));
        dialog_alert("Notepad", m);
        return;
    }
    strncpy(n->path, path, sizeof n->path - 1);
    n->dirty = true;                           /* force a title update */
    set_dirty(n, false);
    char m[96];
    ksnprintf(m, sizeof m, "Saved %s (%d bytes)", path, o);
    draw_status(n, m);
}

static void replace_done(window_t *w, bool ok, const char *text)
{
    struct notepad *n = w->app;
    if (ok) save_to(n, n->pending);
}

static void saveas_done(window_t *w, bool ok, const char *text)
{
    struct notepad *n = w->app;
    if (!ok || !text[0]) return;
    fs_join("/", text, n->pending);
    struct fs_info info;
    if (strcmp(n->pending, n->path) && fs_stat(n->pending, &info) == 0) {
        char m[200];
        ksnprintf(m, sizeof m, "%s already exists. Replace it?", n->pending);
        dialog_confirm(w, "Save As", m, replace_done);
        return;
    }
    save_to(n, n->pending);
}

static void open_done(window_t *w, bool ok, const char *text)
{
    struct notepad *n = w->app;
    if (!ok || !text[0]) return;
    char p[256];
    fs_join("/", text, p);
    load(n, p);
}

static void new_done(window_t *w, bool ok, const char *text)
{
    struct notepad *n = w->app;
    if (!ok) return;
    n->len = n->cur = n->top = n->left = 0;
    n->path[0] = 0;
    n->dirty = true;
    set_dirty(n, false);
    refresh(n);
}

static void save_as(struct notepad *n)
{
    dialog_prompt(n->w, "Save As", "Save the file as:", n->path[0] ? n->path : "/Documents/untitled.txt", saveas_done);
}

static void action(struct notepad *n, int b)
{
    switch (b) {
    case NB_NEW:
        if (n->dirty) dialog_confirm(n->w, "New", "Throw away your unsaved changes?", new_done);
        else new_done(n->w, true, "");
        break;
    case NB_OPEN:
        dialog_prompt(n->w, "Open", "File to open:", "/Documents/notes.txt", open_done);
        break;
    case NB_SAVE:
        if (n->path[0]) save_to(n, n->path); else save_as(n);
        break;
    case NB_SAVEAS:
        save_as(n);
        break;
    }
}

static void on_key(window_t *w, int k)
{
    struct notepad *n = w->app;
    int col, line = line_of(n, n->cur, &col);
    bool vertical = false;
    switch (k) {
    case KEY_LEFT: if (n->cur > 0) n->cur--; break;
    case KEY_RIGHT: if (n->cur < n->len) n->cur++; break;
    case KEY_UP:
    case KEY_DOWN:
    case KEY_PGUP:
    case KEY_PGDN: {
        int step = (k == KEY_UP || k == KEY_DOWN) ? 1 : nrows(n);
        int target = (k == KEY_UP || k == KEY_PGUP) ? line - step : line + step;
        if (target < 0) target = 0;
        n->cur = pos_of(n, target, n->want_col);
        vertical = true;
        break;
    }
    case KEY_HOME: n->cur = pos_of(n, line, 0); break;
    case KEY_END: n->cur = pos_of(n, line, 1 << 20); break;
    case '\b': if (n->cur > 0) { erase(n, n->cur - 1, 1); n->cur--; } break;
    case KEY_DEL: erase(n, n->cur, 1); break;
    case '\n': insert(n, "\n", 1); break;
    case '\t': insert(n, "    ", 4); break;
    case 19: action(n, NB_SAVE); return;               /* Ctrl+S */
    case 15: action(n, NB_OPEN); return;               /* Ctrl+O */
    default:
        if (k >= 32 && k < 127) { char ch = (char)k; insert(n, &ch, 1); }
        else return;
    }
    if (!vertical) line_of(n, n->cur, &n->want_col);
    refresh(n);
}

static void on_mouse(window_t *w, int x, int y, int ev, int buttons)
{
    struct notepad *n = w->app;
    int over = 0;
    for (int b = NB_NEW; b <= NB_SAVEAS; b++)
        if (rect_has(nbutton(b), x, y)) over = b;
    if (ev == MOUSE_DOWN && over) {
        n->pressed = over;
        n->hover = true;
        draw_toolbar(n);
    } else if (ev == MOUSE_DOWN && rect_has(text_rect(n), x, y)) {
        rect_t r = text_rect(n);
        int row = (y - r.y - 3) / 16, col = (x - r.x - 4 + 4) / 8;
        if (row < 0) row = 0;
        if (col < 0) col = 0;
        n->cur = pos_of(n, n->top + row, n->left + col);
        line_of(n, n->cur, &n->want_col);
        refresh(n);
    } else if (ev == MOUSE_MOVE && n->pressed) {
        bool h = over == n->pressed;
        if (h != n->hover) { n->hover = h; draw_toolbar(n); }
    } else if (ev == MOUSE_UP && n->pressed) {
        int p = n->pressed;
        n->pressed = 0;
        draw_toolbar(n);
        if (over == p) action(n, p);
    }
}

static void on_tick(window_t *w, uint32_t now)
{
    struct notepad *n = w->app;
    bool focused = wm_is_focused(w);
    if (!focused) {
        if (n->cur_on) { n->cur_on = false; draw_text(n); }
        return;
    }
    if (now - n->last_blink >= 500) {
        n->last_blink = now;
        n->cur_on = !n->cur_on;
        draw_text(n);
    }
}

static void on_close(window_t *w)
{
    struct notepad *n = w->app;
    kfree(n->buf);
    kfree(n);
}

static void on_resize(window_t *w, surface_t *old)
{
    (void)old;
    struct notepad *n = w->app;
    draw_toolbar(n);
    refresh(n);
}

void notepad_open(const char *path)
{
    int cw = 600, ch = 400;
    if (cw > fb_width() - 120) cw = fb_width() - 120;
    if (ch > fb_height() - 110) ch = fb_height() - 110;
    window_t *w = wm_create("Notepad", cw, ch);
    if (!w) return;
    struct notepad *n = kzalloc(sizeof *n);
    if (n) n->buf = kmalloc(NP_MAX);
    if (!n || !n->buf) {
        if (n) kfree(n);
        wm_close(w);
        return;
    }
    n->w = w;
    w->app = n;
    w->on_key = on_key;
    w->on_mouse = on_mouse;
    w->on_tick = on_tick;
    w->on_close = on_close;
    w->on_resize = on_resize;
    wm_set_resizable(w, 330, 160);
    gfx_fill(&w->client, 0, 0, cw, ch, COL_FACE);
    draw_toolbar(n);
    update_title(n);
    if (!path || !load(n, path))
        refresh(n);
    wm_invalidate_client(w, 0, 0, cw, ch);
}
