/* Kestrel OS - access to the boot disk
 *
 * Two ways in:
 *   - the ATA driver, when the boot disk is the IDE primary master
 *     (QEMU, v86, older PCs). Fast.
 *   - the BIOS (INT 13h extensions), for anything else: USB sticks,
 *     AHCI/SATA disks, NVMe on real PCs. The BIOS already knows how to
 *     talk to the disk we booted from.
 *
 * Safety: Kestrel only ever touches the disk it booted from. The ATA
 * path is used only if its first sectors are byte-for-byte identical to
 * what the BIOS returns for the boot drive.
 */
#include "kernel.h"

enum { DRV_NONE, DRV_ATA, DRV_BIOS };
static int driver;
static uint8_t boot_drive;
static uint32_t total;

struct dap {
    uint8_t size, zero;
    uint16_t count, off, seg;
    uint32_t lba_lo, lba_hi;
} __attribute__((packed));

static bool bios_xfer(bool write, uint32_t lba, uint32_t count, uint8_t *buf)
{
    while (count) {
        uint32_t n = count > 64 ? 64 : count;          /* 32 KiB per call */
        if (write)
            memcpy((void *)BIOS_BOUNCE, buf, n * 512);
        bool ok = false;
        for (int attempt = 0; attempt < 3 && !ok; attempt++) {
            struct dap *d = (struct dap *)BIOS_SCRATCH;
            d->size = 16; d->zero = 0;
            d->count = (uint16_t)n;
            d->off = BIOS_BOUNCE & 0xF;
            d->seg = BIOS_BOUNCE >> 4;
            d->lba_lo = lba; d->lba_hi = 0;
            struct bios_regs r = { 0 };
            r.eax = write ? 0x4300 : 0x4200;
            r.edx = boot_drive;
            r.esi = BIOS_SCRATCH;
            bios_int(0x13, &r);
            ok = !(r.eflags & 1) && ((r.eax >> 8) & 0xFF) == 0;
            if (!ok) {
                klog("disk: BIOS %s error %x at %u\n", write ? "write" : "read", (r.eax >> 8) & 0xFF, lba);
                struct bios_regs z = { 0 };
                z.edx = boot_drive;                     /* reset and retry */
                bios_int(0x13, &z);
            }
        }
        if (!ok)
            return false;
        if (!write)
            memcpy(buf, (void *)BIOS_BOUNCE, n * 512);
        buf += n * 512;
        lba += n;
        count -= n;
    }
    return true;
}

bool disk_init(void)
{
    boot_drive = (uint8_t)g_boot.boot_drive;
    bios_init();

    struct bios_regs r = { 0 };
    r.eax = 0x4100;
    r.ebx = 0x55AA;
    r.edx = boot_drive;
    bios_int(0x13, &r);
    if ((r.eflags & 1) || (r.ebx & 0xFFFF) != 0xAA55) {
        klog("disk: BIOS has no LBA support\n");
        return false;
    }

    /* disk size from INT 13h AH=48h */
    uint8_t *p = (uint8_t *)BIOS_SCRATCH;
    memset(p, 0, 64);
    *(uint16_t *)p = 0x1A;
    struct bios_regs q = { 0 };
    q.eax = 0x4800;
    q.edx = boot_drive;
    q.esi = BIOS_SCRATCH;
    bios_int(0x13, &q);
    if (!(q.eflags & 1))
        total = *(uint32_t *)(p + 16);

    static uint8_t via_bios[1024], via_ata[1024];
    if (!bios_xfer(false, 0, 2, via_bios)) {
        klog("disk: cannot read the boot disk through the BIOS\n");
        return false;
    }
    driver = DRV_BIOS;
    if (ata_init() && ata_read(0, 2, via_ata) && memcmp(via_ata, via_bios, sizeof via_bios) == 0) {
        driver = DRV_ATA;
        if (!total) total = ata_sectors();
    }
    klog("disk: boot drive %x, %u sectors, using %s\n", boot_drive, total, disk_driver());
    return true;
}

bool disk_read(uint32_t lba, uint32_t count, void *buf)
{
    if (driver == DRV_ATA) return ata_read(lba, count, buf);
    if (driver == DRV_BIOS) return bios_xfer(false, lba, count, buf);
    return false;
}

bool disk_write(uint32_t lba, uint32_t count, const void *buf)
{
    if (driver == DRV_ATA) return ata_write(lba, count, buf);
    if (driver == DRV_BIOS) return bios_xfer(true, lba, count, (uint8_t *)buf);
    return false;
}

const char *disk_driver(void)
{
    switch (driver) {
    case DRV_ATA: return "IDE (ATA PIO driver)";
    case DRV_BIOS: return "BIOS disk services (INT 13h)";
    }
    return "none";
}

uint32_t disk_sectors(void) { return total; }
