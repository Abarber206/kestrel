/* Kestrel OS - the command shell (one per terminal window) */
#include "kernel.h"

#define LINE_MAX 256
#define HIST_MAX 16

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

static void color(uint32_t c) { if (g_term_out) g_term_out->fg = c; }
static void text_color(void) { if (g_term_out) g_term_out->fg = g_term_out->text_color; }

void shell_prompt(term_t *t)
{
    g_term_out = t;
    color(C_PROMPT);
    kprintf("kestrel");
    color(C_DIM);
    kprintf(":");
    color(0x8AB4FF);
    kprintf("%s", t->cwd);
    color(C_DIM);
    kprintf("> ");
    text_color();
}

void cmd_ls(int, char **); void cmd_cd(int, char **); void cmd_pwd(int, char **);
void cmd_cat(int, char **); void cmd_mkdir(int, char **); void cmd_rm(int, char **);
void cmd_cp(int, char **); void cmd_mv(int, char **); void cmd_write(int, char **);
void cmd_df(int, char **); void cmd_files(int, char **); void cmd_notepad(int, char **);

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

static void cmd_clear(int argc, char **argv) { term_clear(g_term_out); }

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
    text_color();
    kprintf("A hobby operating system written from scratch: its own bootloader,\n");
    kprintf("a 32-bit kernel with paging and a heap, drivers for the keyboard,\n");
    kprintf("mouse, timer, clock, speaker and VESA graphics, and a window manager.\n");
    color(C_DIM);
    kprintf("Built %s %s. Type 'info' for the About window.\n", __DATE__, __TIME__);
    text_color();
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
    kprintf("Kernel image:    0x%08X - 0x%08X (%u KB)\n", ks, ke, (ke - ks) / 1024);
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
        kprintf("  %016llX - %016llX  %-10s %u KB\n", b, e - 1, t <= 5 ? types[t] : "other",
                (uint32_t)(g_mmap[i].length >> 10));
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
    kprintf("Mouse:        %s\n", mouse_kind());
}

static void cmd_beep(int argc, char **argv)
{
    int freq = argc > 1 ? atoi(argv[1]) : 880;
    int ms = argc > 2 ? atoi(argv[2]) : 200;
    if (freq < 20 || freq > 20000) freq = 880;
    if (ms < 10 || ms > 5000) ms = 200;
    sound_note(freq, ms, WAVE_SQUARE, 60, 0);
}

static void cmd_sound(int argc, char **argv)
{
    if (argc > 1 && !strcmp(argv[1], "test")) {
        sound_event(SND_TEST);
        return;
    }
    if (argc > 2 && !strcmp(argv[1], "volume")) {
        int v = atoi(argv[2]);
        if (v < 0) v = 0;
        if (v > 100) v = 100;
        g_set.volume = v;
        settings_save();
    }
    kprintf("Sound device: %s\n", sound_device());
    kprintf("Volume: %d%%, system sounds %s\n", g_set.volume, g_set.sounds ? "on" : "off");
    kprintf("Try: sound test, sound volume 50, play <file.wav>, beep 440 300\n");
}

static void cmd_play(int argc, char **argv)
{
    if (argc < 2) {
        media_open(NULL);
        return;
    }
    if (!strcmp(argv[1], "stop")) {
        sound_stop_all();
        return;
    }
    char p[256];
    fs_join(g_term_out ? g_term_out->cwd : "/", argv[1], p);
    void *data;
    uint32_t size;
    int r = fs_read(p, &data, &size);
    if (r) {
        kprintf("play: %s: %s\n", argv[1], fs_strerror(r));
        return;
    }
    const char *why;
    if (sound_play_wav(data, size, &why) < 0)
        kprintf("play: %s: %s\n", argv[1], why);
    else
        kprintf("Playing %s (stop with: play stop)\n", argv[1]);
    kfree(data);
}

static void cmd_pci(int argc, char **argv)
{
    kprintf("%d PCI devices:\n", pci_count());
    for (int i = 0; i < pci_count(); i++) {
        struct pci_dev *d = pci_get(i);
        kprintf("  %02x:%02x.%d  %04x:%04x  %s\n", d->bus, d->dev, d->fn, d->vendor, d->device,
                pci_class_name(d->cls, d->subcls));
    }
}

static void cmd_settings(int argc, char **argv) { settings_open(); }
static void cmd_mouse(int argc, char **argv) { mouse_report(); }
void cmd_net(int argc, char **argv);
void cmd_ping(int argc, char **argv);
void cmd_wget(int argc, char **argv);
void cmd_host(int argc, char **argv);
static void cmd_web(int argc, char **argv) { web_open(argc > 1 ? argv[1] : NULL); }
static void cmd_media(int argc, char **argv) { media_open(argc > 1 ? argv[1] : NULL); }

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
        text_color();
        kprintf("\n");
        return;
    }
    for (int i = 0; i < n; i++) {
        if (strcmp(argv[1], cols[i].name) == 0) {
            g_term_out->text_color = cols[i].c;
            text_color();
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
        text_color();
        char line[40];
        int n = 0;
        for (int col = 0; col < 16; col++) {
            int c = row * 16 + col;
            line[n++] = c == 127 ? ' ' : (char)c;
            line[n++] = ' ';
        }
        line[n++] = '\n';
        line[n] = 0;
        term_write(g_term_out, line);
    }
}

static void cmd_history(int argc, char **argv)
{
    for (int i = 0; i < hist_count; i++)
        kprintf("  %2d  %s\n", i + 1, history[i]);
}

static void cmd_windows(int argc, char **argv)
{
    int n = wm_window_count();
    kprintf("%d window%s open:\n", n, n == 1 ? "" : "s");
    for (int i = 0; i < n; i++) {
        window_t *w = wm_window_at_index(i);
        kprintf("  %-20s at %d,%d  size %dx%d%s%s\n", w->title, w->x, w->y, w->w, w->h,
                wm_is_focused(w) ? "  (focused)" : "", w->minimized ? "  (minimized)" : "");
    }
}

static void cmd_term(int argc, char **argv)
{
    term_t *self = g_term_out;
    if (!term_open(true))
        kprintf("No room for another window.\n");
    g_term_out = self;
}

static void cmd_sketch(int argc, char **argv)
{
    if (argc > 1) {
        char path[256];
        fs_join(g_term_out->cwd, argv[1], path);
        sketch_open(path);
    } else {
        sketch_open(NULL);
    }
}
static void cmd_aboutwin(int argc, char **argv) { about_open(); }
static void cmd_exit(int argc, char **argv) { wm_close(g_term_out->win); }

static void cmd_ps(int argc, char **argv)
{
    static const char *states[] = { "free", "ready", "running", "waiting", "ending" };
    static const char *waits[] = { "", " (sleep)", " (keyboard)", " (events)" };
    color(C_DIM);
    kprintf("  PID  STATE              CPU      NAME\n");
    text_color();
    for (int i = 0; i < MAXPROC; i++) {
        struct proc *p = &procs[i];
        if (p->state == P_FREE && i) continue;
        char st[24];
        ksnprintf(st, sizeof st, "%s%s", i == 0 ? "running" : states[p->state], waits[p->wait]);
        if (i == 0) kprintf("  %3d  %-17s  %-7s  kestrel (the desktop)\n", 0, "running", "-");
        else kprintf("  %3d  %-17s  %3u.%02us  %s\n", p->pid, st, p->cpu_ticks / 100, p->cpu_ticks % 100, p->name);
    }
}

static void cmd_kill(int argc, char **argv)
{
    if (argc < 2) { kprintf("Usage: kill <pid>   (see 'ps')\n"); return; }
    struct proc *p = proc_by_pid(atoi(argv[1]));
    if (!p) { kprintf("No program with PID %s.\n", argv[1]); return; }
    proc_kill(p, "[stopped with kill]");
    kprintf("Stopped %s (PID %d).\n", p->name, p->pid);
}

/* find a program: a path to an .elf or .js file, or a name in /Programs or /Programs/JS */
static bool find_program(const char *name, char *out)
{
    struct fs_info info;
    char tmp[256];
    bool has_ext = false;
    for (const char *p = name; *p; p++) if (*p == '.') has_ext = true;
    fs_join(g_term_out->cwd, name, out);
    if (fs_stat(out, &info) == 0 && !info.is_dir) return true;
    static const char *plain[] = { "%s.elf", "%s.js", "/Programs/%s.elf", "/Programs/JS/%s.js" };
    static const char *dotted[] = { "/Programs/%s", "/Programs/JS/%s" };
    const char **where = has_ext ? dotted : plain;
    int n = has_ext ? 2 : 4;
    if (strchr(name, '/')) n = has_ext ? 0 : 2;  /* a path: only add an extension, don't search */
    for (int i = 0; i < n; i++) {
        ksnprintf(tmp, sizeof tmp, where[i], name);
        fs_join(g_term_out->cwd, tmp, out);
        if (fs_stat(out, &info) == 0 && !info.is_dir) return true;
    }
    return false;
}

static bool is_js(const char *path)
{
    int n = (int)strlen(path);
    return n > 3 && path[n - 3] == '.' && (path[n - 2] | 32) == 'j' && (path[n - 1] | 32) == 's';
}

static bool launch(int argc, char **argv)
{
    char path[256];
    if (!fs_ready() || !find_program(argv[0], path))
        return false;
    bool background = argc > 1 && strcmp(argv[argc - 1], "&") == 0;
    if (background) argc--;
    term_t *t = g_term_out;
    const char *why;
    char *jsargv[16], script[256];
    if (is_js(path)) {                     /* a JavaScript file: js runs it */
        strcpy(script, path);
        jsargv[0] = "js";
        jsargv[1] = script;
        for (int i = 1; i < argc && i < 14; i++) jsargv[i + 1] = argv[i];
        argc = argc + 1 > 15 ? 15 : argc + 1;
        argv = jsargv;
        strcpy(path, "/Programs/js.elf");
    }
    int pid = proc_spawn(path, argc, argv, t, &why);
    if (pid < 0) {
        color(C_ERR);
        kprintf("Couldn't start %s: %s\n", argv[0], why);
        text_color();
        return true;
    }
    if (background) {
        color(C_DIM);
        kprintf("[%d] %s started in the background\n", pid, argv[0]);
        text_color();
    } else {
        t->fg_pid = pid;                   /* keyboard goes to the program; prompt when it ends */
    }
    return true;
}

static void cmd_run(int argc, char **argv)
{
    if (argc < 2) { kprintf("Usage: run <program> [arguments] [&]\n"); return; }
    if (!launch(argc - 1, argv + 1))
        kprintf("No program called '%s'. Programs live in /Programs.\n", argv[1]);
}

static void cmd_crash(int argc, char **argv)
{
    kprintf("Writing to address 0 on purpose. Page 0 is never mapped,\n");
    kprintf("so the CPU will raise a page fault...\n");
    wm_present();
    sleep_ms(600);
    *(volatile uint32_t *)crash_target = 0xDEADBEEF;
}

static void cmd_reboot(int argc, char **argv)
{
    kprintf("Restarting...\n");
    wm_present();
    sound_farewell();
    reboot();
}

static void cmd_shutdown(int argc, char **argv)
{
    kprintf("Shutting down...\n");
    wm_present();
    sleep_ms(500);
    shutdown_screen();
}

static const struct command commands[] = {
    { "help",     "show this list",                          cmd_help },
    { "about",    "what Kestrel is",                         cmd_about },
    { "clear",    "clear the screen (or press Ctrl+L)",      cmd_clear },
    { "echo",     "print some text",                         cmd_echo },
    { "mem",      "memory usage",                            cmd_mem },
    { "mmap",     "the BIOS memory map",                     cmd_mmap },
    { "cpu",      "processor details",                       cmd_cpu },
    { "video",    "display and mouse details",               cmd_video },
    { "date",     "today's date and time",                   cmd_date },
    { "uptime",   "time since boot",                         cmd_uptime },
    { "beep",     "play a tone: beep [hz] [ms]",             cmd_beep },
    { "sound",    "sound card and volume: sound test",       cmd_sound },
    { "play",     "play a WAV file: play song.wav",          cmd_play },
    { "media",    "open the Media Player",                   cmd_media },
    { "pci",      "list the devices on the PCI bus",         cmd_pci },
    { "net",      "network card and address (also: ipconfig)", cmd_net },
    { "mouse",    "what the mouse driver sees",              cmd_mouse },
    { "ipconfig", NULL,                                      cmd_net },
    { "ping",     "check a computer answers: ping example.com", cmd_ping },
    { "host",     "look up a name's address: host example.com", cmd_host },
    { "wget",     "download a file: wget http://site/file",   cmd_wget },
    { "web",      "open Kestrel Web: web [address]",          cmd_web },
    { "settings", "open Settings",                           cmd_settings },
    { "color",    "change the text color",                   cmd_color },
    { "chars",    "show every character in the font",        cmd_chars },
    { "history",  "commands you've typed (Up/Down recall)",  cmd_history },
    { "ls",       "list a folder (also: dir)",               cmd_ls },
    { "dir",      NULL,                                      cmd_ls },
    { "cd",       "change folder: cd Documents, cd .., cd /", cmd_cd },
    { "pwd",      "show the current folder",                 cmd_pwd },
    { "cat",      "show a text file (also: type)",           cmd_cat },
    { "type",     NULL,                                      cmd_cat },
    { "mkdir",    "make a folder",                           cmd_mkdir },
    { "rm",       "delete a file or empty folder (also: del)", cmd_rm },
    { "del",      NULL,                                      cmd_rm },
    { "cp",       "copy a file: cp notes.txt backup.txt",    cmd_cp },
    { "mv",       "move or rename: mv old.txt new.txt",      cmd_mv },
    { "write",    "write text to a file: write hi.txt Hello", cmd_write },
    { "df",       "disk and free space",                     cmd_df },
    { "files",    "open the Files window",                   cmd_files },
    { "notepad",  "open Notepad: notepad [file]",            cmd_notepad },
    { "windows",  "list open windows",                       cmd_windows },
    { "ps",       "list running programs",                   cmd_ps },
    { "kill",     "stop a program: kill <pid>",              cmd_kill },
    { "run",      "run a program: run hello (or just: hello)", cmd_run },
    { "term",     "open another terminal",                   cmd_term },
    { "sketch",   "open Sketch: sketch [picture.bmp]",       cmd_sketch },
    { "info",     "open the About window",                   cmd_aboutwin },
    { "exit",     "close this terminal",                     cmd_exit },
    { "crash",    "crash on purpose to see the error screen", cmd_crash },
    { "reboot",   "restart the computer",                    cmd_reboot },
    { "shutdown", "stop Kestrel",                            cmd_shutdown },
};
#define NCOMMANDS ((int)(sizeof commands / sizeof commands[0]))

static void cmd_help(int argc, char **argv)
{
    kprintf("Commands (put names with spaces in \"quotes\"):\n");
    for (int i = 0; i < NCOMMANDS; i++) {
        if (!commands[i].help)
            continue;
        color(C_HEAD);
        kprintf("  %-10s", commands[i].name);
        text_color();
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
        if (*p == '"') {
            argv[argc++] = ++p;
            while (*p && *p != '"') p++;
        } else {
            argv[argc++] = p;
            while (*p && *p != ' ') p++;
        }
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
    if (launch(argc, argv))
        return;
    color(C_ERR);
    kprintf("Unknown command: %s", argv[0]);
    color(C_DIM);
    kprintf("  (type 'help')\n");
    text_color();
}

/* ------------------------------------------------------------------ */
/* line editing, driven by key events from the window manager          */
/* ------------------------------------------------------------------ */
void shell_start(term_t *t)
{
    char vendor[13], brand[49];
    uint32_t feat;
    cpu_identify(vendor, brand, &feat);
    g_term_out = t;
    t->has_shell = true;
    color(C_HEAD);
    kprintf("Welcome to %s %s\n", OS_NAME, OS_VERSION);
    color(C_DIM);
    kprintf("%ux%u display, %u MB RAM, %s\n", g_boot.fb_width, g_boot.fb_height, pmm_ram_kb() / 1024,
            brand[0] ? brand : vendor);
    text_color();
    kprintf("Type 'help' for commands, 'ls' to look at the disk, or a program\n");
    kprintf("name like 'hello', 'guess' or 'bounce &' (they live in /Programs).\n");
    kprintf("New: JavaScript! Try 'snake' or 'mandelbrot', or 'js' for a prompt.\n\n");
    t->len = 0;
    t->hpos = hist_count;
    shell_prompt(t);
}

/* type a command into a terminal's shell as if from the keyboard (Files uses this) */
void shell_type(term_t *t, const char *cmd)
{
    for (; *cmd; cmd++) shell_key(t, (unsigned char)*cmd);
    shell_key(t, '\n');
}

void shell_key(term_t *t, int k)
{
    if (k == '\n') {
        t->line[t->len] = 0;
        term_putc(t, '\n');
        term_flush(t);
        klog("%s\n", t->line);
        char copy[LINE_MAX];
        strcpy(copy, t->line);
        add_history(t->line);
        t->len = 0;
        t->hpos = hist_count;
        g_term_out = t;
        execute(copy);
        if (!t->win->closing && !t->fg_pid && !t->job)
            shell_prompt(t);
    } else if (k == '\b') {
        if (t->len > 0) {
            t->len--;
            term_putc(t, '\b');
            term_flush(t);
        }
    } else if (k == 3) {                           /* Ctrl+C */
        g_term_out = t;
        kprintf("^C\n");
        t->len = 0;
        shell_prompt(t);
    } else if (k == 12) {                          /* Ctrl+L */
        t->line[t->len] = 0;
        term_clear(t);
        shell_prompt(t);
        term_write(t, t->line);
    } else if (k == KEY_UP || k == KEY_DOWN) {
        if (k == KEY_UP && t->hpos > 0) t->hpos--;
        else if (k == KEY_DOWN && t->hpos < hist_count) t->hpos++;
        else return;
        while (t->len > 0) { term_putc(t, '\b'); t->len--; }
        if (t->hpos < hist_count) {
            strncpy(t->line, history[t->hpos], LINE_MAX - 1);
            t->line[LINE_MAX - 1] = 0;
            t->len = (int)strlen(t->line);
            term_write(t, t->line);
        }
        term_flush(t);
    } else if (k >= 32 && k < 127 && t->len < LINE_MAX - 1) {
        t->line[t->len++] = (char)k;
        term_putc(t, (char)k);
        term_flush(t);
    }
}
