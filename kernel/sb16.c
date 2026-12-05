/* Kestrel OS - Sound Blaster 16
 *
 * The classic ISA sound card at port 0x220, IRQ 5, DMA channel 5. Real PCs
 * stopped having one long ago, but emulators (the browser version, QEMU,
 * VirtualBox, DOSBox) all provide it. The card plays a 16 KiB buffer in a
 * loop by "auto-init" DMA; the mixer keeps writing just ahead of it.
 */
#include "soundcard.h"

#define SB 0x220
#define BUF_PHYS 0x30000u              /* below 1 MiB, inside one 128 KiB DMA page */
#define BUF_FRAMES 4096u               /* 16 KiB of 16-bit stereo */
#define RATE 22050

static void udelay(int n) { while (n--) io_wait(); }

static bool dsp_write(uint8_t v)
{
    for (int i = 0; i < 100000; i++) {
        if (!(inb(SB + 0xC) & 0x80)) {
            outb(SB + 0xC, v);
            return true;
        }
    }
    return false;
}

static int dsp_read(void)
{
    for (int i = 0; i < 100000; i++)
        if (inb(SB + 0xE) & 0x80) return inb(SB + 0xA);
    return -1;
}

static uint32_t dma_words_left(void)
{
    uint32_t a, b;
    do {
        outb(0xD8, 0);                     /* reset the byte flip-flop */
        a = inb(0xC6); a |= (uint32_t)inb(0xC6) << 8;
        outb(0xD8, 0);
        b = inb(0xC6); b |= (uint32_t)inb(0xC6) << 8;
    } while ((a > b ? a - b : b - a) > 64);
    return b;
}

static uint32_t sb_position(void)
{
    uint32_t total = BUF_FRAMES * 2;       /* 16-bit words */
    uint32_t left = dma_words_left() + 1;  /* the register counts down to 0xFFFF */
    if (left > total) left = total;
    return ((total - left) / 2) % BUF_FRAMES;
}

static void sb_irq(struct regs *r)
{
    (void)r;
    inb(SB + 0xF);                         /* acknowledge a 16-bit transfer */
    sound_poll();
}

bool sb16_init(struct sound_card *c)
{
    outb(SB + 0x6, 1);
    udelay(10);
    outb(SB + 0x6, 0);
    bool ok = false;
    for (int i = 0; i < 2000 && !ok; i++) {
        udelay(10);
        if ((inb(SB + 0xE) & 0x80) && inb(SB + 0xA) == 0xAA) ok = true;
    }
    if (!ok)
        return false;
    if (!dsp_write(0xE1))
        return false;
    int major = dsp_read(), minor = dsp_read();
    klog("sb16: DSP version %d.%d\n", major, minor);
    if (major < 4)
        return false;                      /* older Sound Blasters can't do 16-bit */

    outb(SB + 0x4, 0x80); outb(SB + 0x5, 0x02);   /* IRQ 5 */
    outb(SB + 0x4, 0x81); outb(SB + 0x5, 0x22);   /* DMA 1 and 5 */
    outb(SB + 0x4, 0x30); outb(SB + 0x5, 0xF8);   /* master volume, left and right */
    outb(SB + 0x4, 0x31); outb(SB + 0x5, 0xF8);
    outb(SB + 0x4, 0x32); outb(SB + 0x5, 0xF8);   /* digital audio volume */
    outb(SB + 0x4, 0x33); outb(SB + 0x5, 0xF8);

    memset((void *)BUF_PHYS, 0, BUF_FRAMES * 4);

    /* DMA channel 5 (16-bit): read from memory, auto-init, single mode */
    uint32_t words = BUF_FRAMES * 2;
    outb(0xD4, 0x05);                      /* mask channel 5 */
    outb(0xD8, 0);
    outb(0xD6, 0x59);                      /* single, auto-init, memory to card, channel 1 of the 2nd chip */
    outb(0xC4, (BUF_PHYS >> 1) & 0xFF);
    outb(0xC4, (BUF_PHYS >> 9) & 0xFF);
    outb(0x8B, (BUF_PHYS >> 16) & 0xFF);
    outb(0xC6, (words - 1) & 0xFF);
    outb(0xC6, ((words - 1) >> 8) & 0xFF);
    outb(0xD4, 0x01);                      /* unmask */

    irq_install(5, sb_irq);
    pic_unmask(5);

    dsp_write(0x41);                       /* output rate */
    dsp_write((RATE >> 8) & 0xFF);
    dsp_write(RATE & 0xFF);
    uint32_t block = words / 4 - 1;        /* an interrupt every quarter of the buffer */
    dsp_write(0xB6);                       /* 16-bit, auto-init, FIFO */
    dsp_write(0x30);                       /* signed, stereo */
    dsp_write(block & 0xFF);
    dsp_write((block >> 8) & 0xFF);
    dsp_write(0xD1);                       /* speaker on */

    c->name = "Sound Blaster 16";
    c->rate = RATE;
    c->frames = BUF_FRAMES;
    for (uint32_t i = 0; i < BUF_FRAMES / 1024; i++)
        c->pages[i] = (uint8_t *)(BUF_PHYS + i * 4096);
    c->position = sb_position;
    return true;
}
