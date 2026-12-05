/* Kestrel OS - Realtek RTL8111/8168 (and RTL8169) gigabit network cards
 *
 * The Ethernet chip on a huge number of desktop motherboards. Like the
 * Intel cards it uses rings of descriptors: each one points at a buffer and
 * has an OWN bit saying whether the card or the computer holds it.
 *
 * Note: no emulator offers this chip, so this driver hasn't been tested yet.
 * Some revisions want extra PHY setup that their makers' drivers do; the
 * firmware usually leaves the chip ready, so this simple path often works.
 */
#include "net.h"

static uint16_t io;
#define NRX 32
#define NTX 16
#define BUFSZ 2048

struct desc { uint32_t opts1, opts2, lo, hi; };
static volatile struct desc *rx, *tx;
static uint8_t *rxbuf[NRX], *txbuf[NTX];
static uint32_t rx_cur, tx_cur;

#define OWN (1u << 31)
#define EOR (1u << 30)
#define FS (1u << 29)
#define LS (1u << 28)

static bool send(const void *frame, uint32_t len)
{
    if (len > 1518) return false;
    volatile struct desc *d = &tx[tx_cur];
    for (int i = 0; i < 100000 && (d->opts1 & OWN); i++) io_wait();
    if (d->opts1 & OWN) return false;
    memcpy(txbuf[tx_cur], frame, len);
    uint32_t pad = len < 60 ? 60 : len;
    if (pad > len) memset(txbuf[tx_cur] + len, 0, pad - len);
    d->lo = (uint32_t)txbuf[tx_cur];
    d->hi = 0;
    d->opts2 = 0;
    d->opts1 = OWN | FS | LS | (tx_cur == NTX - 1 ? EOR : 0) | pad;
    tx_cur = (tx_cur + 1) % NTX;
    outb(io + 0x38, 0x40);                       /* poll the normal-priority queue */
    return true;
}

static int poll(void *buf, uint32_t max)
{
    volatile struct desc *d = &rx[rx_cur];
    uint32_t o = d->opts1;
    if (o & OWN) return 0;
    int got = 0;
    if ((o & FS) && (o & LS) && !(o & (1u << 21))) {      /* whole frame, no error summary */
        uint32_t n = (o & 0x3FFF);
        n = n > 4 ? n - 4 : 0;                            /* drop the CRC */
        if (n > max) n = max;
        memcpy(buf, rxbuf[rx_cur], n);
        got = (int)n;
    }
    d->opts2 = 0;
    d->opts1 = OWN | (rx_cur == NRX - 1 ? EOR : 0) | BUFSZ;
    rx_cur = (rx_cur + 1) % NRX;
    return got;
}

static bool link_up(void) { return inb(io + 0x6C) & 0x02; }

bool rtl8168_probe(struct netif *n)
{
    struct pci_dev *d = NULL;
    for (int i = 0; i < pci_count() && !d; i++) {
        struct pci_dev *x = pci_get(i);
        if ((x->vendor == 0x10EC && (x->device == 0x8168 || x->device == 0x8169 || x->device == 0x8161 ||
                                     x->device == 0x8136)) ||
            (x->vendor == 0x1186 && x->device == 0x4300) || (x->vendor == 0x1259 && x->device == 0xC107))
            d = x;
    }
    if (!d) return false;
    bool is_io = false;
    uint32_t base = 0;
    for (int b = 0; b < 6 && !is_io; b++) {
        base = pci_bar_addr(d, b, &is_io);
        if (!base) is_io = false;
    }
    if (!is_io || !base) return false;
    io = (uint16_t)base;
    pci_enable(d, false, true, true);

    outb(io + 0x37, 0x10);                       /* reset */
    for (int i = 0; i < 100000 && (inb(io + 0x37) & 0x10); i++) io_wait();
    for (int i = 0; i < 6; i++) n->mac[i] = inb(io + i);

    uint32_t page = pmm_alloc(), tpage = pmm_alloc();
    if (!page || !tpage) return false;
    rx = (volatile struct desc *)page;
    tx = (volatile struct desc *)tpage;
    memset((void *)page, 0, 4096);
    memset((void *)tpage, 0, 4096);
    for (int i = 0; i < NRX; i += 2) {
        uint32_t p = pmm_alloc();
        if (!p) return false;
        rxbuf[i] = (uint8_t *)p;
        rxbuf[i + 1] = (uint8_t *)(p + 2048);
    }
    for (int i = 0; i < NTX; i += 2) {
        uint32_t p = pmm_alloc();
        if (!p) return false;
        txbuf[i] = (uint8_t *)p;
        txbuf[i + 1] = (uint8_t *)(p + 2048);
    }
    for (int i = 0; i < NRX; i++) {
        rx[i].lo = (uint32_t)rxbuf[i];
        rx[i].hi = 0;
        rx[i].opts2 = 0;
        rx[i].opts1 = OWN | (i == NRX - 1 ? EOR : 0) | BUFSZ;
    }

    outb(io + 0x50, 0xC0);                       /* unlock the configuration registers */
    outw(io + 0xE0, (uint16_t)(inw(io + 0xE0) & ~0x60));   /* no VLAN or checksum offload */
    outw(io + 0xDA, 0x1FFF);                     /* largest frame we accept */
    outb(io + 0xEC, 0x3B);                       /* largest frame we send, in 128-byte units */
    outl(io + 0x20, tpage);                      /* transmit ring */
    outl(io + 0x24, 0);
    outl(io + 0xE4, page);                       /* receive ring */
    outl(io + 0xE8, 0);
    outw(io + 0x3C, 0x0000);                     /* no interrupts */
    outb(io + 0x37, 0x0C);                       /* receiver and transmitter on */
    outl(io + 0x44, 0x0000E70E);                 /* unlimited DMA bursts; our address, multicast, broadcast */
    outl(io + 0x40, 0x03000700);                 /* standard gap, unlimited DMA bursts */
    outb(io + 0x50, 0x00);                       /* lock again */
    rx_cur = tx_cur = 0;

    n->name = d->device == 0x8136 ? "Realtek RTL8101/8102" : d->device == 0x8169 ? "Realtek RTL8169" : "Realtek RTL8111/8168";
    n->send = send;
    n->poll = poll;
    n->link_up = link_up;
    return true;
}
