/* Kestrel OS - sound
 *
 * One software mixer feeds whichever sound card was found: Intel HD Audio
 * (nearly every PC since 2004), or a Sound Blaster 16 (emulators: the
 * browser version, QEMU, VirtualBox). The card plays a ring buffer in a loop
 * on its own; every timer tick the mixer checks how far it has got and
 * writes the next stretch of sound just ahead of it.
 *
 * Without a card, notes go to the PC speaker one at a time.
 */
#include "soundcard.h"

static struct sound_card card;
static bool have_card, ready;

static const int16_t sine[256] = {
    0, 804, 1608, 2410, 3212, 4011, 4808, 5602, 6393, 7179, 7962, 8739, 9512, 10278, 11039, 11793,
    12539, 13279, 14010, 14732, 15446, 16151, 16846, 17530, 18204, 18868, 19519, 20159, 20787, 21403, 22005, 22594,
    23170, 23731, 24279, 24811, 25329, 25832, 26319, 26790, 27245, 27683, 28105, 28510, 28898, 29268, 29621, 29956,
    30273, 30571, 30852, 31113, 31356, 31580, 31785, 31971, 32137, 32285, 32412, 32521, 32609, 32678, 32728, 32757,
    32767, 32757, 32728, 32678, 32609, 32521, 32412, 32285, 32137, 31971, 31785, 31580, 31356, 31113, 30852, 30571,
    30273, 29956, 29621, 29268, 28898, 28510, 28105, 27683, 27245, 26790, 26319, 25832, 25329, 24811, 24279, 23731,
    23170, 22594, 22005, 21403, 20787, 20159, 19519, 18868, 18204, 17530, 16846, 16151, 15446, 14732, 14010, 13279,
    12539, 11793, 11039, 10278, 9512, 8739, 7962, 7179, 6393, 5602, 4808, 4011, 3212, 2410, 1608, 804,
    0, -804, -1608, -2410, -3212, -4011, -4808, -5602, -6393, -7179, -7962, -8739, -9512, -10278, -11039, -11793,
    -12539, -13279, -14010, -14732, -15446, -16151, -16846, -17530, -18204, -18868, -19519, -20159, -20787, -21403, -22005, -22594,
    -23170, -23731, -24279, -24811, -25329, -25832, -26319, -26790, -27245, -27683, -28105, -28510, -28898, -29268, -29621, -29956,
    -30273, -30571, -30852, -31113, -31356, -31580, -31785, -31971, -32137, -32285, -32412, -32521, -32609, -32678, -32728, -32757,
    -32767, -32757, -32728, -32678, -32609, -32521, -32412, -32285, -32137, -31971, -31785, -31580, -31356, -31113, -30852, -30571,
    -30273, -29956, -29621, -29268, -28898, -28510, -28105, -27683, -27245, -26790, -26319, -25832, -25329, -24811, -24279, -23731,
    -23170, -22594, -22005, -21403, -20787, -20159, -19519, -18868, -18204, -17530, -16846, -16151, -15446, -14732, -14010, -13279,
    -12539, -11793, -11039, -10278, -9512, -8739, -7962, -7179, -6393, -5602, -4808, -4011, -3212, -2410, -1608, -804,
};

/* ---- voices ---- */
#define MAXV 24
enum { V_FREE, V_TONE, V_PCM };
#define PLUCK 0x10

struct voice {
    int kind, id;
    uint32_t start;                /* absolute frame where it begins */
    /* tones */
    uint32_t len, phase, step;
    int wave, vol;                 /* vol 0..256 */
    bool pluck;
    uint32_t noise;
    /* recordings */
    const int16_t *pcm;
    uint32_t nframes, pos, frac, inc;   /* pos.frac in source frames, inc in 1/65536 */
    int channels;
    bool owned;
};
static struct voice voices[MAXV];
static int next_id = 1;

static uint32_t hw_last, abs_play, abs_write, abs_zero;

static int16_t *frame_at(uint32_t abs_frame)
{
    uint32_t f = abs_frame % card.frames;
    return (int16_t *)(card.pages[f >> 10] + (f & 1023) * 4);
}

static int wave_sample(struct voice *v)
{
    uint32_t ph = v->phase;
    v->phase += v->step;
    switch (v->wave) {
    case WAVE_SINE: return sine[ph >> 24];
    case WAVE_TRIANGLE: {
        int t = (int)(ph >> 16);                 /* 0..65535 */
        return t < 32768 ? (t - 16384) * 2 : (49151 - t) * 2;
    }
    case WAVE_SAW: return (int)(ph >> 16) - 32768;
    case WAVE_NOISE:
        if ((ph ^ v->phase) & 0x80000000u) {   /* new random value twice per cycle */
            v->noise ^= v->noise << 13; v->noise ^= v->noise >> 17; v->noise ^= v->noise << 5;
        }
        return (int)(v->noise & 0xFFFF) - 32768;
    default: return (ph & 0x80000000u) ? 20000 : -20000;
    }
}

static int envelope(struct voice *v, uint32_t t)
{
    uint32_t attack = (uint32_t)card.rate / 250;          /* 4 ms */
    if (attack > v->len / 4) attack = v->len / 4;
    if (attack && t < attack) return (int)(t * 256 / attack);
    if (v->pluck) {
        uint32_t rest = v->len - attack;
        uint32_t left = v->len - t;
        uint32_t k = rest ? left * 256 / rest : 0;
        return (int)(k * k / 256);               /* a fading, bell-like curve */
    }
    uint32_t release = v->len / 4;
    if (release > (uint32_t)card.rate / 10) release = (uint32_t)card.rate / 10;
    if (release && t > v->len - release) return (int)((v->len - t) * 256 / release);
    return 256;
}

static void render(uint32_t from, uint32_t to)
{
    int master = g_set.volume * g_set.volume / 100;     /* 0..100, gentler at the low end */
    for (uint32_t f = from; f != to; f++) {
        int32_t l = 0, r = 0;
        for (int i = 0; i < MAXV; i++) {
            struct voice *v = &voices[i];
            if (v->kind == V_FREE || (int32_t)(f - v->start) < 0)
                continue;
            if (v->kind == V_TONE) {
                uint32_t t = f - v->start;
                if (t >= v->len) { v->kind = V_FREE; continue; }
                int s = wave_sample(v) * envelope(v, t) / 256 * v->vol / 256 / 3;
                l += s;
                r += s;
            } else {
                if (v->pos >= v->nframes) {
                    if (v->owned) kfree((void *)v->pcm);
                    v->kind = V_FREE;
                    continue;
                }
                const int16_t *p = v->pcm + v->pos * (uint32_t)v->channels;
                bool last = v->pos + 1 >= v->nframes;
                int a = p[0], b = last ? a : p[v->channels];
                int sl = a + ((b - a) * (int)(v->frac >> 1)) / 32768;
                int sr = sl;
                if (v->channels == 2) {
                    int c = p[1], d = last ? c : p[3];
                    sr = c + ((d - c) * (int)(v->frac >> 1)) / 32768;
                }
                l += sl * v->vol / 256;
                r += sr * v->vol / 256;
                v->frac += v->inc;
                v->pos += v->frac >> 16;
                v->frac &= 0xFFFF;
            }
        }
        l = l * master / 100;
        r = r * master / 100;
        if (l > 32767) l = 32767;
        if (l < -32768) l = -32768;
        if (r > 32767) r = 32767;
        if (r < -32768) r = -32768;
        int16_t *out = frame_at(f);
        out[0] = (int16_t)l;
        out[1] = (int16_t)r;
    }
}

/* ---- the PC speaker, for computers without a sound card ---- */
#define MAXBEEP 32
static struct { uint32_t start, end; int freq; } beeps[MAXBEEP];
static int speaker_freq;

static void speaker_set(int freq)
{
    if (freq == speaker_freq) return;
    speaker_freq = freq;
    if (!freq) {
        outb(0x61, inb(0x61) & 0xFC);
        return;
    }
    uint32_t div = 1193182u / (uint32_t)freq;
    outb(0x43, 0xB6);
    outb(0x42, div & 0xFF);
    outb(0x42, (div >> 8) & 0xFF);
    outb(0x61, inb(0x61) | 0x03);
}

static void speaker_poll(void)
{
    uint32_t now = timer_ms();
    int best = -1;
    for (int i = 0; i < MAXBEEP; i++) {
        if (!beeps[i].freq) continue;
        if ((int32_t)(now - beeps[i].end) >= 0) { beeps[i].freq = 0; continue; }
        if ((int32_t)(now - beeps[i].start) >= 0 && (best < 0 || beeps[i].start > beeps[best].start))
            best = i;
    }
    speaker_set(best >= 0 ? beeps[best].freq : 0);
}

/* ---- keeping the card fed (timer interrupt, and the card's own) ---- */
void sound_poll(void)
{
    if (!have_card) {
        if (ready) speaker_poll();
        return;
    }
    static bool busy;
    if (busy) return;
    busy = true;
    uint32_t p = card.position() % card.frames;
    abs_play += (p - hw_last + card.frames) % card.frames;
    hw_last = p;
    uint32_t lead = (uint32_t)card.rate / 16;              /* stay ~60 ms ahead */
    if (lead > card.frames / 2) lead = card.frames / 2;
    if ((int32_t)(abs_write - abs_play) < 0)
        abs_write = abs_play;                              /* we fell behind: skip ahead */
    uint32_t target = abs_play + lead;
    if ((int32_t)(target - abs_write) > 0) {
        render(abs_write, target);
        abs_write = target;
    }
    /* clear what lies beyond, so a stall plays silence rather than old sound */
    uint32_t guard = card.frames - lead - card.frames / 8;
    uint32_t zfrom = (int32_t)(abs_zero - abs_write) > 0 ? abs_zero : abs_write;
    uint32_t zto = abs_write + guard;
    for (uint32_t f = zfrom; (int32_t)(zto - f) > 0; f++) {
        int16_t *o = frame_at(f);
        o[0] = o[1] = 0;
    }
    if ((int32_t)(zto - abs_zero) > 0) abs_zero = zto;
    busy = false;
}

/* ---- starting sounds ---- */
static struct voice *new_voice(void)
{
    for (int i = 0; i < MAXV; i++)
        if (voices[i].kind == V_FREE) return &voices[i];
    /* all busy: replace the tone that started first */
    struct voice *old = NULL;
    for (int i = 0; i < MAXV; i++)
        if (voices[i].kind == V_TONE && (!old || (int32_t)(voices[i].start - old->start) < 0)) old = &voices[i];
    return old;
}

void sound_note(int freq, int ms, int wave, int vol, int delay_ms)
{
    if (freq < 20 || freq > 20000 || ms <= 0 || vol <= 0) return;
    if (ms > 10000) ms = 10000;
    if (vol > 100) vol = 100;
    if (delay_ms < 0) delay_ms = 0;
    if (delay_ms > 10000) delay_ms = 10000;
    uint32_t f = irq_save();
    if (!have_card) {
        if ((wave & 15) != WAVE_NOISE) {
            for (int i = 0; i < MAXBEEP; i++) {
                if (beeps[i].freq) continue;
                beeps[i].start = timer_ms() + (uint32_t)delay_ms;
                beeps[i].end = beeps[i].start + (uint32_t)(ms < 30 ? 30 : ms);
                beeps[i].freq = freq;
                break;
            }
        }
        irq_restore(f);
        return;
    }
    struct voice *v = new_voice();
    if (v) {
        memset(v, 0, sizeof *v);
        v->kind = V_TONE;
        v->start = abs_write + (uint32_t)card.rate * (uint32_t)delay_ms / 1000;
        v->len = (uint32_t)card.rate * (uint32_t)ms / 1000;
        v->step = (uint32_t)freq * (0xFFFFFFFFu / (uint32_t)card.rate);   /* phase step per frame */
        v->wave = wave & 15;
        v->pluck = (wave & PLUCK) != 0;
        v->vol = vol * 256 / 100;
        v->noise = 0x12345678u ^ (uint32_t)freq;
    }
    irq_restore(f);
}

int sound_play_pcm(const int16_t *samples, uint32_t frames, int rate, int channels, bool owned)
{
    if (!have_card || !frames || rate < 4000 || rate > 96000 || (channels != 1 && channels != 2)) {
        if (owned) kfree((void *)samples);
        return -1;
    }
    uint32_t f = irq_save();
    struct voice *v = NULL;
    for (int i = 0; i < MAXV && !v; i++)
        if (voices[i].kind == V_FREE) v = &voices[i];
    if (!v) {
        irq_restore(f);
        if (owned) kfree((void *)samples);
        return -1;
    }
    memset(v, 0, sizeof *v);
    v->kind = V_PCM;
    v->id = next_id++;
    v->start = abs_write;
    v->pcm = samples;
    v->nframes = frames;
    v->channels = channels;
    v->inc = (((uint32_t)rate << 14) / (uint32_t)card.rate) << 2;
    v->vol = 256;
    v->owned = owned;
    int id = v->id;
    irq_restore(f);
    return id;
}

static struct voice *pcm_voice(int id)
{
    for (int i = 0; i < MAXV; i++)
        if (voices[i].kind == V_PCM && voices[i].id == id) return &voices[i];
    return NULL;
}

void sound_stop_pcm(int id)
{
    uint32_t f = irq_save();
    struct voice *v = pcm_voice(id);
    if (v) {
        if (v->owned) kfree((void *)v->pcm);
        v->kind = V_FREE;
    }
    irq_restore(f);
}

bool sound_pcm_playing(int id) { return pcm_voice(id) != NULL; }

uint32_t sound_pcm_position(int id)
{
    struct voice *v = pcm_voice(id);
    return v ? v->pos : 0;
}

void sound_stop_all(void)
{
    uint32_t f = irq_save();
    for (int i = 0; i < MAXV; i++) {
        if (voices[i].kind == V_PCM && voices[i].owned) kfree((void *)voices[i].pcm);
        voices[i].kind = V_FREE;
    }
    for (int i = 0; i < MAXBEEP; i++) beeps[i].freq = 0;
    irq_restore(f);
}

/* ---- WAV files ---- */
static uint32_t le32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static uint16_t le16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }

int16_t *wav_decode(const void *data, uint32_t size, uint32_t *frames_out, int *rate_out, int *ch_out, const char **why)
{
    const uint8_t *b = data;
    *why = NULL;
    if (size < 12 || memcmp(b, "RIFF", 4) || memcmp(b + 8, "WAVE", 4)) { *why = "not a WAV file"; return NULL; }
    uint32_t off = 12;
    int fmt = 0, ch = 0, rate = 0, bits = 0;
    const uint8_t *pcm = NULL;
    uint32_t pcm_len = 0;
    while (off + 8 <= size) {
        uint32_t len = le32(b + off + 4);
        const uint8_t *body = b + off + 8;
        if (len > size - off - 8) len = size - off - 8;
        if (!memcmp(b + off, "fmt ", 4) && len >= 16) {
            fmt = le16(body);
            ch = le16(body + 2);
            rate = (int)le32(body + 4);
            bits = le16(body + 14);
        } else if (!memcmp(b + off, "data", 4)) {
            pcm = body;
            pcm_len = len;
        }
        off += 8 + len + (len & 1);
    }
    if (!fmt || !pcm) { *why = "the file is damaged"; return NULL; }
    if (fmt != 1 || (bits != 8 && bits != 16) || (ch != 1 && ch != 2) || rate < 4000 || rate > 96000) {
        *why = "only plain 8- or 16-bit WAV files are supported";
        return NULL;
    }
    uint32_t frames = pcm_len / (uint32_t)(ch * bits / 8);
    int16_t *s = kmalloc(frames * (uint32_t)ch * 2 + 4);
    if (!s) { *why = "not enough memory"; return NULL; }
    for (uint32_t i = 0; i < frames * (uint32_t)ch; i++)
        s[i] = bits == 16 ? (int16_t)le16(pcm + i * 2) : (int16_t)(((int)pcm[i] - 128) << 8);
    *frames_out = frames;
    *rate_out = rate;
    *ch_out = ch;
    return s;
}

int sound_play_wav(const void *data, uint32_t size, const char **why)
{
    if (!have_card) { *why = "there is no sound card"; return -1; }
    uint32_t frames;
    int rate, ch;
    int16_t *s = wav_decode(data, size, &frames, &rate, &ch, why);
    if (!s) return -1;
    int id = sound_play_pcm(s, frames, rate, ch, true);
    if (id < 0) *why = "too many sounds are playing";
    return id;
}

/* ---- system sounds ---- */
void sound_event(int which)
{
    if (!g_set.sounds && which != SND_TEST)
        return;
    switch (which) {
    case SND_STARTUP: {
        static const int n[] = { 392, 523, 659, 784, 1047 };
        for (int i = 0; i < 5; i++)
            sound_note(n[i], 1100 - i * 80, WAVE_TRIANGLE | PLUCK, 55, i * 130);
        sound_note(262, 1400, WAVE_SINE | PLUCK, 45, 520);
        sound_note(523, 1400, WAVE_SINE | PLUCK, 35, 520);
        break;
    }
    case SND_SHUTDOWN: {
        static const int n[] = { 1047, 784, 659, 523, 392 };
        for (int i = 0; i < 5; i++)
            sound_note(n[i], 700, WAVE_TRIANGLE | PLUCK, 50, i * 140);
        sound_note(196, 1200, WAVE_SINE | PLUCK, 45, 560);
        break;
    }
    case SND_ERROR:
        sound_note(330, 110, WAVE_SQUARE, 35, 0);
        sound_note(247, 200, WAVE_SQUARE, 35, 120);
        break;
    case SND_DING:
        sound_note(1319, 700, WAVE_SINE | PLUCK, 60, 0);
        sound_note(2637, 400, WAVE_SINE | PLUCK, 25, 0);
        break;
    case SND_CLICK:
        sound_note(2000, 12, WAVE_NOISE, 25, 0);
        break;
    case SND_DONE:
        sound_note(784, 160, WAVE_TRIANGLE | PLUCK, 55, 0);
        sound_note(1047, 450, WAVE_TRIANGLE | PLUCK, 55, 150);
        break;
    case SND_TEST:
    default:
        sound_note(523, 900, WAVE_TRIANGLE | PLUCK, 50, 0);
        sound_note(659, 900, WAVE_TRIANGLE | PLUCK, 50, 120);
        sound_note(784, 900, WAVE_TRIANGLE | PLUCK, 50, 240);
        sound_note(1047, 1100, WAVE_SINE | PLUCK, 45, 360);
        break;
    }
}

/* play the goodbye sound and let it finish (and the card's ring empty out) */
void sound_farewell(void)
{
    if (!ready || !g_set.sounds) return;
    sti();
    sound_event(SND_SHUTDOWN);
    sleep_ms(1500);
    sound_stop_all();
    if (have_card) sleep_ms(250);
    else speaker_set(0);
}

/* ---- start-up ---- */
const char *sound_device(void) { return have_card ? card.name : "PC speaker"; }
bool sound_has_card(void) { return have_card; }

void sound_init(void)
{
    memset(&card, 0, sizeof card);
    if (hda_init(&card) || sb16_init(&card)) {
        have_card = true;
        hw_last = card.position() % card.frames;
        abs_play = abs_write = abs_zero = 0;
        klog("sound: %s, %d Hz, %u frame ring\n", card.name, card.rate, card.frames);
    } else {
        klog("sound: no sound card, using the PC speaker\n");
    }
    ready = true;
}
