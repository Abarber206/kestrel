/* Kestrel OS - text console drawn into a rectangle of the screen */
#include "kernel.h"

static struct {
    int x, y, cols, rows, cx, cy;
    uint32_t fg, bg;
    bool ready, cur_vis;
    uint32_t last_blink;
    int dx0, dy0, dx1, dy1;        /* dirty rectangle */
} con;

static void mark(int x, int y, int w, int h)
{
    if (con.dx1 <= con.dx0 || con.dy1 <= con.dy0) {
        con.dx0 = x; con.dy0 = y; con.dx1 = x + w; con.dy1 = y + h;
        return;
    }
    if (x < con.dx0) con.dx0 = x;
    if (y < con.dy0) con.dy0 = y;
    if (x + w > con.dx1) con.dx1 = x + w;
    if (y + h > con.dy1) con.dy1 = y + h;
}

static void draw_cursor(bool on)
{
    int px = con.x + con.cx * 8, py = con.y + con.cy * 16;
    fb_fill(px, py + 13, 8, 2, on ? con.fg : con.bg);
    mark(px, py + 13, 8, 2);
    con.cur_vis = on;
}

void console_init(int x, int y, int cols, int rows)
{
    con.x = x; con.y = y; con.cols = cols; con.rows = rows;
    con.cx = con.cy = 0;
    con.fg = 0xD8D8D8;
    con.bg = 0x101418;
    fb_fill(x, y, cols * 8, rows * 16, con.bg);
    mark(x, y, cols * 8, rows * 16);
    con.ready = true;
}

bool console_ready(void) { return con.ready; }
int console_cols(void) { return con.cols; }

void console_set_color(uint32_t fg, uint32_t bg) { con.fg = fg; con.bg = bg; }
void console_get_color(uint32_t *fg, uint32_t *bg) { *fg = con.fg; *bg = con.bg; }

static void scroll(void)
{
    uint32_t *b = fb_backbuffer();
    int W = fb_width();
    int lines = (con.rows - 1) * 16;
    for (int r = 0; r < lines; r++)
        memmove(b + (con.y + r) * W + con.x, b + (con.y + r + 16) * W + con.x, (size_t)con.cols * 8 * 4);
    fb_fill(con.x, con.y + lines, con.cols * 8, 16, con.bg);
    mark(con.x, con.y, con.cols * 8, con.rows * 16);
}

static void newline(void)
{
    con.cx = 0;
    if (++con.cy >= con.rows) {
        scroll();
        con.cy = con.rows - 1;
    }
}

static void glyph(char c)
{
    int px = con.x + con.cx * 8, py = con.y + con.cy * 16;
    fb_char(px, py, (unsigned char)c, con.fg, con.bg, false);
    mark(px, py, 8, 16);
    if (++con.cx >= con.cols)
        newline();
}

void console_putc(char c)
{
    if (!con.ready)
        return;
    if (con.cur_vis)
        draw_cursor(false);

    switch (c) {
    case '\n':
        newline();
        break;
    case '\r':
        con.cx = 0;
        break;
    case '\b':
        if (con.cx > 0) {
            con.cx--;
        } else if (con.cy > 0) {
            con.cy--;
            con.cx = con.cols - 1;
        } else {
            break;
        }
        fb_fill(con.x + con.cx * 8, con.y + con.cy * 16, 8, 16, con.bg);
        mark(con.x + con.cx * 8, con.y + con.cy * 16, 8, 16);
        break;
    case '\t':
        do { glyph(' '); } while (con.cx % 4);
        break;
    default:
        glyph(c);
        break;
    }
    draw_cursor(true);
    con.last_blink = timer_ms();
}

void console_flush(void)
{
    if (con.dx1 > con.dx0 && con.dy1 > con.dy0)
        fb_flush(con.dx0, con.dy0, con.dx1 - con.dx0, con.dy1 - con.dy0);
    con.dx0 = con.dx1 = con.dy0 = con.dy1 = 0;
}

void console_write(const char *s)
{
    while (*s)
        console_putc(*s++);
    console_flush();
}

void console_clear(void)
{
    fb_fill(con.x, con.y, con.cols * 8, con.rows * 16, con.bg);
    mark(con.x, con.y, con.cols * 8, con.rows * 16);
    con.cx = con.cy = 0;
    draw_cursor(true);
    console_flush();
}

void console_blink(void)
{
    uint32_t now = timer_ms();
    if (now - con.last_blink >= 500) {
        con.last_blink = now;
        draw_cursor(!con.cur_vis);
        console_flush();
    }
}
