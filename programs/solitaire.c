/* solitaire - Klondike patience.
 *
 * Drag cards with the mouse (or a finger), or tap a card and then tap where
 * it should go. Double-click a card to send it up to the foundations. Click
 * the deck to turn cards over. Build the four suits from Ace to King to win.
 *
 * Toolbar: Deal starts a new game, Draw switches between turning one card
 * and three, Undo takes back moves. The window can be resized.
 */
#include "kestrel.h"

#define CW 71
#define CH 96
#define TOOL_H 28
#define STATUS_H 22
#define FELT 0x0B7A3A
#define FACE 0xC6C3BE

enum { P_STOCK, P_WASTE, P_FOUND, P_TAB = 6, NPILES = 13 };
#define UP 0x80
#define RANK(c) (((c) & 0x7F) % 13)
#define SUIT(c) (((c) & 0x7F) / 13)
#define RED(c) (SUIT(c) == 1 || SUIT(c) == 2)

struct state {
    uint8_t pile[NPILES][52];
    int cnt[NPILES];
    int score, moves;
};

static struct state g;
static struct state undo[64];
static int nundo;
static int draw3;
static unsigned start_ms, elapsed_s;
static bool started, won;

static int win, W = 600, H = 460;
static canvas_t *cv, *scene;

/* dragging */
static int drag_pile = -1, drag_idx, drag_n, grab_dx, grab_dy, down_x, down_y, drag_x, drag_y;
static bool dragging, pressing;
static int sel_pile = -1, sel_idx;       /* tap-to-move selection */
static int tool_down = -1;

/* ---- suit pictures, 9x9 ---- */
static const char *suit_img[4][9] = {
    { "....#....", "...###...", "..#####..", ".#######.", "#########", "#########", ".##.#.##.", "....#....", "...###..." },
    { ".##...##.", "####.####", "#########", "#########", ".#######.", "..#####..", "...###...", "....#....", "........." },
    { "....#....", "...###...", "..#####..", ".#######.", "#########", ".#######.", "..#####..", "...###...", "....#...." },
    { "...###...", "..#####..", "..#####..", ".##.#.##.", "#########", "#########", ".##.#.##.", "....#....", "..#####.." },
};
static const char *rank_name[13] = { "A", "2", "3", "4", "5", "6", "7", "8", "9", "10", "J", "Q", "K" };

static void suit(canvas_t *c, int x, int y, int s, int scale, uint32_t col)
{
    for (int r = 0; r < 9; r++)
        for (int k = 0; k < 9; k++)
            if (suit_img[s][r][k] == '#') cv_fill(c, x + k * scale, y + r * scale, scale, scale, col);
}

/* pip layouts: column 0-2, row 0-12 */
static const signed char pips[11][10][2] = {
    [2] = { {1,0},{1,12} },
    [3] = { {1,0},{1,6},{1,12} },
    [4] = { {0,0},{2,0},{0,12},{2,12} },
    [5] = { {0,0},{2,0},{1,6},{0,12},{2,12} },
    [6] = { {0,0},{2,0},{0,6},{2,6},{0,12},{2,12} },
    [7] = { {0,0},{2,0},{1,3},{0,6},{2,6},{0,12},{2,12} },
    [8] = { {0,0},{2,0},{1,3},{0,6},{2,6},{1,9},{0,12},{2,12} },
    [9] = { {0,0},{2,0},{0,4},{2,4},{1,6},{0,8},{2,8},{0,12},{2,12} },
    [10] = { {0,0},{2,0},{1,2},{0,4},{2,4},{0,8},{2,8},{1,10},{0,12},{2,12} },
};

static void card_outline(canvas_t *c, int x, int y, uint32_t fill)
{
    cv_fill(c, x + 1, y + 1, CW - 2, CH - 2, fill);
    cv_fill(c, x + 2, y, CW - 4, 1, 0x000000);
    cv_fill(c, x + 2, y + CH - 1, CW - 4, 1, 0x000000);
    cv_fill(c, x, y + 2, 1, CH - 4, 0x000000);
    cv_fill(c, x + CW - 1, y + 2, 1, CH - 4, 0x000000);
    cv_pixel(c, x + 1, y + 1, 0x000000);
    cv_pixel(c, x + CW - 2, y + 1, 0x000000);
    cv_pixel(c, x + 1, y + CH - 2, 0x000000);
    cv_pixel(c, x + CW - 2, y + CH - 2, 0x000000);
}

static void draw_back(canvas_t *c, int x, int y)
{
    card_outline(c, x, y, 0xFFFFFF);
    cv_fill(c, x + 4, y + 4, CW - 8, CH - 8, 0x1F4AA8);
    for (int yy = 0; yy < CH - 8; yy++)
        for (int xx = 0; xx < CW - 8; xx++)
            if (((xx + yy) % 8 == 0) || ((xx - yy + 800) % 8 == 0))
                cv_pixel(c, x + 4 + xx, y + 4 + yy, 0x5C86D8);
    cv_rect(c, x + 7, y + 7, CW - 14, CH - 14, 0xE07A2E);
}

static void draw_card(canvas_t *c, int x, int y, int card)
{
    if (!(card & UP)) { draw_back(c, x, y); return; }
    int r = RANK(card), s = SUIT(card);
    uint32_t col = RED(card) ? 0xD01020 : 0x101010;
    card_outline(c, x, y, 0xFFFFFF);
    const char *rn = rank_name[r];
    int rw = (int)strlen(rn) * 8;
    cv_text(c, x + 3, y + 2, rn, col);
    suit(c, x + 3, y + 19, s, 1, col);
    cv_text(c, x + CW - 3 - rw, y + CH - 18, rn, col);
    suit(c, x + CW - 12, y + CH - 29, s, 1, col);
    if (r == 0) {
        suit(c, x + (CW - 27) / 2, y + (CH - 27) / 2, s, 3, col);
    } else if (r <= 9) {
        for (int i = 0; i <= r && i < 10; i++) {
            int cx = pips[r + 1][i][0], ry = pips[r + 1][i][1];
            int px = x + 17 + cx * 9 + (cx == 2 ? 1 : 0), py = y + 10 + ry * 58 / 12;
            suit(c, px, py, s, 2, col);
        }
    } else {
        static const uint32_t robe[4] = { 0x3050A0, 0xC03040, 0xD08020, 0x308050 };
        cv_fill(c, x + 14, y + 12, CW - 28, CH - 24, 0xF8E8B0);
        cv_rect(c, x + 14, y + 12, CW - 28, CH - 24, col);
        cv_fill(c, x + 16, y + 52, CW - 32, CH - 66, robe[s]);
        if (r == 12) {                                   /* a crown for the King */
            cv_fill(c, x + 26, y + 20, 20, 6, 0xE0B020);
            for (int i = 0; i < 3; i++) cv_fill(c, x + 26 + i * 8, y + 15, 4, 6, 0xE0B020);
        } else if (r == 11) {                            /* a tiara for the Queen */
            cv_fill(c, x + 28, y + 21, 16, 4, 0xE0B020);
            cv_disc(c, x + 36, y + 19, 2, 0xE04060);
        } else {
            cv_fill(c, x + 27, y + 19, 18, 6, robe[s]);  /* a cap for the Jack */
        }
        cv_disc(c, x + 35, y + 34, 7, 0xF0C8A0);         /* a face */
        cv_pixel(c, x + 32, y + 33, 0x202020);
        cv_pixel(c, x + 38, y + 33, 0x202020);
        cv_fill(c, x + 33, y + 37, 5, 1, 0xA03030);
        cv_text_big(c, x + 25, y + 52, rn, 0xFFFFFF, 2);
        suit(c, x + 17, y + 15, s, 1, col);
        suit(c, x + CW - 26, y + CH - 24, s, 1, col);
    }
}

static void draw_slot(canvas_t *c, int x, int y, const char *label)
{
    cv_rect(c, x, y, CW, CH, 0x0A5C2C);
    cv_rect(c, x + 1, y + 1, CW - 2, CH - 2, 0x2FA05E);
    if (label) cv_text(c, x + (CW - (int)strlen(label) * 8) / 2, y + CH / 2 - 8, label, 0x2FA05E);
}

/* ---- layout ---- */
static int gap(void) { int g2 = (W - 20 - 7 * CW) / 6; return g2 < 4 ? 4 : g2; }
static int col_x(int i) { return 10 + i * (CW + gap()); }
static int top_y(void) { return TOOL_H + 8; }
static int tab_y(void) { return top_y() + CH + 14; }

static void pile_xy(int p, int *x, int *y)
{
    if (p == P_STOCK) { *x = col_x(0); *y = top_y(); }
    else if (p == P_WASTE) { *x = col_x(1); *y = top_y(); }
    else if (p < P_TAB) { *x = col_x(3 + p - P_FOUND); *y = top_y(); }
    else { *x = col_x(p - P_TAB); *y = tab_y(); }
}

static void tab_offsets(int p, int *down, int *up)
{
    int ndown = 0, nup = 0;
    for (int i = 0; i < g.cnt[p]; i++) (g.pile[p][i] & UP) ? nup++ : ndown++;
    *down = 6;
    *up = 22;
    int avail = H - STATUS_H - 4 - tab_y() - CH;
    if (nup > 1 && ndown * *down + (nup - 1) * *up > avail) {
        *up = (avail - ndown * *down) / (nup - 1);
        if (*up < 8) *up = 8;
    }
}

/* where card i of pile p is drawn */
static void card_xy(int p, int i, int *x, int *y)
{
    pile_xy(p, x, y);
    if (p >= P_TAB) {
        int down, up;
        tab_offsets(p, &down, &up);
        for (int k = 0; k < i; k++) *y += (g.pile[p][k] & UP) ? up : down;
    } else if (p == P_WASTE && draw3) {
        int first = g.cnt[p] > 3 ? g.cnt[p] - 3 : 0;
        if (i > first) *x += (i - first) * 15;
    }
}

/* ---- the toolbar and status line ---- */
static const char *tool_label(int i)
{
    static const char *l[3] = { "Deal", NULL, "Undo" };
    if (i == 1) return draw3 ? "Draw 3" : "Draw 1";
    return l[i];
}
static void tool_rect(int i, int *x, int *w) { *x = 6 + i * 86; *w = 80; }

static void draw_chrome(canvas_t *c)
{
    cv_fill(c, 0, 0, W, TOOL_H, FACE);
    cv_fill(c, 0, TOOL_H - 1, W, 1, 0x86837E);
    for (int i = 0; i < 3; i++) {
        int x, w;
        tool_rect(i, &x, &w);
        cv_button(c, x, 3, w, TOOL_H - 7, tool_label(i), (i == 2 && !nundo) ? 0x86837E : 0x101010, tool_down == i);
    }
    cv_fill(c, 0, H - STATUS_H, W, STATUS_H, FACE);
    cv_bevel(c, 4, H - STATUS_H + 2, W - 8, STATUS_H - 4, false);
    char buf[80];
    snprintf(buf, sizeof buf, "Score: %d    Moves: %d    Time: %u:%02u",
             g.score, g.moves, elapsed_s / 60, elapsed_s % 60);
    cv_text(c, 10, H - STATUS_H + 3, buf, 0x101010);
}

static bool is_dragged(int p, int i) { return dragging && p == drag_pile && i >= drag_idx; }

static void render(canvas_t *c, bool skip_drag)
{
    cv_fill(c, 0, TOOL_H, W, H - TOOL_H - STATUS_H, FELT);
    draw_chrome(c);
    int x, y;
    /* stock */
    pile_xy(P_STOCK, &x, &y);
    if (g.cnt[P_STOCK]) {
        int layers = g.cnt[P_STOCK] > 20 ? 3 : g.cnt[P_STOCK] > 8 ? 2 : 1;
        for (int i = 0; i < layers; i++) draw_back(c, x + i * 2, y + i);
    } else {
        draw_slot(c, x, y, NULL);
        cv_ring(c, x + CW / 2, y + CH / 2, 14, 0x2FA05E);         /* "start over" circle */
        cv_ring(c, x + CW / 2, y + CH / 2, 13, 0x2FA05E);
    }
    /* waste */
    pile_xy(P_WASTE, &x, &y);
    if (!g.cnt[P_WASTE]) draw_slot(c, x, y, NULL);
    int first = draw3 && g.cnt[P_WASTE] > 3 ? g.cnt[P_WASTE] - 3 : (draw3 ? 0 : (g.cnt[P_WASTE] ? g.cnt[P_WASTE] - 1 : 0));
    for (int i = first; i < g.cnt[P_WASTE]; i++) {
        if (skip_drag && is_dragged(P_WASTE, i)) continue;
        card_xy(P_WASTE, i, &x, &y);
        draw_card(c, x, y, g.pile[P_WASTE][i]);
    }
    if (skip_drag && dragging && drag_pile == P_WASTE && g.cnt[P_WASTE] >= 2 && !draw3) {
        pile_xy(P_WASTE, &x, &y);
        draw_card(c, x, y, g.pile[P_WASTE][g.cnt[P_WASTE] - 2]);
    }
    /* foundations */
    for (int f = 0; f < 4; f++) {
        int p = P_FOUND + f;
        pile_xy(p, &x, &y);
        int n = g.cnt[p];
        if (skip_drag && dragging && drag_pile == p) n--;
        if (n > 0) draw_card(c, x, y, g.pile[p][n - 1]);
        else draw_slot(c, x, y, "A");
    }
    /* tableau */
    for (int t = 0; t < 7; t++) {
        int p = P_TAB + t;
        pile_xy(p, &x, &y);
        if (!g.cnt[p]) draw_slot(c, x, y, "K");
        for (int i = 0; i < g.cnt[p]; i++) {
            if (skip_drag && is_dragged(p, i)) break;
            card_xy(p, i, &x, &y);
            draw_card(c, x, y, g.pile[p][i]);
            if (p == sel_pile && i >= sel_idx) {
                cv_rect(c, x - 1, y - 1, CW + 2, CH + 2, 0xFFE040);
                cv_rect(c, x - 2, y - 2, CW + 4, CH + 4, 0xFFE040);
            }
        }
    }
    if (sel_pile == P_WASTE && g.cnt[P_WASTE]) {
        card_xy(P_WASTE, g.cnt[P_WASTE] - 1, &x, &y);
        cv_rect(c, x - 1, y - 1, CW + 2, CH + 2, 0xFFE040);
        cv_rect(c, x - 2, y - 2, CW + 4, CH + 4, 0xFFE040);
    }
}

/* the dragged cards, drawn as a column at (x, y) */
static int drag_height(void) { return CH + (drag_n - 1) * 22; }
static void draw_drag(canvas_t *c, int x, int y)
{
    for (int i = 0; i < drag_n; i++)
        draw_card(c, x, y + i * 22, g.pile[drag_pile][drag_idx + i]);
}

static void redraw(void)
{
    render(cv, false);
    win_show(win, cv);
}

/* ---- rules ---- */
static int top(int p) { return g.cnt[p] ? g.pile[p][g.cnt[p] - 1] : -1; }

static bool can_drop(int from, int idx, int to)
{
    if (to == from || to == P_STOCK || to == P_WASTE) return false;
    int card = g.pile[from][idx], n = g.cnt[from] - idx;
    if (to >= P_FOUND && to < P_TAB) {
        if (n != 1) return false;
        int t = top(to);
        if (t < 0) return RANK(card) == 0;
        return SUIT(t) == SUIT(card) && RANK(card) == RANK(t) + 1;
    }
    int t = top(to);
    if (t < 0) return RANK(card) == 12;
    return (t & UP) && RED(t) != RED(card) && RANK(card) + 1 == RANK(t);
}

static void save_undo(void)
{
    if (nundo == 64) { memmove(undo, undo + 1, sizeof undo[0] * 63); nundo--; }
    undo[nundo++] = g;
}

static void tick_sound(void) { play_note(1800, 12, WAVE_NOISE, 25, 0); }

static void check_win(void);

static void move_cards(int from, int idx, int to)
{
    save_undo();
    int n = g.cnt[from] - idx;
    for (int i = 0; i < n; i++) g.pile[to][g.cnt[to]++] = g.pile[from][idx + i];
    g.cnt[from] = idx;
    bool to_found = to >= P_FOUND && to < P_TAB, from_found = from >= P_FOUND && from < P_TAB;
    if (to_found && !from_found) g.score += 10;
    if (from == P_WASTE && to >= P_TAB) g.score += 5;
    if (from_found && to >= P_TAB) g.score = g.score > 15 ? g.score - 15 : 0;
    /* turn over the card underneath */
    if (from >= P_TAB && g.cnt[from] && !(g.pile[from][g.cnt[from] - 1] & UP)) {
        g.pile[from][g.cnt[from] - 1] |= UP;
        g.score += 5;
    }
    g.moves++;
    if (!started) { started = true; start_ms = uptime_ms(); }
    tick_sound();
    check_win();
}

static void deal_from_stock(void)
{
    save_undo();
    if (!g.cnt[P_STOCK]) {
        if (!g.cnt[P_WASTE]) { nundo--; return; }
        while (g.cnt[P_WASTE]) g.pile[P_STOCK][g.cnt[P_STOCK]++] = g.pile[P_WASTE][--g.cnt[P_WASTE]] & ~UP;
        g.score = g.score > (draw3 ? 20 : 100) ? g.score - (draw3 ? 20 : 100) : 0;
    } else {
        for (int k = 0; k < (draw3 ? 3 : 1) && g.cnt[P_STOCK]; k++)
            g.pile[P_WASTE][g.cnt[P_WASTE]++] = g.pile[P_STOCK][--g.cnt[P_STOCK]] | UP;
    }
    g.moves++;
    if (!started) { started = true; start_ms = uptime_ms(); }
    tick_sound();
}

static void new_game(void)
{
    uint8_t deck[52];
    for (int i = 0; i < 52; i++) deck[i] = (uint8_t)i;
    for (int i = 51; i > 0; i--) {
        int j = rand_range(0, i);
        uint8_t t = deck[i]; deck[i] = deck[j]; deck[j] = t;
    }
    memset(&g, 0, sizeof g);
    int k = 0;
    for (int t = 0; t < 7; t++)
        for (int i = 0; i <= t; i++)
            g.pile[P_TAB + t][g.cnt[P_TAB + t]++] = deck[k++] | (i == t ? UP : 0);
    while (k < 52) g.pile[P_STOCK][g.cnt[P_STOCK]++] = deck[k++];
    nundo = 0;
    started = won = false;
    elapsed_s = 0;
    sel_pile = -1;
    for (int i = 0; i < 6; i++) play_note(900 + i * 150, 18, WAVE_NOISE, 20, i * 45);
}

/* ---- the winning cascade ---- */
static bool cascade(void)
{
    struct event ev;
    play_note(523, 120, WAVE_TRIANGLE, 60, 0);
    play_note(659, 120, WAVE_TRIANGLE, 60, 120);
    play_note(784, 120, WAVE_TRIANGLE, 60, 240);
    play_note(1047, 400, WAVE_TRIANGLE, 60, 360);
    for (int r = 12; r >= 0; r--) {
        for (int f = 0; f < 4; f++) {
            int px, py;
            pile_xy(P_FOUND + f, &px, &py);
            int card = (g.pile[P_FOUND + f][r]) | UP;
            int x = px * 16, y = py * 16;
            int vx = (rand_range(0, 1) ? 1 : -1) * rand_range(30, 90), vy = -rand_range(0, 60);
            for (;;) {
                x += vx; y += vy; vy += 12;
                if (y > (H - STATUS_H - CH) * 16) { y = (H - STATUS_H - CH) * 16; vy = -vy * 3 / 4; }
                int sx = x / 16, sy = y / 16;
                if (sx < -CW || sx > W) break;
                draw_card(cv, sx, sy, card);
                win_show_rect(win, cv, sx - 8, sy - 8, CW + 16, CH + 16);
                if (win_event(&ev, 12)) {
                    if (ev.type == EV_CLOSE) exit(0);
                    if (ev.type == EV_MOUSE_DOWN || ev.type == EV_KEY) return true;
                    if (ev.type == EV_RESIZE) return true;
                }
            }
        }
    }
    return true;
}

static void check_win(void)
{
    for (int f = 0; f < 4; f++) if (g.cnt[P_FOUND + f] != 13) return;
    won = true;
    elapsed_s = (uptime_ms() - start_ms) / 1000;
}

/* when everything is face up and the deck is used up, finish the game for the player */
static bool can_autofinish(void)
{
    if (g.cnt[P_STOCK] || g.cnt[P_WASTE]) return false;
    for (int t = 0; t < 7; t++)
        for (int i = 0; i < g.cnt[P_TAB + t]; i++)
            if (!(g.pile[P_TAB + t][i] & UP)) return false;
    return true;
}

static void autofinish(void)
{
    struct event ev;
    while (!won) {
        bool moved = false;
        for (int t = 0; t < 7 && !moved; t++) {
            int p = P_TAB + t;
            if (!g.cnt[p]) continue;
            for (int f = 0; f < 4; f++)
                if (can_drop(p, g.cnt[p] - 1, P_FOUND + f)) { move_cards(p, g.cnt[p] - 1, P_FOUND + f); moved = true; break; }
        }
        if (!moved) return;
        redraw();
        if (win_event(&ev, 60) && ev.type == EV_CLOSE) exit(0);
    }
}

static void after_move(void)
{
    sel_pile = -1;
    redraw();
    if (!won && can_autofinish()) autofinish();
    if (won) {
        cascade();
        render(cv, false);
        cv_fill(cv, W / 2 - 150, H / 2 - 40, 300, 80, FACE);
        cv_bevel(cv, W / 2 - 150, H / 2 - 40, 300, 80, true);
        cv_text_center(cv, H / 2 - 24, "You win!", 0x101010);
        char b[64];
        snprintf(b, sizeof b, "Score %d in %u:%02u", g.score, elapsed_s / 60, elapsed_s % 60);
        cv_text_center(cv, H / 2 - 6, b, 0x101010);
        cv_text_center(cv, H / 2 + 12, "Click Deal to play again.", 0x404040);
        win_show(win, cv);
    }
}

/* ---- hit testing ---- */
static bool in_rect(int px, int py, int x, int y, int w, int h) { return px >= x && px < x + w && py >= y && py < y + h; }

/* which pile and card are under (px, py); idx = -1 for an empty pile */
static int pile_at(int px, int py, int *idx)
{
    int x, y;
    *idx = -1;
    pile_xy(P_STOCK, &x, &y);
    if (in_rect(px, py, x, y, CW + 4, CH + 2)) return P_STOCK;
    if (g.cnt[P_WASTE]) {
        card_xy(P_WASTE, g.cnt[P_WASTE] - 1, &x, &y);
        if (in_rect(px, py, x, y, CW, CH)) { *idx = g.cnt[P_WASTE] - 1; return P_WASTE; }
    }
    pile_xy(P_WASTE, &x, &y);
    if (in_rect(px, py, x, y, CW, CH)) return P_WASTE;
    for (int f = 0; f < 4; f++) {
        pile_xy(P_FOUND + f, &x, &y);
        if (in_rect(px, py, x, y, CW, CH)) { *idx = g.cnt[P_FOUND + f] - 1; return P_FOUND + f; }
    }
    for (int t = 0; t < 7; t++) {
        int p = P_TAB + t;
        for (int i = g.cnt[p] - 1; i >= 0; i--) {
            card_xy(p, i, &x, &y);
            if (in_rect(px, py, x, y, CW, CH)) { *idx = i; return p; }
        }
        pile_xy(p, &x, &y);
        if (!g.cnt[p] && in_rect(px, py, x, y, CW, CH)) return p;
        /* below a column counts as that column, which helps fingers */
        if (g.cnt[p]) {
            card_xy(p, g.cnt[p] - 1, &x, &y);
            if (in_rect(px, py, x, y, CW, H)) { *idx = g.cnt[p] - 1; return p; }
        } else if (in_rect(px, py, x, y, CW, H)) return p;
    }
    return -1;
}

/* the best place to drop the dragged cards: the pile the cards overlap most */
static int drop_target(int cx, int cy)
{
    int best = -1, best_area = 0;
    for (int p = P_FOUND; p < NPILES; p++) {
        if (!can_drop(drag_pile, drag_idx, p)) continue;
        int x, y;
        if (g.cnt[p] && p >= P_TAB) card_xy(p, g.cnt[p] - 1, &x, &y);
        else pile_xy(p, &x, &y);
        int ox = (cx < x ? cx + CW - x : x + CW - cx), oy = (cy < y ? cy + CH - y : y + CH - cy);
        if (ox <= 0 || oy <= 0) continue;
        if (ox > CW) ox = CW;
        if (oy > CH) oy = CH;
        if (ox * oy > best_area) { best_area = ox * oy; best = p; }
    }
    return best;
}

static bool send_to_foundation(int p)
{
    if (p < 0 || !g.cnt[p] || p == P_STOCK) return false;
    for (int f = 0; f < 4; f++) {
        if (P_FOUND + f == p) continue;
        if (can_drop(p, g.cnt[p] - 1, P_FOUND + f)) {
            move_cards(p, g.cnt[p] - 1, P_FOUND + f);
            return true;
        }
    }
    return false;
}

static void click(int p, int idx)
{
    if (p == P_STOCK) {
        sel_pile = -1;
        deal_from_stock();
        after_move();
        return;
    }
    if (p < 0) { sel_pile = -1; redraw(); return; }
    /* a selected card is waiting: try to put it here */
    if (sel_pile >= 0 && sel_pile != p) {
        if (can_drop(sel_pile, sel_idx, p)) {
            move_cards(sel_pile, sel_idx, p);
            after_move();
            return;
        }
        system_sound(SND_ERROR);
        sel_pile = -1;
        redraw();
        return;
    }
    if (sel_pile == p) { sel_pile = -1; redraw(); return; }
    if (idx < 0) return;
    int card = g.pile[p][idx];
    if (p >= P_TAB && idx == g.cnt[p] - 1 && !(card & UP)) {
        save_undo();
        g.pile[p][idx] |= UP;
        g.score += 5;
        g.moves++;
        tick_sound();
        after_move();
        return;
    }
    if (!(card & UP)) return;
    if (p == P_WASTE || (p >= P_FOUND && p < P_TAB)) idx = g.cnt[p] - 1;
    sel_pile = p;
    sel_idx = idx;
    redraw();
}

static void start_drag(void)
{
    dragging = true;
    render(scene, true);
    drag_x = down_x - grab_dx;
    drag_y = down_y - grab_dy;
}

static void drag_to(int mx, int my)
{
    int ox = drag_x, oy = drag_y;
    drag_x = mx - grab_dx;
    drag_y = my - grab_dy;
    int h = drag_height();
    cv_blit(cv, ox, oy, scene, ox, oy, CW, h);         /* put back what was under the cards */
    draw_drag(cv, drag_x, drag_y);
    int x0 = ox < drag_x ? ox : drag_x, y0 = oy < drag_y ? oy : drag_y;
    int x1 = (ox > drag_x ? ox : drag_x) + CW, y1 = (oy > drag_y ? oy : drag_y) + h;
    win_show_rect(win, cv, x0, y0, x1 - x0, y1 - y0);
}

static void finish_drag(void)
{
    dragging = false;
    int to = drop_target(drag_x, drag_y);
    if (to >= 0) {
        move_cards(drag_pile, drag_idx, to);
        after_move();
    } else {
        redraw();
    }
    drag_pile = -1;
}

static void relayout(int w, int h)
{
    W = w;
    H = h;
    cv = canvas_resize(cv, W, H);
    scene = canvas_resize(scene, W, H);
    dragging = pressing = false;
    drag_pile = -1;
    redraw();
}

static void toolbar(int i)
{
    if (i == 0) { new_game(); redraw(); }
    else if (i == 1) { draw3 = !draw3; new_game(); redraw(); }
    else if (i == 2 && nundo) { g = undo[--nundo]; won = false; sel_pile = -1; redraw(); }
}

int main(void)
{
    win = win_create("Solitaire", W, H);
    if (win < 0) return 1;
    win_resizable(win, 7 * CW + 6 * 4 + 20, 400);
    cv = canvas_new(W, H);
    scene = canvas_new(W, H);
    new_game();
    redraw();
    struct event ev;
    for (;;) {
        int got = win_event(&ev, started && !won ? 1000 : -1);
        if (started && !won) {
            unsigned s = (uptime_ms() - start_ms) / 1000;
            if (s != elapsed_s) {
                elapsed_s = s;
                draw_chrome(cv);
                win_show_rect(win, cv, 0, H - STATUS_H, W, STATUS_H);
            }
        }
        if (!got) continue;
        switch (ev.type) {
        case EV_CLOSE:
            return 0;
        case EV_RESIZE:
            relayout(ev.x, ev.y);
            break;
        case EV_KEY:
            if (ev.key == 'n' || ev.key == KEY_F2) toolbar(0);
            else if (ev.key == 'u' || ev.key == 26) toolbar(2);
            else if (ev.key == ' ') click(P_STOCK, -1);
            break;
        case EV_MOUSE_DOWN:
            if (ev.y < TOOL_H) {
                for (int i = 0; i < 3; i++) {
                    int x, w;
                    tool_rect(i, &x, &w);
                    if (ev.x >= x && ev.x < x + w) { tool_down = i; draw_chrome(cv); win_show_rect(win, cv, 0, 0, W, TOOL_H); }
                }
                break;
            }
            if (won) break;
            {
                int idx, p = pile_at(ev.x, ev.y, &idx);
                down_x = ev.x;
                down_y = ev.y;
                pressing = true;
                drag_pile = -1;
                if (p >= 0 && p != P_STOCK && idx >= 0 && (g.pile[p][idx] & UP) && sel_pile < 0) {
                    if (p == P_WASTE || (p >= P_FOUND && p < P_TAB)) idx = g.cnt[p] - 1;
                    int x, y;
                    card_xy(p, idx, &x, &y);
                    drag_pile = p;
                    drag_idx = idx;
                    drag_n = g.cnt[p] - idx;
                    grab_dx = ev.x - x;
                    grab_dy = ev.y - y;
                }
            }
            break;
        case EV_MOUSE_MOVE:
            if (!pressing || drag_pile < 0) break;
            if (!dragging) {
                int dx = ev.x - down_x, dy = ev.y - down_y;
                if (dx * dx + dy * dy < 25) break;
                start_drag();
            }
            drag_to(ev.x, ev.y);
            break;
        case EV_MOUSE_UP:
            if (tool_down >= 0) {
                int i = tool_down, x, w;
                tool_down = -1;
                tool_rect(i, &x, &w);
                draw_chrome(cv);
                win_show_rect(win, cv, 0, 0, W, TOOL_H);
                if (ev.y < TOOL_H && ev.x >= x && ev.x < x + w) toolbar(i);
                break;
            }
            if (!pressing) break;
            pressing = false;
            if (dragging) {
                finish_drag();
            } else {
                int idx, p = pile_at(down_x, down_y, &idx);
                drag_pile = -1;
                click(p, idx);
            }
            break;
        case EV_MOUSE_DBL: {
            if (won) break;
            int idx, p = pile_at(ev.x, ev.y, &idx);
            pressing = false;              /* the button-up that follows is part of this */
            dragging = false;
            drag_pile = -1;
            sel_pile = -1;
            if (p == P_STOCK) { deal_from_stock(); after_move(); break; }
            if (p == P_WASTE || p >= P_TAB) {
                if (send_to_foundation(p)) after_move();
                else redraw();
            }
            break;
        }
        }
    }
}
