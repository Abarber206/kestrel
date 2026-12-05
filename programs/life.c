/* life - Conway's Game of Life.
 * Click cells to toggle them. Space = pause, R = random, C = clear. */
#include "kestrel.h"

#define CW 64
#define CH 44
#define CELL 6
#define TOP 20
#define W (CW * CELL)
#define H (CH * CELL + TOP)

static uint8_t grid[CH][CW], next[CH][CW];

static void randomize(void)
{
    for (int y = 0; y < CH; y++)
        for (int x = 0; x < CW; x++)
            grid[y][x] = rand_range(0, 99) < 28;
}

static void step(void)
{
    for (int y = 0; y < CH; y++)
        for (int x = 0; x < CW; x++) {
            int n = 0;
            for (int dy = -1; dy <= 1; dy++)
                for (int dx = -1; dx <= 1; dx++)
                    if (dx || dy) n += grid[(y + dy + CH) % CH][(x + dx + CW) % CW];
            next[y][x] = n == 3 || (n == 2 && grid[y][x]);
        }
    memcpy(grid, next, sizeof grid);
}

int main(void)
{
    int win = win_create("Life", W, H);
    if (win < 0) return 1;
    canvas_t *c = canvas_new(W, H);
    randomize();
    bool paused = false;
    unsigned gen = 0;
    for (;;) {
        struct event ev;
        while (win_event(&ev, 0)) {
            if (ev.type == EV_CLOSE) return 0;
            if (ev.type == EV_KEY) {
                if (ev.key == ' ') paused = !paused;
                if (ev.key == 'r' || ev.key == 'R') { randomize(); gen = 0; }
                if (ev.key == 'c' || ev.key == 'C') { memset(grid, 0, sizeof grid); gen = 0; paused = true; }
                if (ev.key == 27) return 0;
            }
            if (ev.type == EV_MOUSE_DOWN && ev.y >= TOP) {
                int x = ev.x / CELL, y = (ev.y - TOP) / CELL;
                if (x >= 0 && x < CW && y < CH) grid[y][x] ^= 1;
            }
        }
        if (!paused) { step(); gen++; }
        cv_clear(c, 0x101418);
        cv_fill(c, 0, 0, W, TOP, 0x1B2F5E);
        char info[64];
        snprintf(info, sizeof info, "Gen %u  %s", gen, paused ? "paused: space to run" : "space pause  R random  C clear");
        cv_text(c, 6, 2, info, 0xFFFFFF);
        for (int y = 0; y < CH; y++)
            for (int x = 0; x < CW; x++)
                if (grid[y][x])
                    cv_fill(c, x * CELL, TOP + y * CELL, CELL - 1, CELL - 1, 0x7FD67F);
        win_show(win, c);
        sleep_ms(paused ? 50 : 90);
    }
}
