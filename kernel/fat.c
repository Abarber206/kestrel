/* Kestrel OS - FAT32 file system
 *
 * Reads and writes the FAT32 partition on the boot disk, including long
 * file names, so files are shared with Windows, macOS, Linux and phones.
 *
 * Files are read and written whole (fs_read / fs_write), which keeps the
 * driver simple. Metadata goes through a small write-back sector cache
 * that is flushed at the end of every operation.
 */
#include "kernel.h"

#define EOC 0x0FFFFFFFu

static struct {
    bool mounted;
    uint32_t part_lba, spc, reserved, nfats, fat_size, root_clus, fsinfo;
    uint32_t fat_lba, data_lba, nclusters, clus_bytes;
    uint32_t free_count, next_free;
    char label[12];
} fs;

/* ------------------------------------------------------------------ */
/* sector cache                                                        */
/* ------------------------------------------------------------------ */
#define NCACHE 64
static struct {
    uint32_t lba, used;
    bool valid, dirty;
    uint8_t data[512];
} cache[NCACHE];
static uint32_t cache_clock;
static bool io_error, modified;
static uint32_t generation, fsi_free = 0xFFFFFFFF, fsi_next;
uint32_t fs_generation(void) { return generation; }

static bool flush_entry(int i)
{
    if (cache[i].valid && cache[i].dirty) {
        if (!disk_write(cache[i].lba, 1, cache[i].data)) {
            io_error = true;
            return false;
        }
        cache[i].dirty = false;
    }
    return true;
}

static uint8_t *cache_get(uint32_t lba)
{
    int victim = 0;
    for (int i = 0; i < NCACHE; i++) {
        if (cache[i].valid && cache[i].lba == lba) {
            cache[i].used = ++cache_clock;
            return cache[i].data;
        }
        if (!cache[i].valid || cache[i].used < cache[victim].used)
            victim = i;
    }
    if (cache[victim].valid && !flush_entry(victim))
        return NULL;
    cache[victim].valid = false;
    if (!disk_read(lba, 1, cache[victim].data)) {
        io_error = true;
        return NULL;
    }
    cache[victim].lba = lba;
    cache[victim].valid = true;
    cache[victim].dirty = false;
    cache[victim].used = ++cache_clock;
    return cache[victim].data;
}

static void cache_dirty(uint32_t lba)
{
    for (int i = 0; i < NCACHE; i++)
        if (cache[i].valid && cache[i].lba == lba)
            cache[i].dirty = true;
    modified = true;
}

static void cache_drop(uint32_t lba, uint32_t count)     /* data written around the cache */
{
    for (int i = 0; i < NCACHE; i++)
        if (cache[i].valid && cache[i].lba >= lba && cache[i].lba < lba + count)
            cache[i].valid = false;
}

static bool sync(void)
{
    if (fs.free_count != fsi_free || fs.next_free != fsi_next) {
        uint8_t *s = cache_get(fs.part_lba + fs.fsinfo);
        if (s && *(uint32_t *)s == 0x41615252) {
            *(uint32_t *)(s + 488) = fs.free_count;
            *(uint32_t *)(s + 492) = fs.next_free;
            cache_dirty(fs.part_lba + fs.fsinfo);
        }
        fsi_free = fs.free_count;
        fsi_next = fs.next_free;
    }
    bool ok = true;
    for (int i = 0; i < NCACHE; i++)
        ok &= flush_entry(i);
    return ok;
}

/* ------------------------------------------------------------------ */
/* the FAT                                                             */
/* ------------------------------------------------------------------ */
static bool is_eoc(uint32_t v) { return v >= 0x0FFFFFF8u; }
static bool valid_clus(uint32_t c) { return c >= 2 && c < fs.nclusters + 2; }
static uint32_t clus_lba(uint32_t c) { return fs.data_lba + (c - 2) * fs.spc; }

static uint32_t fat_get(uint32_t c)
{
    uint32_t off = c * 4;
    uint8_t *s = cache_get(fs.fat_lba + off / 512);
    if (!s)
        return EOC;
    return *(uint32_t *)(s + off % 512) & 0x0FFFFFFF;
}

static void fat_set(uint32_t c, uint32_t v)
{
    uint32_t off = c * 4;
    for (uint32_t i = 0; i < fs.nfats; i++) {
        uint32_t lba = fs.fat_lba + i * fs.fat_size + off / 512;
        uint8_t *s = cache_get(lba);
        if (!s)
            return;
        uint32_t *e = (uint32_t *)(s + off % 512);
        *e = (*e & 0xF0000000u) | (v & 0x0FFFFFFF);
        cache_dirty(lba);
    }
}

static uint32_t alloc_cluster(uint32_t prev)
{
    if (fs.free_count == 0)
        return 0;
    uint32_t c = valid_clus(fs.next_free) ? fs.next_free : 2;
    for (uint32_t n = 0; n < fs.nclusters; n++, c++) {
        if (!valid_clus(c))
            c = 2;
        if (fat_get(c) == 0) {
            fat_set(c, EOC);
            if (prev)
                fat_set(prev, c);
            fs.free_count--;
            fs.next_free = c + 1;
            return c;
        }
    }
    fs.free_count = 0;
    return 0;
}

static void free_chain(uint32_t c)
{
    for (uint32_t guard = 0; valid_clus(c) && guard < fs.nclusters; guard++) {
        uint32_t next = fat_get(c);
        fat_set(c, 0);
        fs.free_count++;
        if (c < fs.next_free)
            fs.next_free = c;
        if (is_eoc(next) || next == 0)
            break;
        c = next;
    }
}

static bool zero_cluster(uint32_t c)
{
    for (uint32_t i = 0; i < fs.spc; i++) {
        uint8_t *s = cache_get(clus_lba(c) + i);
        if (!s)
            return false;
        memset(s, 0, 512);
        cache_dirty(clus_lba(c) + i);
    }
    return true;
}

/* ------------------------------------------------------------------ */
/* directory entries                                                   */
/* ------------------------------------------------------------------ */
struct fentry {
    char name[256];
    char short_name[13];
    uint8_t attr;
    uint32_t clus, size;
    uint16_t wdate, wtime;
    uint32_t first, idx;           /* first entry (LFN start) and the 8.3 entry */
};

/* pointer to entry `idx` of the directory starting at `dclus` */
static uint8_t *dir_entry(uint32_t dclus, uint32_t idx, uint32_t *lba_out, bool extend)
{
    uint32_t per = fs.clus_bytes / 32;
    uint32_t c = dclus;
    for (uint32_t i = 0; i < idx / per; i++) {
        uint32_t next = fat_get(c);
        if (is_eoc(next) || !valid_clus(next)) {
            if (!extend)
                return NULL;
            next = alloc_cluster(c);
            if (!next || !zero_cluster(next))
                return NULL;
        }
        c = next;
    }
    uint32_t within = idx % per;
    uint32_t lba = clus_lba(c) + within / 16;
    uint8_t *s = cache_get(lba);
    if (!s)
        return NULL;
    *lba_out = lba;
    return s + (within % 16) * 32;
}

static uint8_t lfn_checksum(const uint8_t *n)
{
    uint8_t sum = 0;
    for (int i = 0; i < 11; i++)
        sum = (uint8_t)(((sum & 1) ? 0x80 : 0) + (sum >> 1) + n[i]);
    return sum;
}

static char lower(char c) { return (c >= 'A' && c <= 'Z') ? c + 32 : c; }
static char upper(char c) { return (c >= 'a' && c <= 'z') ? c - 32 : c; }

static void short_to_str(const uint8_t *e, char *out, bool apply_case)
{
    int n = 0;
    uint8_t nt = apply_case ? e[12] : 0;
    for (int i = 0; i < 8 && e[i] != ' '; i++) {
        char c = (i == 0 && e[0] == 0x05) ? (char)0xE5 : (char)e[i];
        out[n++] = (nt & 0x08) ? lower(c) : c;
    }
    if (e[8] != ' ') {
        out[n++] = '.';
        for (int i = 8; i < 11 && e[i] != ' '; i++)
            out[n++] = (nt & 0x10) ? lower((char)e[i]) : (char)e[i];
    }
    out[n] = 0;
}

static const int lfn_off[13] = { 1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30 };

/* read the next real entry (skipping deleted, labels, "." and "..") */
static bool dir_next(uint32_t dclus, uint32_t *pos, struct fentry *fe)
{
    char lfn[256];
    bool have = false;
    uint8_t sum = 0;
    uint32_t first = 0;
    for (;;) {
        uint32_t lba, idx = (*pos)++;
        uint8_t *e = dir_entry(dclus, idx, &lba, false);
        if (!e || e[0] == 0x00)
            return false;
        if (e[0] == 0xE5) { have = false; continue; }
        if (e[11] == 0x0F) {
            if (e[0] & 0x40) {
                memset(lfn, 0, sizeof lfn);
                have = true;
                sum = e[13];
                first = idx;
            }
            if (!have || e[13] != sum) { have = false; continue; }
            int base = ((e[0] & 0x1F) - 1) * 13;
            for (int k = 0; k < 13; k++) {
                uint16_t ch = (uint16_t)(e[lfn_off[k]] | (e[lfn_off[k] + 1] << 8));
                if (ch == 0 || ch == 0xFFFF || base + k >= 255)
                    break;
                lfn[base + k] = ch < 128 ? (char)ch : '?';
            }
            continue;
        }
        if (e[11] & 0x08) { have = false; continue; }   /* volume label */
        if (e[0] == '.') { have = false; continue; }    /* "." and ".." */

        short_to_str(e, fe->short_name, false);
        if (have && lfn_checksum(e) == sum && lfn[0]) {
            strcpy(fe->name, lfn);
            fe->first = first;
        } else {
            short_to_str(e, fe->name, true);
            fe->first = idx;
        }
        fe->idx = idx;
        fe->attr = e[11];
        fe->clus = (uint32_t)(*(uint16_t *)(e + 20)) << 16 | *(uint16_t *)(e + 26);
        fe->size = *(uint32_t *)(e + 28);
        fe->wtime = *(uint16_t *)(e + 22);
        fe->wdate = *(uint16_t *)(e + 24);
        return true;
    }
}

static int name_cmp(const char *a, const char *b)
{
    while (*a && lower(*a) == lower(*b)) { a++; b++; }
    return (unsigned char)lower(*a) - (unsigned char)lower(*b);
}

static bool find_in(uint32_t dclus, const char *name, struct fentry *fe)
{
    uint32_t pos = 0;
    while (dir_next(dclus, &pos, fe))
        if (name_cmp(fe->name, name) == 0 || name_cmp(fe->short_name, name) == 0)
            return true;
    return false;
}

/* ------------------------------------------------------------------ */
/* paths                                                               */
/* ------------------------------------------------------------------ */
void fs_join(const char *cwd, const char *path, char *out)
{
    char tmp[512];
    if (path[0] == '/')
        strncpy(tmp, path, sizeof tmp - 1);
    else
        ksnprintf(tmp, sizeof tmp, "%s/%s", cwd, path);
    tmp[sizeof tmp - 1] = 0;

    char *parts[64];
    int n = 0;
    char *p = tmp;
    while (*p) {
        while (*p == '/') *p++ = 0;
        if (!*p) break;
        char *s = p;
        while (*p && *p != '/') p++;
        if (*p) *p++ = 0;
        if (strcmp(s, ".") == 0) continue;
        if (strcmp(s, "..") == 0) { if (n) n--; continue; }
        if (n < 64) parts[n++] = s;
    }
    int len = 0;
    out[0] = 0;
    for (int i = 0; i < n && len < 250; i++)
        len += ksnprintf(out + len, (size_t)(256 - len), "/%s", parts[i]);
    if (n == 0)
        strcpy(out, "/");
}

/* walk an absolute normalized path; the root is a directory entry too */
static int lookup(const char *path, struct fentry *fe)
{
    memset(fe, 0, sizeof *fe);
    fe->attr = 0x10;
    fe->clus = fs.root_clus;
    strcpy(fe->name, "/");
    char comp[256];
    const char *p = path;
    while (*p) {
        while (*p == '/') p++;
        if (!*p) break;
        int n = 0;
        while (*p && *p != '/' && n < 255) comp[n++] = *p++;
        comp[n] = 0;
        if (!(fe->attr & 0x10))
            return FS_ENOTDIR;
        uint32_t dclus = fe->clus ? fe->clus : fs.root_clus;
        if (!find_in(dclus, comp, fe))
            return io_error ? FS_EIO : FS_ENOENT;
    }
    return 0;
}

/* split "/a/b/c" into parent directory cluster and "c" */
static int parent_of(const char *path, uint32_t *dclus, char *name)
{
    const char *slash = path;
    for (const char *p = path; *p; p++)
        if (*p == '/') slash = p;
    strncpy(name, slash + 1, 255);
    name[255] = 0;
    char dir[256];
    int dl = (int)(slash - path);
    memcpy(dir, path, (size_t)dl);
    dir[dl] = 0;
    if (!dir[0]) strcpy(dir, "/");
    if (!name[0])
        return FS_EINVAL;
    struct fentry d;
    int r = lookup(dir, &d);
    if (r) return r;
    if (!(d.attr & 0x10)) return FS_ENOTDIR;
    *dclus = d.clus ? d.clus : fs.root_clus;
    return 0;
}

static bool valid_name(const char *n)
{
    if (!n[0] || strlen(n) > 255 || strcmp(n, ".") == 0 || strcmp(n, "..") == 0)
        return false;
    for (const char *p = n; *p; p++)
        if ((unsigned char)*p < 32 || strchr("\\/:*?\"<>|", *p))
            return false;
    return true;
}

/* ------------------------------------------------------------------ */
/* creating entries                                                    */
/* ------------------------------------------------------------------ */
static void fat_now(uint16_t *date, uint16_t *time)
{
    struct rtc_time t;
    rtc_read(&t);
    *date = (uint16_t)(((t.year - 1980) << 9) | (t.month << 5) | t.day);
    *time = (uint16_t)((t.hour << 11) | (t.minute << 5) | (t.second / 2));
}

static bool short_exists(uint32_t dclus, const uint8_t *n11)
{
    for (uint32_t i = 0;; i++) {
        uint32_t lba;
        uint8_t *e = dir_entry(dclus, i, &lba, false);
        if (!e || e[0] == 0)
            return false;
        if (e[0] != 0xE5 && e[11] != 0x0F && memcmp(e, n11, 11) == 0)
            return true;
    }
}

static bool sfn_char(char c)
{
    return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') ||
           strchr("!#$%&'()-@^_`{}~", c) != NULL;
}

/* choose the 8.3 name; returns true if a long name entry is needed */
static bool make_short(uint32_t dclus, const char *name, uint8_t n11[11], uint8_t *ntres)
{
    memset(n11, ' ', 11);
    *ntres = 0;
    const char *dot = NULL;
    for (const char *p = name; *p; p++)
        if (*p == '.') dot = p;
    int blen = dot ? (int)(dot - name) : (int)strlen(name);
    int elen = dot ? (int)strlen(dot + 1) : 0;

    /* fits 8.3 exactly? (one dot, valid characters, consistent case) */
    bool fits = blen >= 1 && blen <= 8 && elen <= 3 && (!dot || elen > 0);
    int bu = 0, bl = 0, eu = 0, el = 0;
    for (int i = 0; fits && name[i]; i++) {
        char c = name[i];
        if (name + i == dot) continue;
        if (c == '.' || !sfn_char(c)) { fits = false; break; }
        bool in_ext = dot && name + i > dot;
        if (c >= 'A' && c <= 'Z') { if (in_ext) eu++; else bu++; }
        if (c >= 'a' && c <= 'z') { if (in_ext) el++; else bl++; }
    }
    if (fits && !(bu && bl) && !(eu && el)) {
        for (int i = 0; i < blen; i++) n11[i] = (uint8_t)upper(name[i]);
        for (int i = 0; i < elen; i++) n11[8 + i] = (uint8_t)upper(dot[1 + i]);
        if (bl) *ntres |= 0x08;
        if (el) *ntres |= 0x10;
        if (n11[0] == 0xE5) n11[0] = 0x05;
        return false;
    }

    /* long name: build a "BASIS~N.EXT" alias */
    char basis[9], ext[4];
    int b = 0, x = 0;
    for (int i = 0; i < blen && b < 6; i++) {
        char c = upper(name[i]);
        if (c == ' ' || c == '.') continue;
        basis[b++] = sfn_char(c) ? c : '_';
    }
    if (!b) basis[b++] = '_';
    for (int i = 0; i < elen && x < 3; i++) {
        char c = upper(dot[1 + i]);
        if (c == ' ') continue;
        ext[x++] = sfn_char(c) ? c : '_';
    }
    for (int num = 1; num < 1000000; num++) {
        char tail[8];
        int tl = ksnprintf(tail, sizeof tail, "~%d", num);
        int keep = b;
        if (keep + tl > 8) keep = 8 - tl;
        memset(n11, ' ', 11);
        memcpy(n11, basis, (size_t)keep);
        memcpy(n11 + keep, tail, (size_t)tl);
        memcpy(n11 + 8, ext, (size_t)x);
        if (!short_exists(dclus, n11))
            break;
    }
    return true;
}

/* find `n` consecutive free slots; returns the index of the first */
static uint32_t find_slots(uint32_t dclus, int n)
{
    uint32_t start = 0;
    int run = 0;
    for (uint32_t i = 0;; i++) {
        uint32_t lba;
        uint8_t *e = dir_entry(dclus, i, &lba, false);
        if (!e || e[0] == 0x00)
            return run ? start : i;        /* everything from here on is free */
        if (e[0] == 0xE5) {
            if (run++ == 0) start = i;
            if (run == n) return start;
        } else {
            run = 0;
        }
    }
}

static int create_entry(uint32_t dclus, const char *name, uint8_t attr, uint32_t clus, uint32_t size,
                        uint16_t date, uint16_t time)
{
    uint8_t n11[11], ntres;
    bool lfn = make_short(dclus, name, n11, &ntres);
    int nl = lfn ? (int)((strlen(name) + 12) / 13) : 0;
    uint32_t start = find_slots(dclus, nl + 1);
    uint8_t sum = lfn_checksum(n11);
    int len = (int)strlen(name);

    for (int k = nl; k >= 1; k--) {
        uint32_t lba;
        uint8_t *e = dir_entry(dclus, start + (uint32_t)(nl - k), &lba, true);
        if (!e) return FS_ENOSPC;
        memset(e, 0, 32);
        e[0] = (uint8_t)(k | (k == nl ? 0x40 : 0));
        e[11] = 0x0F;
        e[13] = sum;
        for (int j = 0; j < 13; j++) {
            int ci = (k - 1) * 13 + j;
            uint16_t ch = ci < len ? (uint8_t)name[ci] : (ci == len ? 0x0000 : 0xFFFF);
            e[lfn_off[j]] = ch & 0xFF;
            e[lfn_off[j] + 1] = ch >> 8;
        }
        cache_dirty(lba);
    }
    uint32_t lba;
    uint8_t *e = dir_entry(dclus, start + (uint32_t)nl, &lba, true);
    if (!e) return FS_ENOSPC;
    memset(e, 0, 32);
    memcpy(e, n11, 11);
    e[11] = attr;
    e[12] = ntres;
    *(uint16_t *)(e + 14) = time;
    *(uint16_t *)(e + 16) = date;
    *(uint16_t *)(e + 18) = date;
    *(uint16_t *)(e + 20) = (uint16_t)(clus >> 16);
    *(uint16_t *)(e + 22) = time;
    *(uint16_t *)(e + 24) = date;
    *(uint16_t *)(e + 26) = (uint16_t)clus;
    *(uint32_t *)(e + 28) = size;
    cache_dirty(lba);
    return 0;
}

static void delete_entries(uint32_t dclus, const struct fentry *fe)
{
    for (uint32_t i = fe->first; i <= fe->idx; i++) {
        uint32_t lba;
        uint8_t *e = dir_entry(dclus, i, &lba, false);
        if (e) {
            e[0] = 0xE5;
            cache_dirty(lba);
        }
    }
}

/* ------------------------------------------------------------------ */
/* data transfer, in runs of contiguous clusters                       */
/* ------------------------------------------------------------------ */
static bool chain_io(uint32_t first, uint8_t *buf, uint32_t size, bool write)
{
    uint32_t c = first, done = 0;
    uint8_t *tail = NULL;
    while (done < size) {
        if (!valid_clus(c))
            return false;
        uint32_t run = 1;                       /* clusters c, c+1, ... in a row */
        uint32_t next = fat_get(c);
        while (next == c + run && run < 64 && done + (run + 1) * fs.clus_bytes <= size) {
            run++;
            next = fat_get(c + run - 1);
        }
        uint32_t bytes = run * fs.clus_bytes;
        bool ok;
        if (done + bytes <= size) {
            ok = write ? disk_write(clus_lba(c), run * fs.spc, buf + done)
                       : disk_read(clus_lba(c), run * fs.spc, buf + done);
        } else {                                /* last, partial cluster */
            if (!tail && !(tail = kmalloc(fs.clus_bytes)))
                return false;
            uint32_t rest = size - done;
            if (write) {
                memset(tail, 0, fs.clus_bytes);
                memcpy(tail, buf + done, rest);
                ok = disk_write(clus_lba(c), fs.spc, tail);
            } else {
                ok = disk_read(clus_lba(c), fs.spc, tail);
                memcpy(buf + done, tail, rest);
            }
            bytes = rest;
            run = 1;
        }
        if (write)
            cache_drop(clus_lba(c), run * fs.spc);
        if (!ok) {
            kfree(tail);
            return false;
        }
        done += bytes;
        c = run > 1 ? fat_get(c + run - 1) : next;
        if (done < size && is_eoc(c)) {
            kfree(tail);
            return false;
        }
    }
    kfree(tail);
    return true;
}

/* ------------------------------------------------------------------ */
/* public API                                                          */
/* ------------------------------------------------------------------ */
bool fs_mount(void)
{
    static uint8_t sec[512];
    if (!disk_read(0, 1, sec) || sec[510] != 0x55 || sec[511] != 0xAA)
        return false;
    fs.part_lba = 0;
    for (int i = 0; i < 4; i++) {
        uint8_t *p = sec + 446 + i * 16;
        uint8_t type = p[4];
        if (type == 0x0B || type == 0x0C || type == 0x1B || type == 0x1C) {
            fs.part_lba = *(uint32_t *)(p + 8);
            break;
        }
    }
    if (!fs.part_lba || !disk_read(fs.part_lba, 1, sec))
        return false;
    uint16_t bps = *(uint16_t *)(sec + 11);
    fs.spc = sec[13];
    fs.reserved = *(uint16_t *)(sec + 14);
    fs.nfats = sec[16];
    uint16_t root_entries = *(uint16_t *)(sec + 17);
    uint32_t total = *(uint16_t *)(sec + 19);
    if (!total) total = *(uint32_t *)(sec + 32);
    fs.fat_size = *(uint32_t *)(sec + 36);
    fs.root_clus = *(uint32_t *)(sec + 44);
    fs.fsinfo = *(uint16_t *)(sec + 48);
    if (bps != 512 || !fs.spc || (fs.spc & (fs.spc - 1)) || root_entries || !fs.fat_size || !fs.nfats) {
        klog("fat: partition at %u is not FAT32 with 512-byte sectors\n", fs.part_lba);
        return false;
    }
    memcpy(fs.label, sec + 71, 11);
    fs.label[11] = 0;
    for (int i = 10; i >= 0 && fs.label[i] == ' '; i--) fs.label[i] = 0;
    fs.fat_lba = fs.part_lba + fs.reserved;
    fs.data_lba = fs.fat_lba + fs.nfats * fs.fat_size;
    fs.nclusters = (total - (fs.data_lba - fs.part_lba)) / fs.spc;
    fs.clus_bytes = fs.spc * 512;
    uint32_t max_by_fat = fs.fat_size * 128 - 2;
    if (fs.nclusters > max_by_fat) fs.nclusters = max_by_fat;

    fs.free_count = 0xFFFFFFFF;
    uint8_t *fi = cache_get(fs.part_lba + fs.fsinfo);
    if (fi && *(uint32_t *)fi == 0x41615252 && *(uint32_t *)(fi + 484) == 0x61417272) {
        fs.free_count = fsi_free = *(uint32_t *)(fi + 488);
        fs.next_free = fsi_next = *(uint32_t *)(fi + 492);
    }
    if (fs.free_count > fs.nclusters) {                 /* unknown: count it */
        fs.free_count = 0;
        for (uint32_t c = 2; c < fs.nclusters + 2; c++)
            if (fat_get(c) == 0) fs.free_count++;
    }
    fs.mounted = true;
    klog("fat: FAT32 '%s' at %u, %u clusters of %u bytes, %u free\n", fs.label, fs.part_lba,
         fs.nclusters, fs.clus_bytes, fs.free_count);
    return true;
}

bool fs_ready(void) { return fs.mounted; }
const char *fs_label(void) { return fs.label; }
uint32_t fs_total_kb(void) { return fs.nclusters * (fs.clus_bytes / 512) / 2; }
uint32_t fs_free_kb(void) { return fs.free_count * (fs.clus_bytes / 512) / 2; }

static void fill_info(const struct fentry *fe, struct fs_info *out)
{
    strncpy(out->name, fe->name, sizeof out->name - 1);
    out->name[sizeof out->name - 1] = 0;
    out->size = fe->size;
    out->is_dir = (fe->attr & 0x10) != 0;
    out->date = fe->wdate;
    out->time = fe->wtime;
}

static int finish(int r)
{
    if (!sync() && r == 0)
        r = FS_EIO;
    if (modified && r == 0)
        generation++;
    modified = false;
    if (io_error && r == 0)
        r = FS_EIO;
    io_error = false;
    return r;
}

int fs_stat(const char *path, struct fs_info *out)
{
    if (!fs.mounted) return FS_ENOFS;
    struct fentry fe;
    int r = lookup(path, &fe);
    if (r == 0) fill_info(&fe, out);
    return finish(r);
}

int fs_list(const char *path, struct fs_info *out, int max)
{
    if (!fs.mounted) return FS_ENOFS;
    struct fentry fe;
    int r = lookup(path, &fe);
    if (r) return finish(r);
    if (!(fe.attr & 0x10)) return finish(FS_ENOTDIR);
    uint32_t dclus = fe.clus ? fe.clus : fs.root_clus, pos = 0;
    int n = 0;
    while (n < max && dir_next(dclus, &pos, &fe))
        fill_info(&fe, &out[n++]);
    r = finish(0);
    return r ? r : n;
}

int fs_read(const char *path, void **data, uint32_t *size)
{
    if (!fs.mounted) return FS_ENOFS;
    struct fentry fe;
    int r = lookup(path, &fe);
    if (r) return finish(r);
    if (fe.attr & 0x10) return finish(FS_EISDIR);
    uint8_t *buf = kmalloc(fe.size + 1);
    if (!buf) return finish(FS_ENOSPC);
    if (fe.size && !chain_io(fe.clus, buf, fe.size, false)) {
        kfree(buf);
        return finish(FS_EIO);
    }
    buf[fe.size] = 0;
    *data = buf;
    *size = fe.size;
    return finish(0);
}

int fs_write(const char *path, const void *data, uint32_t size)
{
    if (!fs.mounted) return FS_ENOFS;
    uint32_t dclus;
    char name[256];
    int r = parent_of(path, &dclus, name);
    if (r) return finish(r);
    if (!valid_name(name)) return finish(FS_EINVAL);

    struct fentry fe;
    bool exists = find_in(dclus, name, &fe);
    if (exists && (fe.attr & 0x10)) return finish(FS_EISDIR);
    uint32_t need = (size + fs.clus_bytes - 1) / fs.clus_bytes;
    uint32_t have = 0;
    if (exists)
        for (uint32_t c = fe.clus; valid_clus(c) && have <= need; c = fat_get(c)) have++;
    if (need > fs.free_count + have) return finish(FS_ENOSPC);
    if (exists && fe.clus) free_chain(fe.clus);

    uint32_t first = 0, prev = 0;
    for (uint32_t i = 0; i < need; i++) {
        uint32_t c = alloc_cluster(prev);
        if (!c) {
            if (first) free_chain(first);
            return finish(FS_ENOSPC);
        }
        if (!first) first = c;
        prev = c;
    }
    if (size && !chain_io(first, (uint8_t *)data, size, true)) {
        free_chain(first);
        return finish(FS_EIO);
    }

    uint16_t date, time;
    fat_now(&date, &time);
    if (exists) {
        uint32_t lba;
        uint8_t *e = dir_entry(dclus, fe.idx, &lba, false);
        if (!e) return finish(FS_EIO);
        *(uint16_t *)(e + 20) = (uint16_t)(first >> 16);
        *(uint16_t *)(e + 26) = (uint16_t)first;
        *(uint32_t *)(e + 28) = size;
        *(uint16_t *)(e + 22) = time;
        *(uint16_t *)(e + 24) = date;
        *(uint16_t *)(e + 18) = date;
        e[11] |= 0x20;
        cache_dirty(lba);
        return finish(0);
    }
    return finish(create_entry(dclus, name, 0x20, first, size, date, time));
}

int fs_mkdir(const char *path)
{
    if (!fs.mounted) return FS_ENOFS;
    uint32_t dclus;
    char name[256];
    int r = parent_of(path, &dclus, name);
    if (r) return finish(r);
    if (!valid_name(name)) return finish(FS_EINVAL);
    struct fentry fe;
    if (find_in(dclus, name, &fe)) return finish(FS_EEXIST);
    uint32_t c = alloc_cluster(0);
    if (!c) return finish(FS_ENOSPC);
    if (!zero_cluster(c)) return finish(FS_EIO);

    uint16_t date, time;
    fat_now(&date, &time);
    uint32_t lba;
    uint32_t parent = dclus == fs.root_clus ? 0 : dclus;
    for (int i = 0; i < 2; i++) {
        uint8_t *e = dir_entry(c, (uint32_t)i, &lba, false);
        memset(e, ' ', 11);
        e[0] = '.';
        if (i) e[1] = '.';
        e[11] = 0x10;
        uint32_t target = i ? parent : c;
        *(uint16_t *)(e + 20) = (uint16_t)(target >> 16);
        *(uint16_t *)(e + 26) = (uint16_t)target;
        *(uint16_t *)(e + 22) = time;
        *(uint16_t *)(e + 24) = date;
        cache_dirty(lba);
    }
    r = create_entry(dclus, name, 0x10, c, 0, date, time);
    if (r) free_chain(c);
    return finish(r);
}

int fs_remove(const char *path)
{
    if (!fs.mounted) return FS_ENOFS;
    if (strcmp(path, "/") == 0) return FS_EINVAL;
    uint32_t dclus;
    char name[256];
    int r = parent_of(path, &dclus, name);
    if (r) return finish(r);
    struct fentry fe;
    if (!find_in(dclus, name, &fe)) return finish(FS_ENOENT);
    if (fe.attr & 0x10) {
        struct fentry child;
        uint32_t pos = 0;
        if (dir_next(fe.clus, &pos, &child)) return finish(FS_ENOTEMPTY);
    }
    if (fe.clus) free_chain(fe.clus);
    delete_entries(dclus, &fe);
    return finish(0);
}

int fs_rename(const char *from, const char *to)
{
    if (!fs.mounted) return FS_ENOFS;
    size_t fl = strlen(from);
    if (strcmp(from, "/") == 0 || (strncmp(to, from, fl) == 0 && to[fl] == '/'))
        return FS_EINVAL;                          /* can't move a folder into itself */
    uint32_t sdir, ddir;
    char sname[256], dname[256];
    int r = parent_of(from, &sdir, sname);
    if (!r) r = parent_of(to, &ddir, dname);
    if (r) return finish(r);
    if (!valid_name(dname)) return finish(FS_EINVAL);
    struct fentry fe, other;
    if (!find_in(sdir, sname, &fe)) return finish(FS_ENOENT);
    if (find_in(ddir, dname, &other) && !(ddir == sdir && other.idx == fe.idx))
        return finish(FS_EEXIST);

    r = create_entry(ddir, dname, fe.attr, fe.clus, fe.size, fe.wdate, fe.wtime);
    if (r) return finish(r);
    delete_entries(sdir, &fe);
    if ((fe.attr & 0x10) && ddir != sdir) {        /* fix the moved folder's ".." */
        uint32_t lba;
        uint8_t *e = dir_entry(fe.clus, 1, &lba, false);
        if (e && e[0] == '.' && e[1] == '.') {
            uint32_t parent = ddir == fs.root_clus ? 0 : ddir;
            *(uint16_t *)(e + 20) = (uint16_t)(parent >> 16);
            *(uint16_t *)(e + 26) = (uint16_t)parent;
            cache_dirty(lba);
        }
    }
    return finish(0);
}

const char *fs_strerror(int e)
{
    switch (e) {
    case FS_ENOENT: return "not found";
    case FS_EEXIST: return "already exists";
    case FS_ENOTDIR: return "not a folder";
    case FS_EISDIR: return "is a folder";
    case FS_ENOSPC: return "disk full";
    case FS_EIO: return "disk error";
    case FS_EINVAL: return "invalid name";
    case FS_ENOTEMPTY: return "folder not empty";
    case FS_ENOFS: return "no disk";
    }
    return "error";
}
