/* Kestrel OS - Settings
 *
 * Preferences live in /System/Settings.ini as key=value lines. The Settings
 * window has tabs for the desktop, colors, mouse, clock and sound; changes
 * apply at once and are written to the disk a moment later.
 */
#include "kernel.h"

uint32_t g_col_navy = 0x1B2F5E, g_col_sky = 0x4B86C7;

struct settings g_set = {
    .wall_style = WALL_GRADIENT,
    .wall_color = 0x1E6A70,
    .wall_picture = "",
    .theme = 0,
    .clock24 = false,
    .clock_seconds = false,
    .mouse_speed = 3,
    .dbl_ms = 500,
    .volume = 70,
    .sounds = true,
    .home_page = "",
};

const struct theme themes[] = {
    { "Kestrel", 0x1B2F5E, 0x4B86C7 },
    { "Ember", 0x6E1A12, 0xE0703A },
    { "Forest", 0x14452A, 0x4E9A5E },
    { "Slate", 0x2C3440, 0x7C8A9C },
    { "Plum", 0x3E1A4E, 0x9A5CB8 },
    { "Ocean", 0x0E4A52, 0x2EA0A8 },
    { "Rose", 0x7A2A48, 0xE07AA0 },
    { "Midnight", 0x000000, 0x34405A },
};
const int ntheme = (int)(sizeof themes / sizeof themes[0]);

static const uint32_t palette[12] = {
    0x1E6A70, 0x245A9C, 0x2E3A66, 0x5A3A7A, 0x8A2E3E, 0xA8582A,
    0x3E6E32, 0x6A6A2A, 0x4A4E56, 0x1A1C20, 0xB08A5A, 0x5E8FB0,
};

static const int dbl_steps[5] = { 900, 700, 500, 380, 260 };

#define SETTINGS_PATH "/System/Settings.ini"

void settings_apply_theme(void)
{
    int t = g_set.theme >= 0 && g_set.theme < ntheme ? g_set.theme : 0;
    g_col_navy = themes[t].title1;
    g_col_sky = themes[t].title2;
}

/* ------------------------------------------------------------------ */
/* the file                                                            */
/* ------------------------------------------------------------------ */
static uint32_t parse_hex(const char *s)
{
    uint32_t v = 0;
    if (s[0] == '#') s++;
    else if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) s += 2;
    for (; *s; s++) {
        int d;
        if (*s >= '0' && *s <= '9') d = *s - '0';
        else if (*s >= 'a' && *s <= 'f') d = *s - 'a' + 10;
        else if (*s >= 'A' && *s <= 'F') d = *s - 'A' + 10;
        else break;
        v = v << 4 | (uint32_t)d;
    }
    return v & 0xFFFFFF;
}

static int parse_int(const char *s)
{
    int v = 0, neg = 0;
    if (*s == '-') { neg = 1; s++; }
    while (*s >= '0' && *s <= '9') v = v * 10 + (*s++ - '0');
    return neg ? -v : v;
}

static bool parse_bool(const char *s)
{
    return s[0] == '1' || s[0] == 'y' || s[0] == 'Y' || s[0] == 't' || s[0] == 'T' ||
           (s[0] == 'o' && s[1] == 'n');
}

static const char *style_names[] = { "gradient", "solid", "checks", "picture" };

void settings_load(void)
{
    void *data;
    uint32_t size;
    if (!fs_ready() || fs_read(SETTINGS_PATH, &data, &size) != 0)
        return;
    char *p = data;
    while (*p) {
        char *line = p;
        while (*p && *p != '\n') p++;
        if (*p) *p++ = 0;
        char *cr = line + strlen(line);
        while (cr > line && (cr[-1] == '\r' || cr[-1] == ' ')) *--cr = 0;
        char *eq = strchr(line, '=');
        if (!eq || line[0] == '#' || line[0] == ';')
            continue;
        *eq = 0;
        char *k = line, *v = eq + 1;
        while (*v == ' ') v++;
        char *ke = eq;
        while (ke > k && ke[-1] == ' ') *--ke = 0;
        if (!strcmp(k, "wallpaper")) {
            for (int i = 0; i < 4; i++)
                if (!strcmp(v, style_names[i])) g_set.wall_style = i;
        } else if (!strcmp(k, "wallpaper_color")) g_set.wall_color = parse_hex(v);
        else if (!strcmp(k, "wallpaper_picture")) strncpy(g_set.wall_picture, v, sizeof g_set.wall_picture - 1);
        else if (!strcmp(k, "theme")) {
            for (int i = 0; i < ntheme; i++)
                if (!strcmp(v, themes[i].name)) g_set.theme = i;
        } else if (!strcmp(k, "clock_24h")) g_set.clock24 = parse_bool(v);
        else if (!strcmp(k, "clock_seconds")) g_set.clock_seconds = parse_bool(v);
        else if (!strcmp(k, "mouse_speed")) g_set.mouse_speed = parse_int(v);
        else if (!strcmp(k, "double_click_ms")) g_set.dbl_ms = parse_int(v);
        else if (!strcmp(k, "volume")) g_set.volume = parse_int(v);
        else if (!strcmp(k, "system_sounds")) g_set.sounds = parse_bool(v);
        else if (!strcmp(k, "home_page")) strncpy(g_set.home_page, v, sizeof g_set.home_page - 1);
    }
    kfree(data);
    if (g_set.mouse_speed < 1 || g_set.mouse_speed > 5) g_set.mouse_speed = 3;
    if (g_set.dbl_ms < 150 || g_set.dbl_ms > 1500) g_set.dbl_ms = 500;
    if (g_set.volume < 0) g_set.volume = 0;
    if (g_set.volume > 100) g_set.volume = 100;
    settings_apply_theme();
}

void settings_save(void)
{
    if (!fs_ready())
        return;
    char buf[1024];
    ksnprintf(buf, sizeof buf,
              "; Kestrel settings. The Settings app writes this file; you can edit it too.\r\n"
              "wallpaper=%s\r\nwallpaper_color=#%06x\r\nwallpaper_picture=%s\r\n"
              "theme=%s\r\nclock_24h=%s\r\nclock_seconds=%s\r\n"
              "mouse_speed=%d\r\ndouble_click_ms=%d\r\n"
              "volume=%d\r\nsystem_sounds=%s\r\nhome_page=%s\r\n",
              style_names[g_set.wall_style & 3], g_set.wall_color, g_set.wall_picture,
              themes[g_set.theme >= 0 && g_set.theme < ntheme ? g_set.theme : 0].name, g_set.clock24 ? "yes" : "no", g_set.clock_seconds ? "yes" : "no",
              g_set.mouse_speed, g_set.dbl_ms, g_set.volume, g_set.sounds ? "yes" : "no", g_set.home_page);
    fs_mkdir("/System");                      /* fine if it's already there */
    fs_write(SETTINGS_PATH, buf, (uint32_t)strlen(buf));
}

/* ------------------------------------------------------------------ */
/* the window                                                          */
/* ------------------------------------------------------------------ */
enum { TAB_DESKTOP, TAB_LOOK, TAB_MOUSE, TAB_CLOCK, TAB_SOUND, NTABS };
static const char *tab_names[NTABS] = { "Desktop", "Appearance", "Mouse", "Clock", "Sound" };

enum { H_TAB, H_STYLE, H_COLOR, H_PICPREV, H_PICNEXT, H_THEME, H_SLIDER, H_CLOCK24, H_SECONDS,
       H_SOUNDS, H_TEST, H_CLOSE, H_DBLTEST };
enum { S_MOUSE, S_DBL, S_VOL };

struct hit { rect_t r; int kind, arg; };

static struct {
    window_t *w;
    int tab;
    struct hit hits[48];
    int nhits;
    int pressed;                   /* hit index of a button held down, or -1 */
    bool hover;
    int slider;                    /* slider being dragged, or -1 */
    rect_t slider_r[3];
    bool dirty;
    uint32_t dirty_ms;
    int last_sec;
    bool dbl_open;                 /* the double-click test box */
    char pics[16][64];
    int npics;
} st;

static uint8_t font[4096];
static bool have_font;

static void add_hit(rect_t r, int kind, int arg)
{
    if (st.nhits < 48) {
        st.hits[st.nhits].r = r;
        st.hits[st.nhits].kind = kind;
        st.hits[st.nhits].arg = arg;
        st.nhits++;
    }
}

static void big_text(surface_t *c, int x, int y, const char *s, uint32_t color, int scale)
{
    if (!have_font) {
        gfx_copy_font(font);
        have_font = true;
    }
    for (; *s; s++, x += 8 * scale) {
        const uint8_t *g = font + (unsigned char)*s * 16;
        for (int r = 0; r < 16; r++)
            for (int b = 0; b < 8; b++)
                if (g[r] & (0x80 >> b))
                    gfx_fill(c, x + b * scale, y + r * scale, scale, scale, color);
    }
}

static void radio(surface_t *c, int x, int y, bool on, const char *label, int kind, int arg)
{
    gfx_disc(c, x + 6, y + 7, 6, COL_SHADOW);
    gfx_disc(c, x + 6, y + 7, 5, 0xFFFFFF);
    if (on) gfx_disc(c, x + 6, y + 7, 2, COL_DARK);
    gfx_text(c, x + 18, y, label, COL_DARK, 0, true);
    rect_t r = { x - 2, y - 2, 22 + (int)strlen(label) * 8, 20 };
    add_hit(r, kind, arg);
}

static void checkbox(surface_t *c, int x, int y, bool on, const char *label, int kind)
{
    gfx_fill(c, x, y + 1, 13, 13, 0xFFFFFF);
    gfx_bevel(c, x, y + 1, 13, 13, false);
    if (on) {
        for (int i = 0; i < 3; i++) gfx_fill(c, x + 3 + i, y + 6 + i, 1, 3, COL_DARK);
        for (int i = 0; i < 4; i++) gfx_fill(c, x + 6 + i, y + 8 - i, 1, 3, COL_DARK);
    }
    gfx_text(c, x + 20, y, label, COL_DARK, 0, true);
    rect_t r = { x - 2, y - 2, 24 + (int)strlen(label) * 8, 20 };
    add_hit(r, kind, 0);
}

/* pos is 0..max; returns nothing, records the track for dragging */
static void slider(surface_t *c, int x, int y, int w, int pos, int max, int which,
                   const char *lo, const char *hi)
{
    gfx_fill(c, x, y + 8, w, 4, 0xFFFFFF);
    gfx_bevel(c, x, y + 8, w, 4, false);
    for (int i = 0; i <= max && max <= 10; i++)
        gfx_vline(c, x + 5 + (w - 10) * i / max, y + 22, 4, COL_DARK);
    int tx = x + (w - 10) * pos / (max ? max : 1);
    gfx_fill(c, tx, y, 11, 20, COL_FACE);
    gfx_bevel(c, tx, y, 11, 20, true);
    if (lo) gfx_text(c, x, y + 26, lo, COL_DARK, 0, true);
    if (hi) gfx_text(c, x + w - (int)strlen(hi) * 8, y + 26, hi, COL_DARK, 0, true);
    rect_t r = { x - 6, y - 4, w + 12, 30 };
    st.slider_r[which] = r;
    add_hit(r, H_SLIDER, which);
}

static void button(surface_t *c, rect_t r, const char *label, int kind, int arg)
{
    bool down = st.pressed >= 0 && st.hover && st.hits[st.pressed].kind == kind && st.hits[st.pressed].arg == arg;
    gfx_button(c, r.x, r.y, r.w, r.h, label, down);
    add_hit(r, kind, arg);
}

/* wrap text into lines of at most cols characters */
static int wrap(surface_t *c, int x, int y, int cols, const char *s, uint32_t color)
{
    char line[96];
    while (*s) {
        int n = (int)strlen(s);
        if (n > cols) {
            n = cols;
            while (n > 0 && s[n] != ' ') n--;
            if (n == 0) n = cols;
        }
        if (n > 95) n = 95;
        memcpy(line, s, (size_t)n);
        line[n] = 0;
        gfx_text(c, x, y, line, color, 0, true);
        y += 16;
        s += n;
        while (*s == ' ') s++;
    }
    return y;
}

const surface_t *wm_backdrop(void);

static bool ends_bmp(const char *n)
{
    size_t l = strlen(n);
    if (l < 4) return false;
    const char *e = n + l - 4;
    return e[0] == '.' && (e[1] | 32) == 'b' && (e[2] | 32) == 'm' && (e[3] | 32) == 'p';
}

static void scan_pictures(void)
{
    static struct fs_info list[32];
    st.npics = 0;
    int n = fs_ready() ? fs_list("/Pictures", list, 32) : 0;
    for (int i = 0; i < n && st.npics < 16; i++) {
        if (list[i].is_dir || !ends_bmp(list[i].name) || strlen(list[i].name) > 50)
            continue;
        ksnprintf(st.pics[st.npics++], 64, "/Pictures/%s", list[i].name);
    }
}

static int current_pic(void)
{
    for (int i = 0; i < st.npics; i++)
        if (!strcmp(st.pics[i], g_set.wall_picture)) return i;
    return -1;
}

static void draw_desktop_tab(surface_t *c)
{
    /* a little monitor showing the desktop */
    int mx = 20, my = 44;
    gfx_fill(c, mx, my, 168, 128, 0xC8C4BC);
    gfx_bevel(c, mx, my, 168, 128, true);
    gfx_fill(c, mx + 8, my + 8, 152, 112, 0);
    const surface_t *bd = wm_backdrop();
    for (int y = 0; y < 110; y++) {
        int sy = y * bd->h / 110;
        for (int x = 0; x < 150; x++)
            c->px[(my + 9 + y) * c->stride + mx + 9 + x] = bd->px[sy * bd->stride + x * bd->w / 150];
    }
    gfx_fill(c, mx + 9, my + 9 + 103, 150, 7, COL_FACE);      /* a tiny taskbar */
    gfx_fill(c, mx + 10, my + 9 + 104, 16, 5, COL_FACE_HI);
    gfx_fill(c, mx + 70, my + 128, 28, 8, 0xA8A49C);
    gfx_fill(c, mx + 50, my + 136, 68, 6, 0xC8C4BC);
    gfx_bevel(c, mx + 50, my + 136, 68, 6, true);

    static const char *labels[4] = { "Gradient", "Solid color", "Checks", "Picture" };
    gfx_text(c, 210, 40, "Background", COL_DARK, 0, true);
    for (int i = 0; i < 4; i++)
        radio(c, 214, 62 + i * 22, g_set.wall_style == i, labels[i], H_STYLE, i);

    gfx_text(c, 210, 156, "Color", COL_DARK, 0, true);
    for (int i = 0; i < 12; i++) {
        rect_t r = { 212 + (i % 6) * 36, 176 + (i / 6) * 30, 30, 24 };
        bool sel = g_set.wall_color == palette[i];
        gfx_fill(c, r.x - 2, r.y - 2, r.w + 4, r.h + 4, sel ? COL_DARK : COL_FACE);
        gfx_fill(c, r.x, r.y, r.w, r.h, palette[i]);
        gfx_bevel(c, r.x, r.y, r.w, r.h, false);
        add_hit(r, H_COLOR, i);
    }

    int py = 244;
    rect_t prev = { 20, py, 26, 24 }, next = { 162, py, 26, 24 };
    button(c, prev, "<", H_PICPREV, 0);
    button(c, next, ">", H_PICNEXT, 0);
    gfx_fill(c, 50, py, 108, 24, 0xFFFFFF);
    gfx_bevel(c, 50, py, 108, 24, false);
    int cur = current_pic();
    char name[16];
    const char *full = cur >= 0 ? st.pics[cur] + 10 : (st.npics ? "(choose)" : "(no pictures)");
    strncpy(name, full, 13);
    name[13] = 0;
    gfx_text(c, 54, py + 4, name, COL_DARK, 0, true);
    gfx_text(c, 210, py + 4, "Pictures come from", COL_SHADOW, 0, true);
    gfx_text(c, 210, py + 20, "the Pictures folder.", COL_SHADOW, 0, true);
}

static void draw_look_tab(surface_t *c)
{
    gfx_text(c, 20, 40, "Window colors", COL_DARK, 0, true);
    for (int i = 0; i < ntheme; i++) {
        int x = 20 + (i / 4) * 212, y = 64 + (i % 4) * 54;
        radio(c, x, y, g_set.theme == i, themes[i].name, H_THEME, i);
        gfx_gradient_h(c, x + 18, y + 20, 176, 20, themes[i].title1, themes[i].title2);
        gfx_logo(c, x + 23, y + 27, COL_ACCENT, 1);
        gfx_text_bold(c, x + 40, y + 22, "Kestrel", 0xFFFFFF);
        gfx_fill(c, x + 174, y + 23, 16, 14, COL_FACE);
        gfx_bevel(c, x + 174, y + 23, 16, 14, true);
        rect_t r = { x + 16, y + 18, 180, 24 };
        add_hit(r, H_THEME, i);
    }
}

static void draw_mouse_tab(surface_t *c)
{
    gfx_text(c, 20, 42, "Pointer speed", COL_DARK, 0, true);
    slider(c, 24, 64, 240, g_set.mouse_speed - 1, 4, S_MOUSE, "Slow", "Fast");
    int d = 0;
    for (int i = 0; i < 5; i++)
        if (g_set.dbl_ms <= dbl_steps[i]) d = i;
    gfx_text(c, 20, 122, "Double-click speed", COL_DARK, 0, true);
    slider(c, 24, 144, 240, d, 4, S_DBL, "Slow", "Fast");

    rect_t box = { 296, 64, 136, 108 };
    gfx_fill(c, box.x, box.y, box.w, box.h, 0xFFFFFF);
    gfx_bevel(c, box.x, box.y, box.w, box.h, false);
    int bx = box.x + 52, by = box.y + 20;
    if (st.dbl_open) {                                          /* an open folder */
        gfx_fill(c, bx, by + 6, 14, 5, 0xC8962E);
        gfx_fill(c, bx, by + 10, 32, 22, 0xE8B84A);
        gfx_fill(c, bx + 4, by + 16, 32, 16, 0xF6D77E);
    } else {
        gfx_fill(c, bx, by + 6, 14, 5, 0xC8962E);
        gfx_fill(c, bx, by + 10, 32, 22, 0xE8B84A);
        gfx_fill(c, bx, by + 10, 32, 2, 0xF6D77E);
    }
    gfx_text(c, box.x + 12, box.y + 66, "Double-click", COL_DARK, 0, true);
    gfx_text(c, box.x + 12, box.y + 82, "here to test", COL_DARK, 0, true);
    add_hit(box, H_DBLTEST, 0);
    wrap(c, 20, 206, 52, "The speed setting affects ordinary mice. Touch screens, tablets and the browser version follow your finger exactly.", COL_SHADOW);
}

static void draw_clock_tab(surface_t *c)
{
    gfx_text(c, 20, 42, "Clock style", COL_DARK, 0, true);
    radio(c, 24, 64, !g_set.clock24, "12-hour (3:45 PM)", H_CLOCK24, 0);
    radio(c, 24, 88, g_set.clock24, "24-hour (15:45)", H_CLOCK24, 1);
    checkbox(c, 24, 122, g_set.clock_seconds, "Show seconds", H_SECONDS);

    struct rtc_time tm;
    rtc_read(&tm);
    st.last_sec = tm.second;
    rect_t box = { 236, 56, 196, 112 };
    gfx_fill(c, box.x, box.y, box.w, box.h, 0x101418);
    gfx_bevel(c, box.x, box.y, box.w, box.h, false);
    char t[16], dt[32];
    int h12 = tm.hour % 12 ? tm.hour % 12 : 12;
    if (g_set.clock24) ksnprintf(t, sizeof t, "%02d:%02d:%02d", tm.hour, tm.minute, tm.second);
    else ksnprintf(t, sizeof t, "%d:%02d:%02d", h12, tm.minute, tm.second);
    big_text(c, box.x + (box.w - (int)strlen(t) * 16) / 2, box.y + 22, t, 0x7FD67F, 2);
    static const char *mon[] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
    ksnprintf(dt, sizeof dt, "%d %s %d%s", tm.day, mon[(tm.month + 11) % 12], tm.year,
              g_set.clock24 ? "" : (tm.hour < 12 ? "  AM" : "  PM"));
    gfx_text(c, box.x + (box.w - (int)strlen(dt) * 8) / 2, box.y + 74, dt, 0xA8C8A8, 0, true);
    wrap(c, 20, 206, 52, "Kestrel reads the time from the computer's clock chip, the same one your PC's setup screen shows.", COL_SHADOW);
}

static void draw_sound_tab(surface_t *c)
{
    char line[80];
    ksnprintf(line, sizeof line, "Sound device: %s", sound_device());
    gfx_text(c, 20, 42, line, COL_DARK, 0, true);
    ksnprintf(line, sizeof line, "Volume: %d%%", g_set.volume);
    gfx_text(c, 20, 76, line, COL_DARK, 0, true);
    slider(c, 24, 98, 300, g_set.volume / 5, 20, S_VOL, "Quiet", "Loud");
    checkbox(c, 24, 152, g_set.sounds, "Play system sounds", H_SOUNDS);
    rect_t test = { 24, 182, 120, 26 };
    button(c, test, "Test sound", H_TEST, 0);
    if (!sound_has_card())
        wrap(c, 20, 222, 52, "No sound card was found, so Kestrel beeps on the PC speaker instead. Music and recordings need a sound card.", COL_SHADOW);
    else
        wrap(c, 20, 222, 52, "System sounds play when Kestrel starts, when something goes wrong, and when you shut down.", COL_SHADOW);
}

static void draw(void)
{
    surface_t *c = &st.w->client;
    st.nhits = 0;
    gfx_fill(c, 0, 0, c->w, c->h, COL_FACE);
    int ph = c->h - 27 - 42;
    gfx_bevel(c, 6, 27, c->w - 12, ph, true);
    int x = 8;
    for (int i = 0; i < NTABS; i++) {
        int w = (int)strlen(tab_names[i]) * 8 + 20;
        bool on = i == st.tab;
        int y = on ? 6 : 9, h = on ? 23 : 19;
        rect_t r = { on ? x - 2 : x, y, on ? w + 4 : w, h };
        gfx_fill(c, r.x, r.y, r.w, r.h, COL_FACE);
        gfx_hline(c, r.x + 2, r.y, r.w - 4, COL_LIGHT);
        gfx_vline(c, r.x, r.y + 2, r.h - 2, COL_LIGHT);
        gfx_pixel(c, r.x + 1, r.y + 1, COL_LIGHT);
        gfx_vline(c, r.x + r.w - 1, r.y + 2, r.h - 2, COL_DARK);
        gfx_vline(c, r.x + r.w - 2, r.y + 1, r.h - 1, COL_SHADOW);
        if (on) gfx_hline(c, r.x + 1, 27, r.w - 2, COL_FACE);
        gfx_text(c, x + 10, y + 3, tab_names[i], COL_DARK, 0, true);
        add_hit(r, H_TAB, i);
        x += w;
    }
    switch (st.tab) {
    case TAB_DESKTOP: draw_desktop_tab(c); break;
    case TAB_LOOK: draw_look_tab(c); break;
    case TAB_MOUSE: draw_mouse_tab(c); break;
    case TAB_CLOCK: draw_clock_tab(c); break;
    case TAB_SOUND: draw_sound_tab(c); break;
    }
    gfx_text(c, 10, c->h - 30, "Changes are saved automatically.", COL_SHADOW, 0, true);
    rect_t close = { c->w - 94, c->h - 35, 86, 26 };
    button(c, close, "Close", H_CLOSE, 0);
    wm_invalidate_client(st.w, 0, 0, c->w, c->h);
}

static void changed(bool visual)
{
    if (visual)
        wm_settings_changed();
    st.dirty = true;
    st.dirty_ms = timer_ms();
    draw();
}

static void set_slider(int which, int x)
{
    rect_t r = st.slider_r[which];
    int w = r.w - 12, rel = x - (r.x + 6);
    if (rel < 0) rel = 0;
    if (rel > w) rel = w;
    switch (which) {
    case S_MOUSE: {
        int v = 1 + (rel * 4 + w / 2) / w;
        if (v != g_set.mouse_speed) { g_set.mouse_speed = v; changed(false); }
        break;
    }
    case S_DBL: {
        int v = dbl_steps[(rel * 4 + w / 2) / w];
        if (v != g_set.dbl_ms) { g_set.dbl_ms = v; changed(false); }
        break;
    }
    case S_VOL: {
        int v = ((rel * 20 + w / 2) / w) * 5;
        if (v != g_set.volume) { g_set.volume = v; changed(false); }
        break;
    }
    }
}

static void activate(struct hit *h)
{
    switch (h->kind) {
    case H_TAB:
        st.tab = h->arg;
        if (st.tab == TAB_DESKTOP) scan_pictures();
        draw();
        break;
    case H_STYLE:
        if (h->arg == WALL_PICTURE && current_pic() < 0) {
            if (!st.npics) { dialog_alert("Settings", "There are no BMP pictures in the Pictures folder yet. Save one from Sketch first."); return; }
            strcpy(g_set.wall_picture, st.pics[0]);
        }
        g_set.wall_style = h->arg;
        changed(true);
        break;
    case H_COLOR:
        g_set.wall_color = palette[h->arg];
        if (g_set.wall_style == WALL_PICTURE) g_set.wall_style = WALL_GRADIENT;
        changed(true);
        break;
    case H_PICPREV:
    case H_PICNEXT: {
        if (!st.npics) return;
        int i = current_pic();
        i = h->kind == H_PICNEXT ? (i + 1) % st.npics : (i <= 0 ? st.npics - 1 : i - 1);
        strcpy(g_set.wall_picture, st.pics[i]);
        g_set.wall_style = WALL_PICTURE;
        changed(true);
        break;
    }
    case H_THEME:
        g_set.theme = h->arg;
        changed(true);
        break;
    case H_CLOCK24:
        g_set.clock24 = h->arg;
        changed(true);
        break;
    case H_SECONDS:
        g_set.clock_seconds = !g_set.clock_seconds;
        changed(true);
        break;
    case H_SOUNDS:
        g_set.sounds = !g_set.sounds;
        changed(false);
        break;
    case H_TEST:
        sound_event(SND_TEST);
        break;
    case H_CLOSE:
        wm_close(st.w);
        break;
    }
}

static int hit_at(int x, int y)
{
    for (int i = st.nhits - 1; i >= 0; i--)
        if (rect_has(st.hits[i].r, x, y)) return i;
    return -1;
}

static bool is_button(int kind) { return kind == H_CLOSE || kind == H_TEST || kind == H_PICPREV || kind == H_PICNEXT; }

static void on_mouse(window_t *w, int x, int y, int ev, int buttons)
{
    (void)w; (void)buttons;
    if (ev == MOUSE_DOWN || ev == MOUSE_DBL) {
        int i = hit_at(x, y);
        if (i < 0) return;
        struct hit h = st.hits[i];
        if (h.kind == H_DBLTEST) {
            if (ev == MOUSE_DBL) { st.dbl_open = !st.dbl_open; draw(); }
            return;
        }
        if (ev == MOUSE_DBL) return;
        if (h.kind == H_SLIDER) {
            st.slider = h.arg;
            set_slider(h.arg, x);
        } else if (is_button(h.kind)) {
            st.pressed = i;
            st.hover = true;
            draw();
        } else {
            activate(&h);
        }
    } else if (ev == MOUSE_MOVE) {
        if (st.slider >= 0) {
            set_slider(st.slider, x);
        } else if (st.pressed >= 0) {
            bool h = rect_has(st.hits[st.pressed].r, x, y);
            if (h != st.hover) { st.hover = h; draw(); }
        }
    } else if (ev == MOUSE_UP) {
        st.slider = -1;
        if (st.pressed >= 0) {
            struct hit h = st.hits[st.pressed];
            bool fire = st.hover;
            st.pressed = -1;
            draw();
            if (fire) activate(&h);
        }
    }
}

static void on_key(window_t *w, int k)
{
    if (k == 27 || k == '\n') {
        wm_close(w);
    } else if (k == KEY_RIGHT || k == '\t') {
        st.tab = (st.tab + 1) % NTABS;
        if (st.tab == TAB_DESKTOP) scan_pictures();
        draw();
    } else if (k == KEY_LEFT) {
        st.tab = (st.tab + NTABS - 1) % NTABS;
        if (st.tab == TAB_DESKTOP) scan_pictures();
        draw();
    }
}

static void on_tick(window_t *w, uint32_t now)
{
    (void)w;
    if (st.dirty && now - st.dirty_ms > 800 && st.slider < 0) {
        settings_save();
        st.dirty = false;
    }
    if (st.tab == TAB_CLOCK) {
        struct rtc_time tm;
        rtc_read(&tm);
        if (tm.second != st.last_sec) draw();
    }
}

static void on_close(window_t *w)
{
    (void)w;
    if (st.dirty) settings_save();
    st.dirty = false;
    st.w = NULL;
}

void settings_open(void)
{
    if (st.w) {
        wm_focus(st.w);
        return;
    }
    window_t *w = wm_create("Settings", 452, 340);
    if (!w) return;
    st.w = w;
    st.tab = TAB_DESKTOP;
    st.pressed = -1;
    st.slider = -1;
    st.dirty = false;
    st.dbl_open = false;
    w->on_mouse = on_mouse;
    w->on_key = on_key;
    w->on_tick = on_tick;
    w->on_close = on_close;
    scan_pictures();
    wm_center(w);
    draw();
}
