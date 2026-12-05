/* Kestrel OS - NE2000 network card (PCI: Realtek RTL8029 and clones)
 *
 * The classic 1990s card, built around National Semiconductor's DP8390.
 * The card has 16 KiB of its own memory: received frames land in a ring
 * there, and we copy frames in and out through a data port ("remote DMA").
 * The browser version of Kestrel gets one of these from the v86 emulator.
 */
#include "net.h"

static uint16_t io;

#define CR 0x00
#define PSTART 0x01
#define PSTOP 0x02
#define BNRY 0x03
#define TPSR 0x04
#define TBCR0 0x05
#define TBCR1 0x06
#define ISR 0x07
#define RSAR0 0x08
#define RSAR1 0x09
#define RBCR0 0x0A
#define RBCR1 0x0B
#define RCR 0x0C
#define TCR 0x0D
#define DCR 0x0E
#define IMR 0x0F
#define DATA 0x10
#define RESET 0x1F

#define TX_PAGE 0x40
#define RX_START 0x46
#define RX_STOP 0x80

static void remote_setup(uint16_t addr, uint16_t count, uint8_t cmd)
{
    outb(io + RBCR0, count & 0xFF);
    outb(io + RBCR1, count >> 8);
    outb(io + RSAR0, addr & 0xFF);
    outb(io + RSAR1, addr >> 8);
    outb(io + CR, cmd);
}

static void read_mem(uint16_t addr, uint8_t *dst, uint16_t count)
{
    uint16_t n = (uint16_t)((count + 1) & ~1);
    remote_setup(addr, n, 0x0A);                 /* remote read, start */
    for (uint16_t i = 0; i < n; i += 2) {
        uint16_t w = inw(io + DATA);
        dst[i] = (uint8_t)w;
        if (i + 1 < count) dst[i + 1] = (uint8_t)(w >> 8);
    }
    for (int i = 0; i < 10000 && !(inb(io + ISR) & 0x40); i++) ;
    outb(io + ISR, 0x40);
}

static bool send(const void *frame, uint32_t len)
{
    if (len > 1514) return false;
    for (int i = 0; i < 100000 && (inb(io + CR) & 0x04); i++) ;   /* wait for the last frame to go */
    uint16_t n = (uint16_t)((len + 1) & ~1u);
    outb(io + ISR, 0x40);
    remote_setup(TX_PAGE << 8, n, 0x12);         /* remote write, start */
    const uint8_t *p = frame;
    for (uint16_t i = 0; i < n; i += 2)
        outw(io + DATA, (uint16_t)(p[i] | ((uint32_t)i + 1 < len ? p[i + 1] << 8 : 0)));
    for (int i = 0; i < 100000 && !(inb(io + ISR) & 0x40); i++) ;
    outb(io + ISR, 0x40);
    outb(io + TPSR, TX_PAGE);
    outb(io + TBCR0, len & 0xFF);
    outb(io + TBCR1, (len >> 8) & 0xFF);
    outb(io + CR, 0x26);                         /* start, transmit, no DMA */
    return true;
}

static int poll(void *buf, uint32_t max)
{
    uint8_t isr = inb(io + ISR);
    if (isr & 0x10) {                            /* ring overflow: start the ring over */
        outb(io + CR, 0x21);
        outb(io + RBCR0, 0);
        outb(io + RBCR1, 0);
        outb(io + TCR, 0x02);
        outb(io + CR, 0x22);
        outb(io + BNRY, RX_START);
        outb(io + CR, 0x62);
        outb(io + 0x07, RX_START + 1);
        outb(io + CR, 0x22);
        outb(io + TCR, 0x00);
        outb(io + ISR, 0x10);
        return 0;
    }
    outb(io + CR, 0x62);                         /* page 1 to read CURR */
    uint8_t curr = inb(io + 0x07);
    outb(io + CR, 0x22);
    uint8_t next = (uint8_t)(inb(io + BNRY) + 1);
    if (next >= RX_STOP) next = RX_START;
    if (next == curr) return 0;
    uint8_t hdr[4];
    read_mem((uint16_t)(next << 8), hdr, 4);
    uint16_t len = (uint16_t)(hdr[2] | hdr[3] << 8);
    uint8_t after = hdr[1];
    int got = 0;
    if (len >= 4 + 14 && len <= 1518 + 4 && (hdr[0] & 0x01)) {
        uint16_t n = (uint16_t)(len - 4);
        if (n > max) n = (uint16_t)max;
        /* the frame may wrap around the end of the ring */
        uint16_t start = (uint16_t)((next << 8) + 4);
        uint16_t till_end = (uint16_t)((RX_STOP << 8) - start);
        if (n <= till_end) {
            read_mem(start, buf, n);
        } else {
            read_mem(start, buf, till_end);
            read_mem(RX_START << 8, (uint8_t *)buf + till_end, (uint16_t)(n - till_end));
        }
        got = n;
    }
    if (after < RX_START || after >= RX_STOP) after = RX_START;
    uint8_t bnry = (uint8_t)(after - 1);
    if (bnry < RX_START) bnry = RX_STOP - 1;
    outb(io + BNRY, bnry);
    outb(io + ISR, 0x01);
    return got;
}

static bool link_up(void) { return true; }

bool ne2k_probe(struct netif *n)
{
    struct pci_dev *d = NULL;
    for (int i = 0; i < pci_count(); i++) {
        struct pci_dev *x = pci_get(i);
        if (x->vendor == 0x10EC && x->device == 0x8029) { d = x; break; }
    }
    if (!d) return false;
    bool is_io;
    io = (uint16_t)pci_bar_addr(d, 0, &is_io);
    if (!is_io || !io) return false;
    pci_enable(d, false, true, false);

    outb(io + RESET, inb(io + RESET));           /* reset */
    for (int i = 0; i < 100000 && !(inb(io + ISR) & 0x80); i++) ;
    outb(io + ISR, 0xFF);
    outb(io + CR, 0x21);                         /* stop, page 0, no DMA */
    outb(io + DCR, 0x49);                        /* 16-bit transfers, normal mode, FIFO 8 */
    outb(io + RBCR0, 0);
    outb(io + RBCR1, 0);
    outb(io + RCR, 0x20);                        /* monitor mode while we set up */
    outb(io + TCR, 0x02);                        /* internal loopback */
    outb(io + ISR, 0xFF);
    outb(io + IMR, 0x00);                        /* we poll: no interrupts */

    uint8_t prom[32];
    read_mem(0, prom, 32);                       /* the MAC address, each byte doubled */
    for (int i = 0; i < 6; i++) n->mac[i] = prom[i * 2];

    outb(io + PSTART, RX_START);
    outb(io + PSTOP, RX_STOP);
    outb(io + BNRY, RX_START);
    outb(io + TPSR, TX_PAGE);
    outb(io + CR, 0x61);                         /* page 1 */
    for (int i = 0; i < 6; i++) outb(io + 0x01 + i, n->mac[i]);
    for (int i = 0; i < 8; i++) outb(io + 0x08 + i, 0xFF);
    outb(io + 0x07, RX_START + 1);               /* CURR */
    outb(io + CR, 0x22);                         /* start, page 0 */
    outb(io + TCR, 0x00);
    outb(io + RCR, 0x04);                        /* our address and broadcasts */
    outb(io + ISR, 0xFF);

    n->name = "NE2000 (RTL8029)";
    n->max_window = 8192;                        /* the card's receive ring is under 15 KiB */
    n->send = send;
    n->poll = poll;
    n->link_up = link_up;
    return true;
}
