/* Kestrel OS - IDE/ATA disk driver (primary master, 28-bit LBA, PIO)
 * Used when the boot disk is an IDE disk, as in QEMU, v86 and older PCs. */
#include "kernel.h"

#define ATA_DATA    0x1F0
#define ATA_ERROR   0x1F1
#define ATA_COUNT   0x1F2
#define ATA_LBA0    0x1F3
#define ATA_LBA1    0x1F4
#define ATA_LBA2    0x1F5
#define ATA_DRIVE   0x1F6
#define ATA_CMD     0x1F7
#define ATA_CTRL    0x3F6

#define ST_ERR  0x01
#define ST_DRQ  0x08
#define ST_DF   0x20
#define ST_BSY  0x80

static uint32_t sectors;
static bool present;

static void delay400(void)
{
    for (int i = 0; i < 4; i++)
        (void)inb(ATA_CTRL);
}

/* Waits are timed by the clock, not by loop counts: on a slow disk (or in
 * the browser, where v86 fetches sectors over the network) a busy drive
 * can take a while. Interrupts stay on while we wait so the timer ticks. */
#define ATA_TIMEOUT_MS 10000

static bool wait_ready(void)
{
    uint32_t f = irq_save();
    sti();
    uint32_t start = timer_ms();
    bool ok = false;
    for (;;) {
        uint8_t s = inb(ATA_CMD);
        if (s == 0xFF) break;                  /* nothing on the bus */
        if (!(s & ST_BSY)) { ok = true; break; }
        if (timer_ms() - start > ATA_TIMEOUT_MS) break;
    }
    irq_restore(f);
    if (!(f & 0x200)) cli();
    return ok;
}

static bool wait_drq(void)
{
    uint32_t f = irq_save();
    sti();
    uint32_t start = timer_ms();
    bool ok = false;
    for (;;) {
        uint8_t s = inb(ATA_CMD);
        if (s & (ST_ERR | ST_DF)) break;
        if (!(s & ST_BSY) && (s & ST_DRQ)) { ok = true; break; }
        if (timer_ms() - start > ATA_TIMEOUT_MS) break;
    }
    irq_restore(f);
    if (!(f & 0x200)) cli();
    return ok;
}

bool ata_init(void)
{
    outb(ATA_CTRL, 0x02);              /* no interrupts: we poll */
    if (inb(ATA_CMD) == 0xFF)
        return false;
    outb(ATA_DRIVE, 0xA0);
    delay400();
    outb(ATA_COUNT, 0);
    outb(ATA_LBA0, 0);
    outb(ATA_LBA1, 0);
    outb(ATA_LBA2, 0);
    outb(ATA_CMD, 0xEC);               /* IDENTIFY */
    delay400();
    if (inb(ATA_CMD) == 0)
        return false;
    if (!wait_ready())
        return false;
    if (inb(ATA_LBA1) || inb(ATA_LBA2))
        return false;                  /* ATAPI or SATA signature: not for us */
    if (!wait_drq())
        return false;
    uint16_t id[256];
    __asm__ volatile ("rep insw" : : "D"(id), "c"(256), "d"(ATA_DATA) : "memory");
    sectors = id[60] | ((uint32_t)id[61] << 16);
    present = sectors != 0;
    klog("ata: primary master, %u sectors\n", sectors);
    return present;
}

uint32_t ata_sectors(void) { return sectors; }

static bool setup(uint32_t lba, uint32_t count, uint8_t cmd)
{
    if (!wait_ready())
        return false;
    outb(ATA_DRIVE, 0xE0 | ((lba >> 24) & 0x0F));
    delay400();
    outb(ATA_COUNT, (uint8_t)count);
    outb(ATA_LBA0, lba & 0xFF);
    outb(ATA_LBA1, (lba >> 8) & 0xFF);
    outb(ATA_LBA2, (lba >> 16) & 0xFF);
    outb(ATA_CMD, cmd);
    return true;
}

bool ata_read(uint32_t lba, uint32_t count, void *buf)
{
    uint8_t *p = buf;
    while (count) {
        uint32_t n = count > 128 ? 128 : count;
        if (!setup(lba, n, 0x20))
            return false;
        for (uint32_t i = 0; i < n; i++) {
            if (!wait_drq())
                return false;
            __asm__ volatile ("rep insw" : "+D"(p) : "c"(256), "d"(ATA_DATA) : "memory");
        }
        lba += n;
        count -= n;
    }
    return true;
}

bool ata_write(uint32_t lba, uint32_t count, const void *buf)
{
    const uint8_t *p = buf;
    while (count) {
        uint32_t n = count > 128 ? 128 : count;
        if (!setup(lba, n, 0x30))
            return false;
        for (uint32_t i = 0; i < n; i++) {
            if (!wait_drq())
                return false;
            __asm__ volatile ("rep outsw" : "+S"(p) : "c"(256), "d"(ATA_DATA) : "memory");
        }
        lba += n;
        count -= n;
    }
    if (!wait_ready())
        return false;
    outb(ATA_CMD, 0xE7);               /* flush the drive's cache */
    return wait_ready();
}
