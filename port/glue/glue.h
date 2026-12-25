/* glue.h - declarations shared by the files in port/glue (the GameCube SDK on the PSP).
 * Built with the PSP SDK headers, not the decomp's: the few SDK structures the glue touches are declared here with
 * the layouts of include/dolphin (offsets checked against those headers). */
#ifndef RE4_GLUE_H
#define RE4_GLUE_H
#include <stdint.h>
#include <stddef.h>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int8_t s8;
typedef int16_t s16;
typedef int32_t s32;
typedef int64_t s64;
typedef float f32;
typedef int BOOL;
typedef s64 OSTime;
typedef u32 OSTick;

#define GC_TIMER_HZ 40500000u /* OS_TIMER_CLOCK = bus clock 162 MHz / 4 */

/* the big lock: OSDisableInterrupts / OSRestoreInterrupts and every "interrupt" callback (DVD, VI) take it */
void glue_lock(void);
void glue_unlock(void);
int glue_lock_release_all(void);
void glue_lock_restore(int depth);
/* around every other lock a game thread can take: OSSuspendThread waits until the thread has left it (thread.c) */
void glue_defer_suspend_begin(void);
void glue_defer_suspend_end(void);
void glue_log(const char *fmt, ...);
void glue_fatal(const char *fmt, ...);
void glue_memmap(const char *why);                   /* memmap.c: user partition map in the log */
void glue_mm_note(const char *name, void *p, u32 n); /* a partition block for the map */
void glue_log_flush(void);
void glue_log_request(void); /* the log thread writes what is there */
void glue_log_thread_start(void);
/* 1 = the counters of every part of the port in the log every 120 frames. 65 lines cost 7 ms, so only in scripted runs
 * (input.txt) and with stats.txt (0 turns it off for a scripted run). */
extern int glue_stats;
#define glue_stat(...)             \
    do {                           \
        if (glue_stats) {          \
            glue_log(__VA_ARGS__); \
        }                          \
    } while (0)
/* 1 = logsync.txt is there: lines written at once, frame marks from pad read 1690 */
extern int glue_log_sync;
void glue_fnprof_init(void); /* fnprof.c: per-function profiler (RE4_FNPROF builds) */
void glue_fnprof_frame(u32 frame);
int glue_mtx_concat_scratch(void);
int glue_dbg_flags(void);   /* gxdbg.txt (gx.c), read on first use */
extern char glue_root[128]; /* the EBOOT's folder with a trailing '/', e.g. ms0:/PSP/GAME/RE4PSP/ */

/* Switch files: optional text files next to the EBOOT that turn debug options on, read at start only. */
int glue_switch_open(const char *name);                       /* file descriptor, or < 0 */
int glue_switch_present(const char *name);                    /* 1 = the file exists */
int glue_switch_text(const char *name, char *text, int size); /* 1 = it exists; text = its start, 0-terminated */

/* (frame plan N2): D-cache writeback. Past 16 KB the whole cache (16 KB, ~15 us on the PSP) is cheaper than
 * a ranged walk (~0.9 us per KB: the kernel touches every 64-byte line of the range). Writeback only, never for an
 * invalidate. r2off 0x1000: always ranged (old). */
extern u32 re4_r2off;
extern u32 re4_enemyoff;
/* worldoff.txt: world-render items off (bit per item W0..W3) */
extern u32 re4_worldoff;
extern u32 re4_kernoff;   /* kernoff.txt: kernel-time cuts off, bit per item (gx.c, docs/devlog.md) */
extern u32 re4_smalloff;  /* smalloff.txt: small-item speedups off, bit per item (gx.c) */
extern u32 re4_staticoff; /* staticoff.txt: code-read items off, bit per item (gx.c) */
/* gx/texture_binding.inl: memory rewritten by a load, VRAM texture copies of it are stale */
void glue_tex_range_written(const void *p, u32 len);
/* ge_store.c: the GE-ready geometry and textures of the disc files */
extern const char *glue_converted_dir; /* dvd.c */
void ge_store_init(void);
void ge_store_file_opened(u32 file, const char *name);
void ge_store_file_read(u32 file);
void ge_store_room_change(void);
void ge_store_out_of_memory(void);
int ge_store_find(u32 k1, u32 k2, void **out, u32 *size);
extern int glue_ge_try_again;
void sceKernelDcacheWritebackAll(void);
void sceKernelDcacheWritebackRange(const void *p, unsigned int n);
static inline void glue_wb(const void *p, u32 n)
{
    if (n > 16384 && !(re4_r2off & 0x1000)) {
        sceKernelDcacheWritebackAll();
    } else {
        sceKernelDcacheWritebackRange(p, n);
    }
}

/* include/dolphin/dvd.h */
typedef struct DVDDiskID {
    char gameName[4];
    char company[2];
    u8 diskNumber, gameVersion, streaming, streamingBufSize;
    u8 padding[22];
} DVDDiskID;
typedef struct DVDCommandBlock DVDCommandBlock;
typedef void (*DVDCBCallback)(s32 result, DVDCommandBlock *block);
struct DVDCommandBlock {
    DVDCommandBlock *next, *prev;
    u32 command;
    s32 state;
    u32 offset, length;
    void *addr;
    u32 currTransferSize, transferredSize;
    DVDDiskID *id;
    DVDCBCallback callback;
    void *userData;
};
typedef struct DVDFileInfo DVDFileInfo;
typedef void (*DVDCallback)(s32 result, DVDFileInfo *fileInfo);
struct DVDFileInfo {
    DVDCommandBlock cb;
    u32 startAddr, length;
    DVDCallback callback;
};

/* include/dolphin/pad.h */
typedef struct PADStatus {
    u16 button;
    s8 stickX, stickY, substickX, substickY;
    u8 triggerLeft, triggerRight, analogA, analogB;
    s8 err;
} PADStatus;

/* include/dolphin/os.h */
typedef struct OSCalendarTime {
    int sec, min, hour, mday, mon, year, wday, yday, msec, usec;
} OSCalendarTime;
typedef struct OSStopwatch {
    char *name;
    u32 hits;
    OSTime total, min, max, last;
    BOOL running;
    u32 _padding;
} OSStopwatch;
#endif

/* test: gxdbg.txt bit 0x1000 adds random short delays at thread hand-offs (load hang hunt) */
extern int gx_dbg;
void glue_stress(void);

void glue_suspend_point(void);
int glue_lock_uid(void);
