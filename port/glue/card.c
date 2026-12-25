/* card.c - the GameCube memory card (CARD*) as one file, save.bin in the game's folder: the directory table is kept in
 * RAM, the card files stay on the memory stick (64 KB per save were missing in the game); a changed file is in RAM
 * until it is written. The whole card is written after every change. The game's own state machine (its slot screens)
 * drives it; every call completes at once. Save data is stored as the game wrote it (PSP byte order, read back by the
 * PSP only). One virtual card in slot A. was the system's save data utility; the PSP refused the call (80110388) while
 * the game showed "Save Successful". */
#include <pspiofilemgr.h>
#include <pspsysmem.h>
#include <pspthreadman.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "glue.h"

enum {
    OK = 0,
    WRONGDEVICE = -2,
    NOCARD = -3,
    NOFILE = -4,
    IOERROR = -5,
    EXIST = -7,
    NOENT = -8,
    INSSPACE = -9,
    NAMETOOLONG = -12
};
#define SECTOR 0x2000
#define BLOCKS \
    200 /* the game has 20 slots of 8 blocks and the system file of 1: never full (tester: full at 12 saves) */
#define NFILES 64   /* shortcut: 64 directory entries (the game needs 21), the real card has 127 */
#define STATSZ 0x6C /* CARDStat */

typedef struct {
    u32 used;
    char name[32];
    u32 length;
    u8 stat[STATSZ];
} Ent;
typedef struct {
    s32 chan, fileNo, offset, length;
    u16 iBlock, pad;
} FileInfo; /* CardFileInfo */

static Ent dir[NFILES];
#define COPY NFILES /* fdata[COPY]: the buffer of card_flush */
#define COPY_BYTES 0x8000
static u8 *fdata[NFILES + 1];     /* the contents of a card file while it is in RAM (new or changed), else 0 */
static SceUID fblock[NFILES + 1]; /* its partition block, 0 = from the C heap */
static u32 fat[NFILES];           /* where the file's contents are in save.bin */
static int loaded, dirty, last_result;

static void file_free(int i)
{
    if (fblock[i]) {
        sceKernelFreePartitionMemory(fblock[i]);
    } else {
        free(fdata[i]);
    }
    fdata[i] = 0;
    fblock[i] = 0;
}
/* zeroed. The draw caches can fill the C heap; saving failed then, with the PS2's blank error text ("dammy") on the
 * screen */
static int file_alloc(int i, u32 size)
{
    file_free(i);
    if ((fdata[i] = calloc(1, size))) {
        return 1;
    }
    SceUID id = sceKernelAllocPartitionMemory(2, "re4_save", PSP_SMEM_High, size, NULL);
    if (id < 0) {
        glue_log("card: no memory for a file of %u bytes\n", (unsigned)size);
        return 0;
    }
    fblock[i] = id;
    fdata[i] = sceKernelGetBlockHeadAddr(id);
    memset(fdata[i], 0, size);
    return 1;
}

static void save_path(char *p, int n, const char *name) { snprintf(p, n, "%s%s", glue_root, name); }

/* save.tmp is complete and save.bin removed: its new name. While that fails save.tmp is the only copy and is not
 * written again */
static int renaming;
static int rename_tmp(void)
{
    if (renaming) {
        char tmp[160], bin[160];
        save_path(tmp, sizeof tmp, "save.tmp");
        save_path(bin, sizeof bin, "save.bin");
        renaming = sceIoRename(tmp, bin) < 0;
    }
    return !renaming;
}
/* a piece of card file i from save.bin. 0 = not read */
static int file_read(SceUID f, int i, void *to, u32 off, u32 len)
{
    return sceIoLseek32(f, fat[i] + off, PSP_SEEK_SET) == (int)(fat[i] + off) && sceIoRead(f, to, len) == (int)len;
}
static int file_read_open(int i, void *to, u32 off, u32 len)
{
    char p[160];
    save_path(p, sizeof p, "save.bin");
    SceUID f = rename_tmp() ? sceIoOpen(p, PSP_O_RDONLY, 0) : -1;
    int ok = f >= 0 && file_read(f, i, to, off, len);
    if (f >= 0) {
        sceIoClose(f);
    }
    if (!ok) {
        glue_log("card: file %d not read (%u at %u)\n", i, (unsigned)len, (unsigned)off);
    }
    return ok;
}

/* save.tmp first, then in place of save.bin: a full stick or a pulled battery leaves the old save. 0 = written */
static int card_write(void)
{
    if (!rename_tmp()) {
        return IOERROR;
    }
    if (!dirty) {
        return OK;
    }
    char tmp[160], bin[160];
    save_path(tmp, sizeof tmp, "save.tmp");
    save_path(bin, sizeof bin, "save.bin");
    SceUID old = sceIoOpen(bin, PSP_O_RDONLY, 0); /* the unchanged files are copied from it */
    SceUID f = sceIoOpen(tmp, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
    int ok = f >= 0 && file_alloc(COPY, COPY_BYTES) && sceIoWrite(f, dir, sizeof dir) == sizeof dir;
    u32 n = sizeof dir, at[NFILES];
    for (int i = 0; ok && i < NFILES; i++) {
        if (!dir[i].used) {
            continue;
        }
        at[i] = n;
        for (u32 k = 0; ok && k < dir[i].length; k += COPY_BYTES) {
            u32 len = dir[i].length - k < COPY_BYTES ? dir[i].length - k : COPY_BYTES;
            ok = (fdata[i] || (old >= 0 && file_read(old, i, fdata[COPY], k, len))) &&
                 sceIoWrite(f, fdata[i] ? fdata[i] + k : fdata[COPY], len) == (int)len;
        }
        n += dir[i].length;
    }
    file_free(COPY);
    if (old >= 0) {
        sceIoClose(old);
    }
    if (f >= 0 && sceIoClose(f) < 0) {
        ok = 0;
    }
    if (!ok) { /* the card stays dirty and the changed files in RAM: the next change tries again */
        glue_log("card: %s: %u bytes NOT SAVED (save.tmp %08x)\n", bin, (unsigned)n, (unsigned)f);
        return IOERROR;
    }
    for (int i = 0; i < NFILES; i++) {
        if (dir[i].used) {
            fat[i] = at[i];
        }
        file_free(i);
    }
    dirty = 0;
    sceIoRemove(bin);
    renaming = 1;
    ok = rename_tmp();
    glue_log("card: %s: %u bytes %s\n", bin, (unsigned)n, ok ? "saved" : "NOT RENAMED");
    return ok ? OK : IOERROR;
}

/* The game saves in three writes in a row. On a PSP the second one failed at its start and the next one worked, but the
 * game had already shown "save failed": try again before saying so. */
static int card_flush(void)
{
    int r = card_write();
    for (int i = 0; r != OK && i < 5; i++) {
        sceKernelDelayThread(200 * 1000);
        r = card_write();
    }
    return r;
}

/* the directory from one file; 0 = not there or cut short (then nothing is kept) */
static int card_read(const char *name)
{
    char p[160];
    save_path(p, sizeof p, name);
    SceUID f = sceIoOpen(p, PSP_O_RDONLY, 0);
    if (f < 0) {
        return 0;
    }
    int ok = sceIoRead(f, dir, sizeof dir) == sizeof dir;
    u32 n = sizeof dir;
    for (int i = 0; ok && i < NFILES; i++) {
        if (dir[i].used) {
            ok = dir[i].length <= BLOCKS * SECTOR;
            fat[i] = n;
            n += dir[i].length;
        }
    }
    ok = ok && sceIoLseek32(f, 0, PSP_SEEK_END) >= (int)n;
    sceIoClose(f);
    glue_log("card: %s %s\n", p, ok ? "loaded" : "is damaged");
    if (!ok) {
        memset(dir, 0, sizeof dir);
    }
    return ok;
}

static void dir_load(void)
{
    if (loaded) {
        return;
    }
    loaded = 1;
    if (!card_read("save.bin") && card_read("save.tmp")) { /* stopped between the two steps of card_flush */
        char tmp[160], bin[160], bad[160];
        save_path(tmp, sizeof tmp, "save.tmp");
        save_path(bin, sizeof bin, "save.bin");
        save_path(bad, sizeof bad, "save.bad");
        sceIoRename(bin, bad); /* only if a damaged one is there */
        if (sceIoRename(tmp, bin) < 0) {
            glue_log("card: save.tmp not renamed\n");
            memset(dir, 0, sizeof dir);
        }
    }
}
static int find(const char *name)
{
    dir_load();
    for (int i = 0; i < NFILES; i++) {
        if (dir[i].used && !strncmp(dir[i].name, name, 32)) {
            return i;
        }
    }
    return -1;
}
static s32 done(s32 r, void *cb, s32 chan)
{
    last_result = r;
    if (cb) {
        ((void (*)(s32, s32))cb)(chan, r);
    }
    return OK;
}

s32 CARDInit(void) { return 0; }
s32 CARDProbeEx(s32 chan, s32 *memSize, s32 *sectorSize)
{
    if (chan != 0) {
        return NOCARD;
    }
    if (memSize) {
        *memSize = 16;
    }
    if (sectorSize) {
        *sectorSize = SECTOR;
    }
    return OK;
}
s32 CARDMountAsync(s32 chan, void *work, void *detach, void *attach)
{
    (void)work;
    (void)detach;
    (void)attach;
    dir_load();
    return done(chan ? NOCARD : OK, 0, chan);
}
s32 CARDUnmount(s32 chan)
{
    (void)chan;
    card_flush(); /* the write that failed has reported it: an error here made the game ask again for ever */
    return OK;
}
s32 CARDGetResultCode(s32 chan)
{
    (void)chan;
    return last_result;
}
s32 CARDCheckAsync(s32 chan, void *cb) { return done(OK, cb, chan); }
s32 CARDFreeBlocks(s32 chan, s32 *bytes, s32 *files)
{
    int used = 0, nf = 0;
    (void)chan;
    dir_load();
    for (int i = 0; i < NFILES; i++) {
        if (dir[i].used) {
            used += dir[i].length / SECTOR;
            nf++;
        }
    }
    if (bytes) {
        *bytes = (BLOCKS - used) * SECTOR;
    }
    if (files) {
        *files = 127 - nf;
    }
    return OK;
}
s32 CARDCreateAsync(s32 chan, const char *name, u32 size, void *fi, void *cb)
{
    int i;
    size_t nl = strnlen(name, 32);
    if (nl == 32) {
        return done(NAMETOOLONG, cb, chan);
    }
    if (find(name) >= 0) {
        return done(EXIST, cb, chan);
    }
    s32 freeb;
    CARDFreeBlocks(chan, &freeb, 0);
    if (size % SECTOR || (s32)size > freeb) {
        return done(INSSPACE, cb, chan);
    }
    for (i = 0; i < NFILES && dir[i].used; i++) {
    }
    if (i == NFILES) {
        return done(NOENT, cb, chan);
    }
    memset(&dir[i], 0, sizeof dir[i]);
    dir[i].used = 1;
    dir[i].length = size;
    strncpy(dir[i].name, name, 31);
    memcpy(dir[i].stat, name, nl);
    *(u32 *)(dir[i].stat + 0x20) = size;
    /* commentAddr: unset until CARDSetStatus (the game tests it) */
    *(u32 *)(dir[i].stat + 0x38) = 0xFFFFFFFF;
    if (!file_alloc(i, size)) {
        dir[i].used = 0;
        return done(IOERROR, cb, chan);
    }
    dirty = 1;
    if (fi) {
        FileInfo *x = fi;
        x->chan = chan;
        x->fileNo = i;
        x->offset = 0;
        x->length = size;
        x->iBlock = 0;
    }
    return done(OK, cb, chan);
}
s32 CARDDeleteAsync(s32 chan, const char *name, void *cb)
{
    int i = find(name);
    if (i < 0) {
        return done(NOFILE, cb, chan);
    }
    file_free(i);
    dir[i].used = 0;
    dirty = 1;
    return done(card_flush(), cb, chan);
}
s32 CARDFormatAsync(s32 chan, void *cb)
{
    dir_load();
    for (int i = 0; i < NFILES; i++) {
        file_free(i);
    }
    memset(dir, 0, sizeof dir);
    dirty = 1;
    return done(card_flush(), cb, chan);
}
s32 CARDOpen(s32 chan, const char *name, void *fi)
{
    int i = find(name);
    if (i < 0) {
        return NOFILE;
    }
    FileInfo *x = fi;
    x->chan = chan;
    x->fileNo = i;
    x->offset = 0;
    x->length = dir[i].length;
    x->iBlock = 0;
    return OK;
}
s32 CARDClose(void *fi)
{
    (void)fi;
    card_flush(); /* as in CARDUnmount */
    return OK;
}
s32 CARDReadAsync(void *fi, void *buf, s32 len, s32 off, void *cb)
{
    FileInfo *x = fi;
    if (x->fileNo < 0 || x->fileNo >= NFILES || !dir[x->fileNo].used) {
        return done(NOFILE, cb, x->chan);
    }
    memset(buf, 0, len); /* past the file's end it reads as zeros, like a fresh card block */
    if (off >= 0 && (u32)off < dir[x->fileNo].length) {
        u32 n = (u32)(off + len) > dir[x->fileNo].length ? dir[x->fileNo].length - off : (u32)len;
        if (fdata[x->fileNo]) {
            memcpy(buf, fdata[x->fileNo] + off, n);
        } else if (!file_read_open(x->fileNo, buf, off, n)) {
            return done(IOERROR, cb, x->chan);
        }
    }
    return done(OK, cb, x->chan);
}
s32 CARDWriteAsync(void *fi, const void *buf, s32 len, s32 off, void *cb)
{
    FileInfo *x = fi;
    if (x->fileNo < 0 || x->fileNo >= NFILES || !dir[x->fileNo].used) {
        return done(NOFILE, cb, x->chan);
    }
    if (off < 0 || (u32)(off + len) > dir[x->fileNo].length) {
        return done(IOERROR, cb, x->chan);
    }
    if (!fdata[x->fileNo]) {
        if (!file_alloc(x->fileNo, dir[x->fileNo].length)) {
            return done(IOERROR, cb, x->chan);
        }
        if (!file_read_open(x->fileNo, fdata[x->fileNo], 0, dir[x->fileNo].length)) {
            file_free(x->fileNo);
            return done(IOERROR, cb, x->chan);
        }
    }
    memcpy(fdata[x->fileNo] + off, buf, len);
    dirty = 1;
    return done(card_flush(), cb, x->chan);
}
s32 CARDGetStatus(s32 chan, s32 fileNo, void *stat)
{
    (void)chan;
    dir_load();
    if (fileNo < 0 || fileNo >= NFILES || !dir[fileNo].used) {
        return NOFILE;
    }
    memcpy(stat, dir[fileNo].stat, STATSZ);
    return OK;
}
s32 CARDSetStatusAsync(s32 chan, s32 fileNo, void *stat, void *cb)
{
    dir_load();
    if (fileNo < 0 || fileNo >= NFILES || !dir[fileNo].used) {
        return done(NOFILE, cb, chan);
    }
    memcpy(dir[fileNo].stat, stat, STATSZ);
    memcpy(dir[fileNo].stat, dir[fileNo].name, 32); /* name and length are the card's, not the game's */
    *(u32 *)(dir[fileNo].stat + 0x20) = dir[fileNo].length;
    dirty = 1;
    return done(card_flush(), cb, chan);
}
s32 CARDGetSerialNo(s32 chan, u64 *serial)
{
    (void)chan;
    if (serial) {
        *serial = 0x5245340050535000ull;
    }
    return OK;
}
