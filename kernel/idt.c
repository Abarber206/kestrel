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
extern void isr128(void);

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
    idt_set(0x80, (uint32_t)isr128, 0xEE);  /* system calls: callable from ring 3 */
    struct idt_ptr p = { sizeof(idt) - 1, (uint32_t)idt };
    __asm__ volatile ("lidt %0" : : "m"(p));
}

/* ---- 8259 PIC: remap IRQ 0-15 to vectors 32-47 ---- */
static uint8_t bios_mask1 = 0xB8, bios_mask2 = 0x8F, kmask1, kmask2;
static bool masks_saved;

static void pic_program(uint8_t off1, uint8_t off2, uint8_t m1, uint8_t m2)
{
    outb(0x20, 0x11); io_wait();
    outb(0xA0, 0x11); io_wait();
    outb(0x21, off1); io_wait();
    outb(0xA1, off2); io_wait();
    outb(0x21, 0x04); io_wait();
    outb(0xA1, 0x02); io_wait();
    outb(0x21, 0x01); io_wait();
    outb(0xA1, 0x01); io_wait();
    outb(0x21, m1);
    outb(0xA1, m2);
}

void pic_init(void)
{
    if (!masks_saved) {                /* remember the BIOS's setup for BIOS calls */
        bios_mask1 = inb(0x21);
        bios_mask2 = inb(0xA1);
        masks_saved = true;
    }
    pic_program(0x20, 0x28, 0xFB, 0xFF);   /* everything masked except the cascade */
}

/* Put the PIC (and timer rate) back the way the BIOS expects, around a
 * BIOS call. Keyboard and mouse stay masked so their bytes wait for us. */
void pic_bios_mode(void)
{
    kmask1 = inb(0x21);
    kmask2 = inb(0xA1);
    pic_program(0x08, 0x70, (bios_mask1 | 0x02) & ~0x04, bios_mask2 | 0x10);
    outb(0x43, 0x36);                  /* BIOS timer rate, 18.2 Hz */
    outb(0x40, 0);
    outb(0x40, 0);
}

void pic_kernel_mode(void)
{
    pic_program(0x20, 0x28, kmask1, kmask2);
    timer_restore_rate();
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

static void user_fault(struct regs *r)
{
    static const char *names[] = {
        "a divide by zero", "a debug trap", "an NMI", "a breakpoint", "an overflow", "a bound range error",
        "an invalid instruction", "a missing FPU", "a double fault", "a coprocessor error", "a bad TSS",
        "a missing segment", "a stack fault", "a protection fault", "a page fault",
    };
    char msg[120];
    const char *what = r->int_no < 15 ? names[r->int_no] : "a CPU exception";
    if (r->int_no == 14) {
        uint32_t cr2;
        __asm__ volatile ("mov %%cr2, %0" : "=r"(cr2));
        ksnprintf(msg, sizeof msg, "[%s crashed: %s at %08X, touching %08X. Only the program was stopped.]",
                  current->name, what, r->eip, cr2);
    } else {
        ksnprintf(msg, sizeof msg, "[%s crashed: %s at %08X. Only the program was stopped.]",
                  current->name, what, r->eip);
    }
    klog("%s\n", msg);
    proc_exit(-1, msg);
}

struct regs *isr_handler(struct regs *r)
{
    if (r->int_no == 0x80) {
        syscall_dispatch(r);
        return r;
    }
    if (r->int_no < 32) {
        if (r->int_no == 14 && !(r->err_code & 1)) {
            uint32_t cr2;
            __asm__ volatile ("mov %%cr2, %0" : "=r"(cr2));
            if (proc_grow_stack(cr2))
                return r;              /* the stack grew; run the instruction again */
        }
        if ((r->cs & 3) == 3)
            user_fault(r);             /* a program crashed: stop just the program */
        panic_exception(r);
    }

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
