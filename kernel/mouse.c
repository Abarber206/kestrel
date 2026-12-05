/* Kestrel OS - mouse drivers
 *
 * 1. PS/2 mouse (IRQ 12): 3-byte relative packets. Works on real PCs.
 * 2. VMware absolute pointer ("vmmouse", I/O port 0x5658): provided by
 *    VMware, QEMU and the v86 browser emulator. It reports exact screen
 *    positions, so the cursor follows the host pointer or a finger. When
 *    it is active, PS/2 packets are drained and ignored.
 */
#include "kernel.h"

#define MQ 128
static struct mouse_event queue[MQ];
static volatile uint32_t qhead, qtail;

static uint8_t pkt[4];
static int pidx, psize = 3;           /* 4 with a wheel ("IntelliMouse" mode) */
static uint8_t dev_id = 0xFF;
static uint32_t last_byte_ms;
static uint32_t n_bytes, n_packets, n_resync, n_overflow, n_polled;
static uint32_t last_packet_ms, gap_sum, gap_count;
static int wheel_total;
static bool have_ps2, vmmouse;

static void push(int32_t x, int32_t y, uint8_t buttons, bool absolute)
{
    uint32_t f = irq_save();
    uint32_t n = (qhead + 1) % MQ;
    if (n != qtail) {
        queue[qhead].x = x;
        queue[qhead].y = y;
        queue[qhead].buttons = buttons;
        queue[qhead].absolute = absolute;
        qhead = n;
    }
    irq_restore(f);
}

bool mouse_get(struct mouse_event *ev)
{
    rng_stir((uint32_t)ev->x * 31u + (uint32_t)ev->y);
    uint32_t f = irq_save();
    bool ok = qhead != qtail;
    if (ok) {
        *ev = queue[qtail];
        qtail = (qtail + 1) % MQ;
    }
    irq_restore(f);
    return ok;
}

/* ---------------- PS/2 ---------------- */
void mouse_ps2_byte(uint8_t b)
{
    rng_stir(b);
    n_bytes++;
    /* a packet's bytes arrive together; after a pause, start a fresh packet
     * (keeps us in step if a byte was lost, as USB-to-PS/2 emulation sometimes does) */
    uint32_t now = timer_ms();
    if (pidx && now - last_byte_ms > 100) { pidx = 0; n_resync++; }
    last_byte_ms = now;
    if (pidx == 0 && !(b & 0x08)) {   /* a first byte always has bit 3 set: resync */
        n_resync++;
        return;
    }
    pkt[pidx++] = b;
    if (pidx < psize)
        return;
    pidx = 0;
    if (n_packets && now - last_packet_ms < 250) { gap_sum += now - last_packet_ms; gap_count++; }   /* while moving */
    last_packet_ms = now;
    n_packets++;
    if (vmmouse) return;              /* the absolute device is in charge */
    if (pkt[0] & 0xC0) { n_overflow++; return; }
    int dx = (int)pkt[1] - ((pkt[0] << 4) & 0x100);
    int dy = (int)pkt[2] - ((pkt[0] << 3) & 0x100);
    if (psize == 4) {
        int z = dev_id == 4 ? (int8_t)(pkt[3] << 4) >> 4 : (int8_t)pkt[3];
        wheel_total += z;
    }
    push(dx, -dy, pkt[0] & 7, false);
}

/* read every byte the controller has waiting (one interrupt can stand for several
 * when the BIOS is emulating the mouse) */
static void drain(void)
{
    for (int i = 0; i < 16; i++) {
        uint8_t st = inb(0x64);
        if (!(st & 1))
            return;
        uint8_t b = inb(0x60);
        if (st & 0x20)
            mouse_ps2_byte(b);
        else
            keyboard_byte(b);
    }
}

static void mouse_irq(struct regs *r)
{
    (void)r;
    drain();
}

/* called from the desktop's loop: catch any byte whose interrupt went missing */
void ps2_poll(void)
{
    if (vmmouse) return;
    uint32_t f = irq_save();
    if (inb(0x64) & 1) { n_polled++; drain(); }
    irq_restore(f);
}

static bool wait_write(void)
{
    for (int i = 0; i < 100000; i++)
        if (!(inb(0x64) & 2))
            return true;
    return false;
}

static bool wait_read(void)
{
    for (int i = 0; i < 100000; i++)
        if (inb(0x64) & 1)
            return true;
    return false;
}

static void ctrl_cmd(uint8_t c) { wait_write(); outb(0x64, c); }

static uint8_t mouse_cmd(uint8_t v)
{
    ctrl_cmd(0xD4);
    wait_write();
    outb(0x60, v);
    return wait_read() ? inb(0x60) : 0;
}

/* ---------------- VMware absolute pointer ---------------- */
#define VMW_MAGIC 0x564D5868u
#define VMW_PORT  0x5658
#define VMW_GETVERSION     10
#define VMW_ABSPTR_DATA    39
#define VMW_ABSPTR_STATUS  40
#define VMW_ABSPTR_COMMAND 41

static void vmw(uint32_t cmd, uint32_t arg, uint32_t r[4])
{
    uint32_t a = VMW_MAGIC, b = arg, c = cmd, d = VMW_PORT;
    __asm__ volatile ("inl %%dx, %%eax" : "+a"(a), "+b"(b), "+c"(c), "+d"(d) :: "memory");
    r[0] = a; r[1] = b; r[2] = c; r[3] = d;
}

static bool vmmouse_enable(void)
{
    uint32_t r[4];
    vmw(VMW_GETVERSION, ~VMW_MAGIC, r);
    if (r[1] != VMW_MAGIC)
        return false;                 /* not running under a VMware-style hypervisor */
    vmw(VMW_ABSPTR_COMMAND, 0x45414552, r);      /* enable */
    vmw(VMW_ABSPTR_STATUS, 0, r);
    if ((r[0] & 0xFFFF) == 0 || (r[0] & 0xFFFF0000u) == 0xFFFF0000u)
        return false;
    vmw(VMW_ABSPTR_DATA, 1, r);
    if (r[0] != 0x3442554A)                      /* version id */
        return false;
    vmw(VMW_ABSPTR_COMMAND, 0x53424152, r);      /* request absolute mode */
    return true;
}

void mouse_poll(void)
{
    if (!vmmouse)
        return;
    for (int guard = 0; guard < 64; guard++) {
        uint32_t r[4];
        vmw(VMW_ABSPTR_STATUS, 0, r);
        if ((r[0] & 0xFFFF0000u) == 0xFFFF0000u) {   /* host reset the device: start again */
            klog("mouse: vmmouse reset, re-enabling\n");
            vmmouse = vmmouse_enable();
            return;
        }
        if ((r[0] & 0xFFFF) < 4)
            return;
        vmw(VMW_ABSPTR_DATA, 4, r);
        uint32_t st = r[0];
        uint8_t btn = (st & 0x20 ? MB_LEFT : 0) | (st & 0x10 ? MB_RIGHT : 0) | (st & 0x08 ? MB_MIDDLE : 0);
        if (st & 0x10000)
            push((int32_t)r[1], -(int32_t)r[2], btn, false);   /* relative packet */
        else
            push((int32_t)(r[1] & 0xFFFF), (int32_t)(r[2] & 0xFFFF), btn, true);
    }
}

void mouse_init(void)
{
    uint32_t f = irq_save();
    for (int i = 0; i < 64 && (inb(0x64) & 1); i++)
        (void)inb(0x60);

    ctrl_cmd(0xA8);                   /* enable the auxiliary (mouse) port */
    ctrl_cmd(0x20);                   /* read controller config */
    uint8_t cfg = wait_read() ? inb(0x60) : 0x47;
    cfg |= 0x02;                      /* IRQ 12 on */
    cfg &= ~0x20;                     /* mouse clock on */
    ctrl_cmd(0x60);
    wait_write();
    outb(0x60, cfg);

    /* Start from a clean slate: reset the mouse (it answers ACK, then AA 00 after
     * its self-test). The BIOS's USB-to-PS/2 emulation may have been left in a
     * mode with 4-byte packets; reading those 3 bytes at a time makes the pointer
     * jump and stall. */
    uint8_t a1 = mouse_cmd(0xFF);
    for (int i = 0; i < 2 && a1 == 0xFA; i++) {
        for (int k = 0; k < 600 && !(inb(0x64) & 1); k++)
            for (int j = 0; j < 1000; j++) io_wait();     /* up to ~0.6 s for the self-test */
        if (inb(0x64) & 1) (void)inb(0x60);
    }
    if (a1 != 0xFA) a1 = mouse_cmd(0xF6);                /* no reset? at least the defaults */
    /* ask for the wheel ("IntelliMouse": rates 200, 100, 80), then ask what we have */
    mouse_cmd(0xF3); mouse_cmd(200);
    mouse_cmd(0xF3); mouse_cmd(100);
    mouse_cmd(0xF3); mouse_cmd(80);
    if (mouse_cmd(0xF2) == 0xFA && wait_read()) dev_id = inb(0x60);
    psize = (dev_id == 3 || dev_id == 4) ? 4 : 3;
    /* the defaults are 4 counts per mm at 100 reports a second, which feels sluggish:
     * ask for 8 counts per mm and 200 reports a second */
    mouse_cmd(0xE8); mouse_cmd(0x03);
    mouse_cmd(0xF3); mouse_cmd(200);
    uint8_t a2 = mouse_cmd(0xF4);     /* start streaming */
    have_ps2 = (a1 == 0xFA || a2 == 0xFA);
    for (int i = 0; i < 64 && (inb(0x64) & 1); i++)
        (void)inb(0x60);
    pidx = 0;

    irq_install(12, mouse_irq);
    pic_unmask(12);
    vmmouse = vmmouse_enable();
    irq_restore(f);
    klog("mouse: ps2=%d id=%d packet=%d bytes vmmouse=%d\n", have_ps2, dev_id, psize, vmmouse);
}

/* the `mouse` command: what the mouse driver has seen */
void mouse_report(void)
{
    kprintf("Mouse:    %s\n", mouse_kind());
    if (have_ps2)
        kprintf("PS/2:     device id %d, %d-byte packets\n", dev_id == 0xFF ? -1 : dev_id, psize);
    kprintf("Received: %u bytes, %u packets, %u resyncs, %u overflows, wheel %d\n",
            n_bytes, n_packets, n_resync, n_overflow, wheel_total);
    if (gap_count)
        kprintf("Rate:     about %u reports a second while moving\n", gap_count * 1000 / (gap_sum ? gap_sum : 1));
    kprintf("Polling:  found a byte its interrupt missed %u times\n", n_polled);
    kprintf("Speed:    %d of 5 (Settings, Mouse)\n", g_set.mouse_speed);
}

const char *mouse_kind(void)
{
    if (vmmouse) return "absolute pointer (VMware protocol)";
    if (have_ps2) return "PS/2 mouse";
    if (n_packets) return "PS/2 mouse (didn't answer setup)";
    return "none found";
}
