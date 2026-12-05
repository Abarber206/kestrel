/* bounce - balls bouncing in a window. Open a few at once!
 * Click to add a ball, space to pause. */
#include "kestrel.h"

#define W 320
#define H 220
#define MAXB 24

struct ball { int x, y, vx, vy, r; uint32_t color; };   /* positions in 1/16 pixel */

static const uint32_t colors[] = { 0xE07A2E, 0x4B86C7, 0x3BB273, 0xF5D547, 0xD7263D, 0x7B4FC9, 0xE86FB0, 0x1E9AA0 };

static void add(struct ball *b, int x, int y)
{
    b->r = rand_range(6, 16);
    b->x = x * 16;
    b->y = y * 16;
    b->vx = rand_range(30, 70) * (rand_range(0, 1) ? 1 : -1);
    b->vy = rand_range(-60, -10);
    b->color = colors[rand_range(0, 7)];
}

int main(void)
{
    char title[32];
    snprintf(title, sizeof title, "Bounce (PID %d)", getpid());
    int win = win_create(title, W, H);
    if (win < 0) { printf("bounce: no window\n"); return 1; }
    canvas_t *c = canvas_new(W, H);
    struct ball balls[MAXB];
    int n = 5;
    bool paused = false;
    for (int i = 0; i < n; i++) add(&balls[i], rand_range(30, W - 30), rand_range(30, H / 2));

    for (;;) {
        struct event ev;
        while (win_event(&ev, 0)) {
            if (ev.type == EV_CLOSE) return 0;
            if (ev.type == EV_MOUSE_DOWN && n < MAXB) add(&balls[n++], ev.x, ev.y);
            if (ev.type == EV_KEY && ev.key == ' ') paused = !paused;
            if (ev.type == EV_KEY && ev.key == 27) return 0;
        }
        if (!paused) {
            for (int i = 0; i < n; i++) {
                struct ball *b = &balls[i];
                b->vy += 3;                                      /* gravity */
                b->x += b->vx;
                b->y += b->vy;
                if (b->x < b->r * 16) { b->x = b->r * 16; b->vx = -b->vx; }
                if (b->x > (W - b->r) * 16) { b->x = (W - b->r) * 16; b->vx = -b->vx; }
                if (b->y > (H - b->r) * 16) { b->y = (H - b->r) * 16; b->vy = -b->vy * 15 / 16; }
                if (b->y < b->r * 16) { b->y = b->r * 16; b->vy = -b->vy; }
                if (b->vy > -8 && b->vy < 8 && b->y >= (H - b->r) * 16 - 16) b->vy = -rand_range(50, 80);
            }
        }
        for (int y = 0; y < H; y++)                              /* night sky gradient */
            cv_fill(c, 0, y, W, 1, (uint32_t)((10 + y / 12) << 16 | (20 + y / 8) << 8 | (40 + y / 5)));
        for (int i = 0; i < n; i++) {
            struct ball *b = &balls[i];
            cv_disc(c, b->x / 16 + 2, b->y / 16 + 3, b->r, 0x0A0F1A);
            cv_disc(c, b->x / 16, b->y / 16, b->r, b->color);
            cv_disc(c, b->x / 16 - b->r / 3, b->y / 16 - b->r / 3, b->r / 4 + 1, 0xFFFFFF);
        }
        char info[48];
        snprintf(info, sizeof info, "%d balls  %s", n, paused ? "(paused)" : "click to add");
        cv_text(c, 6, 4, info, 0xC8D6E8);
        win_show(win, c);
        sleep_ms(20);
    }
}
