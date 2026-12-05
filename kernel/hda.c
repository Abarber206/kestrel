/* Kestrel OS - Intel High Definition Audio
 *
 * The sound hardware in nearly every PC since 2004. The controller (found on
 * the PCI bus) talks to one or more codec chips over a serial link; we send
 * them commands ("verbs") through a ring in memory called the CORB and read
 * the answers from another called the RIRB.
 *
 * Each codec is a little graph of widgets: converters (DACs) turn numbers
 * into sound, pins are the jacks and speakers, and mixers and selectors sit
 * in between. We find a way from a DAC to every output pin (speakers,
 * headphones, line out), switch everything on along the way, and point the
 * DAC at a DMA stream that plays our ring buffer: 48 kHz, 16-bit stereo.
 *
 * Every buffer the card reads is written through an uncached mapping, so it
 * works even on chipsets that don't snoop the CPU's caches.
 */
#include "soundcard.h"

static volatile uint8_t *hda;
#define R8(o)  (*(volatile uint8_t *)(hda + (o)))
#define R16(o) (*(volatile uint16_t *)(hda + (o)))
#define R32(o) (*(volatile uint32_t *)(hda + (o)))

#define GCAP 0x00
#define GCTL 0x08
#define STATESTS 0x0E
#define INTCTL 0x20
#define CORBLBASE 0x40
#define CORBUBASE 0x44
#define CORBWP 0x48
#define CORBRP 0x4A
#define CORBCTL 0x4C
#define CORBSIZE 0x4E
#define RIRBLBASE 0x50
#define RIRBUBASE 0x54
#define RIRBWP 0x58
#define RINTCNT 0x5A
#define RIRBCTL 0x5C
#define RIRBSTS 0x5D
#define RIRBSIZE 0x5E

#define RING_PAGES 8

static volatile uint32_t *corb, *rirb;
static int corb_n, rirb_n, rirb_rp;
static uint32_t sd;                       /* our output stream's registers */

enum { W_DAC = 0, W_ADC = 1, W_MIXER = 2, W_SELECTOR = 3, W_PIN = 4 };

struct widget {
    uint8_t type, nconn;
    uint32_t caps, pincaps, config, outamp, inamp;
    uint8_t conn[16];
};
static struct widget wid[128];
static uint32_t afg_outamp, afg_inamp;

static void udelay(int n) { while (n--) io_wait(); }

static void *dma_page(uint32_t *phys)
{
    uint32_t p = pmm_alloc();
    if (!p) return NULL;
    *phys = p;
    void *v = vmm_map_mmio(p, 4096);
    if (v) memset(v, 0, 4096);
    return v;
}

static bool wait16(uint32_t reg, uint16_t mask, uint16_t want)
{
    for (int i = 0; i < 20000; i++) {
        if ((R16(reg) & mask) == want) return true;
        udelay(1);
    }
    return false;
}

static bool command(uint32_t cmd, uint32_t *resp)
{
    uint16_t wp = (uint16_t)((R16(CORBWP) & 0xFF) + 1) % (uint16_t)corb_n;
    corb[wp] = cmd;
    R16(CORBWP) = wp;
    for (int i = 0; i < 50000; i++) {
        if ((R16(RIRBWP) & 0xFF) != rirb_rp) {
            rirb_rp = (rirb_rp + 1) % rirb_n;
            if (resp) *resp = rirb[rirb_rp * 2];
            R8(RIRBSTS) = 0x05;            /* some controllers wait for this before answering again */
            return true;
        }
        udelay(1);
    }
    return false;
}

static uint32_t verb(int codec, int nid, uint32_t v12, uint32_t payload)
{
    uint32_t r = 0;
    command((uint32_t)codec << 28 | (uint32_t)nid << 20 | v12 << 8 | (payload & 0xFF), &r);
    return r;
}

static void verb4(int codec, int nid, uint32_t v4, uint32_t payload)
{
    command((uint32_t)codec << 28 | (uint32_t)nid << 20 | v4 << 16 | (payload & 0xFFFF), NULL);
}

static uint32_t param(int codec, int nid, int id) { return verb(codec, nid, 0xF00, (uint32_t)id); }

static bool controller_reset(void)
{
    R8(CORBCTL) = 0;
    R8(RIRBCTL) = 0;
    udelay(100);
    R32(GCTL) &= ~1u;
    for (int i = 0; i < 20000 && (R32(GCTL) & 1); i++) udelay(1);
    udelay(200);
    R32(GCTL) |= 1u;
    for (int i = 0; i < 20000 && !(R32(GCTL) & 1); i++) udelay(1);
    if (!(R32(GCTL) & 1)) return false;
    udelay(3000);                           /* let the codecs wake up and announce themselves */
    return true;
}

static int ring_entries(uint32_t reg)
{
    uint8_t cap = R8(reg);
    if (cap & 0x40) { R8(reg) = (cap & ~3) | 2; return 256; }
    if (cap & 0x20) { R8(reg) = (cap & ~3) | 1; return 16; }
    R8(reg) = cap & ~3;
    return 2;
}

static bool setup_rings(void)
{
    uint32_t cphys = 0, rphys = 0;
    corb = dma_page(&cphys);
    rirb = dma_page(&rphys);
    if (!corb || !rirb) return false;
    R32(CORBLBASE) = cphys;
    R32(CORBUBASE) = 0;
    corb_n = ring_entries(CORBSIZE);
    R16(CORBWP) = 0;
    R16(CORBRP) = 0x8000;                   /* reset the read pointer */
    wait16(CORBRP, 0x8000, 0x8000);
    R16(CORBRP) = 0;
    wait16(CORBRP, 0x8000, 0);
    R8(CORBCTL) = 2;                        /* run */

    R32(RIRBLBASE) = rphys;
    R32(RIRBUBASE) = 0;
    rirb_n = ring_entries(RIRBSIZE);
    R16(RIRBWP) = 0x8000;                   /* reset the write pointer */
    R16(RINTCNT) = 0xFF;
    R8(RIRBCTL) = 2;                        /* run */
    rirb_rp = 0;
    udelay(100);
    return true;
}

/* ---- reading a codec's widget graph ---- */
static void read_connections(int codec, int nid)
{
    struct widget *w = &wid[nid];
    w->nconn = 0;
    if (!(w->caps & (1u << 8))) return;
    uint32_t len = param(codec, nid, 0x0E);
    bool lng = len & 0x80;
    int n = (int)(len & 0x7F);
    int per = lng ? 2 : 4, prev = 0;
    for (int i = 0; i < n && w->nconn < 16; i += per) {
        uint32_t r = verb(codec, nid, 0xF02, (uint32_t)i);
        for (int k = 0; k < per && i + k < n && w->nconn < 16; k++) {
            uint32_t e = lng ? (r >> (k * 16)) & 0xFFFF : (r >> (k * 8)) & 0xFF;
            bool range = lng ? (e & 0x8000) : (e & 0x80);
            int id = (int)(e & (lng ? 0x7FFF : 0x7F));
            if (range && prev) {
                for (int x = prev + 1; x <= id && w->nconn < 16; x++) w->conn[w->nconn++] = (uint8_t)x;
            } else if (id < 128) {
                w->conn[w->nconn++] = (uint8_t)id;
            }
            prev = id;
        }
    }
}

static int path[8], path_idx[8], path_len;

static bool find_dac(int nid, int depth)
{
    if (depth >= 7 || nid <= 0 || nid >= 128) return false;
    struct widget *w = &wid[nid];
    path[depth] = nid;
    if (w->type == W_DAC) {
        if (w->caps & (1u << 9)) return false;   /* digital (S/PDIF, HDMI) */
        path_len = depth + 1;
        return true;
    }
    if (depth > 0 && w->type != W_MIXER && w->type != W_SELECTOR) return false;
    for (int i = 0; i < w->nconn; i++) {
        path_idx[depth] = i;
        if (find_dac(w->conn[i], depth + 1)) return true;
    }
    return false;
}

static uint32_t gain_0db(uint32_t ampcaps)
{
    uint32_t off = ampcaps & 0x7F, steps = (ampcaps >> 8) & 0x7F;
    return off > steps ? steps : off;
}

static void unmute_out(int codec, int nid)
{
    struct widget *w = &wid[nid];
    if (!(w->caps & (1u << 2))) return;
    uint32_t caps = (w->caps & (1u << 3)) ? w->outamp : afg_outamp;
    verb4(codec, nid, 0x3, 0xB000 | gain_0db(caps));         /* output, left+right, unmuted */
}

static void unmute_in(int codec, int nid, int index)
{
    struct widget *w = &wid[nid];
    if (!(w->caps & (1u << 1))) return;
    uint32_t caps = (w->caps & (1u << 3)) ? w->inamp : afg_inamp;
    verb4(codec, nid, 0x3, 0x7000 | (uint32_t)index << 8 | gain_0db(caps));
}

static int setup_codec(int codec)
{
    uint32_t sub = param(codec, 0, 0x04);
    int fg_start = (int)(sub >> 16) & 0xFF, fg_n = (int)sub & 0xFF;
    int afg = -1;
    for (int i = 0; i < fg_n; i++)
        if ((param(codec, fg_start + i, 0x05) & 0xFF) == 1) afg = fg_start + i;
    if (afg < 0) return 0;
    verb(codec, afg, 0x705, 0);                               /* power on (D0) */
    udelay(1000);
    afg_outamp = param(codec, afg, 0x12);
    afg_inamp = param(codec, afg, 0x0D);
    sub = param(codec, afg, 0x04);
    int w0 = (int)(sub >> 16) & 0xFF, wn = (int)sub & 0xFF;
    memset(wid, 0, sizeof wid);
    for (int nid = w0; nid < w0 + wn && nid < 128; nid++) {
        struct widget *w = &wid[nid];
        w->caps = param(codec, nid, 0x09);
        w->type = (uint8_t)((w->caps >> 20) & 0xF);
        if (w->caps & (1u << 3)) {
            w->outamp = param(codec, nid, 0x12);
            w->inamp = param(codec, nid, 0x0D);
        }
        if (w->type == W_PIN) {
            w->pincaps = param(codec, nid, 0x0C);
            w->config = verb(codec, nid, 0xF1C, 0);
        }
        read_connections(codec, nid);
    }

    int outputs = 0;
    for (int nid = w0; nid < w0 + wn && nid < 128; nid++) {
        struct widget *w = &wid[nid];
        if (w->type != W_PIN || !(w->pincaps & (1u << 4)) || (w->caps & (1u << 9)))
            continue;
        uint32_t conn = w->config >> 30, dev = (w->config >> 20) & 0xF;
        if (conn == 1 || dev > 2)              /* not wired up, or not line out / speaker / headphones */
            continue;
        if (!find_dac(nid, 0))
            continue;
        klog("hda: codec %d pin %d (%s) -> DAC %d, %d steps\n", codec, nid,
             dev == 0 ? "line out" : dev == 1 ? "speaker" : "headphones", path[path_len - 1], path_len);
        for (int k = 0; k < path_len; k++) {
            int n = path[k];
            struct widget *x = &wid[n];
            verb(codec, n, 0x705, 0);
            if (x->type == W_PIN) {
                verb(codec, n, 0x707, 0x40 | (dev == 2 ? 0x80 : 0));   /* output on (+ headphone amp) */
                if (x->pincaps & (1u << 16)) verb(codec, n, 0x70C, 0x02);   /* external amplifier on */
            }
            if (k < path_len - 1) {
                if (x->type != W_MIXER && x->nconn > 1) verb(codec, n, 0x701, (uint32_t)path_idx[k]);
                if (x->type == W_MIXER) unmute_in(codec, n, path_idx[k]);
            }
            unmute_out(codec, n);
            if (x->type == W_DAC) {
                verb(codec, n, 0x706, 1 << 4);                /* stream 1, channel 0 */
                verb4(codec, n, 0x2, 0x0011);                 /* 48 kHz, 16-bit, 2 channels */
            }
        }
        outputs++;
    }
    return outputs;
}

/* ---- the output stream ---- */
static uint32_t hda_position(void)
{
    return (R32(sd + 0x04) / 4) % (RING_PAGES * 1024);
}

bool hda_init(struct sound_card *c)
{
    struct pci_dev *d = pci_find_class(0x04, 0x03, 0);
    if (!d) return false;
    bool io;
    uint32_t phys = pci_bar_addr(d, 0, &io);
    if (io || !phys) return false;
    pci_enable(d, true, false, true);
    hda = vmm_map_mmio(phys, 0x4000);
    if (!hda) return false;
    if (!controller_reset()) { klog("hda: controller didn't come out of reset\n"); return false; }
    R32(INTCTL) = 0;
    uint16_t codecs = R16(STATESTS);
    klog("hda: controller %04x:%04x, codecs %x\n", d->vendor, d->device, codecs);
    if (!codecs || !setup_rings()) return false;

    int outputs = 0;
    for (int cdc = 0; cdc < 15 && !outputs; cdc++)
        if (codecs & (1u << cdc)) outputs = setup_codec(cdc);
    if (!outputs) { klog("hda: no usable outputs\n"); return false; }

    uint16_t gcap = R16(GCAP);
    int iss = (gcap >> 8) & 0xF, oss = (gcap >> 12) & 0xF;
    if (!oss) return false;
    sd = 0x80 + (uint32_t)iss * 0x20;

    R8(sd) = 0;
    udelay(10);
    R8(sd) |= 1;                                 /* reset the stream */
    for (int i = 0; i < 10000 && !(R8(sd) & 1); i++) udelay(1);
    R8(sd) &= ~1;
    for (int i = 0; i < 10000 && (R8(sd) & 1); i++) udelay(1);

    uint32_t bdl_phys;
    volatile uint32_t *bdl = dma_page(&bdl_phys);
    if (!bdl) return false;
    for (int i = 0; i < RING_PAGES; i++) {
        uint32_t p;
        c->pages[i] = dma_page(&p);
        if (!c->pages[i]) return false;
        bdl[i * 4 + 0] = p;
        bdl[i * 4 + 1] = 0;
        bdl[i * 4 + 2] = 4096;
        bdl[i * 4 + 3] = 0;                      /* no interrupts: we poll */
    }
    R32(sd + 0x18) = bdl_phys;
    R32(sd + 0x1C) = 0;
    R32(sd + 0x08) = RING_PAGES * 4096;          /* cyclic buffer length */
    R16(sd + 0x0C) = RING_PAGES - 1;             /* last valid index */
    R16(sd + 0x12) = 0x0011;                     /* 48 kHz, 16-bit, stereo */
    R8(sd + 2) = (uint8_t)((R8(sd + 2) & 0x0F) | 1 << 4);   /* stream tag 1 */
    R8(sd) |= 2;                                 /* run */

    c->name = "Intel HD Audio";
    c->rate = 48000;
    c->frames = RING_PAGES * 1024;
    c->position = hda_position;
    return true;
}
