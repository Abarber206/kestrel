/* Kestrel OS - Realtek RTL8111/8168 (and RTL8169, RTL8101) network cards
 *
 * The Ethernet chip on a huge number of desktop motherboards ("Realtek PCIe GbE
 * Family Controller" in Windows). Like the Intel cards it uses rings of
 * descriptors: each one points at a buffer and has an OWN bit saying whether
 * the card or the computer holds it.
 *
 * The family has had dozens of revisions since 2004, told apart by the XID bits
 * of the TxConfig register. The newer ones (8111G and later, most boards since
 * about 2013) need more than the old ones:
 *  - Windows and the BIOS often leave the chip in "out of band" mode, where the
 *    chip's own microcontroller handles the network for wake-on-LAN. Received
 *    frames then go to it instead of to our memory, even though the link is up.
 *    We take the chip back and make its internal FIFOs ready.
 *  - Their receiver starts "gated" (MISC bit 19) and stays deaf until ungated.
 *  - RxConfig bits 13-15 mean different things on old and new chips.
 *
 * No emulator offers this chip, so this was written from the chips' register
 * descriptions; `net card` prints what the chip reports, to help on a real PC. */
#include "net.h"

static uint16_t io;
static struct pci_dev *pdev;
static uint32_t xid;                           /* chip revision, from TxConfig */
static bool newer;                             /* 8111G or later */
#define NRX 256                                 /* one 4 KB page of descriptors */
#define NTX 16
#define BUFSZ 2048

struct desc { uint32_t opts1, opts2, lo, hi; };
static volatile struct desc *rx, *tx;
static uint8_t *rxbuf[NRX], *txbuf[NTX];
static uint32_t rx_cur, tx_cur;
static uint32_t n_rx, n_tx, n_rx_err, n_tx_busy, n_restarts;
static uint16_t isr_seen;
static uint32_t last_rx_ms, ring_page, tx_page;
static uint8_t mac[6];
static void hw_start(void);

#define OWN (1u << 31)
#define EOR (1u << 30)
#define FS (1u << 29)
#define LS (1u << 28)

/* registers */
enum {
    R_TXDESC = 0x20, R_CMD = 0x37, R_TPPOLL = 0x38, R_IMR = 0x3C, R_ISR = 0x3E,
    R_TXCFG = 0x40, R_RXCFG = 0x44, R_CFG9346 = 0x50, R_CONFIG2 = 0x53, R_CONFIG5 = 0x56,
    R_PHYSTATUS = 0x6C, R_ERIDR = 0x70, R_ERIAR = 0x74, R_OCP = 0xB0, R_MCU = 0xD3,
    R_RMS = 0xDA, R_CPCMD = 0xE0, R_INTRMIT = 0xE2, R_RXDESC = 0xE4, R_MTPS = 0xEC, R_MISC = 0xF0,
};
#define MCU_NOW_IS_OOB (1u << 7)
#define MCU_RXTX_EMPTY (3u << 4)
#define MISC_RXDV_GATED (1u << 19)
#define TXCFG_EMPTY (1u << 11)

/* this runs during boot, before interrupts are on, so no sleep_ms: count I/O waits
 * (each one is a bus cycle of about a microsecond) */
static void delay_ms(int ms)
{
    for (int i = 0; i < ms * 1000; i++) io_wait();
}

static bool wait_until(bool (*cond)(void), int ms)
{
    for (int i = 0; i < ms * 10; i++) {
        if (cond()) return true;
        for (int k = 0; k < 100; k++) io_wait();    /* about 100 us */
    }
    return cond();
}

/* the chip's internal registers ("MAC OCP"), 16 bits each, reached through one window */
static uint16_t ocp_read(uint16_t reg)
{
    outl(io + R_OCP, (uint32_t)reg << 15);
    return (uint16_t)inl(io + R_OCP);
}
static void ocp_write(uint16_t reg, uint16_t v)
{
    outl(io + R_OCP, 0x80000000u | (uint32_t)reg << 15 | v);
}

/* extended registers ("ERI"), 32 bits each */
static bool eri_idle(void) { return !(inl(io + R_ERIAR) & 0x80000000u); }
static bool eri_ready(void) { return inl(io + R_ERIAR) & 0x80000000u; }
static uint32_t eri_read(uint16_t addr)
{
    outl(io + R_ERIAR, 0x0000F000u | addr);           /* read, all four bytes */
    wait_until(eri_ready, 2);
    return inl(io + R_ERIDR);
}
static void eri_write_mask(uint16_t addr, uint32_t bytes, uint32_t v)   /* bytes: which of the 4 to write */
{
    outl(io + R_ERIDR, v);
    outl(io + R_ERIAR, 0x80000000u | (bytes & 15) << 12 | addr);
    wait_until(eri_idle, 2);
}
static void eri_write(uint16_t addr, uint32_t v) { eri_write_mask(addr, 15, v); }

static bool txcfg_empty(void) { return inl(io + R_TXCFG) & TXCFG_EMPTY; }
static bool rxtx_empty(void) { return (inb(io + R_MCU) & MCU_RXTX_EMPTY) == MCU_RXTX_EMPTY; }
static bool fifo_ready(void) { return ocp_read(0xE00E) & (1u << 13); }
static bool reset_done(void) { return !(inb(io + R_CMD) & 0x10); }

/* 8111G and later: take the chip back from its microcontroller (wake-on-LAN mode)
 * and wait for the FIFO it shares between the two to be ready */
static void leave_oob_mode(void)
{
    outl(io + R_MISC, inl(io + R_MISC) | MISC_RXDV_GATED);   /* stop receiving while we switch */
    wait_until(txcfg_empty, 50);
    wait_until(rxtx_empty, 50);
    outb(io + R_CMD, inb(io + R_CMD) & ~0x0C);              /* transmitter and receiver off */
    delay_ms(2);
    outb(io + R_MCU, inb(io + R_MCU) & ~MCU_NOW_IS_OOB);
    ocp_write(0xE8DE, ocp_read(0xE8DE) & ~(1u << 14));
    wait_until(fifo_ready, 50);
    ocp_write(0xE8DE, ocp_read(0xE8DE) | (1u << 15));
    wait_until(fifo_ready, 50);
}

/* PCI power management: a card that Windows put to sleep (D3) answers but does nothing */
static void power_on(struct pci_dev *d)
{
    if (!(pci_read16(d, 0x06) & 0x10)) return;              /* no capability list */
    uint8_t cap = (uint8_t)(pci_read(d, 0x34) & 0xFC);
    for (int guard = 0; cap && guard < 48; guard++) {
        uint32_t hdr = pci_read(d, cap);
        if ((hdr & 0xFF) == 0x01) {                          /* power management */
            uint16_t pmcsr = pci_read16(d, (uint8_t)(cap + 4));
            if (pmcsr & 3) {
                /* waking from D3 can reset the card, addresses included: put them back */
                uint32_t saved[6], cmd = pci_read(d, 0x04);
                for (int b = 0; b < 6; b++) saved[b] = pci_read(d, (uint8_t)(0x10 + b * 4));
                pci_write16(d, (uint8_t)(cap + 4), (uint16_t)(pmcsr & ~3u));
                delay_ms(20);
                for (int b = 0; b < 6; b++)
                    if (pci_read(d, (uint8_t)(0x10 + b * 4)) != saved[b]) pci_write(d, (uint8_t)(0x10 + b * 4), saved[b]);
                pci_write16(d, 0x04, (uint16_t)cmd);
                klog("rtl8168: woke the card from power state D%u\n", pmcsr & 3);
            }
            return;
        }
        cap = (uint8_t)((hdr >> 8) & 0xFC);
    }
}

static bool link_up(void) { return inb(io + R_PHYSTATUS) & 0x02; }

static bool send(const void *frame, uint32_t len)
{
    if (len > 1518) return false;
    volatile struct desc *d = &tx[tx_cur];
    for (int i = 0; i < 100000 && (d->opts1 & OWN); i++) io_wait();
    if (d->opts1 & OWN) { n_tx_busy++; return false; }
    memcpy(txbuf[tx_cur], frame, len);
    uint32_t pad = len < 60 ? 60 : len;                     /* some revisions don't pad short frames */
    if (pad > len) memset(txbuf[tx_cur] + len, 0, pad - len);
    d->lo = (uint32_t)txbuf[tx_cur];
    d->hi = 0;
    d->opts2 = 0;
    __asm__ volatile ("" ::: "memory");
    d->opts1 = OWN | FS | LS | (tx_cur == NTX - 1 ? EOR : 0) | pad;
    tx_cur = (tx_cur + 1) % NTX;
    outb(io + R_TPPOLL, 0x40);                               /* poll the normal-priority queue */
    n_tx++;
    return true;
}

static int poll(void *buf, uint32_t max)
{
    /* no interrupts are used, but some revisions stall until their status bits are acknowledged */
    uint16_t isr = inw(io + R_ISR);
    if (isr && isr != 0xFFFF) { isr_seen |= isr; outw(io + R_ISR, isr); }
    volatile struct desc *d = &rx[rx_cur];
    uint32_t o = d->opts1;
    if (o & OWN) {
        /* Watchdog: on a real 8111H the receiver was seen to stop for good after one
         * lap of the ring, with no error reported. A home network is never quiet for
         * long (broadcasts arrive every second or so), so after 3 s of silence with
         * the cable in, start the chip again. */
        uint32_t now = timer_ms();
        if (now - last_rx_ms > 3000 && link_up()) {
            n_restarts++;
            hw_start();
            last_rx_ms = now;
        }
        return 0;
    }
    last_rx_ms = timer_ms();
    int got = 0;
    if ((o & FS) && (o & LS) && !(o & (1u << 21))) {      /* whole frame, no error summary */
        uint32_t n = (o & 0x3FFF);
        n = n > 4 ? n - 4 : 0;                            /* drop the CRC */
        if (n > max) n = max;
        memcpy(buf, rxbuf[rx_cur], n);
        got = (int)n;
        n_rx++;
    } else {
        n_rx_err++;
    }
    d->opts2 = 0;
    d->lo = (uint32_t)rxbuf[rx_cur];
    d->hi = 0;
    __asm__ volatile ("" ::: "memory");
    d->opts1 = OWN | (rx_cur == NRX - 1 ? EOR : 0) | BUFSZ;
    rx_cur = (rx_cur + 1) % NRX;
    return got;
}

static const char *family(void)
{
    uint32_t x = xid & 0x7CF;
    if (x == 0x541 || x == 0x540 || x == 0x548) return "8111H";
    if ((x & 0x7C0) == 0x4C0) return "8111G";
    if ((x & 0x7C0) == 0x500) return "8111EP";
    if ((x & 0x7C0) == 0x540) return "8111FP/H";
    if (x == 0x488) return "8411";
    if ((x & 0x7C8) == 0x480) return "8111F";
    if (x == 0x2C8) return "8111E-VL";
    if ((x & 0x7C0) == 0x2C0) return "8111E";
    if ((x & 0x7C0) == 0x280) return "8111D";
    if ((x & 0x7C0) == 0x3C0 || (x & 0x7C0) == 0x340) return "8111C";
    if ((x & 0x7C0) == 0x380 || (x & 0x7C0) == 0x300) return "8111B";
    if (x < 0x100) return "8169";
    return "newer/unknown";
}

/* `net card`: what the chip says, for working out problems on a real PC */
static void details(void)
{
    kprintf("Chip:     RTL%s (XID %03x), PCI %02x:%02x.%x, I/O port %04x\n", family(), xid, pdev->bus, pdev->dev, pdev->fn, io);
    kprintf("Status:   cmd %02x  phy %02x  isr seen %04x  mcu %02x  misc %08x\n",
            inb(io + R_CMD), inb(io + R_PHYSTATUS), isr_seen, inb(io + R_MCU), inl(io + R_MISC));
    kprintf("Config:   rx %08x  tx %08x  c+ %04x\n", inl(io + R_RXCFG), inl(io + R_TXCFG), inw(io + R_CPCMD));
    kprintf("Rings:    rx %u/%u (head %s), tx %u/%u\n", rx_cur, NRX, (rx[rx_cur].opts1 & OWN) ? "waiting" : "has data",
            tx_cur, NTX);
    kprintf("Frames:   %u received, %u bad, %u sent, %u send timeouts\n", n_rx, n_rx_err, n_tx, n_tx_busy);
    kprintf("Restarts: %u (receiver went quiet)   missed by the chip: %u\n", n_restarts, inl(io + 0x4C) & 0xFFFFFF);
    kprintf("Address:  chip says %02x:%02x:%02x:%02x:%02x:%02x\n", inb(io), inb(io + 1), inb(io + 2), inb(io + 3), inb(io + 4), inb(io + 5));
}

/* reset the chip and set everything up: at start, and again if the receiver stalls */
static void hw_start(void)
{
    if (newer) leave_oob_mode();
    outb(io + R_CMD, 0x10);                                  /* reset */
    wait_until(reset_done, 100);

    outb(io + R_CFG9346, 0xC0);                              /* unlock the configuration registers */
    outl(io + 4, (uint32_t)mac[4] | (uint32_t)mac[5] << 8);  /* our address, high part first */
    outl(io + 0, (uint32_t)mac[0] | (uint32_t)mac[1] << 8 | (uint32_t)mac[2] << 16 | (uint32_t)mac[3] << 24);
    memset((void *)ring_page, 0, 4096);
    memset((void *)tx_page, 0, 4096);
    for (int i = 0; i < NRX; i++) {
        rx[i].lo = (uint32_t)rxbuf[i];
        rx[i].hi = 0;
        rx[i].opts2 = 0;
        rx[i].opts1 = OWN | (i == NRX - 1 ? EOR : 0) | BUFSZ;
    }
    rx_cur = tx_cur = 0;
    outb(io + R_CONFIG2, inb(io + R_CONFIG2) & ~0x80);       /* no clock-request power saving */
    outb(io + R_CONFIG5, inb(io + R_CONFIG5) & ~0x01);       /* no ASPM power saving: we poll */
    outw(io + R_CPCMD, (uint16_t)(inw(io + R_CPCMD) & ~0x60));   /* no VLAN or checksum offload */
    outw(io + R_INTRMIT, 0);
    outw(io + R_RMS, 0x1FFF);                                /* largest frame we accept */
    outb(io + R_MTPS, 0x3B);                                 /* largest frame we send, in 128-byte units */
    outl(io + R_TXDESC + 4, 0);                              /* ring addresses: high half first */
    outl(io + R_TXDESC, tx_page);
    outl(io + R_RXDESC + 4, 0);
    outl(io + R_RXDESC, ring_page);
    if (newer) {
        /* the chip's internal FIFO sizes (static and dynamic, receive and transmit)
         * and flow-control thresholds, as the 8111G/H are set up by other systems:
         * after a reset they may not be */
        eri_write(0xC8, 0x00080002);
        eri_write(0xE8, 0x00100006);
        eri_write_mask(0xCC, 1, 0x38);
        eri_write_mask(0xD0, 1, 0x48);
        uint32_t f = eri_read(0xDC);                         /* restart the packet filter */
        eri_write(0xDC, f & ~1u);
        eri_write(0xDC, f | 1u);
        outl(io + R_MISC, inl(io + R_MISC) & ~MISC_RXDV_GATED);   /* let the receiver hear */
    }
    outl(io + 0x08, 0xFFFFFFFF);                             /* hear every multicast group */
    outl(io + 0x0C, 0xFFFFFFFF);
    outb(io + R_CFG9346, 0x00);                              /* lock again */

    outw(io + R_IMR, 0x0000);                                /* no interrupts */
    outw(io + R_ISR, 0xFFFF);
    outb(io + R_CMD, 0x0C);                                  /* receiver and transmitter on */

    /* receive: unlimited DMA bursts; the top bits are the old FIFO threshold on early
     * chips, other features on later ones */
    uint32_t rxcfg;
    if (newer) rxcfg = 0xCF00;                               /* 128-byte fetch, multi-descriptor, early-off */
    else if (xid == 0x2C8 || (xid & 0xFF8) == 0x480 || xid == 0x488) rxcfg = 0xC700;
    else if ((xid & 0x7C0) == 0x280 || (xid & 0x7C0) == 0x2C0) rxcfg = 0x8700;
    else rxcfg = 0xE700;
    /* accept every address (bit 0), broadcast, multicast and ours: if the chip's own
     * address filter misbehaves, a router's reply sent straight to us would be lost.
     * net.c filters by MAC itself. */
    outl(io + R_RXCFG, rxcfg | 0x0F);
    /* transmit: standard gap, unlimited DMA bursts (and automatic FIFO on the E-VL and later) */
    bool auto_fifo = newer || xid == 0x2C8 || (xid & 0xFF8) == 0x480 || xid == 0x488;
    outl(io + R_TXCFG, 0x03000700 | (auto_fifo ? 0x80 : 0));
}

bool rtl8168_probe(struct netif *n)
{
    struct pci_dev *d = NULL;
    for (int i = 0; i < pci_count() && !d; i++) {
        struct pci_dev *x = pci_get(i);
        if ((x->vendor == 0x10EC && (x->device == 0x8168 || x->device == 0x8169 || x->device == 0x8161 ||
                                     x->device == 0x8136 || x->device == 0x8167)) ||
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
    pdev = d;
    power_on(d);
    pci_enable(d, false, true, true);

    xid = (inl(io + R_TXCFG) >> 20) & 0xFCF;
    newer = (xid & 0x7C0) >= 0x4C0 && (xid & 0x7C0) <= 0x5C0;     /* 8111G, H, EP, FP */
    /* the address: read it once (a reset reloads it from the chip's own memory) */
    if (newer) leave_oob_mode();
    outb(io + R_CMD, 0x10);
    wait_until(reset_done, 100);
    for (int i = 0; i < 6; i++) mac[i] = inb(io + i);
    bool blank = true;
    for (int i = 0; i < 6; i++) if (mac[i] != 0 && mac[i] != 0xFF) blank = false;
    if (blank) {
        /* no address in the chip: make up a "locally administered" one */
        uint32_t r = timer_ms() * 2654435761u ^ (uint32_t)io;
        uint8_t m[6] = { 0x02, 0x4B, (uint8_t)(r >> 24), (uint8_t)(r >> 16), (uint8_t)(r >> 8), (uint8_t)r };
        memcpy(mac, m, 6);
    }
    memcpy(n->mac, mac, 6);

    ring_page = pmm_alloc();
    tx_page = pmm_alloc();
    if (!ring_page || !tx_page) return false;
    rx = (volatile struct desc *)ring_page;
    tx = (volatile struct desc *)tx_page;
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
    hw_start();
    last_rx_ms = timer_ms();

    static char name[48];
    if (d->device == 0x8136) ksnprintf(name, sizeof name, "Realtek RTL8101/8102");
    else ksnprintf(name, sizeof name, "Realtek RTL%s (XID %03x)", family(), xid);
    n->name = name;
    n->send = send;
    n->poll = poll;
    n->link_up = link_up;
    n->details = details;
    return true;
}
