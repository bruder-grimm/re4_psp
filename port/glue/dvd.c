/* dvd.c - DVD glue: use the installed asset index when present, or a development disc image and its FST.
 * Reads run on a worker thread that sets the command block
 * busy, reads, then calls the completion callback under the interrupt lock like the drive interrupt would. */
#include <pspkernel.h>
#include <pspiofilemgr.h>
#include <string.h>
#include <stdlib.h>
#include <malloc.h>
#include <ctype.h>
#include <stdio.h>
#include "glue.h"

static const char *paths[] = {"", "host0:/re4.gcm", "umd0:/re4.gcm", 0}; /* "" = <glue_root>re4.gcm */
static SceUID disc = -1;
/* optional second image (re4_2.gcm): its files that disc 1 lacks follow disc 1's entries */
static SceUID disc2 = -1;
#define D2 0x80000000u /* flag on a startAddr / offset: the byte lives in disc 2 */
#define DVD_STATE_CANCELED 10
static u32 disc1_entry_count; /* entries of disc 1's FST; nent = disc1_entry_count + disc 2's extra files */
static u32 *extra_entry_offset,
    *extra_entry_length; /* per extra entry (e - disc1_entry_count): disc 2 offset, length */
static DVDDiskID disk_id;
static u32 nent, fst_size;
static int installed_assets;
static u8 *fst;
static char **names; /* full path of each entry, lower case, no leading '/' */

static u32 be32(const u8 *p) { return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3]; }
static int valid_fst(const u8 *b, u32 size, u32 *count)
{
    if (!b || size < 12) {
        return 0;
    }
    u32 n = be32(b + 8);
    if (!n || n > size / 12) {
        return 0;
    }
    u32 str = n * 12;
    for (u32 i = 1; i < n; i++) {
        const u8 *e = b + i * 12;
        u32 off = be32(e) & 0xFFFFFFu;
        if (off >= size - str || !memchr(b + str + off, 0, size - str - off)) {
            return 0;
        }
        if (e[0]) {
            u32 next = be32(e + 8);
            if (next <= i || next > n) {
                return 0;
            }
        }
    }
    *count = n;
    return 1;
}

static int disc_read(void *dst, u32 len, u32 off)
{
    SceUID fd = off & D2 ? disc2 : disc;
    off &= ~D2;
    if (sceIoLseek(fd, (SceOff)off, PSP_SEEK_SET) < 0) {
        return -1;
    }
    u32 got = 0;
    while (got < len) {
        int n = sceIoRead(fd, (u8 *)dst + got, len - got > 0x100000 ? 0x100000 : len - got);
        if (n <= 0) {
            return got ? (int)got : -1;
        }
        got += (u32)n;
    }
    return (int)got;
}

static int build_names(const u8 *fst, char **names, u32 i, u32 end, const char *prefix, u32 strtab)
{
    while (i < end) {
        const u8 *e = fst + i * 12;
        const char *nm = (const char *)fst + strtab + (be32(e) & 0xFFFFFF);
        size_t lp = strlen(prefix), ln = strlen(nm);
        char *full = malloc(lp + ln + 2);
        if (!full) {
            return 0;
        }
        memcpy(full, prefix, lp);
        for (size_t k = 0; k < ln; k++) {
            full[lp + k] = (char)tolower((unsigned char)nm[k]);
        }
        full[lp + ln] = 0;
        names[i] = full;
        if (e[0]) { /* a directory: its entries run to `next` */
            u32 next = be32(e + 8);
            if (next <= i || next > end) {
                free(full);
                names[i] = 0;
                return 0;
            }
            char *dir = malloc(lp + ln + 2);
            if (!dir) {
                free(full);
                names[i] = 0;
                return 0;
            }
            memcpy(dir, full, lp + ln);
            dir[lp + ln] = '/';
            dir[lp + ln + 1] = 0;
            int ok = build_names(fst, names, i + 1, next, dir, strtab);
            free(dir);
            if (!ok) {
                return 0;
            }
            i = next;
        } else {
            i++;
        }
    }
    return 1;
}

static void dvd_disc2_close(void)
{
    if (disc2 >= 0) {
        sceIoClose(disc2);
    }
    disc2 = -1;
}

/* disc 2 (optional): append the files whose path disc 1 lacks as entries disc1_entry_count... (callers hold no lock:
 * start-up only)
 */
static void dvd_open_disc2(void)
{
    disc2 = glue_switch_open("re4_2.gcm");
    if (disc2 < 0) {
        glue_log("dvd: no disc 2 image\n");
        return;
    }
    u8 hdr[0x440];
    SceOff d2sz = sceIoLseek(disc2, 0, PSP_SEEK_END);
    if (d2sz < sizeof hdr || disc_read(hdr, sizeof hdr, D2) != sizeof hdr) {
        glue_log("dvd: disc 2 header unreadable\n");
        dvd_disc2_close();
        return;
    }
    u32 n2 = 0, fo = be32(hdr + 0x424), fs = be32(hdr + 0x428);
    if (fs < 12 || fs > 0x7FFFFFFFu || fo > (u32)d2sz || fs > (u32)d2sz - fo) {
        glue_log("dvd: disc 2 FST bounds invalid\n");
        dvd_disc2_close();
        return;
    }
    u8 *f2 = malloc(fs);
    if (!f2 || disc_read(f2, fs, fo | D2) < (int)fs) {
        glue_log("dvd: disc 2 FST unreadable\n");
        free(f2);
        dvd_disc2_close();
        return;
    }
    if (!valid_fst(f2, fs, &n2)) {
        glue_log("dvd: disc 2 FST malformed\n");
        free(f2);
        dvd_disc2_close();
        return;
    }
    char **nm2 = calloc(n2, sizeof *nm2);
    if (!nm2) {
        free(f2);
        dvd_disc2_close();
        return;
    }
    nm2[0] = "";
    if (!build_names(f2, nm2, 1, n2, "", n2 * 12)) {
        for (u32 i = 1; i < n2; i++) {
            free(nm2[i]);
        }
        free(nm2);
        free(f2);
        dvd_disc2_close();
        return;
    }
    u32 extra = 0;
    char **nn = realloc(names, (disc1_entry_count + n2) * sizeof *names);
    u32 *xs = calloc(n2, 4), *xl = calloc(n2, 4);
    if (!nn || !xs || !xl) {
        if (nn) {
            names = nn;
        }
        free(xs);
        free(xl);
        for (u32 i = 1; i < n2; i++) {
            free(nm2[i]);
        }
        free(nm2);
        free(f2);
        dvd_disc2_close();
        return;
    }
    names = nn;
    for (u32 i = 1; i < n2; i++) {
        if (f2[i * 12]) {
            continue; /* directories: not opened by the game */
        }
        u32 j;
        for (j = 1; j < disc1_entry_count; j++) {
            if (names[j] && !strcmp(names[j], nm2[i])) {
                break;
            }
        }
        if (j < disc1_entry_count) {
            continue;
        }
        names[disc1_entry_count + extra] = nm2[i];
        nm2[i] = 0;
        xs[extra] = be32(f2 + i * 12 + 4) | D2;
        xl[extra] = be32(f2 + i * 12 + 8);
        extra++;
    }
    extra_entry_offset = xs;
    extra_entry_length = xl;
    nent = disc1_entry_count + extra;
    glue_log("dvd: disc 2: %u extra files\n", extra);
    for (u32 i = 1; i < n2; i++) {
        free(nm2[i]);
    }
    free(nm2);
    free(f2);
}

/* files.idx (port/tools/asset_index.py): a line per file, "path" or "path<TAB>size" */
static u32 *indexed_size; /* per entry, 0 = not in the index */
static int dvd_open_assets(void)
{
    char path[320];
    snprintf(path, sizeof path, "%sdisc/files.idx", glue_root);
    SceUID fd = sceIoOpen(path, PSP_O_RDONLY, 0);
    if (fd < 0) {
        return 0;
    }
    SceOff size = sceIoLseek(fd, 0, PSP_SEEK_END);
    if (size <= 0 || size > 256 * 1024) {
        glue_fatal("Invalid asset index: %s\n", path);
    }
    char *index = malloc((size_t)size + 1);
    if (!index || sceIoLseek(fd, 0, PSP_SEEK_SET) < 0 || sceIoRead(fd, index, (u32)size) != size ||
        index[size - 1] != '\n') {
        glue_fatal("Cannot read asset index: %s\n", path);
    }
    sceIoClose(fd);
    index[size] = 0;
    nent = 1;
    for (SceOff i = 0; i < size; ++i) {
        nent += index[i] == '\n';
    }
    names = calloc(nent, sizeof *names);
    indexed_size = calloc(nent, sizeof *indexed_size);
    if (!names || !indexed_size) {
        glue_fatal("Asset name table allocation failed\n");
    }
    names[0] = "";
    char *line = index;
    for (u32 i = 1; i < nent; ++i) {
        char *end = strchr(line, '\n');
        if (!end || end == line || end - line >= 255 || *line == '/' || memchr(line, ':', end - line)) {
            glue_fatal("Invalid asset path: %s\n", path);
        }
        *end = 0;
        char *tab = strchr(line, '\t');
        if (tab) {
            *tab = 0;
            indexed_size[i] = strtoul(tab + 1, 0, 10);
        }
        if (strstr(line, "..") || strchr(line, '\\')) {
            glue_fatal("Invalid asset path: %s\n", path);
        }
        if (i > 1 && strcmp(names[i - 1], line) >= 0) {
            glue_fatal("Asset index is not sorted: %s\n", path);
        }
        names[i] = line;
        line = end + 1;
    }
    memcpy(disk_id.gameName, "G4BE", 4);
    memcpy(disk_id.company, "08", 2);
    fst_size = (u32)size;
    installed_assets = 1;
    glue_log("dvd: installed assets, %u files\n", nent - 1);
    return 1;
}

static int dvd_open_disc(void)
{
    glue_lock();
    if (installed_assets || disc >= 0 || dvd_open_assets()) {
        glue_unlock();
        return 1;
    }
    for (int k = 0; paths[k]; k++) {
        char p[160];
        snprintf(p, sizeof p, "%s", paths[k][0] ? paths[k] : glue_root);
        if (!paths[k][0]) {
            strncat(p, "re4.gcm", sizeof p - strlen(p) - 1);
        }
        disc = sceIoOpen(p, PSP_O_RDONLY, 0);
        if (disc >= 0) {
            glue_log("dvd: disc image %s\n", p);
            break;
        }
    }
    if (disc < 0) {
        glue_fatal("Game assets missing.\n Install the converted assets in %sdisc/\n", glue_root);
    }
    u8 hdr[0x440];
    SceOff dsz = sceIoLseek(disc, 0, PSP_SEEK_END);
    if (dsz < sizeof hdr || disc_read(hdr, sizeof hdr, 0) != sizeof hdr || be32(hdr + 0x1C) != 0xC2339F3Du) {
        glue_fatal("Not a GameCube disc image: %sre4.gcm\n (short or unreadable file?)\n", glue_root);
    }
    memcpy(&disk_id, hdr, sizeof disk_id);
    u32 fst_off = be32(hdr + 0x424);
    fst_size = be32(hdr + 0x428);
    if (fst_size < 12 || fst_size > 0x7FFFFFFFu || fst_off > (u32)dsz || fst_size > (u32)dsz - fst_off) {
        glue_fatal("Disc FST bounds invalid\n");
    }
    fst = malloc(fst_size);
    if (!fst || disc_read(fst, fst_size, fst_off) != (int)fst_size || !valid_fst(fst, fst_size, &nent)) {
        glue_fatal("Disc FST malformed or unreadable\n");
    }
    names = calloc(nent, sizeof *names);
    if (!names) {
        glue_fatal("Disc FST name table allocation failed\n");
    }
    names[0] = "";
    if (!build_names(fst, names, 1, nent, "", nent * 12)) {
        glue_fatal("Disc FST names could not be built\n");
    }
    disc1_entry_count = nent;
    dvd_open_disc2();
    glue_log("dvd: %.4s%.2s disc %u, %u entries\n", disk_id.gameName, disk_id.company, disk_id.diskNumber, nent);
    glue_unlock();
    return 1;
}

s32 DVDConvertPathToEntrynum(const char *path)
{
    dvd_open_disc();
    while (*path == '/') {
        path++;
    }
    char low[256];
    size_t n = 0;
    for (; path[n] && n < sizeof low - 1; n++) {
        low[n] = (char)tolower((unsigned char)(path[n] == '\\' ? '/' : path[n]));
    }
    low[n] = 0;
    if (installed_assets) {
        u32 first = 1, end = nent;
        while (first < end) {
            u32 mid = first + (end - first) / 2;
            int order = strcmp(names[mid], low);
            if (order == 0) {
                static u8 *seen; /* PSP port: test log (PS2-only asset trace): each opened path once */
                if (!seen) {
                    seen = calloc(nent, 1);
                }
                if (seen && !seen[mid]) {
                    seen[mid] = 1;
                    glue_log("dvd: open %s\n", names[mid]);
                }
                return (s32)mid;
            }
            if (order < 0) {
                first = mid + 1;
            } else {
                end = mid;
            }
        }
    } else {
        for (u32 i = 1; i < nent; i++) {
            if (names[i] && !strcmp(names[i], low)) {
                return (s32)i;
            }
        }
    }
    glue_log("dvd: no file %s\n", path);
    return -1;
}

static u32 converted_size(u32 e);
BOOL DVDFastOpen(s32 entry, DVDFileInfo *fi)
{
    dvd_open_disc();
    if (entry <= 0 || (u32)entry >= nent || ((u32)entry < disc1_entry_count && fst[entry * 12])) {
        return 0;
    }
    memset(fi, 0, sizeof *fi);
    if (installed_assets) {
        fi->startAddr = (u32)entry;
        fi->length = converted_size((u32)entry);
        return fi->length != 0;
    }
    if ((u32)entry >= disc1_entry_count) {
        fi->startAddr = extra_entry_offset[entry - disc1_entry_count];
        fi->length = extra_entry_length[entry - disc1_entry_count];
    } else {
        fi->startAddr = be32(fst + entry * 12 + 4);
        fi->length = be32(fst + entry * 12 + 8);
    }
    /* a converted file can be larger (rooms: decompressed) */
    u32 cl = converted_size((u32)entry);
    if (cl) {
        fi->length = cl;
    }
    return 1;
}
BOOL DVDOpen(const char *path, DVDFileInfo *fi)
{
    s32 e = DVDConvertPathToEntrynum(path);
    return e > 0 && DVDFastOpen(e, fi);
}
BOOL DVDClose(DVDFileInfo *fi)
{
    (void)fi;
    return 1;
}
void *DVDGetFSTLocation(void)
{
    dvd_open_disc();
    return (void *)(0x80000000u + 0x01800000u - fst_size);
}

/* ------------------------------------------------------------------ converted files (port/tools/conv.py) */
/* The converted files are read through a few open handles: a PSP allows only about ten open
 * files (PPSSPP many more), so the least recently used one is closed when another is needed. One semaphore covers the
 * handle cache and the disc image, which two threads read (the DVD worker and the game thread's opens). */
static s8 *converted_state;   /* per entry: 0 = not checked, -1 = no converted file, 1 = converted */
static u32 *converted_length; /* per converted entry: its size */
#define NFD 5
static struct {
    int key;
    SceUID fd;
    u32 used;
} fd_cache[NFD];
static u32 fd_tick, fd_opens, fd_retry;
static SceUID fd_sema = -1;
static void fd_lock(void)
{
    if (fd_sema < 0) {
        fd_sema = sceKernelCreateSema("re4_files", 0, 1, 1, 0);
    }
    glue_defer_suspend_begin();
    sceKernelWaitSema(fd_sema, 1, 0);
}
static void fd_unlock(void)
{
    sceKernelSignalSema(fd_sema, 1);
    glue_defer_suspend_end();
}
/* the open handle for key (entry number), opening path if needed; caller holds fd_lock */
static SceUID fd_get(int key, const char *path)
{
    int slot = -1;
    for (int i = 0; i < NFD; i++) {
        if (fd_cache[i].fd > 0 && fd_cache[i].key == key) {
            fd_cache[i].used = ++fd_tick;
            return fd_cache[i].fd;
        }
    }
    for (int tries = 0; tries < 3; tries++) {
        slot = -1;
        for (int i = 0; i < NFD; i++) {
            if (fd_cache[i].fd <= 0) {
                slot = i;
                break;
            }
            if (slot < 0 || fd_cache[i].used < fd_cache[slot].used) {
                slot = i;
            }
        }
        if (fd_cache[slot].fd > 0) {
            sceIoClose(fd_cache[slot].fd);
            fd_cache[slot].fd = 0;
        }
        SceUID f = sceIoOpen(path, PSP_O_RDONLY, 0);
        fd_opens++;
        if (f >= 0) {
            fd_cache[slot].key = key;
            fd_cache[slot].fd = f;
            fd_cache[slot].used = ++fd_tick;
            return f;
        }
        if ((u32)f == 0x80010002u) {
            return f; /* not found */
        }
        /* too many open files (or a card hiccup): close more */
        fd_retry++;
        glue_log("dvd: open %s failed %08x, closing handles (%u opens, %u retries)\n", path, (unsigned)f, fd_opens,
                 fd_retry);
        for (int i = 0; i < NFD; i++) {
            if (fd_cache[i].fd > 0 && tries) {
                sceIoClose(fd_cache[i].fd);
                fd_cache[i].fd = 0;
            }
        }
        sceKernelDelayThread(2000);
    }
    return -1;
}

void glue_dvd_stats(u32 *opens, u32 *retries)
{
    *opens = fd_opens;
    *retries = fd_retry;
}

const char *glue_converted_dir = "disc/";

/* the converted file of entry e: its handle, or < 0 (none); caller holds fd_lock */
static SceUID converted_fd(u32 e)
{
    if (!converted_state) {
        converted_state = calloc(nent, 1);
        converted_length = calloc(nent, sizeof *converted_length);
    }
    if (converted_state[e] < 0) {
        return -1;
    }
    char path[320];
    snprintf(path, sizeof path, "%s%s%s", glue_root, glue_converted_dir, names[e]);
    if (!converted_state[e] && (gx_dbg & 0x4000)) { /* test: slow file opens (0..50 ms) */
        static u32 rs;
        if (!rs) {
            rs = 4242u + ((u32)gx_dbg >> 16) * 31337u;
        }
        rs = rs * 1103515245u + 12345u;
        sceKernelDelayThread((rs >> 16) % 50000);
    }
    SceUID f = fd_get((int)e, path);
    if (converted_state[e]) {
        return f;
    }
    if (f < 0) {
        converted_state[e] = -1;
        size_t l = strlen(names[e]);
        if (l > 4 && (!strcmp(names[e] + l - 4, ".das") || !strcmp(names[e] + l - 4, ".drs") ||
                      !strcmp(names[e] + l - 4, ".dat"))) {
            glue_log("dvd: NOT CONVERTED (big-endian) %s\n", names[e]);
        }
        return -1;
    }
    SceOff end = sceIoLseek(f, 0, PSP_SEEK_END);
    if (indexed_size && indexed_size[e] && end != indexed_size[e]) {
        glue_fatal("%s%s\n has %u bytes instead of %u.\n Copy the disc folder again.\n", glue_converted_dir, names[e],
                   (unsigned)end, (unsigned)indexed_size[e]);
    }
    converted_length[e] = end > 0 ? (u32)end : 0;
    converted_state[e] = 1;
    glue_log("dvd: converted %s\n", names[e]);
    const char *type = strrchr(names[e], '.');
    if (type && (!strcmp(type, ".das") || !strcmp(type, ".drs") || !strcmp(type, ".dat") || !strcmp(type, ".tpl") ||
                 !strcmp(type, ".bin"))) {
        ge_store_file_opened(e, names[e]); /* .bin: an item's model; the others have no geometry */
    }
    return f;
}
static u32 converted_size(u32 e)
{
    if (indexed_size && indexed_size[e]) {
        return indexed_size[e]; /* the game's thread asks; an open costs 17-34 ms on a memory stick */
    }
    fd_lock();
    u32 n = converted_fd(e) >= 0 ? converted_length[e] : 0;
    fd_unlock();
    return n;
}
static int read_entry(u32 start, void *dst, u32 len, u32 off)
{
    u32 e;
    if (installed_assets) {
        e = start;
    } else if (start & D2) {
        for (e = disc1_entry_count; e < nent; e++) {
            if (extra_entry_offset[e - disc1_entry_count] == start && extra_entry_length[e - disc1_entry_count] != 0) {
                break;
            }
        }
    } else {
        for (e = 1; e < disc1_entry_count; e++) {
            if (!fst[e * 12] && be32(fst + e * 12 + 4) == start && be32(fst + e * 12 + 8) != 0) {
                break;
            }
        }
        if (e == disc1_entry_count) {
            e = nent;
        }
    }
    fd_lock();
    SceUID f = e < nent ? converted_fd(e) : -1;
    ge_store_file_read(e);
    int r;
    if (f >= 0) {
        if (sceIoLseek(f, (SceOff)off, PSP_SEEK_SET) < 0) {
            r = -1;
        } else {
            u32 got = 0;
            while (got < len) {
                int n = sceIoRead(f, (u8 *)dst + got, len - got);
                if (n <= 0) {
                    break;
                }
                got += (u32)n;
            }
            /* past the end: the disc would give the next bytes */
            if (got < len) {
                memset((u8 *)dst + got, 0, len - got);
            }
            r = (int)len;
        }
    } else {
        r = installed_assets ? -1 : disc_read(dst, len, start + off);
        if (r >= 0 && (u32)r < len) {
            memset((u8 *)dst + r, 0, len - (u32)r);
            r = (int)len;
        }
    }
    fd_unlock();
    /* VRAM texture copies made from this memory are stale (gx/texture_binding.inl) */
    glue_tex_range_written(dst, len);
    return r;
}

/* ------------------------------------------------------------------ the read worker */
#define NQ 64
static DVDFileInfo *read_queue[NQ];
static DVDCBCallback q_cancel[NQ];
static u8 q_canceled[NQ];
static u32 queue_head, queue_tail;
static DVDFileInfo *active_fi;
static DVDCBCallback active_cancel;
static int active_canceled;
static SceUID queue_sema = -1;

void re4_fpu_noexc(void);
static int worker(SceSize a, void *p)
{
    (void)a;
    (void)p;
    re4_fpu_noexc();
    for (;;) {
        sceKernelWaitSema(queue_sema, 1, 0);
        glue_lock();
        u32 qi = queue_head % NQ;
        DVDFileInfo *fi = queue_head != queue_tail ? read_queue[qi] : 0;
        DVDCBCallback cancel = queue_head != queue_tail ? q_cancel[qi] : 0;
        int canceled = queue_head != queue_tail ? q_canceled[qi] : 0;
        if (fi) {
            read_queue[qi] = 0;
            q_cancel[qi] = 0;
            q_canceled[qi] = 0;
            active_fi = fi;
            active_cancel = cancel;
            active_canceled = canceled;
        }
        if (queue_head != queue_tail) {
            queue_head++;
        }
        glue_unlock();
        if (!fi) {
            continue;
        }
        DVDCommandBlock *cb = &fi->cb;
        if (!cancel && (gx_dbg & 0x2000)) { /* test: slow disc reads (0..30 ms per request) */
            static u32 rs;
            if (!rs) {
                rs = 777u + ((u32)gx_dbg >> 16) * 104729u;
            }
            rs = rs * 1103515245u + 12345u;
            sceKernelDelayThread((rs >> 16) % 30000);
        }
        int r = canceled ? 0 : read_entry(fi->startAddr, cb->addr, cb->length, cb->offset);
        glue_stress();
        glue_lock();
        cb->transferredSize = r > 0 ? (u32)r : 0;
        cb->state = active_canceled ? DVD_STATE_CANCELED : (r < 0 ? -1 : 0);
        if (active_canceled) {
            if (fi->callback) {
                fi->callback(-3, fi);
            }
            if (active_cancel) {
                active_cancel(0, cb);
            }
        } else if (fi->callback) {
            fi->callback(r < 0 ? -1 : (s32)cb->transferredSize, fi);
        }
        active_fi = 0;
        active_cancel = 0;
        active_canceled = 0;
        glue_unlock();
    }
    return 0;
}

BOOL DVDReadAsyncPrio(DVDFileInfo *fi, void *addr, s32 length, s32 offset, DVDCallback callback, s32 prio)
{
    (void)prio;
    dvd_open_disc();
    if (queue_sema < 0) {
        queue_sema = sceKernelCreateSema("re4_dvdq", 0, 0, NQ, 0);
        SceUID t = sceKernelCreateThread("re4_dvd", worker, 0x12, 32 * 1024, PSP_THREAD_ATTR_USER, 0);
        sceKernelStartThread(t, 0, 0);
    }
    glue_lock();
    if (queue_tail - queue_head >= NQ) {
        glue_unlock();
        return 0;
    }
    fi->cb.addr = addr;
    fi->cb.length = (u32)length;
    fi->cb.offset = (u32)offset;
    fi->cb.state = 1;
    fi->cb.transferredSize = 0;
    fi->callback = callback;
    u32 qi = queue_tail++ % NQ;
    read_queue[qi] = fi;
    q_cancel[qi] = 0;
    q_canceled[qi] = 0;
    glue_unlock();
    sceKernelSignalSema(queue_sema, 1);
    return 1;
}
s32 DVDReadPrio(DVDFileInfo *fi, void *addr, s32 length, s32 offset, s32 prio)
{
    (void)prio;
    dvd_open_disc();
    int r = read_entry(fi->startAddr, addr, (u32)length, (u32)offset);
    return r;
}

s32 DVDGetCommandBlockStatus(const DVDCommandBlock *cb) { return cb->state; }
s32 DVDGetDriveStatus(void) { return 0; }
u32 DVDGetTransferredSize(DVDFileInfo *fi) { return fi->cb.transferredSize; }
BOOL DVDCancelAsync(DVDCommandBlock *cb, DVDCBCallback callback)
{
    glue_lock();
    for (u32 n = queue_head; n < queue_tail; n++) {
        u32 qi = n % NQ;
        if (read_queue[qi] && &read_queue[qi]->cb == cb) {
            q_cancel[qi] = callback;
            q_canceled[qi] = 1;
            glue_unlock();
            return 1;
        }
    }
    if (active_fi && &active_fi->cb == cb) {
        active_cancel = callback;
        active_canceled = 1;
        glue_unlock();
        return 1;
    }
    glue_unlock();
    /* a block with no read in flight (the game cancels a request between two pieces) gets its callback
     * at once, as the SDK does for an ended block. Without it the request waited for the callback for ever and held
     * the DVD queue: every later background read (the map's room models) never started. */
    if (callback) {
        callback(0, cb);
    }
    return 1;
}
s32 DVDCancelAll(void) { return 0; }
DVDDiskID *DVDGetCurrentDiskID(void)
{
    dvd_open_disc();
    return &disk_id;
}
BOOL DVDCompareDiskID(const DVDDiskID *a, const DVDDiskID *b)
{
    (void)a;
    (void)b;
    return 1; /* disc swaps never happen: both images are open (re4_2.gcm is optional) */
}
BOOL DVDChangeDiskAsync(DVDCommandBlock *cb, DVDDiskID *id, DVDCBCallback callback)
{
    (void)id;
    if (callback) {
        callback(0, cb);
    }
    return 1;
}
DVDDiskID *DVDGenerateDiskID(DVDDiskID *id, const char *game, const char *company, u8 disk, u8 version)
{
    memset(id, 0, sizeof *id);
    if (game) {
        memcpy(id->gameName, game, 4);
    }
    if (company) {
        memcpy(id->company, company, 2);
    }
    id->diskNumber = disk;
    id->gameVersion = version;
    return id;
}
