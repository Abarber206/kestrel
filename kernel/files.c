/* Kestrel OS - Files: a file browser window */
#include "kernel.h"

#define MAXF    256
#define ROW_H   18
#define TB_H    34
#define PATH_Y  36
#define LIST_Y  62
#define STATUS_H 22
#define SB_W    16

struct files {
    window_t *w;
    char path[256];
    struct fs_info *list;
    int n, sel, top;
    uint32_t gen;
    int pressed;                   /* toolbar or scrollbar button held */
    bool hover;
    char pending[256];             /* path waiting on a dialog */
};

enum { B_UP = 1, B_NEWDIR, B_RENAME, B_DELETE, B_EDIT, B_SCRUP, B_SCRDN };

static rect_t button(struct files *f, int b)
{
    static const int xs[] = { 0, 6, 64, 166, 242, 312 }, ws[] = { 0, 54, 98, 72, 66, 50 };
    rect_t r = { 0, 5, 0, 24 };
    if (b < B_SCRUP) {
        r.x = xs[b];
        r.w = ws[b];
    } else {
        int lw = f->w->client.w - 12, lh = f->w->client.h - LIST_Y - STATUS_H - 4;
        r.x = 6 + lw - SB_W - 2;
        r.w = SB_W;
        r.h = SB_W;
        r.y = b == B_SCRUP ? LIST_Y + 2 : LIST_Y + lh - SB_W - 2;
    }
    return r;
}

static rect_t list_rect(struct files *f)
{
    rect_t r = { 6, LIST_Y, f->w->client.w - 12, f->w->client.h - LIST_Y - STATUS_H - 4 };
    return r;
}

static int visible_rows(struct files *f) { return (list_rect(f).h - 4 - ROW_H) / ROW_H; }

static int kind_of(const struct fs_info *e)
{
    if (e->is_dir) return 0;
    const char *dot = NULL;
    for (const char *p = e->name; *p; p++) if (*p == '.') dot = p;
    if (!dot) return 1;
    char ext[8];
    int n = 0;
    for (const char *p = dot + 1; *p && n < 7; p++) ext[n++] = (char)(*p | 32);
    ext[n] = 0;
    if (!strcmp(ext, "bmp")) return 2;
    if (!strcmp(ext, "elf")) return 4;
    if (!strcmp(ext, "wav")) return 5;
    if (!strcmp(ext, "htm") || !strcmp(ext, "html")) return 6;
    if (!strcmp(ext, "js")) return 7;
    static const char *text[] = { "txt", "md", "log", "ini", "cfg", "c", "h", "asm", "py",
                                  "json", "csv", "css", "sh", "bat", "xml", NULL };
    for (int i = 0; text[i]; i++) if (!strcmp(ext, text[i])) return 1;
    return 3;
}

static void small_icon(surface_t *s, int kind, int x, int y)
{
    if (kind == 0) {
        gfx_fill(s, x + 1, y + 2, 6, 2, 0xC8962E);
        gfx_fill(s, x + 1, y + 4, 14, 10, 0xE8B84A);
        gfx_hline(s, x + 1, y + 4, 14, 0xF6D77E);
        gfx_hline(s, x + 1, y + 13, 14, 0x8A6418);
        return;
    }
    gfx_fill(s, x + 3, y + 1, 10, 14, 0xFFFFFF);
    gfx_hline(s, x + 3, y + 1, 10, COL_SHADOW);
    gfx_hline(s, x + 3, y + 14, 10, COL_SHADOW);
    gfx_vline(s, x + 3, y + 1, 14, COL_SHADOW);
    gfx_vline(s, x + 12, y + 1, 14, COL_SHADOW);
    if (kind == 1)
        for (int i = 0; i < 4; i++) gfx_hline(s, x + 5, y + 4 + i * 2 + i, 6, 0x5577AA);
    if (kind == 4) {                                   /* program: a little window */
        gfx_fill(s, x + 1, y + 2, 14, 12, 0xFFFFFF);
        gfx_fill(s, x + 1, y + 2, 14, 3, COL_NAVY);
        gfx_hline(s, x + 1, y + 13, 14, COL_SHADOW);
        gfx_vline(s, x + 14, y + 2, 12, COL_SHADOW);
        gfx_vline(s, x + 1, y + 2, 12, COL_SHADOW);
        gfx_logo(s, x + 2, y + 7, COL_ACCENT, 1);
        return;
    }
    if (kind == 5) {                                   /* sound: a note */
        gfx_fill(s, x + 8, y + 3, 2, 8, COL_DARK);
        gfx_fill(s, x + 8, y + 3, 4, 2, COL_DARK);
        gfx_fill(s, x + 5, y + 9, 4, 3, COL_DARK);
    }
    if (kind == 6) {                                   /* web page: a globe */
        gfx_disc(s, x + 8, y + 8, 4, 0x3E86D8);
        gfx_pixel(s, x + 7, y + 7, 0x5CB85C);
        gfx_pixel(s, x + 9, y + 9, 0x5CB85C);
    }
    if (kind == 7) {                                   /* JavaScript: a yellow "JS" tag */
        gfx_fill(s, x + 4, y + 7, 8, 7, 0xF0DB4F);
        gfx_hline(s, x + 5, y + 3, 6, 0x5577AA);
        gfx_hline(s, x + 5, y + 5, 4, 0x5577AA);
        gfx_vline(s, x + 7, y + 8, 4, 0x323330);
        gfx_pixel(s, x + 6, y + 11, 0x323330);
        gfx_hline(s, x + 9, y + 8, 2, 0x323330);
        gfx_pixel(s, x + 9, y + 9, 0x323330);
        gfx_hline(s, x + 9, y + 10, 2, 0x323330);
        gfx_pixel(s, x + 10, y + 11, 0x323330);
        gfx_hline(s, x + 9, y + 12, 2, 0x323330);
    }
    if (kind == 2) {
        gfx_fill(s, x + 5, y + 4, 6, 8, 0x6FA8DC);
        gfx_fill(s, x + 5, y + 9, 6, 3, 0x3BB273);
        gfx_pixel(s, x + 9, y + 5, 0xF5D547);
    }
}

static void draw_list(struct files *f)
{
    surface_t *c = &f->w->client;
    rect_t r = list_rect(f);
    gfx_fill(c, r.x, r.y, r.w, r.h, 0xFFFFFF);
    gfx_bevel(c, r.x, r.y, r.w, r.h, false);
    int iw = r.w - 4 - SB_W - 2;                       /* inner width without scrollbar */
    int size_x = r.x + iw - 150, date_x = r.x + iw - 126;

    gfx_fill(c, r.x + 2, r.y + 2, iw, ROW_H, COL_FACE);
    gfx_text(c, r.x + 26, r.y + 3, "Name", COL_DARK, 0, true);
    gfx_text(c, size_x - 32, r.y + 3, "Size", COL_DARK, 0, true);
    gfx_text(c, date_x + 12, r.y + 3, "Modified", COL_DARK, 0, true);
    gfx_hline(c, r.x + 2, r.y + 2 + ROW_H - 1, iw, COL_SHADOW);

    int rows = visible_rows(f);
    surface_t area = gfx_sub(c, r.x + 2, r.y + 2 + ROW_H, iw, rows * ROW_H + ROW_H);
    for (int i = 0; i < rows && f->top + i < f->n; i++) {
        struct fs_info *e = &f->list[f->top + i];
        int y = i * ROW_H;
        bool sel = (f->top + i == f->sel);
        if (sel) gfx_fill(&area, 0, y, iw, ROW_H, COL_NAVY);
        uint32_t fg = sel ? 0xFFFFFF : COL_DARK;
        small_icon(&area, kind_of(e), 4, y + 1);
        char name[64];
        int maxc = (size_x - r.x - 2 - 26 - 60) / 8;
        if (maxc > 63) maxc = 63;
        strncpy(name, e->name, (size_t)maxc);
        name[maxc] = 0;
        if ((int)strlen(e->name) > maxc && maxc > 3) strcpy(name + maxc - 3, "...");
        gfx_text(&area, 24, y + 1, name, fg, 0, true);
        if (!e->is_dir) {
            char sz[24];
            fs_format_size(e->size, sz, sizeof sz);
            gfx_text(&area, size_x - r.x - 2 - (int)strlen(sz) * 8, y + 1, sz, fg, 0, true);
        }
        char d[24];
        ksnprintf(d, sizeof d, "%04d-%02d-%02d %02d:%02d", (e->date >> 9) + 1980, (e->date >> 5) & 15,
                  e->date & 31, e->time >> 11, (e->time >> 5) & 63);
        gfx_text(&area, date_x - r.x - 2, y + 1, d, sel ? 0xDDE6F5 : COL_SHADOW, 0, true);
    }
    if (f->n == 0)
        gfx_text(&area, 24, 4, "This folder is empty.", COL_SHADOW, 0, true);

    /* scrollbar */
    int sx = r.x + r.w - SB_W - 2, sy = r.y + 2, sh = r.h - 4;
    gfx_fill(c, sx, sy, SB_W, sh, 0xDCD9D4);
    for (int b = B_SCRUP; b <= B_SCRDN; b++) {
        rect_t br = button(f, b);
        bool down = f->pressed == b && f->hover;
        gfx_fill(c, br.x, br.y, br.w, br.h, COL_FACE);
        gfx_bevel(c, br.x, br.y, br.w, br.h, !down);
        int ax = br.x + 4, ay = br.y + (b == B_SCRUP ? 6 : 9);
        for (int k = 0; k < 4; k++)
            gfx_hline(c, ax + 3 - k, b == B_SCRUP ? ay + k : ay - k, 1 + 2 * k, COL_DARK);
    }
    int track = sh - 2 * SB_W;
    if (f->n > rows && track > 10) {
        int th = track * rows / f->n;
        if (th < 12) th = 12;
        int ty = sy + SB_W + (track - th) * f->top / (f->n - rows);
        gfx_fill(c, sx, ty, SB_W, th, COL_FACE);
        gfx_bevel(c, sx, ty, SB_W, th, true);
    }
    wm_invalidate_client(f->w, r.x, r.y, r.w, r.h);
}

static void draw_chrome(struct files *f)
{
    surface_t *c = &f->w->client;
    static const char *labels[] = { "", "Up", "New Folder", "Rename", "Delete", "Edit" };
    gfx_fill(c, 0, 0, c->w, LIST_Y, COL_FACE);
    for (int b = B_UP; b <= B_EDIT; b++) {
        rect_t r = button(f, b);
        gfx_button(c, r.x, r.y, r.w, r.h, labels[b], f->pressed == b && f->hover);
    }
    gfx_fill(c, 6, PATH_Y, c->w - 12, 22, 0xFFFFFF);
    gfx_bevel(c, 6, PATH_Y, c->w - 12, 22, false);
    small_icon(c, 0, 10, PATH_Y + 3);
    char shown[80];
    int maxc = (c->w - 48) / 8;
    int pl = (int)strlen(f->path);
    if (maxc > 79) maxc = 79;
    strncpy(shown, pl > maxc ? f->path + pl - maxc : f->path, (size_t)maxc);
    shown[maxc] = 0;
    gfx_text(c, 30, PATH_Y + 3, shown, COL_DARK, 0, true);
    wm_invalidate_client(f->w, 0, 0, c->w, LIST_Y);
}

static void draw_status(struct files *f, const char *msg)
{
    surface_t *c = &f->w->client;
    int y = c->h - STATUS_H;
    gfx_fill(c, 0, y, c->w, STATUS_H, COL_FACE);
    gfx_bevel(c, 6, y + 1, c->w - 12, STATUS_H - 3, false);
    char buf[96];
    if (msg) strncpy(buf, msg, sizeof buf - 1), buf[sizeof buf - 1] = 0;
    else ksnprintf(buf, sizeof buf, "%d item%s    %u MB free on %s", f->n, f->n == 1 ? "" : "s",
                   fs_free_kb() / 1024, fs_label());
    gfx_text(c, 12, y + 3, buf, COL_DARK, 0, true);
    wm_invalidate_client(f->w, 0, y, c->w, STATUS_H);
}

static void load(struct files *f, const char *keep)
{
    int n = fs_list(f->path, f->list, MAXF);
    f->gen = fs_generation();
    char title[48];
    if (n < 0) {
        f->n = 0;
        draw_list(f);
        char m[96];
        ksnprintf(m, sizeof m, "Couldn't open %s: %s", f->path, fs_strerror(n));
        draw_status(f, m);
        return;
    }
    f->n = n;
    fs_sort_entries(f->list, n);
    f->sel = n ? 0 : -1;
    if (keep)
        for (int i = 0; i < n; i++)
            if (!strcmp(f->list[i].name, keep)) f->sel = i;
    int rows = visible_rows(f);
    if (f->sel >= f->top + rows) f->top = f->sel - rows + 1;
    if (f->top > f->n - rows) f->top = f->n - rows;
    if (f->top < 0) f->top = 0;
    const char *base = f->path;
    for (const char *p = f->path; *p; p++) if (*p == '/' && p[1]) base = p + 1;
    ksnprintf(title, sizeof title, "%s - Files", strcmp(f->path, "/") ? base : fs_label());
    wm_set_title(f->w, title);
    draw_chrome(f);
    draw_list(f);
    draw_status(f, NULL);
}

static void go(struct files *f, const char *path)
{
    char p[256];
    fs_join(f->path, path, p);
    char from[256];
    strcpy(from, f->path);
    strcpy(f->path, p);
    f->top = 0;
    /* going up: keep the folder we came from selected */
    const char *keep = NULL;
    size_t pl = strlen(p);
    if (strlen(from) > pl && !strncmp(from, p, pl)) {
        keep = from + pl;
        while (*keep == '/') keep++;
    }
    load(f, keep);
}

static void child_path(struct files *f, const char *name, char *out)
{
    ksnprintf(out, 256, "%s/%s", strcmp(f->path, "/") ? f->path : "", name);
}

static void open_selected(struct files *f)
{
    if (f->sel < 0 || f->sel >= f->n) return;
    struct fs_info *e = &f->list[f->sel];
    char p[256];
    child_path(f, e->name, p);
    switch (kind_of(e)) {
    case 0: go(f, e->name); break;
    case 1: notepad_open(p); break;
    case 2: sketch_open(p); break;
    case 5: media_open(p); break;
    case 6: web_open(p); break;
    case 7: {                                      /* JavaScript: run it in a new terminal */
        term_t *t = term_open(true);
        if (t) {
            char cmd[300];
            ksnprintf(cmd, sizeof cmd, "js \"%s\"", p);
            shell_type(t, cmd);
        }
        break;
    }
    case 4: {
        char *argv[1] = { e->name };
        const char *why;
        if (proc_spawn(p, 1, argv, NULL, &why) < 0) {
            char m[160];
            ksnprintf(m, sizeof m, "Couldn't start %s: %s.", e->name, why);
            dialog_alert("Files", m);
        }
        break;
    }
    default: {
        char m[160];
        ksnprintf(m, sizeof m, "Kestrel doesn't have an app for \"%s\" yet. It can open text, pictures (.bmp), sounds (.wav), web pages (.html), programs (.elf) and JavaScript (.js).", e->name);
        dialog_alert("Files", m);
    }
    }
}

static void after_op(struct files *f, int r, const char *what, const char *keep)
{
    if (r) {
        char m[160];
        ksnprintf(m, sizeof m, "Couldn't %s: %s.", what, fs_strerror(r));
        dialog_alert("Files", m);
    }
    load(f, keep);
}

static void newdir_done(window_t *w, bool ok, const char *text)
{
    struct files *f = w->app;
    if (!ok || !text[0]) return;
    char p[256];
    child_path(f, text, p);
    after_op(f, fs_mkdir(p), "make the folder", text);
}

static void rename_done(window_t *w, bool ok, const char *text)
{
    struct files *f = w->app;
    if (!ok || !text[0]) return;
    char p[256];
    child_path(f, text, p);
    after_op(f, fs_rename(f->pending, p), "rename it", text);
}

static void delete_done(window_t *w, bool ok, const char *text)
{
    struct files *f = w->app;
    if (!ok) return;
    after_op(f, fs_remove(f->pending), "delete it", NULL);
}

static void action(struct files *f, int b)
{
    struct fs_info *e = (f->sel >= 0 && f->sel < f->n) ? &f->list[f->sel] : NULL;
    char m[200];
    switch (b) {
    case B_UP:
        if (strcmp(f->path, "/")) go(f, "..");
        break;
    case B_NEWDIR:
        dialog_prompt(f->w, "New Folder", "Name for the new folder:", "New Folder", newdir_done);
        break;
    case B_RENAME:
        if (!e) break;
        child_path(f, e->name, f->pending);
        ksnprintf(m, sizeof m, "New name for \"%s\":", e->name);
        dialog_prompt(f->w, "Rename", m, e->name, rename_done);
        break;
    case B_DELETE:
        if (!e) break;
        child_path(f, e->name, f->pending);
        ksnprintf(m, sizeof m, "Delete \"%s\"%s? This can't be undone.", e->name,
                  e->is_dir ? " (it must be empty)" : "");
        dialog_confirm(f->w, "Delete", m, delete_done);
        break;
    case B_EDIT:
        if (!e || e->is_dir) break;
        child_path(f, e->name, m);
        notepad_open(m);
        break;
    }
}

static void scroll_to(struct files *f, int top)
{
    int rows = visible_rows(f);
    if (top > f->n - rows) top = f->n - rows;
    if (top < 0) top = 0;
    if (top != f->top) { f->top = top; draw_list(f); }
}

static void select_row(struct files *f, int i)
{
    if (f->n == 0) return;
    if (i < 0) i = 0;
    if (i >= f->n) i = f->n - 1;
    f->sel = i;
    int rows = visible_rows(f);
    if (i < f->top) f->top = i;
    if (i >= f->top + rows) f->top = i - rows + 1;
    draw_list(f);
}

static void on_mouse(window_t *w, int x, int y, int ev, int buttons)
{
    struct files *f = w->app;
    int over = 0;
    for (int b = B_UP; b <= B_SCRDN; b++)
        if (rect_has(button(f, b), x, y)) over = b;
    if (ev == MOUSE_DOWN) {
        if (over) {
            f->pressed = over;
            f->hover = true;
            if (over >= B_SCRUP) { scroll_to(f, f->top + (over == B_SCRUP ? -1 : 1)); draw_list(f); }
            else draw_chrome(f);
            return;
        }
        rect_t r = list_rect(f);
        int iw = r.w - 4 - SB_W - 2;
        if (x >= r.x + 2 + iw && rect_has(r, x, y)) {     /* scrollbar track: page */
            int rows = visible_rows(f);
            scroll_to(f, f->top + (y < r.y + r.h / 2 ? -rows : rows));
            return;
        }
        int row = (y - r.y - 2 - ROW_H) / ROW_H;
        if (rect_has(r, x, y) && y >= r.y + 2 + ROW_H && row < visible_rows(f)) {
            int i = f->top + row;
            if (i < f->n && i != f->sel) { f->sel = i; draw_list(f); }
        }
    } else if (ev == MOUSE_DBL) {
        rect_t r = list_rect(f);
        int row = (y - r.y - 2 - ROW_H) / ROW_H;
        if (rect_has(r, x, y) && y >= r.y + 2 + ROW_H && f->top + row == f->sel)
            open_selected(f);
    } else if (ev == MOUSE_MOVE && f->pressed) {
        bool h = over == f->pressed;
        if (h != f->hover) {
            f->hover = h;
            if (f->pressed >= B_SCRUP) draw_list(f); else draw_chrome(f);
        }
    } else if (ev == MOUSE_UP && f->pressed) {
        int p = f->pressed;
        f->pressed = 0;
        if (p >= B_SCRUP) draw_list(f);
        else {
            draw_chrome(f);
            if (over == p) action(f, p);
        }
    }
}

static void on_key(window_t *w, int k)
{
    struct files *f = w->app;
    int rows = visible_rows(f);
    switch (k) {
    case KEY_UP: select_row(f, f->sel - 1); break;
    case KEY_DOWN: select_row(f, f->sel + 1); break;
    case KEY_PGUP: select_row(f, f->sel - rows); break;
    case KEY_PGDN: select_row(f, f->sel + rows); break;
    case KEY_HOME: select_row(f, 0); break;
    case KEY_END: select_row(f, f->n - 1); break;
    case '\n': open_selected(f); break;
    case '\b': action(f, B_UP); break;
    case KEY_DEL: action(f, B_DELETE); break;
    case KEY_F2: action(f, B_RENAME); break;
    }
}

static void on_tick(window_t *w, uint32_t now)
{
    struct files *f = w->app;
    if (f->gen != fs_generation()) {           /* something changed the disk: refresh */
        char keep[256] = "";
        if (f->sel >= 0 && f->sel < f->n) strcpy(keep, f->list[f->sel].name);
        load(f, keep[0] ? keep : NULL);
    }
}

static void on_close(window_t *w)
{
    struct files *f = w->app;
    kfree(f->list);
    kfree(f);
}

static void on_resize(window_t *w, surface_t *old)
{
    (void)old;
    struct files *f = w->app;
    int rows = visible_rows(f);
    if (f->top > f->n - rows) f->top = f->n - rows > 0 ? f->n - rows : 0;
    if (f->sel >= 0 && f->sel < f->top) f->top = f->sel;
    if (f->sel >= f->top + rows) f->top = f->sel - rows + 1;
    draw_chrome(f);
    draw_list(f);
    draw_status(f, NULL);
}

void files_open(const char *path)
{
    if (!fs_ready()) {
        dialog_alert("Files", "Kestrel couldn't find its FAT32 disk, so there are no files to show.");
        return;
    }
    int cw = 560, ch = 380;
    if (cw > fb_width() - 120) cw = fb_width() - 120;
    if (ch > fb_height() - 110) ch = fb_height() - 110;
    window_t *w = wm_create("Files", cw, ch);
    if (!w) return;
    struct files *f = kzalloc(sizeof *f);
    if (f) f->list = kmalloc(sizeof(struct fs_info) * MAXF);
    if (!f || !f->list) {
        if (f) kfree(f);
        wm_close(w);
        return;
    }
    f->w = w;
    f->sel = -1;
    w->app = f;
    w->on_mouse = on_mouse;
    w->on_key = on_key;
    w->on_tick = on_tick;
    w->on_close = on_close;
    w->on_resize = on_resize;
    wm_set_resizable(w, 330, 200);
    gfx_fill(&w->client, 0, 0, cw, ch, COL_FACE);
    strcpy(f->path, "/");
    struct fs_info info;
    char p[256];
    fs_join("/", path ? path : "/", p);
    if (fs_stat(p, &info) == 0 && info.is_dir) strcpy(f->path, p);
    load(f, NULL);
    wm_invalidate_client(w, 0, 0, cw, ch);
}
