/* Kestrel OS - kernel main */
#include "net.h"

struct bootinfo g_boot;
struct e820_entry g_mmap[64];
uint32_t g_mmap_count;

static void ok(const char *msg)
{
    term_t *t = g_term_out;
    uint32_t fg = t->fg;
    t->fg = 0x8A939C; kprintf("[ ");
    t->fg = 0x7FD67F; kprintf("ok");
    t->fg = 0x8A939C; kprintf(" ] ");
    t->fg = fg;
    kprintf("%s\n", msg);
}

void kmain(struct bootinfo *bi)
{
    serial_init();
    klog("\n%s %s kernel starting\n", OS_NAME, OS_VERSION);

    if (bi->magic != BOOTINFO_MAGIC) {
        klog("bad boot info (magic %x)\n", bi->magic);
        halt_forever();
    }
    memcpy(&g_boot, bi, sizeof g_boot);
    g_mmap_count = bi->mmap_count > 64 ? 64 : bi->mmap_count;
    memcpy(g_mmap, (void *)bi->mmap_addr, g_mmap_count * sizeof(struct e820_entry));
    gfx_set_font((const uint8_t *)bi->font_addr);
    klog("boot: drive %x, kernel %u sectors, %u memory map entries\n",
         g_boot.boot_drive, g_boot.kernel_sectors, g_mmap_count);
    klog("boot: video %ux%ux%u mode %x at %x\n", g_boot.fb_width, g_boot.fb_height,
         g_boot.fb_bpp, g_boot.vbe_mode, g_boot.fb_addr);

    gdt_init();
    idt_init();
    pic_init();
    pmm_init(g_mmap, g_mmap_count);
    vmm_init(g_boot.fb_addr, g_boot.fb_pitch * g_boot.fb_height);
    cpu_write_combining();                 /* fast writes to the screen on real PCs */
    heap_init();
    sched_init();
    fpu_init();
    fb_init(&g_boot);
    timer_init(100);
    keyboard_init();
    mouse_init();
    pci_init();
    bool have_disk = disk_init();
    bool have_fs = have_disk && fs_mount();
    if (have_fs)
        settings_load();
    sound_init();
    net_init();
    wm_init();

    term_t *t = term_open(false);
    if (!t)
        panic("Could not open the first terminal window");
    char msg[96];
    ok("CPU tables ready (GDT, IDT, TSS)");
    ksnprintf(msg, sizeof msg, "Memory: %u MB RAM, %u MB free, paging on",
              pmm_ram_kb() / 1024, pmm_free_pages() / 256);
    ok(msg);
    ksnprintf(msg, sizeof msg, "Display: %ux%u, %u-bit color", g_boot.fb_width, g_boot.fb_height, g_boot.fb_bpp);
    ok(msg);
    ok("Timer running at 100 Hz");
    ok("Keyboard ready");
    ksnprintf(msg, sizeof msg, "Mouse: %s", mouse_kind());
    ok(msg);
    ksnprintf(msg, sizeof msg, "Disk: %s", have_disk ? disk_driver() : "not available");
    ok(msg);
    if (have_fs) {
        ksnprintf(msg, sizeof msg, "File system: FAT32 \"%s\", %u MB free", fs_label(), fs_free_kb() / 1024);
        ok(msg);
    }
    ksnprintf(msg, sizeof msg, "PCI: %d devices", pci_count());
    ok(msg);
    ksnprintf(msg, sizeof msg, "Sound: %s", sound_device());
    ok(msg);
    {
        struct net_status ns;
        net_get_status(&ns);
        if (ns.card) ksnprintf(msg, sizeof msg, "Network: %s (getting an address...)", ns.card_name);
        else ksnprintf(msg, sizeof msg, "Network: no supported card (type 'pci' to see devices)");
        ok(msg);
    }
    ok("Window manager running");
    kprintf("\n");
    shell_start(t);

    sti();
    sound_event(SND_STARTUP);
    klog("boot complete\n");
    wm_run();
}
