/* Kestrel OS - the crash screen, reboot and halt */
#include "kernel.h"

static const char *exc_names[32] = {
    "Divide Error", "Debug", "Non-Maskable Interrupt", "Breakpoint",
    "Overflow", "Bound Range Exceeded", "Invalid Opcode", "Device Not Available",
    "Double Fault", "Coprocessor Segment Overrun", "Invalid TSS", "Segment Not Present",
    "Stack-Segment Fault", "General Protection Fault", "Page Fault", "Reserved",
    "x87 Floating-Point Error", "Alignment Check", "Machine Check", "SIMD Floating-Point Error",
    "Virtualization Exception", "Control Protection Exception", "Reserved", "Reserved",
    "Reserved", "Reserved", "Reserved", "Reserved",
    "Hypervisor Injection", "VMM Communication", "Security Exception", "Reserved",
};

void halt_forever(void)
{
    for (;;) {
        cli();
        hlt();
    }
}

void reboot(void)
{
    cli();
    for (int i = 0; i < 100000 && (inb(0x64) & 0x02); i++)
        ;
    outb(0x64, 0xFE);              /* pulse the CPU reset line */
    /* if that did nothing, force a triple fault */
    struct { uint16_t limit; uint32_t base; } __attribute__((packed)) null_idt = { 0, 0 };
    __asm__ volatile ("lidt %0; int $3" : : "m"(null_idt));
    halt_forever();
}

static void wait_any_key(void)
{
    for (int i = 0; i < 64 && (inb(0x64) & 1); i++)
        (void)inb(0x60);
    for (;;) {
        if (inb(0x64) & 1) {
            uint8_t sc = inb(0x60);
            if (sc != 0xE0 && !(sc & 0x80))
                return;
        }
    }
}

#define MAXL 12
static void __attribute__((noreturn)) crash_screen(char lines[][96], int n)
{
    cli();
    serial_write("\n*** KESTREL CRASH ***\n");
    for (int i = 0; i < n; i++) {
        serial_write(lines[i]);
        serial_write("\n");
    }
    if (!fb_ready())
        halt_forever();

    int W = fb_width(), H = fb_height();
    uint32_t blue = 0x1034A6, white = 0xF2F2F2;
    fb_fill(0, 0, W, H, blue);

    int block_h = (n + 4) * 16;
    int top = (H - block_h) / 2;
    const char *head = " Kestrel ";
    int hw = (int)strlen(head) * 8;
    fb_fill((W - hw) / 2, top, hw, 16, 0xC6C3BE);
    fb_text((W - hw) / 2, top, head, blue, 0, true);

    int left = (W - 70 * 8) / 2;
    if (left < 8) left = 8;
    for (int i = 0; i < n; i++)
        fb_text(left, top + 32 + i * 16, lines[i], white, 0, true);

    const char *tail = "Press any key to restart.";
    int tw = (int)strlen(tail) * 8;
    fb_text((W - tw) / 2, top + 32 + (n + 1) * 16, tail, white, 0, true);
    fb_flush_all();

    wait_any_key();
    reboot();
}

void panic(const char *msg)
{
    char lines[MAXL][96];
    int n = 0;
    ksnprintf(lines[n++], 96, "Kestrel hit an internal error and stopped to keep");
    ksnprintf(lines[n++], 96, "your data safe.");
    lines[n++][0] = 0;
    ksnprintf(lines[n++], 96, "  Reason: %s", msg);
    crash_screen(lines, n);
}

void panic_exception(struct regs *r)
{
    char lines[MAXL][96];
    int n = 0;
    uint32_t v = r->int_no & 31;
    ksnprintf(lines[n++], 96, "Kestrel ran into a problem it couldn't recover from,");
    ksnprintf(lines[n++], 96, "so it stopped to keep your data safe.");
    lines[n++][0] = 0;
    ksnprintf(lines[n++], 96, "  Error:    %s (exception 0x%02X)", exc_names[v], v);
    ksnprintf(lines[n++], 96, "  Where:    %04X:%08X", r->cs & 0xFFFF, r->eip);
    if (v == 14) {
        uint32_t cr2;
        __asm__ volatile ("mov %%cr2, %0" : "=r"(cr2));
        ksnprintf(lines[n++], 96, "  Details:  tried to %s address 0x%08X (%s)",
                  (r->err_code & 2) ? "write" : "read", cr2,
                  (r->err_code & 1) ? "protection violation" : "page not present");
    } else if (r->err_code) {
        ksnprintf(lines[n++], 96, "  Code:     0x%08X", r->err_code);
    }
    lines[n++][0] = 0;
    ksnprintf(lines[n++], 96, "  EAX=%08X  EBX=%08X  ECX=%08X  EDX=%08X", r->eax, r->ebx, r->ecx, r->edx);
    ksnprintf(lines[n++], 96, "  ESI=%08X  EDI=%08X  EBP=%08X  EFL=%08X", r->esi, r->edi, r->ebp, r->eflags);
    crash_screen(lines, n);
}
