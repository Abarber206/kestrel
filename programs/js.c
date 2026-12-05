/* js - JavaScript for Kestrel.
 *
 *   js                 a JavaScript prompt (type code, see the answer)
 *   js game.js [args]  run a program; it keeps running while it has windows or timers
 *   js -e "code"       run one line
 *
 * The language itself is QuickJS by Fabrice Bellard and Charlie Gordon (third_party/quickjs).
 * This file connects it to Kestrel: the terminal, files, windows, drawing, sound and an event
 * loop for timers and window events. The friendlier JavaScript API is in js_prelude.js. */
#include "kestrel.h"
#include <math.h>
#include "quickjs.h"
#include "js_prelude.h"          /* js_prelude.js as a C string (made by the Makefile) */

static JSRuntime *rt;
static JSContext *ctx;
static JSValue fn_event, fn_timers, fn_wait, fn_inspect, fn_report, fn_wincount, fn_stoptimers;
static bool had_window;

/* ------------------------------------------------------------------ text */

/* code page 437, the PC font: what each byte 128-255 looks like in Unicode */
static const uint16_t cp437[128] = {
    0x00c7,0x00fc,0x00e9,0x00e2,0x00e4,0x00e0,0x00e5,0x00e7,0x00ea,0x00eb,0x00e8,0x00ef,0x00ee,0x00ec,0x00c4,0x00c5,
    0x00c9,0x00e6,0x00c6,0x00f4,0x00f6,0x00f2,0x00fb,0x00f9,0x00ff,0x00d6,0x00dc,0x00a2,0x00a3,0x00a5,0x20a7,0x0192,
    0x00e1,0x00ed,0x00f3,0x00fa,0x00f1,0x00d1,0x00aa,0x00ba,0x00bf,0x2310,0x00ac,0x00bd,0x00bc,0x00a1,0x00ab,0x00bb,
    0x2591,0x2592,0x2593,0x2502,0x2524,0x2561,0x2562,0x2556,0x2555,0x2563,0x2551,0x2557,0x255d,0x255c,0x255b,0x2510,
    0x2514,0x2534,0x252c,0x251c,0x2500,0x253c,0x255e,0x255f,0x255a,0x2554,0x2569,0x2566,0x2560,0x2550,0x256c,0x2567,
    0x2568,0x2564,0x2565,0x2559,0x2558,0x2552,0x2553,0x256b,0x256a,0x2518,0x250c,0x2588,0x2584,0x258c,0x2590,0x2580,
    0x03b1,0x00df,0x0393,0x03c0,0x03a3,0x03c3,0x00b5,0x03c4,0x03a6,0x0398,0x03a9,0x03b4,0x221e,0x03c6,0x03b5,0x2229,
    0x2261,0x00b1,0x2265,0x2264,0x2320,0x2321,0x00f7,0x2248,0x00b0,0x2219,0x00b7,0x221a,0x207f,0x00b2,0x25a0,0x00a0,
};

/* UTF-8 (how JavaScript strings come out) to the PC font, in place; returns the new length */
static int utf8_to_pc(char *s, int len)
{
    int o = 0;
    for (int i = 0; i < len;) {
        unsigned c = (unsigned char)s[i];
        unsigned cp = c, extra = 0;
        if (c >= 0xf0) { cp = c & 7; extra = 3; }
        else if (c >= 0xe0) { cp = c & 15; extra = 2; }
        else if (c >= 0xc0) { cp = c & 31; extra = 1; }
        i++;
        for (unsigned j = 0; j < extra && i < len; j++, i++) cp = (cp << 6) | ((unsigned char)s[i] & 63);
        if (cp < 128) { s[o++] = (char)cp; continue; }
        char out = '?';
        for (int b = 0; b < 128; b++) if (cp437[b] == cp) { out = (char)(128 + b); break; }
        if (cp == 0x2014 || cp == 0x2013) out = '-';
        if (cp == 0x2018 || cp == 0x2019) out = '\'';
        if (cp == 0x201c || cp == 0x201d) out = '"';
        if (cp == 0x2026) { s[o++] = '.'; s[o++] = '.'; out = '.'; }     /* ... fits: it was 3 bytes */
        s[o++] = out;
    }
    return o;
}

static void out_text(const char *s, size_t len)
{
    while (len) {
        char buf[1024];
        int n = len > sizeof buf ? (int)sizeof buf : (int)len;
        /* don't cut a UTF-8 character in half */
        if ((size_t)n < len) while (n > 1 && ((unsigned char)s[n] & 0xc0) == 0x80) n--;
        memcpy(buf, s, (size_t)n);
        int m = utf8_to_pc(buf, n);
        write(1, buf, m);
        s += n;
        len -= (size_t)n;
    }
}

static void report_exception(void)
{
    JSValue e = JS_GetException(ctx);
    JSValue r = JS_Call(ctx, fn_report, JS_UNDEFINED, 1, (JSValueConst *)&e);
    if (JS_IsException(r)) {                      /* reporting failed too: say something plain */
        JSValue e2 = JS_GetException(ctx);
        const char *s = JS_ToCString(ctx, e);
        printf("Uncaught %s\n", s ? s : "exception");
        if (s) JS_FreeCString(ctx, s);
        JS_FreeValue(ctx, e2);
    }
    JS_FreeValue(ctx, r);
    JS_FreeValue(ctx, e);
}

/* ------------------------------------------------------------------ windows */

#define MAXWIN 8
struct jswin { int id; canvas_t *cv; JSValue buf; bool open, dirty; };
static struct jswin wins[MAXWIN];

static struct jswin *win_arg(JSValueConst v)
{
    int32_t i;
    if (JS_ToInt32(ctx, &i, v) || i < 0 || i >= MAXWIN || !wins[i].open) return NULL;
    return &wins[i];
}

static void drop_pixels(struct jswin *w)
{
    if (!JS_IsUndefined(w->buf)) {
        JS_DetachArrayBuffer(ctx, w->buf);       /* old Uint32Arrays now read as empty, never as freed memory */
        JS_FreeValue(ctx, w->buf);
        w->buf = JS_UNDEFINED;
    }
}

static void forget_window(struct jswin *w)
{
    drop_pixels(w);
    canvas_free(w->cv);
    w->cv = NULL;
    w->open = false;
    w->dirty = false;
}

static void present_all(void)
{
    for (int i = 0; i < MAXWIN; i++)
        if (wins[i].open && wins[i].dirty) {
            win_show(wins[i].id, wins[i].cv);
            wins[i].dirty = false;
        }
}

/* ------------------------------------------------------------------ native functions */

#define NATIVE(name) static JSValue name(JSContext *c, JSValueConst this_val, int argc, JSValueConst *argv)
static int ival(JSValueConst v) { int32_t i = 0; JS_ToInt32(ctx, &i, v); return i; }

NATIVE(k_write)
{
    size_t len;
    const char *s = JS_ToCStringLen(c, &len, argv[0]);
    if (!s) return JS_EXCEPTION;
    out_text(s, len);
    JS_FreeCString(c, s);
    return JS_UNDEFINED;
}

NATIVE(k_readline)
{
    char buf[512];
    int n = read(0, buf, (int)sizeof buf - 1);
    if (n <= 0) return JS_NULL;                   /* no terminal, or it closed */
    if (buf[n - 1] == '\n') n--;
    return JS_NewStringLen(c, buf, (size_t)n);
}

NATIVE(k_now) { return JS_NewFloat64(c, (double)uptime_ms()); }
NATIVE(k_sleep) { int ms = ival(argv[0]); if (ms > 0) sleep_ms(ms); return JS_UNDEFINED; }
NATIVE(k_exit) { exit(ival(argv[0])); }

static void free_buffer(JSRuntime *r, void *opaque, void *ptr) { free(ptr); }

NATIVE(k_readfile)
{
    const char *path = JS_ToCString(c, argv[0]);
    if (!path) return JS_EXCEPTION;
    bool binary = JS_ToBool(c, argv[1]);
    char probe;
    int size = read_file(path, &probe, 1);
    JSValue r = JS_NULL;
    if (size >= 0) {
        char *data = malloc((size_t)size + 1);
        if (!data) { JS_FreeCString(c, path); return JS_ThrowOutOfMemory(c); }
        if (size) read_file(path, data, size);
        if (binary) {
            r = JS_NewArrayBuffer(c, (uint8_t *)data, (size_t)size, free_buffer, NULL, 0);
        } else {
            /* text files from Kestrel's apps use \r\n line ends */
            int o = 0;
            for (int i = 0; i < size; i++) if (!(data[i] == '\r' && i + 1 < size && data[i + 1] == '\n')) data[o++] = data[i];
            r = JS_NewStringLen(c, data, (size_t)o);
            free(data);
        }
    }
    JS_FreeCString(c, path);
    return r;
}

NATIVE(k_writefile)
{
    const char *path = JS_ToCString(c, argv[0]);
    if (!path) return JS_EXCEPTION;
    int r;
    if (JS_IsArrayBuffer(argv[1])) {
        size_t len;
        uint8_t *p = JS_GetArrayBuffer(c, &len, argv[1]);
        r = p ? write_file(path, p, (int)len) : -1;
    } else {
        size_t len;
        const char *s = JS_ToCStringLen(c, &len, argv[1]);
        if (!s) { JS_FreeCString(c, path); return JS_EXCEPTION; }
        r = write_file(path, s, (int)len);
        JS_FreeCString(c, s);
    }
    JS_FreeCString(c, path);
    return JS_NewBool(c, r >= 0);
}

NATIVE(k_winopen)
{
    int slot = -1;
    for (int i = 0; i < MAXWIN; i++) if (!wins[i].open) { slot = i; break; }
    if (slot < 0) return JS_NewInt32(c, -1);
    const char *title = JS_ToCString(c, argv[0]);
    if (!title) return JS_EXCEPTION;
    int w = ival(argv[1]), h = ival(argv[2]);
    int id = win_create(title, w, h);
    JS_FreeCString(c, title);
    if (id < 0) return JS_NewInt32(c, -1);
    win_size(id, &w, &h);                         /* the system may have made it smaller */
    canvas_t *cv = canvas_new(w, h);
    if (!cv) { win_close(id); return JS_ThrowOutOfMemory(c); }
    wins[slot] = (struct jswin){ id, cv, JS_UNDEFINED, true, true };
    had_window = true;
    return JS_NewInt32(c, slot);
}

NATIVE(k_winclose)
{
    struct jswin *w = win_arg(argv[0]);
    if (w) { win_close(w->id); forget_window(w); }
    return JS_UNDEFINED;
}

NATIVE(k_wintitle)
{
    struct jswin *w = win_arg(argv[0]);
    const char *s = JS_ToCString(c, argv[1]);
    if (!s) return JS_EXCEPTION;
    if (w) win_title(w->id, s);
    JS_FreeCString(c, s);
    return JS_UNDEFINED;
}

NATIVE(k_winresizable)
{
    struct jswin *w = win_arg(argv[0]);
    if (w) win_resizable(w->id, ival(argv[1]), ival(argv[2]));
    return JS_UNDEFINED;
}

NATIVE(k_winsize)
{
    struct jswin *w = win_arg(argv[0]);
    JSValue a = JS_NewArray(c);
    JS_SetPropertyUint32(c, a, 0, JS_NewInt32(c, w ? w->cv->w : 0));
    JS_SetPropertyUint32(c, a, 1, JS_NewInt32(c, w ? w->cv->h : 0));
    return a;
}

#define DRAW(name, body) NATIVE(name) { struct jswin *w = win_arg(argv[0]); if (w) { canvas_t *cv = w->cv; body; w->dirty = true; } return JS_UNDEFINED; }
DRAW(k_fill, cv_fill(cv, ival(argv[1]), ival(argv[2]), ival(argv[3]), ival(argv[4]), (uint32_t)ival(argv[5])))
DRAW(k_pixel, cv_pixel(cv, ival(argv[1]), ival(argv[2]), (uint32_t)ival(argv[3])))
DRAW(k_rect, cv_rect(cv, ival(argv[1]), ival(argv[2]), ival(argv[3]), ival(argv[4]), (uint32_t)ival(argv[5])))
DRAW(k_disc, cv_disc(cv, ival(argv[1]), ival(argv[2]), ival(argv[3]), (uint32_t)ival(argv[4])))
DRAW(k_ring, cv_ring(cv, ival(argv[1]), ival(argv[2]), ival(argv[3]), (uint32_t)ival(argv[4])))
DRAW(k_bevel, cv_bevel(cv, ival(argv[1]), ival(argv[2]), ival(argv[3]), ival(argv[4]), JS_ToBool(c, argv[5])))
DRAW(k_line, {
    int r = ival(argv[6]);
    if (r > 0) cv_thick_line(cv, ival(argv[1]), ival(argv[2]), ival(argv[3]), ival(argv[4]), r, (uint32_t)ival(argv[5]));
    else cv_line(cv, ival(argv[1]), ival(argv[2]), ival(argv[3]), ival(argv[4]), (uint32_t)ival(argv[5]));
})

NATIVE(k_text)
{
    struct jswin *w = win_arg(argv[0]);
    size_t len;
    const char *s = JS_ToCStringLen(c, &len, argv[3]);
    if (!s) return JS_EXCEPTION;
    if (w) {
        char *t = malloc(len + 1);
        if (t) {
            memcpy(t, s, len);
            t[utf8_to_pc(t, (int)len)] = 0;
            int scale = ival(argv[5]);
            if (scale > 1) cv_text_big(w->cv, ival(argv[1]), ival(argv[2]), t, (uint32_t)ival(argv[4]), scale);
            else cv_text(w->cv, ival(argv[1]), ival(argv[2]), t, (uint32_t)ival(argv[4]));
            free(t);
            w->dirty = true;
        }
    }
    JS_FreeCString(c, s);
    return JS_UNDEFINED;
}

NATIVE(k_button)
{
    struct jswin *w = win_arg(argv[0]);
    const char *s = JS_ToCString(c, argv[5]);
    if (!s) return JS_EXCEPTION;
    if (w) {
        cv_button(w->cv, ival(argv[1]), ival(argv[2]), ival(argv[3]), ival(argv[4]), s, (uint32_t)ival(argv[6]), JS_ToBool(c, argv[7]));
        w->dirty = true;
    }
    JS_FreeCString(c, s);
    return JS_UNDEFINED;
}

/* a filled polygon, by scanlines (even-odd rule) */
NATIVE(k_polygon)
{
    struct jswin *w = win_arg(argv[0]);
    if (!w) return JS_UNDEFINED;
    int64_t n64 = 0;
    JSValue lenv = JS_GetPropertyStr(c, argv[1], "length");
    JS_ToInt64(c, &n64, lenv);
    JS_FreeValue(c, lenv);
    int n = (int)(n64 / 2);
    if (n < 3 || n > 4096) return JS_UNDEFINED;
    int *pt = malloc(sizeof(int) * 2 * (size_t)n), *xs = malloc(sizeof(int) * (size_t)n);
    if (!pt || !xs) { free(pt); free(xs); return JS_ThrowOutOfMemory(c); }
    int ymin = 1 << 30, ymax = -(1 << 30);
    for (int i = 0; i < 2 * n; i++) {
        JSValue v = JS_GetPropertyUint32(c, argv[1], (uint32_t)i);
        pt[i] = ival(v);
        JS_FreeValue(c, v);
        if (i & 1) { if (pt[i] < ymin) ymin = pt[i]; if (pt[i] > ymax) ymax = pt[i]; }
    }
    uint32_t col = (uint32_t)ival(argv[2]);
    if (ymin < 0) ymin = 0;
    if (ymax >= w->cv->h) ymax = w->cv->h - 1;
    for (int y = ymin; y <= ymax; y++) {
        int k = 0;
        for (int i = 0, j = n - 1; i < n; j = i++) {
            int yi = pt[2 * i + 1], yj = pt[2 * j + 1];
            if ((yi <= y && yj > y) || (yj <= y && yi > y)) {
                int xi = pt[2 * i], xj = pt[2 * j];
                xs[k++] = xi + (int)((int64_t)(y - yi) * (xj - xi) / (yj - yi));
            }
        }
        for (int a = 1; a < k; a++) { int t = xs[a], b = a; while (b > 0 && xs[b - 1] > t) { xs[b] = xs[b - 1]; b--; } xs[b] = t; }
        for (int a = 0; a + 1 < k; a += 2) cv_fill(w->cv, xs[a], y, xs[a + 1] - xs[a] + 1, 1, col);
    }
    free(pt);
    free(xs);
    w->dirty = true;
    return JS_UNDEFINED;
}

/* draw an image (a Uint32Array of 0xRRGGBB pixels, iw wide) at x, y; pixels equal to
 * `key` are see-through (key -1: none) */
NATIVE(k_blit)
{
    struct jswin *w = win_arg(argv[0]);
    if (!w) return JS_UNDEFINED;
    size_t off, len, bpe, size;
    JSValue ab = JS_GetTypedArrayBuffer(c, argv[1], &off, &len, &bpe);
    if (JS_IsException(ab)) return JS_EXCEPTION;
    uint8_t *base = JS_GetArrayBuffer(c, &size, ab);
    JS_FreeValue(c, ab);
    int iw = ival(argv[2]), ih = ival(argv[3]), x = ival(argv[4]), y = ival(argv[5]), key = ival(argv[6]);
    if (!base || bpe != 4 || iw <= 0 || ih <= 0 || (size_t)iw * ih * 4 > len) return JS_UNDEFINED;
    const uint32_t *src = (const uint32_t *)(base + off);
    canvas_t *cv = w->cv;
    int x0 = x < 0 ? -x : 0, y0 = y < 0 ? -y : 0;
    int x1 = x + iw > cv->w ? cv->w - x : iw, y1 = y + ih > cv->h ? cv->h - y : ih;
    for (int r = y0; r < y1; r++) {
        const uint32_t *s = src + r * iw;
        uint32_t *d = cv->px + (y + r) * cv->w + x;
        if (key < 0) memcpy(d + x0, s + x0, (size_t)(x1 - x0) * 4);
        else for (int i = x0; i < x1; i++) if ((s[i] & 0xffffff) != (uint32_t)key) d[i] = s[i] & 0xffffff;
    }
    w->dirty = true;
    return JS_UNDEFINED;
}

static void no_free(JSRuntime *r, void *opaque, void *ptr) { }

NATIVE(k_pixels)
{
    struct jswin *w = win_arg(argv[0]);
    if (!w) return JS_UNDEFINED;
    if (JS_IsUndefined(w->buf))
        w->buf = JS_NewArrayBuffer(c, (uint8_t *)w->cv->px, (size_t)w->cv->w * w->cv->h * 4, no_free, NULL, 0);
    w->dirty = true;                              /* whoever asks for the pixels probably changes them */
    /* QuickJS's constructor reads all three arguments, so pass them all */
    JSValue args[3] = { JS_DupValue(c, w->buf), JS_NewInt32(c, 0), JS_UNDEFINED };
    JSValue arr = JS_NewTypedArray(c, 3, (JSValueConst *)args, JS_TYPED_ARRAY_UINT32);
    JS_FreeValue(c, args[0]);
    return arr;
}

NATIVE(k_present)
{
    struct jswin *w = win_arg(argv[0]);
    if (w) { win_show(w->id, w->cv); w->dirty = false; }
    return JS_UNDEFINED;
}

NATIVE(k_note)
{
    play_note(ival(argv[0]), ival(argv[1]), ival(argv[2]), ival(argv[3]), ival(argv[4]));
    return JS_UNDEFINED;
}
NATIVE(k_syssound) { system_sound(ival(argv[0])); return JS_UNDEFINED; }
NATIVE(k_stopsounds) { stop_sounds(); return JS_UNDEFINED; }
NATIVE(k_playfile)
{
    const char *p = JS_ToCString(c, argv[0]);
    if (!p) return JS_EXCEPTION;
    int r = play_file(p);
    JS_FreeCString(c, p);
    return JS_NewBool(c, r == 0);
}

static const struct { const char *name; JSCFunction *fn; int args; } natives[] = {
    { "write", k_write, 1 }, { "readLine", k_readline, 0 }, { "now", k_now, 0 }, { "sleep", k_sleep, 1 },
    { "exit", k_exit, 1 }, { "readFile", k_readfile, 2 }, { "writeFile", k_writefile, 2 },
    { "winOpen", k_winopen, 3 }, { "winClose", k_winclose, 1 }, { "winTitle", k_wintitle, 2 },
    { "winResizable", k_winresizable, 3 }, { "winSize", k_winsize, 1 },
    { "fill", k_fill, 6 }, { "pixel", k_pixel, 4 }, { "rect", k_rect, 6 }, { "disc", k_disc, 5 },
    { "ring", k_ring, 5 }, { "bevel", k_bevel, 6 }, { "line", k_line, 7 }, { "text", k_text, 6 },
    { "button", k_button, 8 }, { "polygon", k_polygon, 3 }, { "blit", k_blit, 7 }, { "pixels", k_pixels, 1 }, { "present", k_present, 1 },
    { "note", k_note, 5 }, { "sysSound", k_syssound, 1 }, { "stopSounds", k_stopsounds, 0 }, { "playFile", k_playfile, 1 },
};

/* ------------------------------------------------------------------ modules (import ... from "./x.js") */

static JSModuleDef *load_module(JSContext *c, const char *name, void *opaque)
{
    char probe;
    int size = read_file(name, &probe, 1);
    if (size < 0) {
        JS_ThrowReferenceError(c, "can't find module '%s'", name);
        return NULL;
    }
    char *src = malloc((size_t)size + 1);
    if (!src) { JS_ThrowOutOfMemory(c); return NULL; }
    read_file(name, src, size);
    src[size] = 0;
    JSValue f = JS_Eval(c, src, (size_t)size, name, JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY);
    free(src);
    if (JS_IsException(f)) return NULL;
    JSModuleDef *m = JS_VALUE_GET_PTR(f);
    JS_FreeValue(c, f);
    return m;
}

/* ------------------------------------------------------------------ the event loop */

static void run_jobs(void)
{
    JSContext *jc;
    int r;
    while ((r = JS_ExecutePendingJob(rt, &jc)) != 0)
        if (r < 0) report_exception();
}

static void call0(JSValue fn)
{
    JSValue r = JS_Call(ctx, fn, JS_UNDEFINED, 0, NULL);
    if (JS_IsException(r)) report_exception();
    JS_FreeValue(ctx, r);
}

static double call_number(JSValue fn)
{
    double d = -1;
    JSValue r = JS_Call(ctx, fn, JS_UNDEFINED, 0, NULL);
    if (JS_IsException(r)) report_exception();
    else JS_ToFloat64(ctx, &d, r);
    JS_FreeValue(ctx, r);
    return d;
}

static void dispatch(const struct event *ev)
{
    int slot = -1;
    for (int i = 0; i < MAXWIN; i++) if (wins[i].open && (uint32_t)wins[i].id == ev->win) slot = i;
    if (slot < 0) return;
    struct jswin *w = &wins[slot];
    if (ev->type == EV_CLOSE) {
        forget_window(w);                         /* the window manager already closed it */
    } else if (ev->type == EV_RESIZE) {
        /* a new canvas the new size, keeping the old picture in the corner */
        canvas_t *nc = canvas_new(ev->x, ev->y);
        if (!nc) return;
        cv_blit(nc, 0, 0, w->cv, 0, 0, w->cv->w < nc->w ? w->cv->w : nc->w, w->cv->h < nc->h ? w->cv->h : nc->h);
        drop_pixels(w);
        canvas_free(w->cv);
        w->cv = nc;
        w->dirty = true;
    }
    JSValue a[6] = { JS_NewInt32(ctx, ev->type), JS_NewInt32(ctx, slot), JS_NewInt32(ctx, ev->x),
                     JS_NewInt32(ctx, ev->y), JS_NewInt32(ctx, ev->key), JS_NewInt32(ctx, ev->buttons) };
    JSValue r = JS_Call(ctx, fn_event, JS_UNDEFINED, 6, a);
    if (JS_IsException(r)) report_exception();
    JS_FreeValue(ctx, r);
}

static int open_windows(void)
{
    int n = 0;
    for (int i = 0; i < MAXWIN; i++) n += wins[i].open;
    return n;
}

/* keep going while the program has windows open or timers waiting */
static void run_loop(void)
{
    for (;;) {
        run_jobs();
        present_all();
        int nwin = open_windows();
        if (had_window && nwin == 0) { call0(fn_stoptimers); had_window = false; break; }   /* last window closed */
        double wait = call_number(fn_wait);
        if (wait < 0 && nwin == 0) break;        /* nothing left to do */
        int timeout = wait < 0 ? -1 : (int)ceil(wait);
        struct event ev;
        if (nwin) {
            if (win_event(&ev, timeout) == 1) {
                dispatch(&ev);
                /* take everything else that's waiting before drawing again */
                for (int i = 0; i < 64 && open_windows() && win_event(&ev, 0) == 1; i++) {
                    run_jobs();
                    dispatch(&ev);
                }
            }
        } else if (timeout > 0) {
            sleep_ms(timeout);
        }
        call0(fn_timers);
    }
}

/* ------------------------------------------------------------------ running code */

static int eval_text(const char *src, size_t len, const char *name, bool module, bool show_result)
{
    int flags = module ? JS_EVAL_TYPE_MODULE : JS_EVAL_TYPE_GLOBAL;
    JSValue r = JS_Eval(ctx, src, len, name, flags);
    if (JS_IsException(r)) { report_exception(); return -1; }
    if (show_result && !JS_IsUndefined(r)) {
        JSValue s = JS_Call(ctx, fn_inspect, JS_UNDEFINED, 1, (JSValueConst *)&r);
        if (JS_IsException(s)) report_exception();
        else {
            size_t n;
            const char *t = JS_ToCStringLen(ctx, &n, s);
            if (t) { out_text(t, n); out_text("\n", 1); JS_FreeCString(ctx, t); }
        }
        JS_FreeValue(ctx, s);
    }
    JS_FreeValue(ctx, r);
    return 0;
}

static int run_file(const char *path)
{
    char probe;
    int size = read_file(path, &probe, 1);
    if (size < 0) {
        printf("js: can't open %s\n", path);
        return 1;
    }
    char *src = malloc((size_t)size + 1);
    if (!src) { printf("js: %s is too big\n", path); return 1; }
    read_file(path, src, size);
    src[size] = 0;
    /* a "#!" first line is allowed, like on other systems */
    if (size > 1 && src[0] == '#' && src[1] == '!') for (int i = 0; i < size && src[i] != '\n'; i++) src[i] = ' ';
    bool module = JS_DetectModule(src, (size_t)size);
    int r = eval_text(src, (size_t)size, path, module, false);
    free(src);
    run_loop();
    return r < 0 ? 1 : 0;
}

/* is this text finished, or is a bracket or string still open? */
static bool incomplete(const char *s)
{
    int depth = 0;
    char quote = 0;
    for (; *s; s++) {
        if (quote) {
            if (*s == '\\' && s[1]) s++;
            else if (*s == quote) quote = 0;
            continue;
        }
        if (*s == '/' && s[1] == '/') { while (*s && *s != '\n') s++; if (!*s) break; continue; }
        if (*s == '"' || *s == '\'' || *s == '`') quote = *s;
        else if (*s == '(' || *s == '[' || *s == '{') depth++;
        else if (*s == ')' || *s == ']' || *s == '}') depth--;
    }
    return depth > 0 || quote == '`';
}

static void repl(void)
{
    printf("Kestrel JavaScript, with QuickJS %s.\n", QJS_VERSION);
    printf("Type JavaScript and press Enter. Try  1 + 2  or  new Window(\"Hi\", 200, 100)\n");
    printf("Type .help for more, or .exit (or Ctrl+C) to leave.\n");
    static char code[16384];
    char line[512];
    for (;;) {
        size_t len = 0;
        code[0] = 0;
        out_text("> ", 2);
        for (;;) {
            int n = read(0, line, (int)sizeof line - 1);
            if (n <= 0) return;
            line[n] = 0;
            if (len + (size_t)n + 1 >= sizeof code) { printf("(that's too long for the prompt; put it in a file)\n"); len = 0; code[0] = 0; break; }
            memcpy(code + len, line, (size_t)n + 1);
            len += (size_t)n;
            if (!incomplete(code)) break;
            out_text("... ", 4);
        }
        char *t = code;
        while (*t == ' ') t++;
        if (!strncmp(t, ".exit", 5)) return;
        if (!strncmp(t, ".help", 5)) {
            printf("  print(x)                 show something (console.log works too)\n");
            printf("  let w = new Window(\"Hello\", 320, 200)\n");
            printf("  w.circle(160, 100, 40, \"orange\")   w.text(10, 10, \"hi\", \"white\")\n");
            printf("  w.onkey = key => print(key)         w.onmousedown = (x, y) => ...\n");
            printf("  playNote(\"C5\", 300)        setTimeout(f, ms)    setInterval(f, ms)\n");
            printf("  readFile(path)  writeFile(path, text)  input(question)\n");
            printf("  Examples to run: js /Programs/JS/snake.js (and the others in /Programs/JS)\n");
            continue;
        }
        if (!*t || *t == '\n') continue;
        eval_text(code, len, "<prompt>", false, true);
        run_loop();
    }
}

int main(int argc, char **argv)
{
    rt = JS_NewRuntime();
    if (!rt) { printf("js: not enough memory\n"); return 1; }
    JS_SetMaxStackSize(rt, 3u << 20);            /* Kestrel grows our stack up to 4 MB */
    JS_SetModuleLoaderFunc(rt, NULL, load_module, NULL);
    ctx = JS_NewContext(rt);
    if (!ctx) { printf("js: not enough memory\n"); return 1; }

    JSValue global = JS_GetGlobalObject(ctx);
    JSValue k = JS_NewObject(ctx);
    for (size_t i = 0; i < sizeof natives / sizeof *natives; i++)
        JS_SetPropertyStr(ctx, k, natives[i].name, JS_NewCFunction(ctx, natives[i].fn, natives[i].name, natives[i].args));
    JS_SetPropertyStr(ctx, global, "__k", k);
    JSValue args = JS_NewArray(ctx);
    int first = (argc >= 3 && !strcmp(argv[1], "-e")) ? 3 : 2;
    for (int i = first; i < argc; i++) JS_SetPropertyUint32(ctx, args, (uint32_t)(i - first), JS_NewString(ctx, argv[i]));
    JS_SetPropertyStr(ctx, global, "args", args);

    JSValue r = JS_Eval(ctx, js_prelude, sizeof js_prelude - 1, "<kestrel>", JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(r)) {
        JSValue e = JS_GetException(ctx);
        const char *s = JS_ToCString(ctx, e);
        printf("js: the Kestrel API failed to start: %s\n", s ? s : "?");
        return 1;
    }
    JS_FreeValue(ctx, r);
    fn_event = JS_GetPropertyStr(ctx, global, "__event");
    fn_timers = JS_GetPropertyStr(ctx, global, "__runTimers");
    fn_wait = JS_GetPropertyStr(ctx, global, "__nextWait");
    fn_inspect = JS_GetPropertyStr(ctx, global, "__inspect");
    fn_report = JS_GetPropertyStr(ctx, global, "__report");
    fn_wincount = JS_GetPropertyStr(ctx, global, "__windowCount");
    fn_stoptimers = JS_GetPropertyStr(ctx, global, "__stopTimers");
    static const char *hidden[] = { "__event", "__runTimers", "__nextWait", "__inspect", "__report", "__windowCount", "__stopTimers" };
    for (size_t i = 0; i < sizeof hidden / sizeof *hidden; i++) {
        JSAtom a = JS_NewAtom(ctx, hidden[i]);
        JS_DeleteProperty(ctx, global, a, 0);
        JS_FreeAtom(ctx, a);
    }
    JS_FreeValue(ctx, global);
    for (int i = 0; i < MAXWIN; i++) wins[i].buf = JS_UNDEFINED;

    int code = 0;
    if (argc >= 3 && !strcmp(argv[1], "-e")) {
        eval_text(argv[2], strlen(argv[2]), "<command line>", false, false);
        run_loop();
    } else if (argc >= 2) {
        code = run_file(argv[1]);
    } else {
        repl();
    }
    return code;
}
