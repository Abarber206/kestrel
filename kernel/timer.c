/* Kestrel OS - PIT timer and PC speaker */
#include "kernel.h"

#define PIT_FREQ 1193182u

static volatile uint32_t ticks;
static uint32_t hz = 100;

static void timer_irq(struct regs *r)
{
    ticks++;
    rng_stir(ticks);
    sound_poll();                  /* keep the sound card fed */
    sched_tick(r);                 /* preempt a running user program */
}

void timer_restore_rate(void)
{
    uint32_t div = PIT_FREQ / hz;
    outb(0x43, 0x36);              /* channel 0, lo/hi, mode 3 */
    outb(0x40, div & 0xFF);
    outb(0x40, (div >> 8) & 0xFF);
}

void timer_init(uint32_t freq)
{
    hz = freq;
    timer_restore_rate();
    irq_install(0, timer_irq);
    pic_unmask(0);
}

uint32_t timer_ticks(void) { return ticks; }
uint32_t timer_hz(void) { return hz; }
uint32_t timer_ms(void) { return ticks * (1000 / hz); }

void sleep_ms(uint32_t ms)
{
    uint32_t flags;
    __asm__ volatile ("pushfl; popl %0" : "=r"(flags));
    if (!(flags & 0x200)) {
        /* interrupts are off (early in boot): the timer won't tick, and hlt would
         * never wake up, so wait by counting I/O bus cycles (about 1 us each) */
        for (uint32_t i = 0; i < ms * 1000; i++) io_wait();
        return;
    }
    uint32_t end = ticks + (ms * hz + 999) / 1000;
    while ((int32_t)(ticks - end) < 0)
        hlt();
}

void speaker_beep(uint32_t freq, uint32_t ms)
{
    if (freq < 20) freq = 20;
    uint32_t div = PIT_FREQ / freq;
    outb(0x43, 0xB6);              /* channel 2, square wave */
    outb(0x42, div & 0xFF);
    outb(0x42, (div >> 8) & 0xFF);
    outb(0x61, inb(0x61) | 0x03);  /* speaker on */
    sleep_ms(ms);
    outb(0x61, inb(0x61) & 0xFC);  /* speaker off */
}
