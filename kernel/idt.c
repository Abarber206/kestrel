/* Kestrel OS - Interrupt Descriptor Table, 8259 PIC, IRQ dispatch */
#include "kernel.h"

struct idt_entry {
    uint16_t off_lo, sel;
    uint8_t zero, flags;
    uint16_t off_hi;
} __attribute__((packed));

struct idt_ptr {
    uint16_t limit;
    uint32_t base;
} __attribute__((packed));

extern uint32_t isr_table[48];

static struct idt_entry idt[256];
static irq_handler_t irq_handlers[16];

static void idt_set(int n, uint32_t handler, uint8_t flags)
{
    idt[n].off_lo = handler & 0xFFFF;
    idt[n].sel = 0x08;
    idt[n].zero = 0;
    idt[n].flags = flags;
    idt[n].off_hi = handler >> 16;
}

void idt_init(void)
{
    memset(idt, 0, sizeof idt);
    for (int i = 0; i < 48; i++)
        idt_set(i, isr_table[i], 0x8E);     /* present, ring 0, 32-bit interrupt gate */
    struct idt_ptr p = { sizeof(idt) - 1, (uint32_t)idt };
    __asm__ volatile ("lidt %0" : : "m"(p));
}

/* ---- 8259 PIC: remap IRQ 0-15 to vectors 32-47 ---- */
void pic_init(void)
{
    outb(0x20, 0x11); io_wait();
    outb(0xA0, 0x11); io_wait();
    outb(0x21, 0x20); io_wait();   /* master offset 32 */
    outb(0xA1, 0x28); io_wait();   /* slave offset 40  */
    outb(0x21, 0x04); io_wait();
    outb(0xA1, 0x02); io_wait();
    outb(0x21, 0x01); io_wait();
    outb(0xA1, 0x01); io_wait();
    outb(0x21, 0xFB);              /* everything masked except the cascade */
    outb(0xA1, 0xFF);
}

void pic_unmask(int irq)
{
    uint16_t port = irq < 8 ? 0x21 : 0xA1;
    outb(port, inb(port) & ~(1 << (irq & 7)));
}

void pic_mask(int irq)
{
    uint16_t port = irq < 8 ? 0x21 : 0xA1;
    outb(port, inb(port) | (1 << (irq & 7)));
}

void irq_install(int irq, irq_handler_t h)
{
    if (irq >= 0 && irq < 16)
        irq_handlers[irq] = h;
}

struct regs *isr_handler(struct regs *r)
{
    if (r->int_no < 32)
        panic_exception(r);

    if (r->int_no < 48) {
        int irq = (int)r->int_no - 32;
        /* ignore spurious IRQ 7 / 15 */
        if (irq == 7) {
            outb(0x20, 0x0B);
            if (!(inb(0x20) & 0x80))
                return r;
        }
        if (irq == 15) {
            outb(0xA0, 0x0B);
            if (!(inb(0xA0) & 0x80)) {
                outb(0x20, 0x20);
                return r;
            }
        }
        if (irq >= 8)
            outb(0xA0, 0x20);
        outb(0x20, 0x20);
        if (irq_handlers[irq])
            irq_handlers[irq](r);
    }
    return r;
}
