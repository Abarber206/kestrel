/* Kestrel OS - dialog boxes: text prompt, Yes/No confirm, message */
#include "kernel.h"

enum { KIND_PROMPT, KIND_CONFIRM, KIND_ALERT };

struct dialog {
    window_t *w;
    int kind;
    uint32_t owner_id;
    dialog_cb cb;
    bool answered;
    char msg[200];
    char text[128];
    int len;
    int pressed;                   /* 1 = OK/Yes, 2 = Cancel/No */
    bool hover, cur_on;
    uint32_t last_blink;
};

#define DW 380

static int msg_lines(struct dialog *d, char lines[][48], int max)
{
    int n = 0, len = 0;
    const char *p = d->msg;
    while (*p && n < max) {
        const char *word = p;
        while (*p && *p != ' ' && *p != '\n') p++;
        int wl = (int)(p - word);
        if (len && len + 1 + wl > 44) { lines[n][len] = 0; n++; len = 0; if (n == max) break; }
        if (len) lines[n][len++] = ' ';
        for (int i = 0; i < wl && len < 46; i++) lines[n][len++] = word[i];
        if (*p == '\n') { lines[n][len] = 0; n++; len = 0; }
        if (*p) p++;
    }
    if (len && n < max) { lines[n][len] = 0; n++; }
    return n;
}

static rect_t btn_rect(struct dialog *d, int b)
{
    int cw = d->w->client.w, ch = d->w->client.h;
    if (d->kind == KIND_ALERT) { rect_t r = { cw - 96, ch - 36, 84, 26 }; return r; }
    rect_t r = { b == 1 ? cw - 186 : cw - 96, ch - 36, 84, 26 };
    return r;
}

static int field_y(struct dialog *d) { return d->w->client.h - 72; }

static void draw_field(struct dialog *d)
{
    surface_t *c = &d->w->client;
    int y = field_y(d), fw = c->w - 24;
    gfx_fill(c, 12, y, fw, 24, 0xFFFFFF);
    gfx_bevel(c, 12, y, fw, 24, false);
    int maxc = (fw - 10) / 8;
    const char *shown = d->text + (d->len > maxc - 1 ? d->len - (maxc - 1) : 0);
    gfx_text(c, 17, y + 4, shown, COL_DARK, 0, true);
    if (d->cur_on)
        gfx_fill(c, 17 + (int)strlen(shown) * 8, y + 4, 2, 16, COL_DARK);
    wm_invalidate_client(d->w, 12, y, fw, 24);
}

static void draw_buttons(struct dialog *d)
{
    const char *l1 = d->kind == KIND_CONFIRM ? "Yes" : "OK";
    const char *l2 = d->kind == KIND_CONFIRM ? "No" : "Cancel";
    for (int b = 1; b <= (d->kind == KIND_ALERT ? 1 : 2); b++) {
        rect_t r = btn_rect(d, b);
        gfx_button(&d->w->client, r.x, r.y, r.w, r.h, b == 1 ? l1 : l2, d->pressed == b && d->hover);
        if (b == 1) {                                  /* default button gets a dark outline */
            gfx_hline(&d->w->client, r.x - 1, r.y - 1, r.w + 2, COL_DARK);
            gfx_hline(&d->w->client, r.x - 1, r.y + r.h, r.w + 2, COL_DARK);
            gfx_vline(&d->w->client, r.x - 1, r.y - 1, r.h + 2, COL_DARK);
            gfx_vline(&d->w->client, r.x + r.w, r.y - 1, r.h + 2, COL_DARK);
        }
        wm_invalidate_client(d->w, r.x - 1, r.y - 1, r.w + 2, r.h + 2);
    }
}

static void answer(struct dialog *d, bool ok)
{
    if (d->answered)
        return;
    d->answered = true;
    window_t *owner = d->owner_id ? wm_find(d->owner_id) : NULL;
    if (d->cb && (owner || !d->owner_id))
        d->cb(owner, ok, d->text);
    wm_close(d->w);
}

static void on_mouse(window_t *w, int x, int y, int ev, int buttons)
{
    struct dialog *d = w->app;
    int over = 0;
    for (int b = 1; b <= 2; b++)
        if (rect_has(btn_rect(d, b), x, y) && (b == 1 || d->kind != KIND_ALERT)) over = b;
    if (ev == MOUSE_DOWN && over) {
        d->pressed = over;
        d->hover = true;
        draw_buttons(d);
    } else if (ev == MOUSE_MOVE && d->pressed) {
        bool h = over == d->pressed;
        if (h != d->hover) { d->hover = h; draw_buttons(d); }
    } else if (ev == MOUSE_UP && d->pressed) {
        int p = d->pressed;
        d->pressed = 0;
        draw_buttons(d);
        if (over == p)
            answer(d, p == 1);
    }
}

static void on_key(window_t *w, int k)
{
    struct dialog *d = w->app;
    if (k == '\n') { answer(d, true); return; }
    if (k == 27) { answer(d, false); return; }
    if (d->kind != KIND_PROMPT) {
        if (k == 'y' || k == 'Y') answer(d, true);
        if (k == 'n' || k == 'N') answer(d, false);
        return;
    }
    if (k == '\b' && d->len > 0) d->text[--d->len] = 0;
    else if (k >= 32 && k < 127 && d->len < (int)sizeof d->text - 1) { d->text[d->len++] = (char)k; d->text[d->len] = 0; }
    else return;
    d->cur_on = true;
    d->last_blink = timer_ms();
    draw_field(d);
}

static void on_tick(window_t *w, uint32_t now)
{
    struct dialog *d = w->app;
    if (d->kind != KIND_PROMPT)
        return;
    bool want = wm_is_focused(w) ? (now - d->last_blink >= 500 ? !d->cur_on : d->cur_on) : false;
    if (now - d->last_blink >= 500) d->last_blink = now;
    if (want != d->cur_on) { d->cur_on = want; draw_field(d); }
}

static void on_close(window_t *w)
{
    struct dialog *d = w->app;
    if (!d->answered) {                    /* closed with the X: same as Cancel */
        d->answered = true;
        window_t *owner = d->owner_id ? wm_find(d->owner_id) : NULL;
        if (d->cb && (owner || !d->owner_id))
            d->cb(owner, false, d->text);
    }
    kfree(d);
}

static void open_dialog(int kind, window_t *owner, const char *title, const char *msg,
                        const char *initial, dialog_cb cb)
{
    struct dialog *d = kzalloc(sizeof *d);
    if (!d) return;
    strncpy(d->msg, msg, sizeof d->msg - 1);
    char lines[4][48];
    int n = msg_lines(d, lines, 4);
    int ch = 20 + n * 18 + (kind == KIND_PROMPT ? 40 : 10) + 46;
    window_t *w = wm_create(title, DW, ch);
    if (!w) { kfree(d); return; }
    d->w = w;
    d->kind = kind;
    d->owner_id = owner ? owner->id : 0;
    d->cb = cb;
    if (initial) {
        strncpy(d->text, initial, sizeof d->text - 1);
        d->len = (int)strlen(d->text);
    }
    w->app = d;
    w->on_mouse = on_mouse;
    w->on_key = on_key;
    w->on_tick = on_tick;
    w->on_close = on_close;
    surface_t *c = &w->client;
    gfx_fill(c, 0, 0, c->w, c->h, COL_FACE);
    int icon = kind == KIND_CONFIRM ? '?' : (kind == KIND_ALERT ? '!' : 0);
    int tx = 14;
    if (icon) {
        gfx_disc(c, 26, 26, 13, kind == KIND_ALERT ? 0xC9802A : 0x2E6FD8);
        char s[2] = { (char)icon, 0 };
        gfx_text_bold(c, 22, 18, s, 0xFFFFFF);
        tx = 50;
    }
    for (int i = 0; i < n; i++)
        gfx_text(c, tx, 14 + i * 18, lines[i], COL_DARK, 0, true);
    if (kind == KIND_PROMPT) {
        d->cur_on = true;
        draw_field(d);
    }
    draw_buttons(d);
    wm_invalidate_client(w, 0, 0, c->w, c->h);
    wm_center(w);
}

void dialog_prompt(window_t *owner, const char *title, const char *msg, const char *initial, dialog_cb cb)
{
    open_dialog(KIND_PROMPT, owner, title, msg, initial, cb);
}

void dialog_confirm(window_t *owner, const char *title, const char *msg, dialog_cb cb)
{
    open_dialog(KIND_CONFIRM, owner, title, msg, NULL, cb);
}

void dialog_alert(const char *title, const char *msg)
{
    sound_event(SND_DING);
    open_dialog(KIND_ALERT, NULL, title, msg, NULL, NULL);
}
