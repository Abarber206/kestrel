/* Kestrel OS - Realtek RTL8139 network card
 *
 * A very common card from the late 90s and 2000s (and one QEMU offers).
 * Received frames are written one after another into an 8 KiB ring in our
 * memory; frames to send go in one of four transmit buffers, used in turn.
 */
#include "net.h"

static uint16_t io;
#define RX_PHYS 0x40000u                 /* 8 KiB ring + 16 + room for a frame that wraps */
#define TX_PHYS 0x44000u                 /* four 2 KiB transmit buffers */
#define RX_LEN 8192u
static uint32_t rx_off;
static int tx_next;

static bool send(const void *frame, uint32_t len)
{
    if (len > 1792) return false;
    uint16_t tsd = (uint16_t)(0x10 + tx_next * 4);
    for (int i = 0; i < 100000; i++)                 /* wait until the card is done with this buffer */
        if (inl(io + tsd) & (1u << 13) || !(inl(io + tsd) & 0x1FFF)) break;
    memcpy((void *)(TX_PHYS + (uint32_t)tx_next * 2048), frame, len);
    outl(io + 0x20 + tx_next * 4, TX_PHYS + (uint32_t)tx_next * 2048);
    outl(io + tsd, len);                             /* clears OWN: the card sends it */
    tx_next = (tx_next + 1) % 4;
    return true;
}

static int poll(void *buf, uint32_t max)
{
    if (inb(io + 0x37) & 0x01) return 0;             /* buffer empty */
    uint8_t *ring = (uint8_t *)RX_PHYS;
    uint16_t status = (uint16_t)(ring[rx_off] | ring[rx_off + 1] << 8);
    uint16_t len = (uint16_t)(ring[rx_off + 2] | ring[rx_off + 3] << 8);   /* includes the CRC */
    int got = 0;
    if ((status & 1) && len >= 18 && len <= 1518 + 4) {
        uint32_t n = len - 4u;
        if (n > max) n = max;
        memcpy(buf, ring + rx_off + 4, n);           /* WRAP mode: frames never split */
        got = (int)n;
    } else if (!(status & 1)) {                      /* a bad frame: reset the receiver */
        outb(io + 0x37, 0x04);
        outb(io + 0x37, 0x0C);
        rx_off = 0;
        outw(io + 0x38, (uint16_t)(rx_off - 16));
        return 0;
    }
    rx_off = (rx_off + len + 4 + 3) & ~3u;
    if (rx_off >= RX_LEN) rx_off -= RX_LEN;
    outw(io + 0x38, (uint16_t)(rx_off - 16));        /* CAPR lags by 16 */
    outw(io + 0x3E, 0xFFFF);                          /* clear status bits */
    return got;
}

static bool link_up(void) { return !(inb(io + 0x58) & 0x04); }   /* media status: LINKB low = up */

bool rtl8139_probe(struct netif *n)
{
    struct pci_dev *d = NULL;
    for (int i = 0; i < pci_count(); i++) {
        struct pci_dev *x = pci_get(i);
        if (x->vendor == 0x10EC && x->device == 0x8139) { d = x; break; }
    }
    if (!d) return false;
    bool is_io;
    io = (uint16_t)pci_bar_addr(d, 0, &is_io);
    if (!is_io || !io) return false;
    pci_enable(d, false, true, true);

    outb(io + 0x52, 0x00);                           /* power on */
    outb(io + 0x37, 0x10);                           /* reset */
    for (int i = 0; i < 100000 && (inb(io + 0x37) & 0x10); i++) ;
    for (int i = 0; i < 6; i++) n->mac[i] = inb(io + i);
    memset((void *)RX_PHYS, 0, RX_LEN + 16 + 1536);
    outl(io + 0x30, RX_PHYS);                        /* RBSTART */
    outw(io + 0x3C, 0x0000);                         /* no interrupts */
    outl(io + 0x44, 0x0000008E);                     /* our address, multicast, broadcast; WRAP; 8K ring */
    outl(io + 0x40, 0x03000600);                     /* transmit: normal gap, 1024-byte DMA bursts */
    outb(io + 0x37, 0x0C);                           /* receiver and transmitter on */
    rx_off = 0;
    tx_next = 0;

    n->name = "Realtek RTL8139";
    n->send = send;
    n->poll = poll;
    n->link_up = link_up;
    return true;
}
