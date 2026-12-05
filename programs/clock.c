/* clock - an analog clock that ticks every second */
#include "kestrel.h"

#define W 220
#define H 250
#define CX (W / 2)
#define CY 112
#define R 96

static void hand(canvas_t *c, int deg, int len, int thick, uint32_t color)
{
    int x = CX + isin(deg) * len / 1024, y = CY - icos(deg) * len / 1024;
    cv_thick_line(c, CX, CY, x, y, thick, color);
}

int main(void)
{
    int win = win_create("Clock", W, H);
    if (win < 0) return 1;
    canvas_t *c = canvas_new(W, H);
    for (;;) {
        struct date d;
        get_date(&d);
        cv_clear(c, 0xE9E6E0);
        cv_disc(c, CX, CY, R + 6, 0x1B2F5E);
        cv_disc(c, CX, CY, R, 0xFBFAF7);
        for (int i = 0; i < 60; i++) {
            int a = i * 6, len = i % 5 ? 4 : 10;
            for (int k = 0; k < len; k++) {
                int rr = R - 4 - k;
                cv_pixel(c, CX + isin(a) * rr / 1024, CY - icos(a) * rr / 1024, i % 5 ? 0x8A939C : 0x1B2F5E);
                if (i % 5 == 0) cv_pixel(c, CX + isin(a) * rr / 1024 + 1, CY - icos(a) * rr / 1024, 0x1B2F5E);
            }
        }
        hand(c, (d.hour % 12) * 30 + d.minute / 2, 52, 3, 0x1B2F5E);
        hand(c, d.minute * 6 + d.second / 10, 76, 2, 0x1B2F5E);
        hand(c, d.second * 6, 84, 0, 0xE07A2E);
        cv_disc(c, CX, CY, 5, 0xE07A2E);
        char t[16];
        snprintf(t, sizeof t, "%02d:%02d:%02d", d.hour, d.minute, d.second);
        cv_text_center(c, H - 30, t, 0x1B2F5E);
        win_show(win, c);

        struct event ev;
        unsigned until = uptime_ms() + 1000;
        while ((int)(until - uptime_ms()) > 0) {
            if (win_event(&ev, (int)(until - uptime_ms())) && (ev.type == EV_CLOSE || (ev.type == EV_KEY && ev.key == 27)))
                return 0;
        }
    }
}
