/* Kestrel OS - the PCI bus
 * Finds every device through configuration mechanism #1 (ports 0xCF8/0xCFC),
 * which every PC since the mid-90s has. Drivers look devices up by class or
 * by vendor and device id. */
#include "kernel.h"

#define MAXDEV 64
static struct pci_dev devs[MAXDEV];
static int ndev;

static uint32_t cfg_read(uint8_t bus, uint8_t dev, uint8_t fn, uint8_t off)
{
    outl(0xCF8, 0x80000000u | (uint32_t)bus << 16 | (uint32_t)dev << 11 | (uint32_t)fn << 8 | (off & 0xFC));
    return inl(0xCFC);
}

static void cfg_write(uint8_t bus, uint8_t dev, uint8_t fn, uint8_t off, uint32_t v)
{
    outl(0xCF8, 0x80000000u | (uint32_t)bus << 16 | (uint32_t)dev << 11 | (uint32_t)fn << 8 | (off & 0xFC));
    outl(0xCFC, v);
}

uint32_t pci_read(struct pci_dev *d, uint8_t off) { return cfg_read(d->bus, d->dev, d->fn, off); }
void pci_write(struct pci_dev *d, uint8_t off, uint32_t v) { cfg_write(d->bus, d->dev, d->fn, off, v); }

uint16_t pci_read16(struct pci_dev *d, uint8_t off)
{
    return (uint16_t)(pci_read(d, off) >> ((off & 2) * 8));
}

void pci_write16(struct pci_dev *d, uint8_t off, uint16_t v)
{
    uint32_t old = pci_read(d, off);
    int sh = (off & 2) * 8;
    old = (old & ~(0xFFFFu << sh)) | (uint32_t)v << sh;
    pci_write(d, off, old);
}

void pci_enable(struct pci_dev *d, bool mmio, bool io, bool master)
{
    uint16_t cmd = pci_read16(d, 0x04);
    if (io) cmd |= 1;
    if (mmio) cmd |= 2;
    if (master) cmd |= 4;
    cmd &= (uint16_t)~0x400u;              /* allow interrupts */
    pci_write16(d, 0x04, cmd);
}

uint32_t pci_bar_addr(struct pci_dev *d, int i, bool *is_io)
{
    uint32_t b = d->bar[i];
    *is_io = b & 1;
    return (b & 1) ? (b & ~3u) : (b & ~15u);
}

static void add(uint8_t bus, uint8_t dev, uint8_t fn)
{
    uint32_t id = cfg_read(bus, dev, fn, 0);
    if ((id & 0xFFFF) == 0xFFFF || ndev >= MAXDEV)
        return;
    struct pci_dev *d = &devs[ndev++];
    d->bus = bus; d->dev = dev; d->fn = fn;
    d->vendor = (uint16_t)id;
    d->device = (uint16_t)(id >> 16);
    uint32_t cc = cfg_read(bus, dev, fn, 8);
    d->cls = (uint8_t)(cc >> 24);
    d->subcls = (uint8_t)(cc >> 16);
    d->progif = (uint8_t)(cc >> 8);
    uint32_t hdr = cfg_read(bus, dev, fn, 0x0C) >> 16 & 0x7F;
    if (hdr == 0)
        for (int i = 0; i < 6; i++) d->bar[i] = cfg_read(bus, dev, fn, (uint8_t)(0x10 + i * 4));
    d->irq = (uint8_t)cfg_read(bus, dev, fn, 0x3C);
}

void pci_init(void)
{
    outl(0xCF8, 0x80000000u);
    if (inl(0xCF8) != 0x80000000u) {           /* no configuration mechanism #1 */
        klog("pci: not found\n");
        return;
    }
    for (int bus = 0; bus < 256; bus++) {
        for (int dev = 0; dev < 32; dev++) {
            uint32_t id = cfg_read((uint8_t)bus, (uint8_t)dev, 0, 0);
            if ((id & 0xFFFF) == 0xFFFF)
                continue;
            add((uint8_t)bus, (uint8_t)dev, 0);
            uint32_t hdr = cfg_read((uint8_t)bus, (uint8_t)dev, 0, 0x0C) >> 16;
            if (hdr & 0x80)
                for (int fn = 1; fn < 8; fn++) add((uint8_t)bus, (uint8_t)dev, (uint8_t)fn);
        }
    }
    for (int i = 0; i < ndev; i++)
        klog("pci: %02x:%02x.%d %04x:%04x class %02x.%02x irq %d\n", devs[i].bus, devs[i].dev, devs[i].fn,
             devs[i].vendor, devs[i].device, devs[i].cls, devs[i].subcls, devs[i].irq);
}

int pci_count(void) { return ndev; }
struct pci_dev *pci_get(int i) { return (i >= 0 && i < ndev) ? &devs[i] : NULL; }

struct pci_dev *pci_find_class(uint8_t cls, uint8_t subcls, int nth)
{
    for (int i = 0; i < ndev; i++)
        if (devs[i].cls == cls && devs[i].subcls == subcls && nth-- == 0)
            return &devs[i];
    return NULL;
}

const char *pci_class_name(uint8_t cls, uint8_t sub)
{
    switch (cls) {
    case 0x01:
        switch (sub) {
        case 0x01: return "IDE controller";
        case 0x06: return "SATA controller";
        case 0x08: return "NVMe controller";
        default: return "storage controller";
        }
    case 0x02: return sub == 0x80 ? "network controller" : "Ethernet controller";
    case 0x03: return "display adapter";
    case 0x04: return sub == 0x03 ? "HD Audio controller" : sub == 0x01 ? "sound card" : "multimedia device";
    case 0x05: return "memory controller";
    case 0x06:
        switch (sub) {
        case 0x00: return "host bridge";
        case 0x01: return "ISA bridge";
        case 0x04: return "PCI bridge";
        default: return "bridge";
        }
    case 0x07: return "communication controller";
    case 0x08: return "system device";
    case 0x09: return "input device";
    case 0x0C:
        switch (sub) {
        case 0x03: return "USB controller";
        case 0x05: return "SMBus controller";
        default: return "serial bus controller";
        }
    case 0x0D: return "wireless controller";
    default: return "device";
    }
}
