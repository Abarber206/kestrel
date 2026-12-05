/* Kestrel OS - the command shell */
#include "kernel.h"

#define LINE_MAX 128
#define HIST_MAX 16

#define C_TEXT   0xD8D8D8u
#define C_PROMPT 0x7FD67Fu
#define C_HEAD   0xF0B060u
#define C_DIM    0x8A939Cu
#define C_ERR    0xFF7A6Bu

struct command {
    const char *name;
    const char *help;
    void (*fn)(int argc, char **argv);
};

static char history[HIST_MAX][LINE_MAX];
static int hist_count;
static volatile uint32_t crash_target = 0;

static void color(uint32_t c)
{
    uint32_t fg, bg;
    console_get_color(&fg, &bg);
    console_set_color(c, bg);
}

static uint32_t text_color = C_TEXT;

static void prompt(void)
{
    color(C_PROMPT);
    kprintf("kestrel");
    color(C_DIM);
    kprintf("> ");
    color(text_color);
}

static int wait_key(void)
{
    for (;;) {
        int k = keyboard_get();
        if (k >= 0)
            return k;
        console_blink();
        gui_clock_tick();
        hlt();
    }
}

static void read_line(char *buf, int max)
{
    int len = 0, hpos = hist_count;
    buf[0] = 0;
    for (;;) {
        int k = wait_key();
        if (k == '\n') {
            buf[len] = 0;
            console_putc('\n');
            console_flush();
            serial_write(buf);
            serial_write("\n");
            return;
        } else if (k == '\b') {
            if (len > 0) {
                len--;
                console_putc('\b');
                console_flush();
            }
        } else if (k == 3) {                       /* Ctrl+C */
            kprintf("^C\n");
            buf[0] = 0;
            return;
        } else if (k == 12) {                      /* Ctrl+L */
            buf[len] = 0;
            console_clear();
            prompt();
            kprintf("%s", buf);
        } else if (k == KEY_UP || k == KEY_DOWN) {
            if (k == KEY_UP && hpos > 0) hpos--;
            else if (k == KEY_DOWN && hpos < hist_count) hpos++;
            else continue;
            while (len > 0) { console_putc('\b'); len--; }
            if (hpos < hist_count) {
                strncpy(buf, history[hpos], (size_t)max - 1);
                buf[max - 1] = 0;
                len = (int)strlen(buf);
                console_write(buf);
            }
            console_flush();
        } else if (k >= 32 && k < 127 && len < max - 1) {
            buf[len++] = (char)k;
            console_putc((char)k);
            console_flush();
        }
    }
}

static void add_history(const char *line)
{
    if (!line[0])
        return;
    if (hist_count > 0 && strcmp(history[hist_count - 1], line) == 0)
        return;
    if (hist_count == HIST_MAX) {
        memmove(history[0], history[1], sizeof(history[0]) * (HIST_MAX - 1));
        hist_count--;
    }
    strncpy(history[hist_count], line, LINE_MAX - 1);
    history[hist_count][LINE_MAX - 1] = 0;
    hist_count++;
}

/* ------------------------------------------------------------------ */
/* commands                                                            */
/* ------------------------------------------------------------------ */
static void cmd_help(int argc, char **argv);

static void cmd_clear(int argc, char **argv) { console_clear(); }

static void cmd_echo(int argc, char **argv)
{
    for (int i = 1; i < argc; i++)
        kprintf("%s%s", argv[i], i + 1 < argc ? " " : "");
    kprintf("\n");
}

static void cmd_about(int argc, char **argv)
{
    color(C_HEAD);
    kprintf("%s %s\n", OS_NAME, OS_VERSION);
    color(text_color);
    kprintf("A hobby operating system written from scratch: its own bootloader,\n");
    kprintf("a 32-bit protected-mode kernel with paging and a heap, and drivers\n");
    kprintf("for the keyboard, timer, clock, speaker and VESA graphics.\n");
    color(C_DIM);
    kprintf("Built %s %s.\n", __DATE__, __TIME__);
    color(text_color);
}

static void cmd_mem(int argc, char **argv)
{
    uint32_t ram = pmm_ram_kb();
    uint32_t freep = pmm_free_pages(), usable = pmm_usable_pages();
    uint32_t hm, hu, hf;
    heap_stats(&hm, &hu, &hf);
    uint32_t ks = (uint32_t)__kernel_start, ke = (uint32_t)__kernel_end;
    kprintf("Installed RAM:   %u MB (%u KB)\n", ram / 1024, ram);
    kprintf("Free memory:     %u MB (%u of %u pages free)\n", freep / 256, freep, usable);
    kprintf("Kernel image:    0x%08X - 0x%08X (%u KB, includes stack and tables)\n", ks, ke, (ke - ks) / 1024);
    kprintf("Kernel heap:     %u KB mapped, %u KB in use, %u KB free\n", hm / 1024, hu / 1024, hf / 1024);
    kprintf("Paging:          on, RAM identity-mapped up to 0x%08X\n", vmm_identity_limit());
}

static void cmd_mmap(int argc, char **argv)
{
    static const char *types[] = { "?", "usable", "reserved", "ACPI data", "ACPI NVS", "bad RAM" };
    kprintf("BIOS memory map (%u entries):\n", g_mmap_count);
    for (uint32_t i = 0; i < g_mmap_count; i++) {
        uint64_t b = g_mmap[i].base, e = b + g_mmap[i].length;
        uint32_t t = g_mmap[i].type;
        uint32_t kb = (uint32_t)(g_mmap[i].length >> 10);
        kprintf("  %016llX - %016llX  %-10s %u KB\n", b, e - 1, t <= 5 ? types[t] : "other", kb);
    }
}

static void cmd_uptime(int argc, char **argv)
{
    uint32_t s = timer_ms() / 1000;
    kprintf("Up %u:%02u:%02u  (%u timer ticks at %u Hz)\n", s / 3600, (s / 60) % 60, s % 60,
            timer_ticks(), timer_hz());
}

static int weekday(int y, int m, int d)
{
    static const int t[] = { 0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4 };
    if (m < 3) y--;
    return (y + y / 4 - y / 100 + y / 400 + t[(m - 1) % 12] + d) % 7;
}

static void cmd_date(int argc, char **argv)
{
    static const char *days[] = { "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday" };
    static const char *months[] = { "January", "February", "March", "April", "May", "June", "July",
                                    "August", "September", "October", "November", "December" };
    struct rtc_time t;
    rtc_read(&t);
    int m = (t.month >= 1 && t.month <= 12) ? t.month : 1;
    kprintf("%s, %s %d, %d  %02d:%02d:%02d\n", days[weekday(t.year, m, t.day)], months[m - 1],
            t.day, t.year, t.hour, t.minute, t.second);
}

static void cmd_cpu(int argc, char **argv)
{
    char vendor[13], brand[49];
    uint32_t f;
    cpu_identify(vendor, brand, &f);
    kprintf("Vendor:   %s\n", vendor);
    kprintf("Model:    %s\n", brand[0] ? brand : "(not reported)");
    kprintf("Features:%s%s%s%s%s%s%s%s%s\n",
            (f & 1) ? " FPU" : "", (f & (1 << 4)) ? " TSC" : "", (f & (1 << 3)) ? " PSE" : "",
            (f & (1 << 6)) ? " PAE" : "", (f & (1 << 9)) ? " APIC" : "", (f & (1 << 15)) ? " CMOV" : "",
            (f & (1 << 23)) ? " MMX" : "", (f & (1 << 25)) ? " SSE" : "", (f & (1 << 26)) ? " SSE2" : "");
}

static void cmd_video(int argc, char **argv)
{
    kprintf("Display:      %u x %u, %u-bit color\n", g_boot.fb_width, g_boot.fb_height, g_boot.fb_bpp);
    kprintf("VESA mode:    0x%03X\n", g_boot.vbe_mode);
    kprintf("Framebuffer:  0x%08X, %u bytes per line\n", g_boot.fb_addr, g_boot.fb_pitch);
    kprintf("Font:         8x16 from the video BIOS\n");
}

static void cmd_beep(int argc, char **argv)
{
    int freq = argc > 1 ? atoi(argv[1]) : 880;
    int ms = argc > 2 ? atoi(argv[2]) : 200;
    if (freq < 20 || freq > 20000) freq = 880;
    if (ms < 10 || ms > 5000) ms = 200;
    speaker_beep((uint32_t)freq, (uint32_t)ms);
}

static void cmd_color(int argc, char **argv)
{
    static const struct { const char *name; uint32_t c; } cols[] = {
        { "white", 0xF2F2F2 }, { "gray", 0xD8D8D8 }, { "green", 0x7FD67F }, { "cyan", 0x6FD3E0 },
        { "yellow", 0xF0D060 }, { "orange", 0xF0A050 }, { "red", 0xFF7A6B }, { "pink", 0xF09BD0 },
        { "blue", 0x8AB4FF },
    };
    int n = (int)(sizeof cols / sizeof cols[0]);
    if (argc < 2) {
        kprintf("Usage: color <name>   Colors:");
        for (int i = 0; i < n; i++) {
            color(cols[i].c);
            kprintf(" %s", cols[i].name);
        }
        color(text_color);
        kprintf("\n");
        return;
    }
    for (int i = 0; i < n; i++) {
        if (strcmp(argv[1], cols[i].name) == 0) {
            text_color = cols[i].c;
            color(text_color);
            kprintf("Text color is now %s.\n", cols[i].name);
            return;
        }
    }
    kprintf("Unknown color '%s'. Type 'color' to see the list.\n", argv[1]);
}

static void cmd_chars(int argc, char **argv)
{
    for (int row = 2; row < 16; row++) {
        color(C_DIM);
        kprintf("  %02X  ", row * 16);
        color(text_color);
        for (int col = 0; col < 16; col++) {
            int c = row * 16 + col;
            console_putc(c == 127 ? ' ' : (char)c);
            console_putc(' ');
        }
        console_putc('\n');
    }
    console_flush();
}

static void cmd_history(int argc, char **argv)
{
    for (int i = 0; i < hist_count; i++)
        kprintf("  %2d  %s\n", i + 1, history[i]);
}

static void cmd_crash(int argc, char **argv)
{
    kprintf("Writing to address 0 on purpose. Page 0 is never mapped,\n");
    kprintf("so the CPU will raise a page fault...\n");
    sleep_ms(600);
    *(volatile uint32_t *)crash_target = 0xDEADBEEF;
}

static void cmd_reboot(int argc, char **argv)
{
    kprintf("Restarting...\n");
    sleep_ms(400);
    reboot();
}

static void cmd_shutdown(int argc, char **argv)
{
    kprintf("Shutting down...\n");
    sleep_ms(500);
    cli();
    int W = fb_width(), H = fb_height();
    fb_fill(0, 0, W, H, 0x000000);
    const char *a = "Kestrel has shut down.";
    const char *b = "You can switch off your computer now.";
    gui_draw_logo(W / 2 - 6, H / 2 - 40, COL_ACCENT);
    fb_text((W - (int)strlen(a) * 8) / 2, H / 2 - 16, a, 0xF0A050, 0, true);
    fb_text((W - (int)strlen(b) * 8) / 2, H / 2 + 8, b, 0xF0A050, 0, true);
    fb_flush_all();
    serial_write("Kestrel has shut down.\n");
    halt_forever();
}

static const struct command commands[] = {
    { "help",     "show this list",                         cmd_help },
    { "about",    "what Kestrel is",                        cmd_about },
    { "clear",    "clear the screen (or press Ctrl+L)",     cmd_clear },
    { "echo",     "print some text",                        cmd_echo },
    { "mem",      "memory usage",                           cmd_mem },
    { "mmap",     "the BIOS memory map",                    cmd_mmap },
    { "cpu",      "processor details",                      cmd_cpu },
    { "video",    "display mode details",                   cmd_video },
    { "date",     "today's date and time",                  cmd_date },
    { "uptime",   "time since boot",                        cmd_uptime },
    { "beep",     "play a tone: beep [hz] [ms]",            cmd_beep },
    { "color",    "change the text color",                  cmd_color },
    { "chars",    "show every character in the font",       cmd_chars },
    { "history",  "commands you've typed (Up/Down recall)", cmd_history },
    { "crash",    "crash on purpose to see the error screen", cmd_crash },
    { "reboot",   "restart the computer",                   cmd_reboot },
    { "shutdown", "stop Kestrel",                           cmd_shutdown },
};
#define NCOMMANDS ((int)(sizeof commands / sizeof commands[0]))

static void cmd_help(int argc, char **argv)
{
    kprintf("Commands:\n");
    for (int i = 0; i < NCOMMANDS; i++) {
        color(C_HEAD);
        kprintf("  %-10s", commands[i].name);
        color(text_color);
        kprintf("%s\n", commands[i].help);
    }
}

static void execute(char *line)
{
    char *argv[16];
    int argc = 0;
    char *p = line;
    while (*p && argc < 16) {
        while (*p == ' ') p++;
        if (!*p) break;
        argv[argc++] = p;
        while (*p && *p != ' ') p++;
        if (*p) *p++ = 0;
    }
    if (argc == 0)
        return;
    for (int i = 0; i < NCOMMANDS; i++) {
        if (strcmp(argv[0], commands[i].name) == 0) {
            commands[i].fn(argc, argv);
            return;
        }
    }
    color(C_ERR);
    kprintf("Unknown command: %s", argv[0]);
    color(C_DIM);
    kprintf("  (type 'help')\n");
    color(text_color);
}

void shell_run(void)
{
    char line[LINE_MAX], copy[LINE_MAX];
    char vendor[13], brand[49];
    uint32_t feat;
    cpu_identify(vendor, brand, &feat);

    kprintf("\n");
    color(C_HEAD);
    kprintf("Welcome to %s %s\n", OS_NAME, OS_VERSION);
    color(C_DIM);
    kprintf("%ux%u display, %u MB RAM, %s\n", g_boot.fb_width, g_boot.fb_height, pmm_ram_kb() / 1024,
            brand[0] ? brand : vendor);
    color(text_color);
    kprintf("Type 'help' to see what I can do.\n\n");

    for (;;) {
        prompt();
        read_line(line, LINE_MAX);
        add_history(line);
        strcpy(copy, line);
        execute(copy);
    }
}
