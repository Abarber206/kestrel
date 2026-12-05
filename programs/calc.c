/* calc - a pocket calculator in a window.
 *
 * Click the buttons or type: digits, + - * / = (or Enter), Backspace,
 * Esc clears, Del clears the entry, % for percent, r for 1/x, @ for the
 * square root. The memory keys (MC MR MS M+) keep one number.
 *
 * Uses real floating point: Kestrel saves each program's FPU registers.
 */
#include "kestrel.h"

#define W 254
#define H 246
#define FACE 0xC6C3BE
#define BLUE 0x1030A0
#define RED  0xB01818

static canvas_t *cv;
static int win;

static double acc, mem;
static char entry[32] = "0";
static bool entering, error, has_mem;
static int pending;                 /* '+', '-', '*', '/', or 0 */
static int last_op;                 /* for repeating "=" */
static double last_val;
static char shown[40] = "0";
static int pressed = -1;            /* button held down */

struct key { const char *label; int code; uint32_t color; int x, y, w, h; };
static struct key keys[] = {
    { "Back", 8, RED, 0, 0, 0, 0 }, { "CE", 'E', RED, 0, 0, 0, 0 }, { "C", 27, RED, 0, 0, 0, 0 },
    { "MC", 'L', RED, 0, 0, 0, 0 }, { "7", '7', BLUE, 0, 0, 0, 0 }, { "8", '8', BLUE, 0, 0, 0, 0 },
    { "9", '9', BLUE, 0, 0, 0, 0 }, { "/", '/', RED, 0, 0, 0, 0 }, { "sqrt", '@', BLUE, 0, 0, 0, 0 },
    { "MR", 'R', RED, 0, 0, 0, 0 }, { "4", '4', BLUE, 0, 0, 0, 0 }, { "5", '5', BLUE, 0, 0, 0, 0 },
    { "6", '6', BLUE, 0, 0, 0, 0 }, { "*", '*', RED, 0, 0, 0, 0 }, { "%", '%', BLUE, 0, 0, 0, 0 },
    { "MS", 'M', RED, 0, 0, 0, 0 }, { "1", '1', BLUE, 0, 0, 0, 0 }, { "2", '2', BLUE, 0, 0, 0, 0 },
    { "3", '3', BLUE, 0, 0, 0, 0 }, { "-", '-', RED, 0, 0, 0, 0 }, { "1/x", 'r', BLUE, 0, 0, 0, 0 },
    { "M+", 'P', RED, 0, 0, 0, 0 }, { "0", '0', BLUE, 0, 0, 0, 0 }, { "+/-", 'n', BLUE, 0, 0, 0, 0 },
    { ".", '.', BLUE, 0, 0, 0, 0 }, { "+", '+', RED, 0, 0, 0, 0 }, { "=", '=', RED, 0, 0, 0, 0 },
};
#define NKEYS ((int)(sizeof keys / sizeof keys[0]))

static void layout(void)
{
    /* the top row: Back, CE, C on the right */
    for (int i = 0; i < 3; i++) {
        keys[i].x = 64 + i * 62; keys[i].y = 64; keys[i].w = 58; keys[i].h = 30;
    }
    for (int i = 3; i < NKEYS; i++) {
        int r = (i - 3) / 6, c = (i - 3) % 6;
        keys[i].x = c == 0 ? 8 : 64 + (c - 1) * 37;
        keys[i].y = 104 + r * 35;
        keys[i].w = c == 0 ? 44 : 33;
        keys[i].h = 30;
    }
}

/* ---- numbers to text, up to 13 significant digits ---- */
static double fabs_(double v) { return v < 0 ? -v : v; }

static double my_sqrt(double v)
{
    double r;
    __asm__ ("fsqrt" : "=t"(r) : "0"(v));
    return r;
}

static void format(double v, char *out)
{
    char digits[24];
    if (v != v) { strcpy(out, "Error"); return; }
    if (fabs_(v) > 1e300) { strcpy(out, "Overflow"); return; }
    char *o = out;
    if (v < 0) { *o++ = '-'; v = -v; }
    if (v != 0 && (v >= 1e13 || v < 1e-9)) {
        int e = 0;
        while (v >= 10) { v /= 10; e++; }
        while (v < 1) { v *= 10; e--; }
        int64_t m = (int64_t)(v * 1e9 + 0.5);      /* 10 significant digits */
        if (m >= 10000000000LL) { m /= 10; e++; }
        snprintf(digits, sizeof digits, "%u", (unsigned)(m / 1000000000));
        int64_t frac = m % 1000000000;
        char f[16];
        for (int i = 8; i >= 0; i--) { f[i] = (char)('0' + frac % 10); frac /= 10; }
        f[9] = 0;
        int n = 9;
        while (n > 0 && f[n - 1] == '0') f[--n] = 0;
        snprintf(o, 30, "%s%s%se%c%d", digits, n ? "." : "", f, e < 0 ? '-' : '+', e < 0 ? -e : e);
        return;
    }
    int intdigits = 1;
    for (double t = 10; v >= t && intdigits < 13; t *= 10) intdigits++;
    int dec = 13 - intdigits;
    double scale = 1;
    for (int i = 0; i < dec; i++) scale *= 10;
    int64_t n = (int64_t)(v * scale + 0.5);
    int len = 0;
    do { digits[len++] = (char)('0' + n % 10); n /= 10; } while (n || len <= dec);
    /* digits are reversed: the last dec of them come after the point */
    int lead = len - dec;
    for (int i = 0; i < lead; i++) *o++ = digits[len - 1 - i];
    char frac[16];
    for (int i = 0; i < dec; i++) frac[i] = digits[dec - 1 - i];
    while (dec > 0 && frac[dec - 1] == '0') dec--;
    if (dec) {
        *o++ = '.';
        for (int i = 0; i < dec; i++) *o++ = frac[i];
    }
    *o = 0;
}

static double parse(const char *s)
{
    double v = 0, scale = 1;
    bool neg = false, frac = false;
    if (*s == '-') { neg = true; s++; }
    for (; *s; s++) {
        if (*s == '.') { frac = true; continue; }
        if (frac) { scale /= 10; v += (*s - '0') * scale; }
        else v = v * 10 + (*s - '0');
    }
    return neg ? -v : v;
}

static double current(void) { return entering ? parse(entry) : parse(shown); }

static void show_value(double v)
{
    format(v, shown);
}

static void fail(const char *msg)
{
    strcpy(shown, msg);
    error = true;
    entering = false;
    pending = 0;
    system_sound(SND_ERROR);
}

static bool apply(int op, double a, double b, double *out)
{
    switch (op) {
    case '+': *out = a + b; break;
    case '-': *out = a - b; break;
    case '*': *out = a * b; break;
    case '/':
        if (b == 0) { fail("Cannot divide by zero"); return false; }
        *out = a / b;
        break;
    default: *out = b; break;
    }
    if (fabs_(*out) > 1e300) { fail("Overflow"); return false; }
    return true;
}

static void press(int code)
{
    if (error && code != 27 && code != 'E') return;      /* only C/CE get you out */
    if (code >= '0' && code <= '9') {
        if (!entering) { strcpy(entry, "0"); entering = true; }
        int digits = 0;
        for (char *p = entry; *p; p++) if (*p >= '0' && *p <= '9') digits++;
        if (digits >= 13) return;
        if (!strcmp(entry, "0")) entry[0] = 0;
        else if (!strcmp(entry, "-0")) entry[1] = 0;
        size_t l = strlen(entry);
        entry[l] = (char)code;
        entry[l + 1] = 0;
        strcpy(shown, entry);
    } else if (code == '.') {
        if (!entering) { strcpy(entry, "0"); entering = true; }
        if (!strchr(entry, '.')) strcat(entry, ".");
        strcpy(shown, entry);
    } else if (code == 8) {
        if (!entering) return;
        size_t l = strlen(entry);
        if (l > 0) entry[--l] = 0;
        if (l == 0 || !strcmp(entry, "-")) strcpy(entry, "0");
        strcpy(shown, entry);
    } else if (code == 27) {
        acc = 0; pending = 0; last_op = 0; entering = false; error = false;
        strcpy(shown, "0");
    } else if (code == 'E') {
        entering = false; error = false;
        strcpy(shown, "0");
    } else if (code == '+' || code == '-' || code == '*' || code == '/') {
        double v = current(), r;
        if (pending && entering) {
            if (!apply(pending, acc, v, &r)) return;
            acc = r;
        } else if (!pending || entering) {
            acc = v;
        }
        show_value(acc);
        pending = code;
        last_op = 0;
        entering = false;
    } else if (code == '=' || code == '\n') {
        double v = current(), r;
        if (pending) {
            if (!apply(pending, acc, v, &r)) return;
            last_op = pending;
            last_val = v;
            pending = 0;
        } else if (last_op) {
            if (!apply(last_op, v, last_val, &r)) return;
        } else {
            r = v;
        }
        acc = r;
        show_value(r);
        entering = false;
    } else if (code == 'n') {
        if (entering) {
            if (entry[0] == '-') memmove(entry, entry + 1, strlen(entry));
            else if (strcmp(entry, "0")) { memmove(entry + 1, entry, strlen(entry) + 1); entry[0] = '-'; }
            strcpy(shown, entry);
        } else {
            show_value(-current());
        }
    } else if (code == '@') {
        double v = current();
        if (v < 0) { fail("Invalid input"); return; }
        show_value(my_sqrt(v));
        entering = false;
    } else if (code == 'r') {
        double v = current();
        if (v == 0) { fail("Cannot divide by zero"); return; }
        show_value(1 / v);
        entering = false;
    } else if (code == '%') {
        show_value(acc * current() / 100);
        entering = false;
    } else if (code == 'L') {
        mem = 0; has_mem = false;
    } else if (code == 'R') {
        show_value(mem);
        entering = false;
    } else if (code == 'M') {
        mem = current(); has_mem = mem != 0;
        entering = false;
    } else if (code == 'P') {
        mem += current(); has_mem = mem != 0;
        entering = false;
    }
}

static void draw(void)
{
    cv_clear(cv, FACE);
    /* the display */
    cv_fill(cv, 8, 8, W - 16, 46, 0xFFFFFF);
    cv_bevel(cv, 8, 8, W - 16, 46, false);
    int scale = (int)strlen(shown) * 16 <= W - 32 ? 2 : 1;
    int tw = (int)strlen(shown) * 8 * scale;
    cv_text_big(cv, W - 16 - tw, scale == 2 ? 15 : 23, shown, 0x101010, scale);
    if (pending) {
        char p[2] = { (char)pending, 0 };
        cv_text(cv, 14, 12, p, 0x808080);
    }
    /* the memory light */
    cv_fill(cv, 8, 64, 44, 30, FACE);
    cv_bevel(cv, 10, 66, 40, 26, false);
    if (has_mem) cv_text(cv, 26, 71, "M", 0x101010);
    for (int i = 0; i < NKEYS; i++) {
        struct key *k = &keys[i];
        cv_button(cv, k->x, k->y, k->w, k->h, k->label, k->color, i == pressed);
    }
    win_show(win, cv);
}

static int key_at(int x, int y)
{
    for (int i = 0; i < NKEYS; i++)
        if (x >= keys[i].x && x < keys[i].x + keys[i].w && y >= keys[i].y && y < keys[i].y + keys[i].h)
            return i;
    return -1;
}

int main(void)
{
    win = win_create("Calculator", W, H);
    if (win < 0) return 1;
    cv = canvas_new(W, H);
    layout();
    draw();
    struct event ev;
    for (;;) {
        if (!win_event(&ev, -1)) continue;
        switch (ev.type) {
        case EV_CLOSE:
            return 0;
        case EV_MOUSE_DOWN:
            pressed = key_at(ev.x, ev.y);
            if (pressed >= 0) draw();
            break;
        case EV_MOUSE_UP: {
            int k = key_at(ev.x, ev.y);
            int was = pressed;
            pressed = -1;
            if (k >= 0 && k == was) press(keys[k].code);
            draw();
            break;
        }
        case EV_KEY: {
            int k = ev.key;
            if (k == 127 || k == KEY_DEL) k = 'E';
            if (k == 'c' || k == 'C') k = 27;
            if (k == '\r') k = '\n';
            if (k == 'x' || k == 'X') k = '*';
            press(k);
            draw();
            break;
        }
        }
    }
}
