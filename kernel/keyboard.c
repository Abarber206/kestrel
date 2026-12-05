/* Kestrel OS - PS/2 keyboard driver (scancode set 1, US layout) */
#include "kernel.h"

static const char map_lower[128] = {
    [0x01] = 27,  [0x02] = '1', [0x03] = '2', [0x04] = '3', [0x05] = '4',
    [0x06] = '5', [0x07] = '6', [0x08] = '7', [0x09] = '8', [0x0A] = '9',
    [0x0B] = '0', [0x0C] = '-', [0x0D] = '=', [0x0E] = '\b', [0x0F] = '\t',
    [0x10] = 'q', [0x11] = 'w', [0x12] = 'e', [0x13] = 'r', [0x14] = 't',
    [0x15] = 'y', [0x16] = 'u', [0x17] = 'i', [0x18] = 'o', [0x19] = 'p',
    [0x1A] = '[', [0x1B] = ']', [0x1C] = '\n',
    [0x1E] = 'a', [0x1F] = 's', [0x20] = 'd', [0x21] = 'f', [0x22] = 'g',
    [0x23] = 'h', [0x24] = 'j', [0x25] = 'k', [0x26] = 'l', [0x27] = ';',
    [0x28] = '\'', [0x29] = '`', [0x2B] = '\\',
    [0x2C] = 'z', [0x2D] = 'x', [0x2E] = 'c', [0x2F] = 'v', [0x30] = 'b',
    [0x31] = 'n', [0x32] = 'm', [0x33] = ',', [0x34] = '.', [0x35] = '/',
    [0x37] = '*', [0x39] = ' ', [0x4A] = '-', [0x4C] = '5', [0x4E] = '+',
};

static const char map_upper[128] = {
    [0x01] = 27,  [0x02] = '!', [0x03] = '@', [0x04] = '#', [0x05] = '$',
    [0x06] = '%', [0x07] = '^', [0x08] = '&', [0x09] = '*', [0x0A] = '(',
    [0x0B] = ')', [0x0C] = '_', [0x0D] = '+', [0x0E] = '\b', [0x0F] = '\t',
    [0x10] = 'Q', [0x11] = 'W', [0x12] = 'E', [0x13] = 'R', [0x14] = 'T',
    [0x15] = 'Y', [0x16] = 'U', [0x17] = 'I', [0x18] = 'O', [0x19] = 'P',
    [0x1A] = '{', [0x1B] = '}', [0x1C] = '\n',
    [0x1E] = 'A', [0x1F] = 'S', [0x20] = 'D', [0x21] = 'F', [0x22] = 'G',
    [0x23] = 'H', [0x24] = 'J', [0x25] = 'K', [0x26] = 'L', [0x27] = ':',
    [0x28] = '"', [0x29] = '~', [0x2B] = '|',
    [0x2C] = 'Z', [0x2D] = 'X', [0x2E] = 'C', [0x2F] = 'V', [0x30] = 'B',
    [0x31] = 'N', [0x32] = 'M', [0x33] = '<', [0x34] = '>', [0x35] = '?',
    [0x37] = '*', [0x39] = ' ', [0x4A] = '-', [0x4C] = '5', [0x4E] = '+',
};

#define KB_BUF 128
static volatile int kbuf[KB_BUF];
static volatile uint32_t khead, ktail;
static bool shift_l, shift_r, ctrl, caps, e0;

static void push(int k)
{
    uint32_t n = (khead + 1) % KB_BUF;
    if (n != ktail) {
        kbuf[khead] = k;
        khead = n;
    }
}

static bool nav_key(uint8_t code)
{
    switch (code) {
    case 0x48: push(KEY_UP); return true;
    case 0x50: push(KEY_DOWN); return true;
    case 0x4B: push(KEY_LEFT); return true;
    case 0x4D: push(KEY_RIGHT); return true;
    case 0x47: push(KEY_HOME); return true;
    case 0x4F: push(KEY_END); return true;
    case 0x49: push(KEY_PGUP); return true;
    case 0x51: push(KEY_PGDN); return true;
    case 0x53: push(KEY_DEL); return true;
    }
    return false;
}

static void kb_irq(struct regs *r)
{
    (void)r;
    for (int i = 0; i < 16; i++) {    /* everything that's waiting */
        uint8_t st = inb(0x64);
        if (!(st & 1))
            return;
        uint8_t b = inb(0x60);
        if (st & 0x20)
            mouse_ps2_byte(b);        /* byte from the mouse port */
        else
            keyboard_byte(b);
    }
}

void keyboard_byte(uint8_t sc)
{
    rng_stir(sc);
    if (sc == 0xE0) { e0 = true; return; }
    bool release = sc & 0x80;
    uint8_t code = sc & 0x7F;

    if (e0) {
        e0 = false;
        if (code == 0x1D) { ctrl = !release; return; }
        if (release) return;
        if (code == 0x1C) { push('\n'); return; }   /* keypad Enter */
        if (code == 0x35) { push('/'); return; }    /* keypad / */
        nav_key(code);
        return;
    }

    switch (code) {
    case 0x2A: shift_l = !release; return;
    case 0x36: shift_r = !release; return;
    case 0x1D: ctrl = !release; return;
    case 0x38: return;                              /* alt: unused for now */
    }
    if (release)
        return;
    if (code == 0x3A) { caps = !caps; return; }
    if (nav_key(code))
        return;
    if (code >= 0x3B && code <= 0x44) { push(KEY_F1 + (code - 0x3B)); return; }

    char c = (shift_l || shift_r) ? map_upper[code] : map_lower[code];
    if (!c)
        return;
    if (caps) {
        if (c >= 'a' && c <= 'z') c -= 32;
        else if (c >= 'A' && c <= 'Z') c += 32;
    }
    if (ctrl) {
        if (c >= 'a' && c <= 'z') { push(c - 'a' + 1); return; }
        if (c >= 'A' && c <= 'Z') { push(c - 'A' + 1); return; }
    }
    push(c);
}

void keyboard_init(void)
{
    for (int i = 0; i < 64 && (inb(0x64) & 1); i++)
        (void)inb(0x60);
    irq_install(1, kb_irq);
    pic_unmask(1);
}

int keyboard_get(void)
{
    uint32_t f = irq_save();
    int k = -1;
    if (khead != ktail) {
        k = kbuf[ktail];
        ktail = (ktail + 1) % KB_BUF;
    }
    irq_restore(f);
    return k;
}
