/* Kestrel OS - file commands for the shell */
#include "kernel.h"

#define C_DIR  0x8AB4FFu
#define C_DIM  0x8A939Cu
#define C_ERR  0xFF7A6Bu
#define MAXLIST 256

static void color(uint32_t c) { if (g_term_out) g_term_out->fg = c; }
static void plain(void) { if (g_term_out) g_term_out->fg = g_term_out->text_color; }

static void fail(const char *what, const char *path, int err)
{
    color(C_ERR);
    kprintf("%s: %s: %s\n", what, path, fs_strerror(err));
    plain();
}

static bool need_fs(void)
{
    if (fs_ready())
        return true;
    color(C_ERR);
    kprintf("No disk: Kestrel couldn't find its FAT32 partition.\n");
    plain();
    return false;
}

static void abs_path(const char *p, char *out) { fs_join(g_term_out->cwd, p, out); }

void fs_sort_entries(struct fs_info *a, int n)
{
    for (int i = 1; i < n; i++) {
        struct fs_info tmp = a[i];
        int j = i - 1;
        while (j >= 0) {
            bool after = (a[j].is_dir != tmp.is_dir) ? tmp.is_dir : false;
            if (a[j].is_dir == tmp.is_dir) {
                const char *x = a[j].name, *y = tmp.name;
                while (*x && ((*x | 32) == (*y | 32))) { x++; y++; }
                after = ((*x | 32) > (*y | 32));
            }
            if (!after) break;
            a[j + 1] = a[j];
            j--;
        }
        a[j + 1] = tmp;
    }
}

void fs_format_size(uint32_t bytes, char *out, size_t n)
{
    if (bytes < 1024) ksnprintf(out, n, "%u bytes", bytes);
    else if (bytes < 1024 * 1024) ksnprintf(out, n, "%u KB", (bytes + 1023) / 1024);
    else ksnprintf(out, n, "%u.%u MB", bytes / (1024 * 1024), (bytes % (1024 * 1024)) * 10 / (1024 * 1024));
}

void cmd_ls(int argc, char **argv)
{
    if (!need_fs()) return;
    char path[256];
    abs_path(argc > 1 ? argv[1] : ".", path);
    struct fs_info *list = kmalloc(sizeof(struct fs_info) * MAXLIST);
    if (!list) return;
    int n = fs_list(path, list, MAXLIST);
    if (n < 0) {
        fail("ls", path, n);
        kfree(list);
        return;
    }
    fs_sort_entries(list, n);
    uint32_t bytes = 0;
    int dirs = 0;
    for (int i = 0; i < n; i++) {
        struct fs_info *f = &list[i];
        color(C_DIM);
        kprintf("  %04d-%02d-%02d %02d:%02d  ", (f->date >> 9) + 1980, (f->date >> 5) & 15, f->date & 31,
                f->time >> 11, (f->time >> 5) & 63);
        if (f->is_dir) {
            kprintf("%10s  ", "<folder>");
            color(C_DIR);
            dirs++;
        } else {
            plain();
            kprintf("%10u  ", f->size);
            bytes += f->size;
        }
        kprintf("%s\n", f->name);
        plain();
    }
    color(C_DIM);
    kprintf("  %d file%s (%u bytes), %d folder%s, %u KB free\n", n - dirs, n - dirs == 1 ? "" : "s",
            bytes, dirs, dirs == 1 ? "" : "s", fs_free_kb());
    plain();
    kfree(list);
}

void cmd_cd(int argc, char **argv)
{
    if (!need_fs()) return;
    char path[256];
    abs_path(argc > 1 ? argv[1] : "/", path);
    struct fs_info info;
    int r = fs_stat(path, &info);
    if (r) { fail("cd", path, r); return; }
    if (!info.is_dir) { fail("cd", path, FS_ENOTDIR); return; }
    strcpy(g_term_out->cwd, path);
}

void cmd_pwd(int argc, char **argv) { kprintf("%s\n", g_term_out->cwd); }

void cmd_cat(int argc, char **argv)
{
    if (!need_fs()) return;
    if (argc < 2) { kprintf("Usage: cat <file>\n"); return; }
    char path[256];
    abs_path(argv[1], path);
    void *data;
    uint32_t size;
    int r = fs_read(path, &data, &size);
    if (r) { fail("cat", path, r); return; }
    char *s = data;
    uint32_t shown = size > 16384 ? 16384 : size;
    char chunk[257];
    int n = 0;
    for (uint32_t i = 0; i < shown; i++) {
        char c = s[i];
        if (c == '\r') continue;
        if ((unsigned char)c < 32 && c != '\n' && c != '\t') c = '.';
        chunk[n++] = c;
        if (n == 256) { chunk[n] = 0; term_write(g_term_out, chunk); n = 0; }
    }
    chunk[n] = 0;
    term_write(g_term_out, chunk);
    if (shown && s[shown - 1] != '\n') kprintf("\n");
    if (shown < size) {
        color(C_DIM);
        kprintf("(showing the first 16 KB of %u bytes)\n", size);
        plain();
    }
    kfree(data);
}

void cmd_mkdir(int argc, char **argv)
{
    if (!need_fs()) return;
    if (argc < 2) { kprintf("Usage: mkdir <folder>\n"); return; }
    char path[256];
    abs_path(argv[1], path);
    int r = fs_mkdir(path);
    if (r) fail("mkdir", path, r);
}

void cmd_rm(int argc, char **argv)
{
    if (!need_fs()) return;
    if (argc < 2) { kprintf("Usage: rm <file or empty folder>\n"); return; }
    char path[256];
    abs_path(argv[1], path);
    int r = fs_remove(path);
    if (r) fail("rm", path, r);
}

/* if dst is a folder, append the source's name */
static void into_folder(const char *src, char *dst)
{
    struct fs_info info;
    if (fs_stat(dst, &info) == 0 && info.is_dir) {
        const char *base = src;
        for (const char *p = src; *p; p++)
            if (*p == '/') base = p + 1;
        char tmp[256];
        ksnprintf(tmp, sizeof tmp, "%s/%s", strcmp(dst, "/") ? dst : "", base);
        strcpy(dst, tmp);
    }
}

void cmd_cp(int argc, char **argv)
{
    if (!need_fs()) return;
    if (argc < 3) { kprintf("Usage: cp <file> <destination>\n"); return; }
    char src[256], dst[256];
    abs_path(argv[1], src);
    abs_path(argv[2], dst);
    into_folder(src, dst);
    void *data;
    uint32_t size;
    int r = fs_read(src, &data, &size);
    if (r) { fail("cp", src, r); return; }
    r = fs_write(dst, data, size);
    kfree(data);
    if (r) fail("cp", dst, r);
}

void cmd_mv(int argc, char **argv)
{
    if (!need_fs()) return;
    if (argc < 3) { kprintf("Usage: mv <path> <new name or folder>\n"); return; }
    char src[256], dst[256];
    abs_path(argv[1], src);
    abs_path(argv[2], dst);
    into_folder(src, dst);
    int r = fs_rename(src, dst);
    if (r) fail("mv", src, r);
}

void cmd_write(int argc, char **argv)
{
    if (!need_fs()) return;
    if (argc < 2) { kprintf("Usage: write <file> <text...>\n"); return; }
    char path[256], text[512];
    abs_path(argv[1], path);
    int n = 0;
    for (int i = 2; i < argc && n < 500; i++)
        n += ksnprintf(text + n, sizeof text - (size_t)n, "%s%s", argv[i], i + 1 < argc ? " " : "");
    n += ksnprintf(text + n, sizeof text - (size_t)n, "\r\n");
    int r = fs_write(path, text, (uint32_t)n);
    if (r) fail("write", path, r);
}

void cmd_df(int argc, char **argv)
{
    kprintf("Disk driver:  %s\n", disk_driver());
    kprintf("Disk size:    %u MB (%u sectors)\n", disk_sectors() / 2048, disk_sectors());
    if (!fs_ready()) {
        kprintf("File system:  none found\n");
        return;
    }
    uint32_t total = fs_total_kb(), free_kb = fs_free_kb();
    kprintf("File system:  FAT32, label \"%s\"\n", fs_label());
    kprintf("Space:        %u KB free of %u KB (%u%% used)\n", free_kb, total,
            total ? (total - free_kb) * 100 / total : 0);
}

void cmd_files(int argc, char **argv)
{
    char path[256];
    abs_path(argc > 1 ? argv[1] : ".", path);
    files_open(path);
}

void cmd_notepad(int argc, char **argv)
{
    if (argc > 1) {
        char path[256];
        abs_path(argv[1], path);
        notepad_open(path);
    } else {
        notepad_open(NULL);
    }
}
