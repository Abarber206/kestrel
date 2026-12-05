/* Kestrel OS - Kestrel Web, a small web browser
 *
 * Fetches pages over HTTP (or from the disk), and shows HTML the way early
 * browsers did: text that wraps, headings, bold, lists, links you can click,
 * simple search boxes. Pictures, scripts and styles are skipped. Anything
 * that isn't a page (a .wav, a .bmp, a .zip...) is saved to /Downloads.
 */
#include "net.h"

#define TB_H 34
#define STATUS_H 22
#define SB_W 16
#define MAXRUNS 12000
#define POOL (384 * 1024)
#define MAXLINKS 1500
#define HOME "/System/Web/home.html"

enum { RF_BOLD = 1, RF_LINK = 2, RF_GRAY = 4, RF_RULE = 8, RF_INPUT = 16, RF_BULLET = 32, RF_PRE = 64 };

struct run { int16_t x, w; int32_t y; uint8_t scale, flags; int16_t link; uint32_t text; uint16_t len; };
struct link { uint32_t url; uint32_t field; int form; };          /* offsets into the pool */
struct form { uint32_t action; uint32_t hidden; };

static struct {
    window_t *w;
    char url[512];
    char addr[512];
    int addr_len;
    bool addr_focus, addr_all;
    struct http_req *req;
    char status[128];
    /* the page */
    char *src;                     /* page source, NUL-terminated */
    uint32_t src_len;
    bool plain;                    /* show as plain text */
    bool secure;                   /* came over a checked TLS connection */
    char title[64];
    /* layout */
    struct run *runs;
    int nruns;
    char *pool;
    uint32_t pool_len;
    struct link links[MAXLINKS];
    int nlinks;
    struct form forms[32];
    int nforms;
    struct { uint32_t id; int y; } anchors[400];   /* id="..." positions, for #links */
    int nanchors;
    int doc_h, scroll;
    int width;                     /* laid out for this width */
    /* input */
    int pressed;                   /* toolbar button held */
    bool hover;
    int drag_y0, drag_scroll0, down_x, down_y;
    bool dragging, down_in_page, sb_drag;
    int hover_link;
    char back[16][512], fwd[16][512];
    int nback, nfwd;
    int pending_link;              /* form input waiting on a dialog */
} wb;

enum { B_BACK = 1, B_FWD, B_RELOAD, B_HOME, B_GO };

/* ---------------------------------------------------------------- */
/* geometry                                                          */
/* ---------------------------------------------------------------- */
static surface_t *cl(void) { return &wb.w->client; }
static rect_t page_rect(void) { rect_t r = { 2, TB_H + 2, cl()->w - 4 - SB_W, cl()->h - TB_H - STATUS_H - 4 }; return r; }

static rect_t button(int b)
{
    static const int x[] = { 0, 4, 54, 104, 166, 0 };
    if (b == B_GO) { rect_t r = { cl()->w - 44, 5, 40, 24 }; return r; }
    rect_t r = { x[b], 5, b == B_RELOAD ? 58 : 46, 24 };
    if (b == B_HOME) r.w = 50;
    return r;
}

static rect_t addr_rect(void) { rect_t r = { 222, 5, cl()->w - 222 - 50, 24 }; return r; }

/* ---------------------------------------------------------------- */
/* text helpers                                                      */
/* ---------------------------------------------------------------- */
static uint32_t pool_add(const char *s, uint32_t n)
{
    if (wb.pool_len + n + 1 > POOL) return 0;
    uint32_t off = wb.pool_len;
    memcpy(wb.pool + off, s, n);
    wb.pool[off + n] = 0;
    wb.pool_len += n + 1;
    return off;
}

static bool ieq(const char *a, const char *b)
{
    for (; *a && *b; a++, b++) {
        char x = *a, y = *b;
        if (x >= 'A' && x <= 'Z') x = (char)(x + 32);
        if (y >= 'A' && y <= 'Z') y = (char)(y + 32);
        if (x != y) return false;
    }
    return *a == *b;
}

static bool istarts(const char *s, const char *pre)
{
    for (; *pre; s++, pre++) {
        char x = *s;
        if (x >= 'A' && x <= 'Z') x = (char)(x + 32);
        if (x != *pre) return false;
    }
    return true;
}

/* Latin-1 letters to the PC font's code page 437 */
static unsigned char latin1_to_437(unsigned cp)
{
    static const unsigned char t[64] = {
        'A', 'A', 'A', 'A', 0x8E, 0x8F, 0x92, 0x80, 'E', 0x90, 'E', 'E', 'I', 'I', 'I', 'I',
        'D', 0xA5, 'O', 'O', 'O', 'O', 0x99, 'x', 'O', 'U', 'U', 'U', 0x9A, 'Y', 'P', 0xE1,
        0x85, 0xA0, 0x83, 'a', 0x84, 0x86, 0x91, 0x87, 0x8A, 0x82, 0x88, 0x89, 0x8D, 0xA1, 0x8C, 0x8B,
        'd', 0xA4, 0x95, 0xA2, 0x93, 'o', 0x94, 0xF6, 'o', 0x97, 0xA3, 0x96, 0x81, 'y', 'p', 0x98,
    };
    if (cp >= 0xC0 && cp <= 0xFF) return t[cp - 0xC0];
    switch (cp) {
    case 0xA0: return ' ';
    case 0xA9: return 'c';
    case 0xAB: return 0xAE;
    case 0xBB: return 0xAF;
    case 0xB0: return 0xF8;
    case 0xB7: return 0xFA;
    case 0xA3: return 0x9C;
    case 0xBD: return 0xAB;
    case 0xBC: return 0xAC;
    default: return '?';
    }
}

static unsigned char codepoint_char(unsigned cp)
{
    if (cp < 0x80) return (unsigned char)(cp < 32 ? ' ' : cp);
    if (cp < 0x100) return latin1_to_437(cp);
    switch (cp) {
    case 0x2018: case 0x2019: case 0x2032: return '\'';
    case 0x201C: case 0x201D: case 0x2033: return '"';
    case 0x2013: case 0x2014: case 0x2212: return '-';
    case 0x2022: case 0x25CF: return 0x07;
    case 0x2026: return '.';
    case 0x00D7: return 'x';
    case 0x2192: return 0x1A;
    case 0x2190: return 0x1B;
    case 0x2122: return 'T';
    case 0x20AC: return 'E';
    default: return '?';
    }
}

/* one character from UTF-8 text; advances *p */
static unsigned char next_char(const char **p)
{
    const unsigned char *s = (const unsigned char *)*p;
    unsigned cp = s[0];
    int n = 1;
    if (cp >= 0xF0 && (s[1] & 0xC0) == 0x80) { cp = ((cp & 7) << 18) | ((s[1] & 63u) << 12) | ((s[2] & 63u) << 6) | (s[3] & 63u); n = 4; }
    else if (cp >= 0xE0 && (s[1] & 0xC0) == 0x80) { cp = ((cp & 15) << 12) | ((s[1] & 63u) << 6) | (s[2] & 63u); n = 3; }
    else if (cp >= 0xC0 && (s[1] & 0xC0) == 0x80) { cp = ((cp & 31) << 6) | (s[1] & 63u); n = 2; }
    else if (cp >= 0x80) cp = cp;                               /* stray byte: treat as Latin-1 */
    *p += n;
    return codepoint_char(cp);
}

static unsigned entity(const char **p)
{
    const char *s = *p + 1;
    char name[12];
    int n = 0;
    if (*s == '#') {
        s++;
        unsigned v = 0;
        if (*s == 'x' || *s == 'X') { s++; while ((*s >= '0' && *s <= '9') || ((*s | 32) >= 'a' && (*s | 32) <= 'f')) { v = v * 16 + (unsigned)(*s <= '9' ? *s - '0' : (*s | 32) - 'a' + 10); s++; } }
        else while (*s >= '0' && *s <= '9') v = v * 10 + (unsigned)(*s++ - '0');
        if (*s == ';') s++;
        *p = s;
        return v;
    }
    while (n < 10 && ((*s >= 'a' && *s <= 'z') || (*s >= 'A' && *s <= 'Z') || (*s >= '0' && *s <= '9'))) name[n++] = *s++;
    name[n] = 0;
    static const struct { const char *n; unsigned v; } ents[] = {
        { "amp", '&' }, { "lt", '<' }, { "gt", '>' }, { "quot", '"' }, { "apos", '\'' }, { "nbsp", 0xA0 },
        { "copy", 0xA9 }, { "reg", 0xAE }, { "mdash", 0x2014 }, { "ndash", 0x2013 }, { "hellip", 0x2026 },
        { "lsquo", 0x2018 }, { "rsquo", 0x2019 }, { "ldquo", 0x201C }, { "rdquo", 0x201D }, { "bull", 0x2022 },
        { "middot", 0xB7 }, { "deg", 0xB0 }, { "eacute", 0xE9 }, { "egrave", 0xE8 }, { "aacute", 0xE1 },
        { "agrave", 0xE0 }, { "ouml", 0xF6 }, { "uuml", 0xFC }, { "auml", 0xE4 }, { "ccedil", 0xE7 },
        { "ntilde", 0xF1 }, { "laquo", 0xAB }, { "raquo", 0xBB }, { "times", 0xD7 }, { "rarr", 0x2192 },
        { "larr", 0x2190 }, { "trade", 0x2122 }, { "pound", 0xA3 }, { "euro", 0x20AC }, { "frac12", 0xBD },
        { "minus", 0x2212 }, { NULL, 0 },
    };
    for (int i = 0; ents[i].n; i++) {
        if (!strcmp(name, ents[i].n)) {
            if (*s == ';') s++;
            *p = s;
            return ents[i].v;
        }
    }
    (*p)++;
    return '&';
}

/* ---------------------------------------------------------------- */
/* layout                                                            */
/* ---------------------------------------------------------------- */
static struct {
    int x, y, line_h, left, right;
    int bold, link, gray, pre, center, scale, skip, list_depth;
    int list_kind[8], list_num[8];
    int form;
    char hide_tag[16];                 /* inside an element the page marked hidden */
    int hide_depth;
    bool space_pending, line_empty;
    int line_start_run;
    char word[256];
    int wlen;
} L;

static void center_line(void)
{
    if (!L.center || L.line_start_run >= wb.nruns) return;
    int used = L.x - L.left;
    int shift = (L.right - L.left - used) / 2;
    if (shift <= 0) return;
    for (int i = L.line_start_run; i < wb.nruns; i++) wb.runs[i].x = (int16_t)(wb.runs[i].x + shift);
}

static void new_line(void)
{
    center_line();
    L.y += L.line_h;
    L.x = L.left;
    L.line_h = 16 * L.scale + 2;
    L.space_pending = false;
    L.line_empty = true;
    L.line_start_run = wb.nruns;
}

static void block_break(int gap)
{
    if (!L.line_empty) new_line();
    if (gap && wb.nruns && L.y > 4) L.y += gap;
}

static int flags_now(void)
{
    return (L.bold ? RF_BOLD : 0) | (L.link >= 0 ? RF_LINK : 0) | (L.gray ? RF_GRAY : 0) | (L.pre ? RF_PRE : 0);
}

static void add_run(const char *text, int len, int flags)
{
    int cw = 8 * L.scale, w = len * cw;
    if (wb.nruns >= MAXRUNS) return;
    struct run *last = wb.nruns > L.line_start_run ? &wb.runs[wb.nruns - 1] : NULL;
    if (last && last->flags == flags && last->scale == L.scale && last->link == L.link &&
        last->x + last->w == L.x && last->y == L.y && wb.pool_len == last->text + last->len + 1u &&
        wb.pool_len + (uint32_t)len < POOL) {
        /* extend the previous run: its text is the last thing in the pool */
        memcpy(wb.pool + wb.pool_len - 1, text, (size_t)len);
        wb.pool_len += (uint32_t)len;
        wb.pool[wb.pool_len - 1] = 0;
        last->len = (uint16_t)(last->len + len);
        last->w = (int16_t)(last->w + w);
    } else {
        struct run *r = &wb.runs[wb.nruns];
        r->x = (int16_t)L.x;
        r->y = L.y;
        r->w = (int16_t)w;
        r->scale = (uint8_t)L.scale;
        r->flags = (uint8_t)flags;
        r->link = (int16_t)L.link;
        r->text = pool_add(text, (uint32_t)len);
        r->len = (uint16_t)len;
        if (!r->text && len) return;
        wb.nruns++;
    }
    L.x += w;
    L.line_empty = false;
    if (16 * L.scale + 2 > L.line_h) L.line_h = 16 * L.scale + 2;
}

static void flush_word(void)
{
    if (!L.wlen) return;
    int cw = 8 * L.scale;
    int need = (L.space_pending && !L.line_empty ? cw : 0) + L.wlen * cw;
    if (L.x + need > L.right && !L.line_empty) new_line();
    if (L.space_pending && !L.line_empty) add_run(" ", 1, flags_now() & ~RF_LINK ? flags_now() : flags_now());
    /* a word longer than the line: break it */
    int start = 0;
    while (start < L.wlen) {
        int fit = (L.right - L.x) / cw;
        if (fit <= 0) { new_line(); fit = (L.right - L.x) / cw; if (fit <= 0) fit = 1; }
        int n = L.wlen - start < fit ? L.wlen - start : fit;
        add_run(L.word + start, n, flags_now());
        start += n;
        if (start < L.wlen) new_line();
    }
    L.wlen = 0;
    L.space_pending = false;
}

static void put_char(unsigned char c)
{
    if (L.skip || L.hide_depth) return;
    if (L.pre) {
        if (c == '\n') { flush_word(); new_line(); return; }
        if (c == '\t') { for (int i = 0; i < 4; i++) put_char(' '); return; }
        if (L.wlen < 255) L.word[L.wlen++] = (char)c;
        if (L.x + L.wlen * 8 * L.scale >= L.right) { flush_word(); new_line(); }
        if (c == ' ') { flush_word(); }
        return;
    }
    if (c == ' ' || c == '\n' || c == '\r' || c == '\t') {
        flush_word();
        L.space_pending = true;
        return;
    }
    if (L.wlen >= 255) flush_word();
    L.word[L.wlen++] = (char)c;
}

static void special_run(const char *text, int flags)
{
    flush_word();
    if (L.space_pending && !L.line_empty) { add_run(" ", 1, flags_now()); L.space_pending = false; }
    int len = (int)strlen(text);
    if (L.x + len * 8 * L.scale > L.right && !L.line_empty) new_line();
    add_run(text, len, flags);
}

static void attr(const char *tag, const char *name, char *out, int max)
{
    out[0] = 0;
    int nl = (int)strlen(name);
    const char *p = tag;
    while (*p && *p != ' ' && *p != '\t' && *p != '\n') p++;
    while (*p) {
        while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r' || *p == '/') p++;
        const char *k = p;
        while (*p && *p != '=' && *p != ' ' && *p != '>' && *p != '\t' && *p != '\n') p++;
        int kl = (int)(p - k);
        while (*p == ' ') p++;
        const char *v = "";
        int vl = 0;
        if (*p == '=') {
            p++;
            while (*p == ' ') p++;
            if (*p == '"' || *p == '\'') {
                char q = *p++;
                v = p;
                while (*p && *p != q) p++;
                vl = (int)(p - v);
                if (*p) p++;
            } else {
                v = p;
                while (*p && *p != ' ' && *p != '>' && *p != '\t' && *p != '\n') p++;
                vl = (int)(p - v);
            }
        }
        if (kl == nl) {
            bool same = true;
            for (int i = 0; i < nl && same; i++) {
                char c = k[i];
                if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
                if (c != name[i]) same = false;
            }
            if (same) {
                int o = 0;
                const char *q = v;
                while (q < v + vl && o < max - 1) {                 /* decode entities like &amp; */
                    if (*q == '&') { unsigned e = entity(&q); out[o++] = (char)(e < 128 ? e : codepoint_char(e)); }
                    else out[o++] = *q++;
                }
                out[o] = 0;
                return;
            }
        }
        if (!kl && !vl) break;
    }
}

static int add_link(const char *href, const char *field, int form)
{
    if (wb.nlinks >= MAXLINKS) return -1;
    char abs[512];
    url_resolve(wb.url, href, abs);
    struct link *l = &wb.links[wb.nlinks];
    l->url = pool_add(abs, (uint32_t)strlen(abs));
    l->field = field ? pool_add(field, (uint32_t)strlen(field)) : 0;
    l->form = form;
    return wb.nlinks++;
}

static void handle_tag(const char *tag, int len)
{
    char name[16];
    bool close = tag[0] == '/';
    const char *t = close ? tag + 1 : tag;
    int n = 0;
    while (n < 15 && t[n] && t[n] != ' ' && t[n] != '>' && t[n] != '/' && t[n] != '\t' && t[n] != '\n' && t[n] != '\r') {
        char c = t[n];
        name[n++] = (char)(c >= 'A' && c <= 'Z' ? c + 32 : c);
    }
    name[n] = 0;
    char buf[512];

    if (!strcmp(name, "script") || !strcmp(name, "style") || !strcmp(name, "noscript") || !strcmp(name, "svg") ||
        !strcmp(name, "template") || !strcmp(name, "select") || !strcmp(name, "title")) {
        L.skip += close ? -1 : 1;
        if (L.skip < 0) L.skip = 0;
        return;
    }
    if (L.skip) return;

    /* elements the page hides (hidden, display:none) stay hidden */
    static const char *const voids[] = { "br", "img", "input", "hr", "meta", "link", "wbr", "col", "source", NULL };
    bool is_void = false;
    for (int i = 0; voids[i]; i++) if (!strcmp(name, voids[i])) is_void = true;
    if (L.hide_depth) {
        if (!is_void && !strcmp(name, L.hide_tag)) L.hide_depth += close ? -1 : 1;
        return;
    }
    if (!close) {
        bool hidden = false;
        attr(tag, "hidden", buf, 8);
        if (buf[0] || strstr(tag, " hidden") || strstr(tag, " HIDDEN")) {
            /* attr() can't tell an empty value from no attribute: look for the word itself */
            const char *h = strstr(tag, " hidden");
            if (h && (h[7] == 0 || h[7] == ' ' || h[7] == '=' || h[7] == '/' || h[7] == '>')) hidden = true;
        }
        attr(tag, "style", buf, sizeof buf);
        if (strstr(buf, "display:none") || strstr(buf, "display: none")) hidden = true;
        attr(tag, "aria-hidden", buf, 8);
        if (!strcmp(buf, "true") && strcmp(name, "a") && strcmp(name, "span")) hidden = true;
        if (hidden && !is_void) {
            strcpy(L.hide_tag, name);
            L.hide_depth = 1;
            return;
        }
        attr(tag, "id", buf, 96);
        if (!buf[0] && !strcmp(name, "a")) attr(tag, "name", buf, 96);
        if (buf[0] && wb.nanchors < 400) {
            wb.anchors[wb.nanchors].id = pool_add(buf, (uint32_t)strlen(buf));
            wb.anchors[wb.nanchors].y = L.y;
            wb.nanchors++;
        }
    }

    if (name[0] == 'h' && name[1] >= '1' && name[1] <= '6' && !name[2]) {
        flush_word();
        block_break(close ? 6 : 10);
        if (!close) {
            L.bold++;
            if (name[1] == '1') { L.scale = 2; L.line_h = 34; }
        } else {
            if (L.bold) L.bold--;
            L.scale = 1;
            L.line_h = 18;
        }
        return;
    }
    if (!strcmp(name, "p") || !strcmp(name, "div") || !strcmp(name, "section") || !strcmp(name, "article") ||
        !strcmp(name, "header") || !strcmp(name, "footer") || !strcmp(name, "nav") || !strcmp(name, "main") ||
        !strcmp(name, "form") || !strcmp(name, "table") || !strcmp(name, "dl") || !strcmp(name, "figure") ||
        !strcmp(name, "aside") || !strcmp(name, "address") || !strcmp(name, "fieldset")) {
        flush_word();
        block_break(!strcmp(name, "p") ? 8 : 0);
        if (!strcmp(name, "form") && !close && wb.nforms < 32) {
            attr(tag, "action", buf, sizeof buf);
            char abs[512];
            url_resolve(wb.url, buf[0] ? buf : wb.url, abs);
            wb.forms[wb.nforms].action = pool_add(abs, (uint32_t)strlen(abs));
            wb.forms[wb.nforms].hidden = 0;
            L.form = wb.nforms++;
        } else if (!strcmp(name, "form") && close) {
            L.form = -1;
        }
        return;
    }
    if (!strcmp(name, "br")) { flush_word(); new_line(); return; }
    if (!strcmp(name, "tr") || !strcmp(name, "dt") || !strcmp(name, "caption")) { flush_word(); block_break(0); return; }
    if (!strcmp(name, "dd")) { flush_word(); block_break(0); if (!close) L.x += 24; return; }
    if ((!strcmp(name, "td") || !strcmp(name, "th")) && !close) { flush_word(); if (!L.line_empty) { L.space_pending = true; special_run("  ", flags_now()); } if (!strcmp(name, "th")) L.bold++; return; }
    if (!strcmp(name, "th") && close) { flush_word(); if (L.bold) L.bold--; return; }
    if (!strcmp(name, "hr")) {
        flush_word();
        block_break(4);
        if (wb.nruns < MAXRUNS) {
            struct run *r = &wb.runs[wb.nruns++];
            memset(r, 0, sizeof *r);
            r->x = (int16_t)L.left; r->y = L.y + 6; r->w = (int16_t)(L.right - L.left);
            r->flags = RF_RULE; r->link = -1; r->scale = 1;
        }
        L.y += 14;
        return;
    }
    if (!strcmp(name, "b") || !strcmp(name, "strong")) { flush_word(); L.bold += close ? -1 : 1; if (L.bold < 0) L.bold = 0; return; }
    if (!strcmp(name, "i") || !strcmp(name, "em") || !strcmp(name, "cite") || !strcmp(name, "small")) { flush_word(); L.gray += close ? -1 : 1; if (L.gray < 0) L.gray = 0; return; }
    if (!strcmp(name, "center")) { flush_word(); block_break(0); L.center += close ? -1 : 1; if (L.center < 0) L.center = 0; return; }
    if (!strcmp(name, "pre") || !strcmp(name, "listing") || !strcmp(name, "xmp")) {
        flush_word();
        block_break(6);
        L.pre += close ? -1 : 1;
        if (L.pre < 0) L.pre = 0;
        return;
    }
    if (!strcmp(name, "blockquote")) {
        flush_word();
        block_break(6);
        L.left += close ? -32 : 32;
        if (L.left < 6) L.left = 6;
        L.x = L.left;
        return;
    }
    if (!strcmp(name, "ul") || !strcmp(name, "ol") || !strcmp(name, "menu")) {
        flush_word();
        block_break(close ? 6 : 2);
        if (!close && L.list_depth < 8) {
            L.list_kind[L.list_depth] = name[0] == 'o';
            L.list_num[L.list_depth] = 0;
            L.list_depth++;
            L.left += 28;
        } else if (close && L.list_depth > 0) {
            L.list_depth--;
            L.left -= 28;
        }
        L.x = L.left;
        return;
    }
    if (!strcmp(name, "li") && !close) {
        flush_word();
        block_break(2);
        if (L.list_depth && L.list_kind[L.list_depth - 1]) {
            char num[12];
            ksnprintf(num, sizeof num, "%d.", ++L.list_num[L.list_depth - 1]);
            L.x = L.left - 8 * ((int)strlen(num) + 1);
            add_run(num, (int)strlen(num), RF_BOLD);
        } else {
            L.x = L.left - 16;
            char b[2] = { 0x07, 0 };
            add_run(b, 1, RF_BULLET);
        }
        L.x = L.left;
        L.line_empty = true;
        return;
    }
    if (!strcmp(name, "a")) {
        flush_word();
        if (!close) {
            attr(tag, "href", buf, sizeof buf);
            L.link = buf[0] && !istarts(buf, "javascript:") && !istarts(buf, "mailto:") ? add_link(buf, NULL, -1) : -1;
        } else {
            L.link = -1;
        }
        return;
    }
    if (!strcmp(name, "img") && !close) {
        attr(tag, "alt", buf, 60);
        if (buf[0]) {
            char t2[72];
            ksnprintf(t2, sizeof t2, "[%s]", buf);
            special_run(t2, RF_GRAY | (L.link >= 0 ? RF_LINK : 0));
        } else if (L.link >= 0) {
            special_run("[picture]", RF_GRAY | RF_LINK);
        }
        return;
    }
    if (!strcmp(name, "input") && !close) {
        char type[16];
        attr(tag, "type", type, sizeof type);
        attr(tag, "name", buf, sizeof buf);
        if (ieq(type, "hidden") && L.form >= 0) {
            char val[200], pair[260];
            attr(tag, "value", val, sizeof val);
            ksnprintf(pair, sizeof pair, "%s%s=%s", wb.forms[L.form].hidden ? "&" : "", buf, val);
            /* hidden fields are joined into one string */
            const char *old = wb.forms[L.form].hidden ? wb.pool + wb.forms[L.form].hidden : "";
            char joined[512];
            ksnprintf(joined, sizeof joined, "%s%s", old, pair);
            wb.forms[L.form].hidden = pool_add(joined, (uint32_t)strlen(joined));
            return;
        }
        if (!type[0] || ieq(type, "text") || ieq(type, "search")) {
            if (L.form < 0 || !buf[0]) return;
            int saved = L.link;
            L.link = add_link(wb.pool + wb.forms[L.form].action, buf, L.form);
            special_run("[ type here ]", RF_INPUT | RF_LINK);
            L.link = saved;
        } else if (ieq(type, "submit") || ieq(type, "button")) {
            attr(tag, "value", buf, 40);
            char t2[48];
            ksnprintf(t2, sizeof t2, "[%s]", buf[0] ? buf : "Submit");
            special_run(t2, RF_GRAY);
        }
        return;
    }
    if (!strcmp(name, "textarea") && !close) { special_run("[text box]", RF_GRAY); return; }
}

static void find_title(void)
{
    wb.title[0] = 0;
    const char *t = wb.src;
    while ((t = strchr(t, '<')) != NULL) {
        if (istarts(t, "<title")) {
            t = strchr(t, '>');
            if (!t) return;
            t++;
            int n = 0;
            while (*t && *t != '<' && n < 63) {
                unsigned char c;
                if (*t == '&') { unsigned e = entity(&t); c = codepoint_char(e); }
                else c = next_char(&t);
                if (c == '\n' || c == '\r' || c == '\t') c = ' ';
                if (c == ' ' && (n == 0 || wb.title[n - 1] == ' ')) continue;
                wb.title[n++] = (char)c;
            }
            while (n && wb.title[n - 1] == ' ') n--;
            wb.title[n] = 0;
            return;
        }
        if (istarts(t, "<body")) return;
        t++;
    }
}

static void layout(void)
{
    rect_t pr = page_rect();
    wb.width = pr.w;
    wb.nruns = 0;
    wb.pool_len = 1;                   /* offset 0 means "none" */
    wb.nlinks = 0;
    wb.nforms = 0;
    wb.nanchors = 0;
    memset(&L, 0, sizeof L);
    L.left = 8;
    L.right = pr.w - 8;
    L.x = L.left;
    L.y = 6;
    L.scale = 1;
    L.line_h = 18;
    L.link = -1;
    L.form = -1;
    L.line_empty = true;
    if (!wb.src) { wb.doc_h = 0; return; }
    if (wb.plain) L.pre = 1;
    const char *p = wb.src;
    while (*p) {
        if (!wb.plain && *p == '<') {
            if (!strncmp(p, "<!--", 4)) {
                const char *e = strstr(p + 4, "-->");
                p = e ? e + 3 : p + strlen(p);
                continue;
            }
            const char *e = p + 1;
            char q = 0;
            while (*e && (q || *e != '>')) {               /* quotes may hide a '>' */
                if (q) { if (*e == q) q = 0; }
                else if (*e == '"' || *e == '\'') q = *e;
                e++;
                if (e - p > 4000) break;
            }
            if (e[0] == '>' && (p[1] == '/' || p[1] == '!' || (p[1] >= 'a' && p[1] <= 'z') || (p[1] >= 'A' && p[1] <= 'Z'))) {
                char tag[2048];
                int tl = (int)(e - p - 1);
                if (tl > 2047) tl = 2047;
                memcpy(tag, p + 1, (size_t)tl);
                tag[tl] = 0;
                if (tag[0] != '!') handle_tag(tag, tl);
                p = e + 1;
                continue;
            }
            put_char('<');
            p++;
            continue;
        }
        if (!wb.plain && *p == '&') {
            unsigned e = entity(&p);
            put_char(codepoint_char(e));
            continue;
        }
        put_char(next_char(&p));
    }
    flush_word();
    if (!L.line_empty) new_line();
    wb.doc_h = L.y + 10;
}

/* ---------------------------------------------------------------- */
/* drawing                                                           */
/* ---------------------------------------------------------------- */
static void draw_text_scaled(surface_t *c, int x, int y, const char *s, int len, uint32_t col, int scale, bool bold)
{
    static uint8_t font[4096];
    static bool have;
    if (!have) { gfx_copy_font(font); have = true; }
    for (int i = 0; i < len; i++, x += 8 * scale) {
        const uint8_t *g = font + (unsigned char)s[i] * 16;
        for (int r = 0; r < 16; r++)
            for (int b = 0; b < 8; b++)
                if (g[r] & (0x80 >> b)) {
                    gfx_fill(c, x + b * scale, y + r * scale, scale, scale, col);
                    if (bold) gfx_fill(c, x + b * scale + 1, y + r * scale, scale, scale, col);
                }
    }
}

static void draw_page(void)
{
    surface_t *c = cl();
    rect_t pr = page_rect();
    gfx_fill(c, pr.x, pr.y, pr.w, pr.h, 0xFFFFFF);
    surface_t page = gfx_sub(c, pr.x, pr.y, pr.w, pr.h);
    int top = wb.scroll, bottom = wb.scroll + pr.h;
    char tmp[1024];
    for (int i = 0; i < wb.nruns; i++) {
        struct run *r = &wb.runs[i];
        int h = 16 * r->scale;
        if (r->y + h < top || r->y > bottom) continue;
        int y = r->y - top;
        if (r->flags & RF_RULE) {
            gfx_hline(&page, r->x, y, r->w, COL_SHADOW);
            gfx_hline(&page, r->x, y + 1, r->w, COL_LIGHT);
            continue;
        }
        uint32_t col = 0x101010;
        if (r->flags & RF_GRAY) col = 0x606060;
        if (r->flags & RF_LINK) col = (r->link == wb.hover_link && r->link >= 0) ? 0xC04010 : 0x1030C0;
        if (r->flags & RF_BULLET) col = COL_DARK;
        int n = r->len < 1023 ? r->len : 1023;
        memcpy(tmp, wb.pool + r->text, (size_t)n);
        tmp[n] = 0;
        if (r->flags & RF_INPUT) {
            gfx_fill(&page, r->x - 2, y - 1, r->w + 4, 18, 0xF4F4F4);
            gfx_bevel(&page, r->x - 2, y - 1, r->w + 4, 18, false);
            col = 0x707070;
        }
        if (r->scale > 1) draw_text_scaled(&page, r->x, y, tmp, n, col, r->scale, (r->flags & RF_BOLD) != 0);
        else if (r->flags & RF_BOLD) gfx_text_bold(&page, r->x, y, tmp, col);
        else gfx_text(&page, r->x, y, tmp, col, 0, true);
        if ((r->flags & RF_LINK) && !(r->flags & RF_INPUT) && tmp[0] != ' ')
            gfx_hline(&page, r->x, y + 15 * r->scale, r->w, col);
    }
    /* the scroll bar */
    int sx = pr.x + pr.w, sy = pr.y;
    gfx_fill(c, sx, sy, SB_W, pr.h, 0xE4E2DE);
    if (wb.doc_h > pr.h) {
        int th = pr.h * pr.h / wb.doc_h;
        if (th < 20) th = 20;
        int ty = sy + (pr.h - th) * wb.scroll / (wb.doc_h - pr.h);
        gfx_fill(c, sx, ty, SB_W, th, COL_FACE);
        gfx_bevel(c, sx, ty, SB_W, th, true);
    }
    gfx_bevel(c, pr.x - 2, pr.y - 2, pr.w + SB_W + 4, pr.h + 4, false);
    wm_invalidate_client(wb.w, pr.x - 2, pr.y - 2, pr.w + SB_W + 4, pr.h + 4);
}

static void draw_toolbar(void)
{
    surface_t *c = cl();
    gfx_fill(c, 0, 0, c->w, TB_H, COL_FACE);
    static const char *labels[] = { "", "Back", "Next", "Reload", "Home", "Go" };
    for (int b = B_BACK; b <= B_GO; b++) {
        rect_t r = button(b);
        bool off = (b == B_BACK && !wb.nback) || (b == B_FWD && !wb.nfwd);
        gfx_button(c, r.x, r.y, r.w, r.h, labels[b], wb.pressed == b && wb.hover);
        if (off) gfx_text(c, r.x + (r.w - (int)strlen(labels[b]) * 8) / 2, r.y + 4, labels[b], COL_SHADOW, 0, true);
    }
    rect_t a = addr_rect();
    gfx_fill(c, a.x, a.y, a.w, a.h, 0xFFFFFF);
    gfx_bevel(c, a.x, a.y, a.w, a.h, false);
    if (wb.secure && !wb.addr_focus) {             /* a padlock: this page came over checked TLS */
        int lx = a.x + 5, ly = a.y + 5;
        gfx_fill(c, lx + 2, ly, 6, 2, 0x8A6A10);
        gfx_vline(c, lx + 1, ly + 1, 5, 0x8A6A10);
        gfx_vline(c, lx + 8, ly + 1, 5, 0x8A6A10);
        gfx_fill(c, lx, ly + 6, 10, 8, 0xD8A820);
        gfx_bevel(c, lx, ly + 6, 10, 8, true);
        gfx_fill(c, lx + 4, ly + 8, 2, 4, 0x5A4008);
        a.x += 14;
        a.w -= 14;
    }
    int maxc = (a.w - 10) / 8;
    const char *shown = wb.addr;
    if (wb.addr_len > maxc) shown = wb.addr + wb.addr_len - maxc;
    if (wb.addr_focus && wb.addr_all && wb.addr_len) {
        int tw = (int)strlen(shown) * 8;
        gfx_fill(c, a.x + 4, a.y + 4, tw, 16, COL_NAVY);
        gfx_text(c, a.x + 4, a.y + 4, shown, 0xFFFFFF, 0, true);
    } else {
        gfx_text(c, a.x + 4, a.y + 4, shown, COL_DARK, 0, true);
        if (wb.addr_focus) gfx_fill(c, a.x + 4 + (int)strlen(shown) * 8, a.y + 4, 2, 16, COL_DARK);
    }
    wm_invalidate_client(wb.w, 0, 0, c->w, TB_H);
}

static void draw_status(void)
{
    surface_t *c = cl();
    int y = c->h - STATUS_H;
    gfx_fill(c, 0, y, c->w, STATUS_H, COL_FACE);
    gfx_bevel(c, 2, y + 1, c->w - 4, STATUS_H - 3, false);
    char s[128];
    strncpy(s, wb.status, sizeof s - 1);
    s[sizeof s - 1] = 0;
    int maxc = (c->w - 16) / 8;
    if (maxc < 127 && maxc >= 0) s[maxc] = 0;
    gfx_text(c, 8, y + 3, s, COL_DARK, 0, true);
    wm_invalidate_client(wb.w, 0, y, c->w, STATUS_H);
}

static void set_status(const char *s)
{
    strncpy(wb.status, s, sizeof wb.status - 1);
    wb.status[sizeof wb.status - 1] = 0;
    draw_status();
}

static void draw_all(void)
{
    gfx_fill(cl(), 0, 0, cl()->w, cl()->h, COL_FACE);
    draw_toolbar();
    draw_page();
    draw_status();
}

/* ---------------------------------------------------------------- */
/* loading                                                           */
/* ---------------------------------------------------------------- */
static void set_addr(const char *s)
{
    strncpy(wb.addr, s, sizeof wb.addr - 1);
    wb.addr[sizeof wb.addr - 1] = 0;
    wb.addr_len = (int)strlen(wb.addr);
}

static void show_source(char *src, uint32_t len, bool plain)
{
    if (wb.src) kfree(wb.src);
    wb.src = src;
    wb.src_len = len;
    wb.plain = plain;
    wb.scroll = 0;
    wb.hover_link = -1;
    if (!plain) find_title();
    else wb.title[0] = 0;
    char t[64];
    ksnprintf(t, sizeof t, "%s - Kestrel Web", wb.title[0] ? wb.title : "Untitled");
    wm_set_title(wb.w, t);
    layout();
    draw_all();
}

static void show_message(const char *heading, const char *body)
{
    char *page = kmalloc(3000);
    if (!page) return;
    ksnprintf(page, 3000, "<title>%s</title><h1>%s</h1><p>%s</p><hr><p><a href=\"" HOME "\">Go to the Kestrel Web home page</a></p>",
              heading, heading, body);
    show_source(page, (uint32_t)strlen(page), false);
}

static bool is_local(const char *u) { return u[0] == '/' || istarts(u, "file:"); }

static const char *basename_of(const char *u)
{
    const char *b = u;
    for (const char *p = u; *p && *p != '?' && *p != '#'; p++) if (*p == '/') b = p + 1;
    return b;
}

static void save_download(struct http_req *r)
{
    char name[96];
    int n = 0;
    for (const char *p = basename_of(r->url); *p && *p != '?' && *p != '#' && n < 60; p++) {
        char c = *p;
        if (c == '%' || c == ':' || c == '*' || c == '"' || c == '<' || c == '>' || c == '|' || c == '\\') c = '_';
        name[n++] = c;
    }
    name[n] = 0;
    if (!n) strcpy(name, "download.bin");
    char path[256], msg[600];
    fs_mkdir("/Downloads");
    ksnprintf(path, sizeof path, "/Downloads/%s", name);
    int err = fs_write(path, r->body, r->body_len);
    if (err) {
        ksnprintf(msg, sizeof msg, "Kestrel Web couldn't save %s: %s.", name, fs_strerror(err));
        show_message("Download failed", msg);
        return;
    }
    char size[24];
    fs_format_size(r->body_len, size, sizeof size);
    ksnprintf(msg, sizeof msg, "Saved <b>%s</b> (%s) to the Downloads folder. Open it with Files: it's at <a href=\"%s\">%s</a>.",
              name, size, path, path);
    show_message("Download complete", msg);
    sound_event(SND_DONE);
}

static void load_local(const char *u)
{
    wb.secure = false;
    char path[256];
    const char *p = istarts(u, "file://") ? u + 7 : istarts(u, "file:") ? u + 5 : u;
    fs_join("/", p, path);
    char *hash = strchr(path, '#');
    if (hash) *hash = 0;
    void *data;
    uint32_t size;
    int r = fs_read(path, &data, &size);
    if (r) {
        char m[300];
        ksnprintf(m, sizeof m, "There's no file called %s on this computer (%s).", path, fs_strerror(r));
        show_message("Not found", m);
        set_status("Not found");
        return;
    }
    const char *dot = strrchr(path, '.');
    bool html = dot && (ieq(dot, ".html") || ieq(dot, ".htm"));
    bool text = dot && (ieq(dot, ".txt") || ieq(dot, ".c") || ieq(dot, ".h") || ieq(dot, ".md") || ieq(dot, ".ini"));
    if (!html && !text && dot) {
        kfree(data);
        if (ieq(dot, ".wav")) media_open(path);
        else if (ieq(dot, ".bmp")) sketch_open(path);
        else files_open("/Downloads");
        set_status("Opened in another app");
        return;
    }
    show_source(data, size, !html);
    set_status("Done");
}

static void navigate(const char *u, bool remember)
{
    char url[512];
    while (*u == ' ') u++;
    if (!u[0]) return;
    if (!strcmp(u, "home") || !strcmp(u, "about:home")) u = HOME;
    if (is_local(u)) strncpy(url, u, 511);
    else if (strstr(u, "://")) strncpy(url, u, 511);
    else ksnprintf(url, sizeof url, "http://%s", u);
    url[511] = 0;
    if (remember && wb.url[0] && strcmp(wb.url, url)) {
        if (wb.nback == 16) { memmove(wb.back, wb.back + 1, sizeof wb.back[0] * 15); wb.nback--; }
        strcpy(wb.back[wb.nback++], wb.url);
        wb.nfwd = 0;
    }
    if (wb.req) { http_free(wb.req); wb.req = NULL; }
    strcpy(wb.url, url);
    set_addr(url);
    wb.addr_focus = false;
    draw_toolbar();
    if (is_local(url)) { load_local(url); return; }
    struct net_status ns;
    net_get_status(&ns);
    if (!ns.card) {
        show_message("No network card", "Kestrel didn't find a network card it knows (it has drivers for Intel PRO/1000 "
                     "and I21x, Realtek RTL8139 and RTL8111/8168, and NE2000 cards). Type <b>pci</b> in a terminal to see "
                     "what this computer has. Wi-Fi isn't supported yet: use a cable.");
        set_status("No network");
        return;
    }
    if (!ns.configured) {
        show_message("Not connected yet", ns.link ? "Kestrel is still asking the network for an address (DHCP). Try again in a few seconds."
                                                  : "The network cable seems to be unplugged.");
        set_status("No network");
        return;
    }
    wb.req = http_get(url);
    char s[160];
    ksnprintf(s, sizeof s, "Opening %s ...", url);
    set_status(s);
}

static void finish_load(void)
{
    struct http_req *r = wb.req;
    wb.secure = false;
    if (r->state == HTTP_FAILED) {
        char m[600];
        if (!strncmp(r->error, "couldn't connect securely", 25)) {
            ksnprintf(m, sizeof m, "Kestrel Web couldn't make a secure connection to <b>%s</b>: %s."
                      "<p>Before showing a secure (https) page, Kestrel checks the site's certificate: that it's for this "
                      "site, still valid, and signed by an authority Kestrel trusts. If the date is the problem, check "
                      "this computer's clock in its setup screen.", r->host, r->error + 27);
            show_message("Not a safe connection", m);
        } else {
            ksnprintf(m, sizeof m, "Kestrel Web couldn't open <b>%s</b>: %s.<p>In the browser version Kestrel can only "
                      "reach sites that allow it (its own site and a few others). On a real PC with an Ethernet cable it "
                      "can open most sites, secure or not.", r->url, r->error);
            show_message("Couldn't open the page", m);
        }
        set_status("Failed");
    } else {
        strcpy(wb.url, r->url);                    /* after redirects */
        set_addr(r->url);
        draw_toolbar();
        if (r->status == 502 && r->body && !strncmp((char *)r->body, "Fetch ", 6)) {
            char m[400];
            ksnprintf(m, sizeof m, "<b>%s</b> doesn't allow the browser version of Kestrel to visit. Web browsers only let "
                      "pages fetch sites that say it's OK, and most don't. On a real PC with an Ethernet cable, "
                      "Kestrel can open any site that offers plain http://.", r->host);
            show_message("This site said no", m);
            set_status("Blocked by the browser");
            http_free(r);
            wb.req = NULL;
            return;
        }
        const char *ct = r->content_type;
        bool html = istarts(ct, "text/html") || istarts(ct, "application/xhtml");
        bool text = istarts(ct, "text/") || istarts(ct, "application/json") || istarts(ct, "application/xml");
        if (!ct[0]) {                              /* no type given: sniff */
            html = r->body_len && (strstr((char *)r->body, "<html") || strstr((char *)r->body, "<HTML") || strstr((char *)r->body, "<p>"));
            text = !html;
        }
        if (html || text) {
            char *src = (char *)r->body;
            r->body = NULL;
            wb.secure = r->secure;
            show_source(src, r->body_len, !html);
            char s[128];
            char size[24];
            fs_format_size(r->body_len, size, sizeof size);
            ksnprintf(s, sizeof s, "Done (%s)%s%s%s", size,
                      r->status >= 400 ? " - the server reported an error" : "",
                      r->secure ? "  |  Secure: " : r->via_browser ? "  |  fetched by your browser" : "",
                      r->secure ? r->tls_info : "");
            set_status(s);
        } else {
            save_download(r);
            set_status("Saved to Downloads");
        }
    }
    http_free(r);
    wb.req = NULL;
}

/* ---------------------------------------------------------------- */
/* input                                                             */
/* ---------------------------------------------------------------- */
static void clamp_scroll(void)
{
    int max = wb.doc_h - page_rect().h;
    if (wb.scroll > max) wb.scroll = max;
    if (wb.scroll < 0) wb.scroll = 0;
}

static int link_at(int x, int y)
{
    rect_t pr = page_rect();
    int px = x - pr.x, py = y - pr.y + wb.scroll;
    for (int i = 0; i < wb.nruns; i++) {
        struct run *r = &wb.runs[i];
        if (r->link < 0 || !(r->flags & RF_LINK)) continue;
        if (px >= r->x - 2 && px < r->x + r->w + 2 && py >= r->y - 2 && py < r->y + 16 * r->scale + 2) return r->link;
    }
    return -1;
}

static void url_encode(const char *s, char *out, int max)
{
    int o = 0;
    for (; *s && o < max - 4; s++) {
        unsigned char c = (unsigned char)*s;
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.') out[o++] = (char)c;
        else if (c == ' ') out[o++] = '+';
        else { static const char *hx = "0123456789ABCDEF"; out[o++] = '%'; out[o++] = hx[c >> 4]; out[o++] = hx[c & 15]; }
    }
    out[o] = 0;
}

static void form_done(window_t *w, bool ok, const char *text)
{
    if (!ok || !wb.w || wb.pending_link < 0 || wb.pending_link >= wb.nlinks) return;
    struct link *l = &wb.links[wb.pending_link];
    char enc[300], url[512];
    url_encode(text, enc, sizeof enc);
    const char *action = wb.pool + l->url;
    const char *hidden = l->form >= 0 && wb.forms[l->form].hidden ? wb.pool + wb.forms[l->form].hidden : "";
    char base[512];
    strncpy(base, action, 511);
    base[511] = 0;
    char *q = strchr(base, '?');
    if (q) *q = 0;
    ksnprintf(url, sizeof url, "%s?%s%s%s=%s", base, hidden, hidden[0] ? "&" : "", wb.pool + l->field, enc);
    navigate(url, true);
}

static bool scroll_to_fragment(const char *url);

static void follow(int li)
{
    struct link *l = &wb.links[li];
    if (l->field) {
        wb.pending_link = li;
        dialog_prompt(wb.w, "Kestrel Web", "Type your text and press OK:", "", form_done);
        return;
    }
    if (scroll_to_fragment(wb.pool + l->url)) return;
    navigate(wb.pool + l->url, true);
}

/* "#section" on the page we're showing: scroll to it */
static bool scroll_to_fragment(const char *url)
{
    const char *hash = strchr(url, '#');
    if (!hash || !hash[1]) return false;
    size_t base = (size_t)(hash - url);
    const char *cur = wb.url, *ch = strchr(cur, '#');
    size_t cur_base = ch ? (size_t)(ch - cur) : strlen(cur);
    if (base != cur_base || strncmp(url, cur, base)) return false;
    for (int i = 0; i < wb.nanchors; i++) {
        if (!strcmp(wb.pool + wb.anchors[i].id, hash + 1)) {
            wb.scroll = wb.anchors[i].y - 4;
            clamp_scroll();
            draw_page();
            return true;
        }
    }
    return true;                                     /* same page, unknown anchor: stay put */
}

static void action(int b)
{
    switch (b) {
    case B_BACK:
        if (!wb.nback) return;
        if (wb.nfwd < 16) strcpy(wb.fwd[wb.nfwd++], wb.url);
        { char u[512]; strcpy(u, wb.back[--wb.nback]); navigate(u, false); }
        break;
    case B_FWD:
        if (!wb.nfwd) return;
        if (wb.nback < 16) strcpy(wb.back[wb.nback++], wb.url);
        { char u[512]; strcpy(u, wb.fwd[--wb.nfwd]); navigate(u, false); }
        break;
    case B_RELOAD: { char u[512]; strcpy(u, wb.url); navigate(u, false); break; }
    case B_HOME: navigate(g_set.home_page[0] ? g_set.home_page : HOME, true); break;
    case B_GO: navigate(wb.addr, true); break;
    }
}

static void on_mouse(window_t *w, int x, int y, int ev, int buttons)
{
    rect_t pr = page_rect();
    if (ev == MOUSE_DOWN) {
        for (int b = B_BACK; b <= B_GO; b++) {
            if (rect_has(button(b), x, y)) { wb.pressed = b; wb.hover = true; draw_toolbar(); return; }
        }
        if (rect_has(addr_rect(), x, y)) {
            wb.addr_focus = true;
            wb.addr_all = true;
            draw_toolbar();
            return;
        }
        if (wb.addr_focus) { wb.addr_focus = false; draw_toolbar(); }
        if (x >= pr.x + pr.w && x < pr.x + pr.w + SB_W && y >= pr.y && y < pr.y + pr.h && wb.doc_h > pr.h) {
            wb.sb_drag = true;
            wb.scroll = (y - pr.y) * (wb.doc_h - pr.h) / pr.h;
            clamp_scroll();
            draw_page();
            return;
        }
        if (rect_has(pr, x, y)) {
            wb.down_in_page = true;
            wb.dragging = false;
            wb.down_x = x;
            wb.down_y = y;
            wb.drag_y0 = y;
            wb.drag_scroll0 = wb.scroll;
            int li = link_at(x, y);
            if (li != wb.hover_link) { wb.hover_link = li; draw_page(); }
        }
    } else if (ev == MOUSE_MOVE) {
        if (wb.pressed) {
            bool h = rect_has(button(wb.pressed), x, y);
            if (h != wb.hover) { wb.hover = h; draw_toolbar(); }
        } else if (wb.sb_drag) {
            wb.scroll = (y - pr.y) * (wb.doc_h - pr.h) / (pr.h ? pr.h : 1);
            clamp_scroll();
            draw_page();
        } else if (wb.down_in_page) {
            int dy = y - wb.down_y, dx = x - wb.down_x;
            if (!wb.dragging && dx * dx + dy * dy > 36) { wb.dragging = true; wb.hover_link = -1; }
            if (wb.dragging) {                      /* drag the page, like a phone */
                int old = wb.scroll;
                wb.scroll = wb.drag_scroll0 - (y - wb.drag_y0);
                clamp_scroll();
                if (wb.scroll != old) draw_page();
            }
        }
    } else if (ev == MOUSE_UP) {
        if (wb.pressed) {
            int b = wb.pressed;
            bool fire = wb.hover;
            wb.pressed = 0;
            draw_toolbar();
            if (fire) action(b);
            return;
        }
        wb.sb_drag = false;
        if (wb.down_in_page && !wb.dragging) {
            int li = link_at(x, y);
            wb.down_in_page = false;
            if (li >= 0) { follow(li); return; }
        }
        wb.down_in_page = false;
        wb.dragging = false;
        if (wb.hover_link >= 0) { wb.hover_link = -1; draw_page(); }
    }
}

static void on_key(window_t *w, int k)
{
    if (wb.addr_focus) {
        if (k == '\n') { navigate(wb.addr, true); return; }
        if (k == 27) { wb.addr_focus = false; set_addr(wb.url); draw_toolbar(); return; }
        if (k == '\b') {
            if (wb.addr_all) { wb.addr_len = 0; wb.addr[0] = 0; }
            else if (wb.addr_len) wb.addr[--wb.addr_len] = 0;
            wb.addr_all = false;
            draw_toolbar();
            return;
        }
        if (k >= 32 && k < 127) {
            if (wb.addr_all) { wb.addr_len = 0; wb.addr[0] = 0; wb.addr_all = false; }
            if (wb.addr_len < 500) { wb.addr[wb.addr_len++] = (char)k; wb.addr[wb.addr_len] = 0; }
            draw_toolbar();
            return;
        }
        if (k == KEY_LEFT || k == KEY_RIGHT || k == KEY_END || k == KEY_HOME) { wb.addr_all = false; draw_toolbar(); }
        return;
    }
    int ph = page_rect().h, old = wb.scroll;
    switch (k) {
    case KEY_DOWN: wb.scroll += 32; break;
    case KEY_UP: wb.scroll -= 32; break;
    case KEY_PGDN: case ' ': wb.scroll += ph - 32; break;
    case KEY_PGUP: wb.scroll -= ph - 32; break;
    case KEY_HOME: wb.scroll = 0; break;
    case KEY_END: wb.scroll = wb.doc_h; break;
    case '\b': action(B_BACK); return;
    case KEY_F5: action(B_RELOAD); return;
    case 12:                                        /* Ctrl+L: the address bar */
        wb.addr_focus = true; wb.addr_all = true; draw_toolbar(); return;
    default:
        if (k > 32 && k < 127) {                    /* start typing: it goes to the address bar */
            wb.addr_focus = true;
            wb.addr_all = true;
            on_key(w, k);
        }
        return;
    }
    clamp_scroll();
    if (wb.scroll != old) draw_page();
}

static void on_tick(window_t *w, uint32_t now)
{
    if (!wb.req) return;
    if (wb.req->state != HTTP_BUSY) { finish_load(); return; }
    char s[160], got[24];
    if (wb.req->received) {
        fs_format_size(wb.req->received, got, sizeof got);
        if (wb.req->expected) {
            char total[24];
            fs_format_size(wb.req->expected + wb.req->expected_hdr, total, sizeof total);
            ksnprintf(s, sizeof s, "Downloading %s ... %s of %s", wb.req->host, got, total);
        } else {
            ksnprintf(s, sizeof s, "Downloading %s ... %s", wb.req->host, got);
        }
    } else {
        ksnprintf(s, sizeof s, "Connecting to %s ...", wb.req->host);
    }
    if (strcmp(s, wb.status)) set_status(s);
}

static void on_resize(window_t *w, surface_t *old)
{
    int frac = wb.doc_h ? wb.scroll * 1000 / wb.doc_h : 0;
    layout();
    wb.scroll = wb.doc_h * frac / 1000;
    clamp_scroll();
    draw_all();
}

static void on_close(window_t *w)
{
    if (wb.req) http_free(wb.req);
    wb.req = NULL;
    if (wb.src) kfree(wb.src);
    wb.src = NULL;
    if (wb.runs) kfree(wb.runs);
    if (wb.pool) kfree(wb.pool);
    wb.runs = NULL;
    wb.pool = NULL;
    wb.w = NULL;
}

void web_open(const char *url)
{
    if (wb.w) {
        wm_focus(wb.w);
        if (url) navigate(url, true);
        return;
    }
    int cw = 640, ch = 440;
    if (cw > fb_width() - 100) cw = fb_width() - 100;
    if (ch > fb_height() - 90) ch = fb_height() - 90;
    window_t *w = wm_create("Kestrel Web", cw, ch);
    if (!w) return;
    memset(&wb, 0, sizeof wb);
    wb.runs = kmalloc(sizeof(struct run) * MAXRUNS);
    wb.pool = kmalloc(POOL);
    if (!wb.runs || !wb.pool) {
        if (wb.runs) kfree(wb.runs);
        if (wb.pool) kfree(wb.pool);
        wm_close(w);
        return;
    }
    wb.w = w;
    wb.hover_link = -1;
    wb.pending_link = -1;
    w->on_mouse = on_mouse;
    w->on_key = on_key;
    w->on_tick = on_tick;
    w->on_close = on_close;
    w->on_resize = on_resize;
    wm_set_resizable(w, 420, 200);
    strcpy(wb.status, "Ready");
    draw_all();
    navigate(url ? url : (g_set.home_page[0] ? g_set.home_page : HOME), false);
}
