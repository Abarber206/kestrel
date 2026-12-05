/* Kestrel OS - desktop, taskbar and the shell window frame */
#include "kernel.h"

#define COL_DESKTOP   0x1E6E73u
#define COL_TITLE_L   0x1B2F5Eu
#define COL_TITLE_R   0x4B86C7u
#define COL_CON_BG    0x101418u
#define TASKBAR_H     30

static int clock_x, clock_y, last_minute = -1;

/* a tiny kestrel in flight, 13x7 */
static const char *logo[7] = {
    "#...........#",
    ".##.......##.",
    "..###...###..",
    "...#######...",
    "....#####....",
    ".....###.....",
    "......#......",
};

void gui_draw_logo(int x, int y, uint32_t c)
{
    for (int r = 0; r < 7; r++)
        for (int col = 0; col < 13; col++)
            if (logo[r][col] == '#')
                fb_pixel(x + col, y + r, c);
}

void gui_bevel(int x, int y, int w, int h, bool raised)
{
    uint32_t tl1 = raised ? 0xE4E2DEu : COL_SHADOW;
    uint32_t br1 = raised ? COL_DARK : COL_LIGHT;
    uint32_t tl2 = raised ? COL_LIGHT : COL_DARK;
    uint32_t br2 = raised ? COL_SHADOW : 0xE4E2DEu;
    fb_hline(x, y, w, tl1);
    fb_vline(x, y, h, tl1);
    fb_hline(x, y + h - 1, w, br1);
    fb_vline(x + w - 1, y, h, br1);
    fb_hline(x + 1, y + 1, w - 2, tl2);
    fb_vline(x + 1, y + 1, h - 2, tl2);
    fb_hline(x + 1, y + h - 2, w - 2, br2);
    fb_vline(x + w - 2, y + 1, h - 2, br2);
}

static void bold_text(int x, int y, const char *s, uint32_t c)
{
    fb_text(x, y, s, c, 0, true);
    fb_text(x + 1, y, s, c, 0, true);
}

static void window_frame(int x, int y, int w, int h, const char *title)
{
    fb_fill(x, y, w, h, COL_FACE);
    gui_bevel(x, y, w, h, true);
    fb_gradient_h(x + 4, y + 4, w - 8, 20, COL_TITLE_L, COL_TITLE_R);
    gui_draw_logo(x + 8, y + 11, COL_ACCENT);
    bold_text(x + 28, y + 6, title, COL_LIGHT);

    /* close box */
    int bx = x + w - 24, by = y + 7;
    fb_fill(bx, by, 16, 14, COL_FACE);
    gui_bevel(bx, by, 16, 14, true);
    for (int i = 0; i < 6; i++) {
        fb_pixel(bx + 5 + i, by + 4 + i, COL_DARK);
        fb_pixel(bx + 6 + i, by + 4 + i, COL_DARK);
        fb_pixel(bx + 10 - i, by + 4 + i, COL_DARK);
        fb_pixel(bx + 11 - i, by + 4 + i, COL_DARK);
    }
}

static void taskbar(void)
{
    int W = fb_width(), H = fb_height(), y = H - TASKBAR_H;
    fb_fill(0, y, W, TASKBAR_H, COL_FACE);
    fb_hline(0, y, W, 0xE4E2DEu);
    fb_hline(0, y + 1, W, COL_LIGHT);

    /* main button */
    fb_fill(3, y + 4, 92, 23, COL_FACE);
    gui_bevel(3, y + 4, 92, 23, true);
    gui_draw_logo(10, y + 12, COL_ACCENT);
    bold_text(28, y + 8, "Kestrel", COL_DARK);

    /* the shell's task button, shown pressed */
    fb_fill(101, y + 4, 150, 23, 0xD6D3CEu);
    gui_bevel(101, y + 4, 150, 23, false);
    gui_draw_logo(108, y + 12, COL_TITLE_L);
    fb_text(126, y + 8, "Kestrel Shell", COL_DARK, 0, true);

    /* clock tray */
    clock_x = W - 74;
    clock_y = y + 4;
    gui_bevel(clock_x, clock_y, 70, 23, false);
}

void gui_clock_tick(void)
{
    static uint32_t last_check;
    uint32_t now = timer_ms();
    if (last_minute >= 0 && now - last_check < 1000)
        return;
    last_check = now;

    struct rtc_time t;
    rtc_read(&t);
    if (t.minute == last_minute)
        return;
    last_minute = t.minute;

    char buf[16];
    int h12 = t.hour % 12;
    if (h12 == 0) h12 = 12;
    ksnprintf(buf, sizeof buf, "%d:%02d %s", h12, t.minute, t.hour < 12 ? "AM" : "PM");
    fb_fill(clock_x + 2, clock_y + 2, 66, 19, COL_FACE);
    int tw = (int)strlen(buf) * 8;
    fb_text(clock_x + (70 - tw) / 2, clock_y + 4, buf, COL_DARK, 0, true);
    fb_flush(clock_x, clock_y, 70, 23);
}

void gui_desktop(void)
{
    int W = fb_width(), H = fb_height();

    /* desktop with a soft vertical gradient */
    for (int y = 0; y < H - TASKBAR_H; y++) {
        int k = y * 40 / H;
        uint32_t c = (uint32_t)((0x1E + k / 3) << 16 | (0x6E - k / 2) << 8 | (0x73 - k / 2));
        fb_hline(0, y, W, c);
    }
    taskbar();

    /* shell window sized to the screen */
    int cols = (W - 64) / 8;
    if (cols > 90) cols = 90;
    int rows = (H - TASKBAR_H - 64) / 16;
    if (rows > 30) rows = 30;
    int iw = cols * 8, ih = rows * 16;
    int ww = iw + 16, wh = ih + 38;
    int wx = (W - ww) / 2, wy = (H - TASKBAR_H - wh) / 2;

    window_frame(wx, wy, ww, wh, "Kestrel Shell");
    gui_bevel(wx + 6, wy + 28, iw + 4, ih + 4, false);
    console_init(wx + 8, wy + 30, cols, rows);

    fb_flush_all();
    gui_clock_tick();
}
