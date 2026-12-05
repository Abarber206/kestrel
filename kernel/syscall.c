/* Kestrel OS - system calls (int 0x80)
 * eax = call number, arguments in ebx, ecx, edx, esi, edi; result in eax.
 * Every pointer from a program is checked against its own address space. */
#include "kernel.h"

static bool user_ok(uint32_t addr, uint32_t len)
{
    if (addr < USER_BASE || addr + len < addr || addr + len > USER_TOP)
        return false;
    for (uint32_t pg = addr & ~0xFFFu; pg < addr + len; pg += PAGE_SIZE)
        if (!vmm_lookup(current->pagedir, pg) && !proc_grow_stack(pg))
            return false;
    return true;
}

static bool user_str(uint32_t addr, char *out, int max)
{
    for (int i = 0; i < max; i++) {
        if (!user_ok(addr + (uint32_t)i, 1))
            return false;
        out[i] = *(const char *)(addr + (uint32_t)i);
        if (!out[i])
            return true;
    }
    out[max - 1] = 0;
    return true;
}

static term_t *proc_terminal(void)
{
    if (current->term && !current->term->win->closing)
        return current->term;
    term_t *t = term_open(false);                  /* a console just for this program */
    if (!t)
        return NULL;
    char title[48];
    ksnprintf(title, sizeof title, "%s", current->name);
    wm_set_title(t->win, title);
    t->fg_pid = current->pid;
    current->term = t;
    return t;
}

/* ---- windows owned by programs ---- */
static void uw_key(window_t *w, int k)
{
    struct uevent ev = { EV_KEY, 0, 0, k, 0, w->id };
    proc_push_event(proc_by_pid((int)(uintptr_t)w->app), &ev);
}

static void uw_mouse(window_t *w, int x, int y, int what, int buttons)
{
    static const int map[] = { EV_MOUSE_DOWN, EV_MOUSE_MOVE, EV_MOUSE_UP, EV_MOUSE_DBL };
    struct uevent ev = { map[what], x, y, 0, buttons, w->id };
    proc_push_event(proc_by_pid((int)(uintptr_t)w->app), &ev);
}

static void uw_close(window_t *w)
{
    struct proc *p = proc_by_pid((int)(uintptr_t)w->app);
    if (!p)
        return;
    for (int i = 0; i < 8; i++)
        if (p->wins[i] == w->id) p->wins[i] = 0;
    struct uevent ev = { EV_CLOSE, 0, 0, 0, 0, w->id };
    proc_push_event(p, &ev);
}

/* the program redraws after EV_RESIZE; until then show the old picture */
static void uw_resize(window_t *w, surface_t *old)
{
    gfx_fill(&w->client, 0, 0, w->client.w, w->client.h, 0x000000);
    int cw = old->w < w->client.w ? old->w : w->client.w;
    int ch = old->h < w->client.h ? old->h : w->client.h;
    gfx_blit(&w->client, 0, 0, old, 0, 0, cw, ch);
    struct proc *p = proc_by_pid((int)(uintptr_t)w->app);
    if (!p)
        return;
    struct uevent ev = { EV_RESIZE, w->client.w, w->client.h, 0, 0, w->id };
    proc_push_event(p, &ev);
}

static window_t *my_window(uint32_t id)
{
    window_t *w = wm_find(id);
    if (!w || w->on_key != uw_key || (int)(uintptr_t)w->app != current->pid)
        return NULL;
    return w;
}

static void clip_to(window_t *w, int *x, int *y, int *cw, int *ch)
{
    if (*x < 0) { *cw += *x; *x = 0; }
    if (*y < 0) { *ch += *y; *y = 0; }
    if (*x + *cw > w->client.w) *cw = w->client.w - *x;
    if (*y + *ch > w->client.h) *ch = w->client.h - *y;
}

static uint32_t rng_state;

static int32_t sys_write(uint32_t fd, uint32_t buf, uint32_t len)
{
    if (fd != 1 && fd != 2) return -1;
    if (len > 65536 || !user_ok(buf, len)) return -1;
    term_t *t = proc_terminal();
    if (!t) return (int32_t)len;
    char chunk[257];
    uint32_t done = 0;
    while (done < len) {
        uint32_t n = len - done > 256 ? 256 : len - done;
        memcpy(chunk, (const void *)(buf + done), n);
        chunk[n] = 0;
        for (uint32_t i = 0; i < n; i++) if (!chunk[i]) chunk[i] = ' ';
        term_write(t, chunk);
        done += n;
    }
    return (int32_t)len;
}

static int32_t sys_read(uint32_t fd, uint32_t buf, uint32_t len)
{
    if (fd != 0 || !user_ok(buf, len)) return -1;
    term_t *t = proc_terminal();
    if (!t) return 0;
    if (!t->fg_pid) t->fg_pid = current->pid;      /* keyboard goes to us now */
    while (!current->inready) {
        if (t->fg_pid != current->pid) return 0;   /* someone else owns the keyboard */
        proc_block(W_STDIN, 0);
        if (!current->term) return 0;              /* terminal closed */
    }
    uint32_t n = (uint32_t)current->inlen < len ? (uint32_t)current->inlen : len;
    memcpy((void *)buf, current->inbuf, n);
    current->inlen = 0;
    current->inready = false;
    return (int32_t)n;
}

static int32_t sys_sbrk(int32_t incr)
{
    uint32_t old = current->brk;
    if (incr <= 0) return (int32_t)old;
    uint32_t want = old + (uint32_t)incr;
    if (want < old || want > 0xA0000000u) return -1;
    for (uint32_t a = (old + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1); a < want; a += PAGE_SIZE) {
        if (vmm_lookup(current->pagedir, a)) continue;
        uint32_t f = pmm_alloc();
        if (!f) return -1;
        memset((void *)f, 0, PAGE_SIZE);
        if (!vmm_map_user(current->pagedir, a, f)) { pmm_free(f); return -1; }
    }
    current->brk = want;
    return (int32_t)old;
}

static int32_t sys_readfile(uint32_t upath, uint32_t buf, uint32_t max)
{
    char path[256], abs[256];
    if (!user_str(upath, path, sizeof path) || !user_ok(buf, max)) return FS_EINVAL;
    fs_join(current->term ? current->term->cwd : "/", path, abs);
    void *data;
    uint32_t size;
    int r = fs_read(abs, &data, &size);
    if (r) return r;
    memcpy((void *)buf, data, size < max ? size : max);
    kfree(data);
    return (int32_t)size;
}

static int32_t sys_writefile(uint32_t upath, uint32_t buf, uint32_t len)
{
    char path[256], abs[256];
    if (len > 8u << 20 || !user_str(upath, path, sizeof path) || !user_ok(buf, len)) return FS_EINVAL;
    fs_join(current->term ? current->term->cwd : "/", path, abs);
    void *copy = kmalloc(len ? len : 1);
    if (!copy) return FS_ENOSPC;
    memcpy(copy, (const void *)buf, len);
    int r = fs_write(abs, copy, len);
    kfree(copy);
    return r;
}

static int32_t sys_win_create(uint32_t utitle, uint32_t cw, uint32_t ch)
{
    char title[48];
    if (!user_str(utitle, title, sizeof title)) return -1;
    int slot = -1;
    for (int i = 0; i < 8; i++) if (!current->wins[i]) { slot = i; break; }
    if (slot < 0) return -1;
    if (cw < 40) cw = 40;
    if (ch < 20) ch = 20;
    if ((int)cw > fb_width() - 40) cw = (uint32_t)fb_width() - 40;
    if ((int)ch > fb_height() - 90) ch = (uint32_t)fb_height() - 90;
    window_t *w = wm_create(title, (int)cw, (int)ch);
    if (!w) return -1;
    w->app = (void *)(uintptr_t)current->pid;
    w->on_key = uw_key;
    w->on_mouse = uw_mouse;
    w->on_close = uw_close;
    w->hover_moves = true;
    gfx_fill(&w->client, 0, 0, w->client.w, w->client.h, 0x000000);
    wm_invalidate_client(w, 0, 0, w->client.w, w->client.h);
    current->wins[slot] = w->id;
    return (int32_t)w->id;
}

static int32_t sys_win_blit(uint32_t id, uint32_t uinfo)
{
    window_t *w = my_window(id);
    if (!w || !user_ok(uinfo, sizeof(struct ublit))) return -1;
    struct ublit b = *(struct ublit *)uinfo;
    if (b.w <= 0 || b.h <= 0 || b.stride < b.w || b.w > 4096 || b.h > 4096) return -1;
    if (!user_ok(b.pixels, (uint32_t)(b.stride * (b.h - 1) + b.w) * 4)) return -1;
    int x = b.x, y = b.y, cw = b.w, ch = b.h;
    int sx = x < 0 ? -x : 0, sy = y < 0 ? -y : 0;
    clip_to(w, &x, &y, &cw, &ch);
    for (int r = 0; r < ch; r++)
        memcpy(w->client.px + (y + r) * w->client.stride + x,
               (const uint32_t *)b.pixels + (sy + r) * b.stride + sx, (size_t)cw * 4);
    if (cw > 0 && ch > 0) wm_invalidate_client(w, x, y, cw, ch);
    return 0;
}

static int32_t sys_win_fill(uint32_t id, uint32_t urect, uint32_t color)
{
    window_t *w = my_window(id);
    if (!w || !user_ok(urect, 16)) return -1;
    int32_t *r = (int32_t *)urect;
    int x = r[0], y = r[1], cw = r[2], ch = r[3];
    clip_to(w, &x, &y, &cw, &ch);
    if (cw <= 0 || ch <= 0) return 0;
    gfx_fill(&w->client, x, y, cw, ch, color);
    wm_invalidate_client(w, x, y, cw, ch);
    return 0;
}

static int32_t sys_win_text(uint32_t id, uint32_t xy, uint32_t ustr, uint32_t color, uint32_t bg)
{
    window_t *w = my_window(id);
    char s[128];
    if (!w || !user_str(ustr, s, sizeof s)) return -1;
    int x = (int16_t)(xy & 0xFFFF), y = (int16_t)(xy >> 16);
    gfx_text(&w->client, x, y, s, color, bg & 0xFFFFFF, (bg & 0xFF000000u) != 0);
    int cw = (int)strlen(s) * 8, ch = 16;
    clip_to(w, &x, &y, &cw, &ch);
    if (cw > 0 && ch > 0) wm_invalidate_client(w, x, y, cw, ch);
    return 0;
}

static int32_t sys_win_event(uint32_t uev, uint32_t timeout)
{
    if (!user_ok(uev, sizeof(struct uevent))) return -1;
    if (current->evhead == current->evtail && timeout) {
        proc_block(W_EVENT, timeout == 0xFFFFFFFFu ? 0 : timeout);
    }
    if (current->evhead == current->evtail) return 0;
    *(struct uevent *)uev = current->evq[current->evtail];
    current->evtail = (current->evtail + 1) % EVQ;
    return 1;
}

static int32_t sys_win_title(uint32_t id, uint32_t ustr)
{
    window_t *w = my_window(id);
    char s[48];
    if (!w || !user_str(ustr, s, sizeof s)) return -1;
    wm_set_title(w, s);
    return 0;
}

void syscall_dispatch(struct regs *r)
{
    uint32_t a = r->ebx, b = r->ecx, c = r->edx, d = r->esi, e = r->edi;
    int32_t ret = -1;
    switch (r->eax) {
    case SYS_EXIT:
        proc_exit((int32_t)a, NULL);
        break;
    case SYS_WRITE: ret = sys_write(a, b, c); break;
    case SYS_READ: ret = sys_read(a, b, c); break;
    case SYS_SLEEP:
        if (a) proc_block(W_SLEEP, a);
        ret = 0;
        break;
    case SYS_TIME: ret = (int32_t)timer_ms(); break;
    case SYS_GETPID: ret = current->pid; break;
    case SYS_SBRK: ret = sys_sbrk((int32_t)a); break;
    case SYS_READFILE: ret = sys_readfile(a, b, c); break;
    case SYS_WRITEFILE: ret = sys_writefile(a, b, c); break;
    case SYS_WIN_CREATE: ret = sys_win_create(a, b, c); break;
    case SYS_WIN_CLOSE: {
        window_t *w = my_window(a);
        if (w) {
            for (int i = 0; i < 8; i++) if (current->wins[i] == w->id) current->wins[i] = 0;
            w->app = NULL;
            wm_close(w);
            ret = 0;
        }
        break;
    }
    case SYS_WIN_FILL: ret = sys_win_fill(a, b, c); break;
    case SYS_WIN_TEXT: ret = sys_win_text(a, b, c, d, e); break;
    case SYS_WIN_BLIT: ret = sys_win_blit(a, b); break;
    case SYS_WIN_EVENT: ret = sys_win_event(a, b); break;
    case SYS_WIN_TITLE: ret = sys_win_title(a, b); break;
    case SYS_RANDOM: {
        if (!rng_state) {
            uint32_t lo, hi;
            __asm__ volatile ("rdtsc" : "=a"(lo), "=d"(hi));
            rng_state = lo ^ (hi << 7) ^ timer_ticks() ^ 0x9E3779B9u;
        }
        rng_state ^= rng_state << 13;
        rng_state ^= rng_state >> 17;
        rng_state ^= rng_state << 5;
        ret = (int32_t)(rng_state & 0x7FFFFFFF);
        break;
    }
    case SYS_DATE:
        if (user_ok(a, sizeof(struct rtc_time))) { rtc_read((struct rtc_time *)a); ret = 0; }
        break;
    case SYS_FONT:
        if (user_ok(a, 4096)) { gfx_copy_font((void *)a); ret = 0; }
        break;
    case SYS_YIELD:
        schedule();
        ret = 0;
        break;
    case SYS_WIN_RESIZABLE: {
        window_t *w = my_window(a);
        if (w) {
            w->on_resize = uw_resize;
            wm_set_resizable(w, b < 40 ? 40 : (int)b, c < 20 ? 20 : (int)c);
            ret = 0;
        }
        break;
    }
    case SYS_WIN_SIZE: {
        window_t *w = my_window(a);
        if (w) ret = w->client.w << 16 | w->client.h;
        break;
    }
    case SYS_SOUND:
        if (a == 0) sound_note((int)b, (int)c, (int)(d & 0xFF), (int)((d >> 8) & 0xFF), (int)e);
        else if (a == 1) sound_event((int)b);
        else if (a == 2) sound_stop_all();
        ret = 0;
        break;
    case SYS_PLAYFILE: {
        char path[256], abs[256];
        if (!user_str(a, path, sizeof path)) break;
        fs_join(current->term ? current->term->cwd : "/", path, abs);
        void *data;
        uint32_t size;
        if (fs_read(abs, &data, &size) != 0) break;
        const char *why;
        ret = sound_play_wav(data, size, &why) < 0 ? -1 : 0;
        kfree(data);
        break;
    }
    case SYS_SETTINGS:              /* a = what: 0 = theme title colours */
        if (a == 0 && user_ok(b, 8)) {
            ((uint32_t *)b)[0] = g_col_navy;
            ((uint32_t *)b)[1] = g_col_sky;
            ret = 0;
        }
        break;
    }
    r->eax = (uint32_t)ret;
}
