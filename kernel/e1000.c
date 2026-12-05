/* Kestrel OS - Intel PRO/1000 (e1000 family) network cards
 *
 * Intel's gigabit Ethernet: the 8254x cards, QEMU's default card, and the
 * later chips on many motherboards (82574, I217/I218/I219, I210/I211) that
 * still understand the same "legacy" descriptor rings. The card reads frames
 * to send from one ring of descriptors and writes received frames into
 * buffers listed in another; we just move the head and tail pointers.
 */
#include "net.h"

static volatile uint8_t *regs;
#define R(o) (*(volatile uint32_t *)(regs + (o)))

#define CTRL 0x0000
#define STATUS 0x0008
#define EERD 0x0014
#define CTRL_EXT 0x0018
#define IMC 0x00D8
#define RCTL 0x0100
#define TCTL 0x0400
#define TIPG 0x0410
#define RDBAL 0x2800
#define RDBAH 0x2804
#define RDLEN 0x2808
#define RDH 0x2810
#define RDT 0x2818
#define RXDCTL 0x2828
#define TDBAL 0x3800
#define TDBAH 0x3804
#define TDLEN 0x3808
#define TDH 0x3810
#define TDT 0x3818
#define TXDCTL 0x3828
#define MTA 0x5200
#define RAL 0x5400
#define RAH 0x5404

#define NRX 32
#define NTX 16

struct rxd { uint64_t addr; uint16_t len, csum; uint8_t status, errors; uint16_t special; } __attribute__((packed));
struct txd { uint64_t addr; uint16_t len; uint8_t cso, cmd, status, css; uint16_t special; } __attribute__((packed));

static struct rxd *rx;
static struct txd *tx;
static uint8_t *rxbuf[NRX], *txbuf[NTX];
static uint32_t rx_cur, tx_cur;

static void udelay(int n) { while (n--) io_wait(); }

static bool send(const void *frame, uint32_t len)
{
    if (len > 1518) return false;
    struct txd *d = &tx[tx_cur];
    for (int i = 0; i < 100000 && d->cmd && !(d->status & 1); i++) udelay(1);   /* wait for the slot */
    memcpy(txbuf[tx_cur], frame, len);
    d->addr = (uint32_t)txbuf[tx_cur];
    d->len = (uint16_t)len;
    d->cso = 0;
    d->status = 0;
    d->css = 0;
    d->special = 0;
    d->cmd = 0x01 | 0x02 | 0x08;                 /* end of packet, insert CRC, report status */
    tx_cur = (tx_cur + 1) % NTX;
    R(TDT) = tx_cur;
    return true;
}

static int poll(void *buf, uint32_t max)
{
    struct rxd *d = &rx[rx_cur];
    if (!(d->status & 1)) return 0;              /* not done yet */
    int got = 0;
    if ((d->status & 2) && !d->errors) {         /* a whole frame, no errors */
        uint32_t n = d->len;
        if (n > max) n = max;
        memcpy(buf, rxbuf[rx_cur], n);
        got = (int)n;
    }
    d->status = 0;
    uint32_t done = rx_cur;
    rx_cur = (rx_cur + 1) % NRX;
    R(RDT) = done;                               /* give the buffer back */
    return got;
}

static bool link_up(void) { return R(STATUS) & 2; }

static bool is_igb(uint16_t id)
{
    static const uint16_t ids[] = { 0x10A7, 0x10A9, 0x10C9, 0x10E6, 0x10E7, 0x10E8, 0x1521, 0x1522, 0x1523,
                                    0x1524, 0x1533, 0x1536, 0x1537, 0x1538, 0x1539, 0x157B, 0x157C, 0 };
    for (int i = 0; ids[i]; i++) if (ids[i] == id) return true;
    return false;
}

static uint16_t eeprom_word(int addr, bool new_style)
{
    R(EERD) = new_style ? (uint32_t)addr << 2 | 1 : (uint32_t)addr << 8 | 1;
    for (int i = 0; i < 20000; i++) {
        uint32_t v = R(EERD);
        if (v & (new_style ? 2u : 0x10u)) return (uint16_t)(v >> 16);
        udelay(1);
    }
    return 0;
}

/* chips that speak the e1000 language (8254x, 8257x/ICH, I217-I219, and the igb family) */
static bool supported(uint16_t id)
{
    static const uint16_t ten_gig[] = { 0x10B6, 0x10C6, 0x10C7, 0x10C8, 0x10DB, 0x10DD, 0x10E1, 0x10EC, 0x10F1, 0x10F4, 0 };
    static const uint16_t ranges[][2] = {
        { 0x1000, 0x107C }, { 0x108A, 0x108A }, { 0x1096, 0x10F6 }, { 0x1501, 0x1503 }, { 0x150C, 0x150C },
        { 0x153A, 0x153B }, { 0x1559, 0x155A }, { 0x156F, 0x1570 }, { 0x15A0, 0x15A3 }, { 0x15B7, 0x15BE },
        { 0x15D6, 0x15E3 }, { 0x15F4, 0x15FC }, { 0x0D4C, 0x0D55 }, { 0x0DC5, 0x0DC8 }, { 0x1A1C, 0x1A1F },
        { 0x550A, 0x5511 }, { 0x57A0, 0x57BA }, { 0, 0 },
    };
    if (is_igb(id)) return true;
    for (int i = 0; ten_gig[i]; i++) if (ten_gig[i] == id) return false;
    for (int i = 0; ranges[i][0]; i++) if (id >= ranges[i][0] && id <= ranges[i][1]) return true;
    return false;
}

bool e1000_probe(struct netif *n)
{
    struct pci_dev *d = NULL;
    for (int i = 0; i < pci_count() && !d; i++) {
        struct pci_dev *x = pci_get(i);
        if (x->vendor == 0x8086 && x->cls == 0x02 && supported(x->device))
            d = x;
    }
    if (!d) return false;
    bool io;
    uint32_t phys = pci_bar_addr(d, 0, &io);
    if (io || !phys) return false;
    pci_enable(d, true, false, true);
    regs = vmm_map_mmio(phys, 128 * 1024);
    if (!regs) return false;
    bool igb = is_igb(d->device);

    R(IMC) = 0xFFFFFFFF;                         /* no interrupts: we poll */
    R(CTRL) = R(CTRL) | (1u << 26);              /* reset */
    udelay(5000);
    for (int i = 0; i < 10000 && (R(CTRL) & (1u << 26)); i++) udelay(1);
    R(IMC) = 0xFFFFFFFF;
    R(CTRL_EXT) = R(CTRL_EXT) | (1u << 28);      /* "driver loaded": tells firmware we're in charge */
    uint32_t ctrl = R(CTRL);
    ctrl |= (1u << 6) | (1u << 5);               /* set link up, auto speed */
    ctrl &= ~((1u << 3) | (1u << 31) | (1u << 7) | (1u << 30));   /* no link reset, PHY reset, invert, VLAN */
    R(CTRL) = ctrl;

    uint32_t lo = R(RAL), hi = R(RAH);
    if (hi & (1u << 31)) {
        for (int i = 0; i < 4; i++) n->mac[i] = (uint8_t)(lo >> (i * 8));
        n->mac[4] = (uint8_t)hi;
        n->mac[5] = (uint8_t)(hi >> 8);
    } else {                                     /* older cards: read it from the EEPROM */
        uint16_t id = d->device;
        bool new_style = !(id <= 0x1012 || (id >= 0x1015 && id <= 0x1017) || (id >= 0x1026 && id <= 0x1028) ||
                           (id >= 0x1079 && id <= 0x107B) || id == 0x108A || id == 0x1099 || id == 0x10B5);
        for (int i = 0; i < 3; i++) {
            uint16_t w = eeprom_word(i, new_style);
            n->mac[i * 2] = (uint8_t)w;
            n->mac[i * 2 + 1] = (uint8_t)(w >> 8);
        }
        R(RAL) = (uint32_t)n->mac[0] | (uint32_t)n->mac[1] << 8 | (uint32_t)n->mac[2] << 16 | (uint32_t)n->mac[3] << 24;
        R(RAH) = (uint32_t)n->mac[4] | (uint32_t)n->mac[5] << 8 | (1u << 31);
    }
    for (int i = 0; i < 128; i++) R(MTA + i * 4) = 0;

    /* receive ring */
    uint32_t page = pmm_alloc();
    if (!page) return false;
    rx = (struct rxd *)page;
    memset(rx, 0, 4096);
    for (int i = 0; i < NRX; i += 2) {
        uint32_t p = pmm_alloc();
        if (!p) return false;
        rxbuf[i] = (uint8_t *)p;
        rxbuf[i + 1] = (uint8_t *)(p + 2048);
    }
    for (int i = 0; i < NRX; i++) rx[i].addr = (uint32_t)rxbuf[i];
    R(RDBAL) = page;
    R(RDBAH) = 0;
    R(RDLEN) = NRX * sizeof(struct rxd);
    R(RDH) = 0;
    R(RDT) = NRX - 1;
    rx_cur = 0;
    if (igb) R(RXDCTL) = R(RXDCTL) | (1u << 25);      /* newer chips: switch the queue on */
    /* on, broadcasts, 2 KiB buffers, strip the CRC */
    R(RCTL) = (1u << 1) | (1u << 15) | (1u << 26);

    /* transmit ring */
    page = pmm_alloc();
    if (!page) return false;
    tx = (struct txd *)page;
    memset(tx, 0, 4096);
    for (int i = 0; i < NTX; i += 2) {
        uint32_t p = pmm_alloc();
        if (!p) return false;
        txbuf[i] = (uint8_t *)p;
        txbuf[i + 1] = (uint8_t *)(p + 2048);
    }
    R(TDBAL) = page;
    R(TDBAH) = 0;
    R(TDLEN) = NTX * sizeof(struct txd);
    R(TDH) = 0;
    R(TDT) = 0;
    tx_cur = 0;
    if (igb) R(TXDCTL) = R(TXDCTL) | (1u << 25);
    R(TIPG) = 0x0060200A;
    R(TCTL) = (1u << 1) | (1u << 3) | (0x0Fu << 4) | (0x40u << 12);   /* on, pad short frames */

    n->name = d->device == 0x100E ? "Intel PRO/1000 (82540EM)" :
              d->device == 0x10D3 ? "Intel 82574L" : igb ? "Intel I210/I211 family" : "Intel PRO/1000 family";
    n->send = send;
    n->poll = poll;
    n->link_up = link_up;
    return true;
}
