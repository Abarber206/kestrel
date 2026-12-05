/* Kestrel OS - Media Player
 * Plays .wav files with a little oscilloscope, a seek bar, pause and loop. */
#include "kernel.h"

#define CW 400
#define CH 196
#define SCOPE_X 8
#define SCOPE_Y 8
#define SCOPE_W (CW - 16)
#define SCOPE_H 100
#define BAR_Y 116
#define BTN_Y 138
#define BTN_H 26

enum { B_OPEN = 1, B_PLAY, B_STOP, B_LOOP };

static struct {
    window_t *w;
    char path[256];
    int16_t *buf;
    uint32_t frames;
    int rate, ch;
    int id;                       /* the playing sound, or -1 */
    uint32_t base;                /* where playback (re)started, in frames */
    bool playing, loop;
    int pressed;
    bool hover;
} m;

static rect_t button(int b)
{
    static const int x[] = { 0, 8, 96, 184, 312 };
    rect_t r = { x[b], BTN_Y, b == B_LOOP ? 80 : 82, BTN_H };
    return r;
}

static uint32_t position(void)
{
    if (!m.playing) return m.base;
    uint32_t p = m.base + sound_pcm_position(m.id);
    return p > m.frames ? m.frames : p;
}

static const char *basename(const char *p)
{
    const char *b = p;
    for (; *p; p++) if (*p == '/') b = p + 1;
    return b;
}

static void draw(void)
{
    surface_t *c = &m.w->client;
    gfx_fill(c, 0, 0, CW, CH, COL_FACE);

    /* the screen */
    gfx_fill(c, SCOPE_X, SCOPE_Y, SCOPE_W, SCOPE_H, 0x081008);
    gfx_bevel(c, SCOPE_X, SCOPE_Y, SCOPE_W, SCOPE_H, false);
    int mid = SCOPE_Y + SCOPE_H / 2 + 8;
    for (int x = SCOPE_X + 2; x < SCOPE_X + SCOPE_W - 2; x += 4)
        gfx_pixel(c, x, mid, 0x1E401E);
    char line[96];
    if (!m.buf) {
        gfx_text(c, SCOPE_X + 10, SCOPE_Y + 8, "No file open", 0x7FD67F, 0, true);
        gfx_text(c, SCOPE_X + 10, SCOPE_Y + 28, "Press Open, or double-click a .wav", 0x4FA04F, 0, true);
        gfx_text(c, SCOPE_X + 10, SCOPE_Y + 44, "file in Files. Try the Music folder.", 0x4FA04F, 0, true);
    } else {
        uint32_t pos = position();
        char name[40];
        strncpy(name, basename(m.path), 30);
        name[30] = 0;
        gfx_text(c, SCOPE_X + 8, SCOPE_Y + 6, name, 0x7FD67F, 0, true);
        uint32_t t = pos / (uint32_t)m.rate, total = m.frames / (uint32_t)m.rate;
        ksnprintf(line, sizeof line, "%u:%02u / %u:%02u", t / 60, t % 60, total / 60, total % 60);
        gfx_text(c, SCOPE_X + SCOPE_W - 8 - (int)strlen(line) * 8, SCOPE_Y + 6, line, 0x7FD67F, 0, true);
        if (m.playing) {
            /* the waveform just ahead of the play position, about 1/30 s wide */
            uint32_t span = (uint32_t)m.rate / 30;
            int prev = mid;
            for (int x = 0; x < SCOPE_W - 8; x++) {
                uint32_t f = pos + span * (uint32_t)x / (uint32_t)(SCOPE_W - 8);
                int v = 0;
                if (f < m.frames) {
                    v = m.buf[f * (uint32_t)m.ch];
                    if (m.ch == 2) v = (v + m.buf[f * 2 + 1]) / 2;
                }
                int y = mid - v * (SCOPE_H / 2 - 18) / 32768;
                int y0 = prev < y ? prev : y, y1 = prev < y ? y : prev;
                gfx_vline(c, SCOPE_X + 4 + x, y0, y1 - y0 + 1, 0x7FFF7F);
                prev = y;
            }
        } else {
            gfx_hline(c, SCOPE_X + 4, mid, SCOPE_W - 8, 0x3F8F3F);
            gfx_text(c, SCOPE_X + 8, SCOPE_Y + SCOPE_H - 22, position() ? "Paused" : "Stopped", 0x4FA04F, 0, true);
        }
    }

    /* the seek bar */
    gfx_fill(c, 8, BAR_Y, CW - 16, 14, 0xFFFFFF);
    gfx_bevel(c, 8, BAR_Y, CW - 16, 14, false);
    if (m.buf && m.frames) {
        int fill = (int)muldiv(CW - 20, position(), m.frames);
        gfx_fill(c, 10, BAR_Y + 2, fill, 10, COL_NAVY);
    }

    static const char *labels[] = { "", "Open...", NULL, "Stop", NULL };
    for (int b = B_OPEN; b <= B_LOOP; b++) {
        rect_t r = button(b);
        const char *l = labels[b];
        if (b == B_PLAY) l = m.playing ? "Pause" : "Play";
        if (b == B_LOOP) l = m.loop ? "Loop: on" : "Loop: off";
        gfx_button(c, r.x, r.y, r.w, r.h, l, (m.pressed == b && m.hover) || (b == B_LOOP && m.loop));
    }

    if (m.buf)
        ksnprintf(line, sizeof line, "%d Hz, %s    %s", m.rate, m.ch == 2 ? "stereo" : "mono", sound_device());
    else
        ksnprintf(line, sizeof line, "Sound: %s", sound_device());
    gfx_text(c, 8, CH - 22, line, COL_SHADOW, 0, true);
    wm_invalidate_client(m.w, 0, 0, CW, CH);
}

static void stop(void)
{
    if (m.id >= 0) sound_stop_pcm(m.id);
    m.id = -1;
    m.playing = false;
}

static void play(void)
{
    if (!m.buf) return;
    if (!sound_has_card()) {
        dialog_alert("Media Player", "Kestrel didn't find a sound card, so it can't play recordings. (The PC speaker can only beep.)");
        return;
    }
    if (m.base >= m.frames) m.base = 0;
    m.id = sound_play_pcm(m.buf + m.base * (uint32_t)m.ch, m.frames - m.base, m.rate, m.ch, false);
    m.playing = m.id >= 0;
}

static void pause(void)
{
    m.base = position();
    stop();
}

static bool load(const char *path)
{
    void *data;
    uint32_t size;
    int r = fs_read(path, &data, &size);
    char msg[200];
    if (r) {
        ksnprintf(msg, sizeof msg, "Couldn't open %s: %s.", path, fs_strerror(r));
        dialog_alert("Media Player", msg);
        return false;
    }
    const char *why;
    uint32_t frames;
    int rate, ch;
    int16_t *buf = wav_decode(data, size, &frames, &rate, &ch, &why);
    kfree(data);
    if (!buf) {
        ksnprintf(msg, sizeof msg, "Couldn't play %s: %s.", path, why);
        dialog_alert("Media Player", msg);
        return false;
    }
    stop();
    if (m.buf) kfree(m.buf);
    m.buf = buf;
    m.frames = frames;
    m.rate = rate;
    m.ch = ch;
    m.base = 0;
    strncpy(m.path, path, sizeof m.path - 1);
    char title[64];
    ksnprintf(title, sizeof title, "Media Player - %s", basename(path));
    wm_set_title(m.w, title);
    return true;
}

static void open_done(window_t *w, bool ok, const char *text)
{
    if (!ok || !text[0] || !m.w) return;
    char p[256];
    fs_join("/", text, p);
    if (load(p)) play();
    draw();
}

static void action(int b)
{
    switch (b) {
    case B_OPEN:
        dialog_prompt(m.w, "Open", "Which .wav file? (The Music folder has a few.)", m.buf ? m.path : "/Music/", open_done);
        break;
    case B_PLAY:
        if (m.playing) pause(); else play();
        break;
    case B_STOP:
        stop();
        m.base = 0;
        break;
    case B_LOOP:
        m.loop = !m.loop;
        break;
    }
    draw();
}

static void on_mouse(window_t *w, int x, int y, int ev, int buttons)
{
    if (ev == MOUSE_DOWN) {
        if (y >= BAR_Y - 2 && y < BAR_Y + 16 && m.buf) {          /* seek */
            int rel = x - 10;
            if (rel < 0) rel = 0;
            if (rel > CW - 20) rel = CW - 20;
            bool was = m.playing;
            stop();
            m.base = muldiv(m.frames, (uint32_t)rel, CW - 20);
            if (was) play();
            draw();
            return;
        }
        for (int b = B_OPEN; b <= B_LOOP; b++) {
            if (rect_has(button(b), x, y)) {
                m.pressed = b;
                m.hover = true;
                draw();
            }
        }
    } else if (ev == MOUSE_MOVE && m.pressed) {
        bool h = rect_has(button(m.pressed), x, y);
        if (h != m.hover) { m.hover = h; draw(); }
    } else if (ev == MOUSE_UP && m.pressed) {
        int b = m.pressed;
        bool fire = m.hover;
        m.pressed = 0;
        if (fire) action(b); else draw();
    }
}

static void on_key(window_t *w, int k)
{
    if (k == ' ') action(B_PLAY);
    else if (k == 27) wm_close(w);
}

static void on_tick(window_t *w, uint32_t now)
{
    if (!m.playing) return;
    if (!sound_pcm_playing(m.id)) {
        m.playing = false;
        m.id = -1;
        m.base = 0;
        if (m.loop) play();
    }
    draw();
}

static void on_close(window_t *w)
{
    stop();
    if (m.buf) kfree(m.buf);
    m.buf = NULL;
    m.w = NULL;
}

void media_open(const char *path)
{
    if (!m.w) {
        window_t *w = wm_create("Media Player", CW, CH);
        if (!w) return;
        memset(&m, 0, sizeof m);
        m.w = w;
        m.id = -1;
        w->on_mouse = on_mouse;
        w->on_key = on_key;
        w->on_tick = on_tick;
        w->on_close = on_close;
    } else {
        wm_focus(m.w);
    }
    if (path && load(path)) play();
    draw();
}
