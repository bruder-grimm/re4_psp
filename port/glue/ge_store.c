/* ge_store.c: the GE-ready geometry and textures of the disc files (port/tools/gemodel.py, gedup.py).
 *
 * <converted file>.ge is an index: sorted rows {k1, k2, offset, size}. The data of all files is in disc/ge.pak (index
 * version 4; version 3 has it behind the index). An index stays in memory from the first time the game opens its file.
 *
 * A read from a memory stick costs 4 ms plus 0.1 ms per KB (PSP-2000, 2026-12-23), and one frame made up to 17 of them
 * when the player came to a new place. So a thread reads the rows of a file ahead when the game reads the file:
 * in the order of the pak and in blocks. ge_store_find hands them out. */
#include <pspkernel.h>
#include <pspiofilemgr.h>
#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "glue.h"
#include "../pspsys/heap_kb.h"

void glue_gx_out_of_memory(void); /* gx.c */

typedef struct {
    u32 k1, k2, offset, size;
} Row;
/* a row's data: one of these, or the block read ahead for it */
#define UNREAD ((void *)0)
#define WANTED ((void *)1) /* the thread will read it */
#define TAKEN ((void *)2)  /* the renderer has it */
#define IS_BLOCK(data) ((u32)(data) > 2)
typedef struct {
    u32 file; /* dvd.c's entry number */
    const char *name;
    int row_count, wanted_count, block_count;
    Row *rows; /* 0: not loaded yet (no memory, read error); ge_store_find tries again */
    void **data;
    u8 in_pak, is_room;
    u8 is_core; /* etc/core.das: in the game's memory from start to end */
} Index;
#define INDEX_MAX 1024 /* the disc has about 600 */
static Index indices[INDEX_MAX];
static int index_count;

#define BLOCK_BYTES 65536
#define BLOCK_ROWS 64
#define DEMAND_BYTES 32768             /* the renderer waits for this block: a shorter one */
#define GAP_BYTES 40960                /* reading over a gap up to this is faster than a seek */
#define HEAP_RESERVE (3 * 1024 * 1024) /* of the C heap, for everything else */
static u8 *block;
static int low_memory;  /* nothing is read ahead until the next room */
static int room_in_use; /* the renderer took rows of a room file since the last room change */
static SceUID table_sema = -1, pak_sema = -1, work_sema = -1;

/* ------------------------------------------------------------------ locks */
/* pak: the file handle and the block buffer, held while the card is read. table: the rows' data, held briefly.
 * Who needs both takes pak first. */
static void lock(SceUID sema)
{
    glue_defer_suspend_begin();
    sceKernelWaitSema(sema, 1, 0);
}
static void unlock(SceUID sema)
{
    sceKernelSignalSema(sema, 1);
    glue_defer_suspend_end();
}

/* ------------------------------------------------------------------ files */
static SceUID pak_file = -1;
static int read_at(SceUID file, u32 offset, void *to, u32 size)
{
    return file >= 0 && sceIoLseek(file, (SceOff)offset, PSP_SEEK_SET) >= 0 && sceIoRead(file, to, size) == (int)size;
}
static void index_path(const Index *x, char *path, u32 size)
{
    snprintf(path, size, "%s%s%s.ge", glue_root, glue_converted_dir, x->name);
}
/* caller holds pak */
static int read_data(const Index *x, u32 offset, void *to, u32 size)
{
    char path[340];
    if (!x->in_pak) {
        index_path(x, path, sizeof path);
        SceUID file = sceIoOpen(path, PSP_O_RDONLY, 0);
        int done = read_at(file, offset, to, size);
        if (file >= 0) {
            sceIoClose(file);
        }
        return done;
    }
    for (int tries = 0; tries < 3; tries++) { /* a card hiccup, or the PSP slept: open it again */
        if (pak_file < 0) {
            snprintf(path, sizeof path, "%s%sge.pak", glue_root, glue_converted_dir);
            pak_file = sceIoOpen(path, PSP_O_RDONLY, 0);
        }
        if (read_at(pak_file, offset, to, size)) {
            return 1;
        }
        if (pak_file >= 0) {
            sceIoClose(pak_file);
            pak_file = -1;
        }
    }
    return 0;
}
/* 1 loaded, 0 not now, -1 no index or an unusable one */
static int index_load(Index *x)
{
    char path[340];
    index_path(x, path, sizeof path);
    SceUID file = sceIoOpen(path, PSP_O_RDONLY, 0);
    if (file < 0) {
        return (u32)file == 0x80010002u ? -1 : 0;
    }
    u32 head[4];
    int result = 0;
    if (read_at(file, 0, head, sizeof head)) {
        if (head[0] != 0x43534547u || (head[1] != 3 && head[1] != 4) || head[2] > 0x0FFFFFFEu ||
            sceIoLseek(file, 0, PSP_SEEK_END) < 16 + (SceOff)head[2] * 16) {
            glue_log("ge store: index of %s unusable\n", x->name);
            result = -1;
        } else {
            u32 size = head[2] * sizeof(Row);
            Row *rows = malloc(size);
            void **data = calloc(head[2] + 1, sizeof *data);
            if (rows && data && read_at(file, 16, rows, size)) {
                x->row_count = (int)head[2];
                x->in_pak = head[1] == 4;
                x->data = data;
                x->rows = rows;
                result = 1;
            } else {
                glue_log("ge store: index of %s (%u KB) not loaded, %s\n", x->name, (unsigned)size >> 10,
                         rows && data ? "read error" : "out of memory");
                free(rows);
                free(data);
            }
        }
    }
    sceIoClose(file);
    return result;
}

/* ------------------------------------------------------------------ reading ahead */
static u32 heap_free(void)
{
    struct mallinfo heap = mallinfo();
    return RE4_HEAP_KB * 1024u - (u32)heap.arena + (u32)heap.fordblks;
}
/* all of these: caller holds table */
static void set_data(Index *x, int row, void *data)
{
    x->wanted_count += (data == WANTED) - (x->data[row] == WANTED);
    x->block_count += IS_BLOCK(data) - IS_BLOCK(x->data[row]);
    x->data[row] = data;
}
static void want_all(Index *x)
{
    if (!x->rows || !x->in_pak || low_memory) {
        return;
    }
    for (int i = 0; i < x->row_count; i++) {
        if (x->data[i] == UNREAD) {
            set_data(x, i, WANTED);
        }
    }
    if (x->wanted_count) {
        sceKernelSignalSema(work_sema, 1);
    }
}
static void forget_blocks(Index *x)
{
    for (int i = 0; x->rows && i < x->row_count; i++) {
        if (x->data[i] != TAKEN) {
            if (IS_BLOCK(x->data[i])) {
                free(x->data[i]);
            }
            set_data(x, i, UNREAD);
        }
    }
}
/* the wanted rows of the `limit` bytes from `start` on, in file order, up to the first long gap */
static int collect_rows(const Index *x, u32 start, u32 limit, int *found)
{
    int count = 0;
    for (int i = 0; i < x->row_count; i++) {
        const Row *r = &x->rows[i];
        if (x->data[i] != WANTED || r->offset < start || r->offset + r->size > start + limit) {
            continue;
        }
        int at = count < BLOCK_ROWS ? count++ : BLOCK_ROWS;
        for (; at > 0 && x->rows[found[at - 1]].offset > r->offset; at--) {
            if (at < BLOCK_ROWS) {
                found[at] = found[at - 1];
            }
        }
        if (at < BLOCK_ROWS) {
            found[at] = i;
        }
    }
    u32 end = start;
    for (int i = 0; i < count; i++) {
        const Row *r = &x->rows[found[i]];
        if (r->offset > end + GAP_BYTES) {
            return i;
        }
        end = r->offset + r->size > end ? r->offset + r->size : end;
    }
    return count;
}
/* reads `row` and the wanted rows behind it. Caller holds pak, not table. */
static void read_block(Index *x, int row, u32 limit)
{
    int found[BLOCK_ROWS];
    const Row *first = &x->rows[row];
    lock(table_sema);
    int count = first->size <= limit ? collect_rows(x, first->offset, limit, found) : 0;
    unlock(table_sema);
    int done;
    u32 bytes = 0;
    void *single = 0;
    if (count) {
        for (int i = 0; i < count; i++) {
            const Row *r = &x->rows[found[i]];
            bytes = r->offset + r->size - first->offset > bytes ? r->offset + r->size - first->offset : bytes;
        }
        done = read_data(x, first->offset, block, bytes);
    } else { /* longer than a block */
        found[0] = row;
        count = 1;
        single = memalign(16, first->size);
        done = single && read_data(x, first->offset, single, first->size);
    }
    for (int i = 0; i < count; i++) {
        const Row *r = &x->rows[found[i]];
        void *data = single ? single : done ? memalign(16, r->size) : 0;
        if (data && !single) {
            memcpy(data, block + (r->offset - first->offset), r->size);
        }
        if (!done) {
            free(data);
            data = UNREAD; /* ge_store_find reads it alone and reports what is wrong */
        }
        lock(table_sema);
        if (x->data[found[i]] == WANTED) { /* or the room changed */
            set_data(x, found[i], data);
        } else {
            free(data);
        }
        unlock(table_sema);
    }
}
/* the room's rows first. 0: nothing left. Caller holds pak. */
static int read_next_block(void)
{
    Index *x = 0;
    int row = -1;
    lock(table_sema);
    for (int k = 0; k < index_count; k++) {
        if (indices[k].wanted_count && (!x || indices[k].is_room > x->is_room)) {
            x = &indices[k];
        }
    }
    if (x && heap_free() < HEAP_RESERVE + BLOCK_BYTES) {
        low_memory = 1;
        for (int k = 0; k < index_count; k++) {
            for (int i = 0; indices[k].wanted_count && i < indices[k].row_count; i++) {
                if (indices[k].data[i] == WANTED) {
                    set_data(&indices[k], i, UNREAD);
                }
            }
        }
        x = 0;
        glue_log("ge store: C heap nearly full, nothing more is read ahead in this room\n");
    }
    for (int i = 0; x && i < x->row_count; i++) {
        if (x->data[i] == WANTED && (row < 0 || x->rows[i].offset < x->rows[row].offset)) {
            row = i;
        }
    }
    unlock(table_sema);
    if (row < 0) {
        return 0;
    }
    read_block(x, row, BLOCK_BYTES);
    return 1;
}
static int read_ahead_thread(SceSize args, void *argp)
{
    (void)args;
    (void)argp;
    for (;;) {
        sceKernelWaitSema(work_sema, 1, 0);
        u32 start = sceKernelGetSystemTimeLow();
        int blocks = 0, more;
        do {
            lock(pak_sema);
            more = read_next_block();
            unlock(pak_sema);
            blocks += more;
        } while (more);
        if (blocks) {
            glue_log("ge store: %d blocks read ahead in %u ms, C heap %u KB free\n", blocks,
                     (unsigned)(sceKernelGetSystemTimeLow() - start) / 1000, (unsigned)heap_free() >> 10);
        }
    }
    return 0;
}

/* ------------------------------------------------------------------ interface */
void ge_store_init(void)
{
    table_sema = sceKernelCreateSema("re4_ge_table", 0, 1, 1, 0);
    pak_sema = sceKernelCreateSema("re4_ge_pak", 0, 1, 1, 0);
    work_sema = sceKernelCreateSema("re4_ge_work", 0, 0, 10000, 0);
    block = memalign(64, BLOCK_BYTES);
    /* It nearly always waits for the card. Above every thread that can wait busily (the game's DVD task, 0x18): that
     * one waits for the DVD thread, which needs `table`, and this thread could not give it back */
    SceUID thread = sceKernelCreateThread("re4_ge_store", read_ahead_thread, 0x15, 0x4000, PSP_THREAD_ATTR_USER, 0);
    if (!block || thread < 0) {
        low_memory = 1;
        return;
    }
    sceKernelStartThread(thread, 0, 0);
}
/* dvd.c opens a converted file for the first time */
void ge_store_file_opened(u32 file, const char *name)
{
    Index x = {.file = file, .name = name};
    x.is_room = !strncmp(name, "st", 2) && name[2] && !strncmp(name + 3, "/r", 2);
    x.is_core = !strcmp(name, "etc/core.das");
    if (index_load(&x) < 0) {
        return;
    }
    lock(table_sema);
    if (index_count < INDEX_MAX) {
        indices[index_count++] = x;
    } else {
        glue_log("ge store: more than %d files, %s has no geometry\n", INDEX_MAX, name);
    }
    unlock(table_sema);
}
/* the game reads this file: its geometry is needed soon */
void ge_store_file_read(u32 file)
{
    lock(table_sema);
    for (int k = 0; k < index_count; k++) {
        if (indices[k].file == file) {
            want_all(&indices[k]);
            break;
        }
    }
    unlock(table_sema);
}
/* The renderer is about to free everything it took. What it had from other files than the room's (the player, weapons,
 * enemies) will probably be drawn in the next room too. */
void ge_store_room_change(void)
{
    lock(table_sema);
    if (room_in_use) { /* a door asks twice, the second time when the next room is already being read */
        room_in_use = low_memory = 0;
        for (int k = 0; k < index_count; k++) {
            Index *x = &indices[k];
            if (!x->is_core) {
                forget_blocks(x);
            }
            for (int i = 0; x->rows && i < x->row_count; i++) {
                if (x->data[i] == TAKEN) {
                    set_data(x, i, x->is_room || !x->in_pak ? UNREAD : WANTED);
                }
            }
        }
        sceKernelSignalSema(work_sema, 1);
    }
    unlock(table_sema);
}
/* the C heap is full */
void ge_store_out_of_memory(void)
{
    lock(table_sema);
    low_memory = 1;
    for (int k = 0; k < index_count; k++) {
        forget_blocks(&indices[k]);
    }
    unlock(table_sema);
}

/* the last ge_store_find failed for want of memory or by a read error: the caller must not remember that as "no
 * entry" */
int glue_ge_try_again;
#define RETRY_US 250000 /* after a read error or a missing index: a draw asks every frame */
static int failed;
static u32 failed_at;
/* also empties the draw caches: models that found nothing are marked bad until then */
static int find_failed(int pause)
{
    if (pause && !failed) {
        failed = 1;
        failed_at = sceKernelGetSystemTimeLow();
    }
    glue_ge_try_again = 1;
    glue_gx_out_of_memory();
    return 0;
}
static int find_row(const Index *x, u32 k1, u32 k2)
{
    int low = 0, high = x->row_count - 1;
    while (low <= high) {
        int mid = (low + high) / 2;
        const Row *r = &x->rows[mid];
        if (r->k1 == k1 && r->k2 == k2) {
            return mid;
        }
        if (r->k1 < k1 || (r->k1 == k1 && r->k2 < k2)) {
            low = mid + 1;
        } else {
            high = mid - 1;
        }
    }
    return -1;
}
/* the block read ahead for a row, or 0. Caller holds table. */
static void *take_block(Index *x, int row)
{
    void *data = x->data[row];
    if (!IS_BLOCK(data)) {
        return 0;
    }
    set_data(x, row, TAKEN);
    return data;
}
/* the data for keys (k1, k2) in a 16-aligned block that the caller frees; 0 when no index has it */
int ge_store_find(u32 k1, u32 k2, void **out, u32 *size)
{
    glue_ge_try_again = 0;
    Index *x = 0;
    int row = -1, missing = 0;
    void *data = 0;
    lock(table_sema);
    if (failed && sceKernelGetSystemTimeLow() - failed_at > RETRY_US) {
        failed = 0;
    }
    /* many files have the same entry: first those that were read ahead */
    for (int k = 0; k < index_count * 2 && row < 0; k++) {
        x = &indices[k % index_count];
        if ((x->wanted_count || x->block_count) != (k < index_count)) {
            continue;
        }
        if (!x->rows && (failed || index_load(x) != 1)) {
            missing = 1;
            continue;
        }
        row = find_row(x, k1, k2);
    }
    if (row >= 0) {
        room_in_use |= x->is_room;
        data = take_block(x, row);
        if (!data && x->is_room) {
            want_all(x); /* the same room again, its file still in memory */
        }
    }
    unlock(table_sema);
    if (row < 0) {
        return missing ? find_failed(1) : 0;
    }
    u32 bytes = x->rows[row].size;
    if (!data) {
        lock(pak_sema);
        if (x->data[row] == WANTED) {
            read_block(x, row, DEMAND_BYTES);
        }
        lock(table_sema);
        data = take_block(x, row);
        unlock(table_sema);
        if (!data) {
            data = memalign(16, bytes);
            if (!data || failed || !read_data(x, x->rows[row].offset, data, bytes)) {
                static int reports;
                if (!failed && reports++ < 8) {
                    glue_log("ge store: read failed (%u bytes, %s)\n", (unsigned)bytes, data ? "io" : "out of memory");
                }
                unlock(pak_sema);
                int no_memory = !data;
                free(data);
                return find_failed(!no_memory);
            }
            lock(table_sema);
            set_data(x, row, TAKEN);
            unlock(table_sema);
        }
        unlock(pak_sema);
    }
    *out = data;
    *size = bytes;
    return 1;
}
