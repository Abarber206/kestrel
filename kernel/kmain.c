/* Kestrel OS - kernel main */
#include "kernel.h"

struct bootinfo g_boot;
struct e820_entry g_mmap[64];
uint32_t g_mmap_count;

static void ok(const char *msg)
{
    uint32_t fg, bg;
    console_get_color(&fg, &bg);
    console_set_color(0x8A939C, bg);
    kprintf("[ ");
    console_set_color(0x7FD67F, bg);
    kprintf("ok");
    console_set_color(0x8A939C, bg);
    kprintf(" ] ");
    console_set_color(fg, bg);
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
    fb_set_font((const uint8_t *)bi->font_addr);
    klog("boot: drive %x, kernel %u sectors, %u memory map entries\n",
         g_boot.boot_drive, g_boot.kernel_sectors, g_mmap_count);
    klog("boot: video %ux%ux%u mode %x at %x\n", g_boot.fb_width, g_boot.fb_height,
         g_boot.fb_bpp, g_boot.vbe_mode, g_boot.fb_addr);

    gdt_init();
    idt_init();
    pic_init();
    pmm_init(g_mmap, g_mmap_count);
    vmm_init(g_boot.fb_addr, g_boot.fb_pitch * g_boot.fb_height);
    heap_init();
    fb_init(&g_boot);
    gui_desktop();

    char msg[96];
    ok("CPU tables ready (GDT, IDT, TSS)");
    ksnprintf(msg, sizeof msg, "Memory: %u MB RAM, %u MB free, paging on",
              pmm_ram_kb() / 1024, pmm_free_pages() / 256);
    ok(msg);
    ksnprintf(msg, sizeof msg, "Display: %ux%u, %u-bit color", g_boot.fb_width, g_boot.fb_height, g_boot.fb_bpp);
    ok(msg);

    timer_init(100);
    ok("Timer running at 100 Hz");
    keyboard_init();
    ok("Keyboard ready");
    sti();

    klog("boot complete\n");
    shell_run();
}
