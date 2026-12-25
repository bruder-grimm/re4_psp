/* os.c - OS glue: the "interrupts disabled" lock, reports, arena, time, console info, fonts, stopwatches. */
#include <pspkernel.h>
#include <pspthreadman.h>
#include <psprtc.h>
#include <pspintrman.h>
#include <pspkerror.h>
#include <pspdebug.h>
#include <pspiofilemgr.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <stdlib.h>
#include "glue.h"

/* ------------------------------------------------------------------ the big lock (OSDisableInterrupts) */
static SceLwMutexWorkarea big;
static int big_lock_ready;
static int big_depth; /* lock depth of the owner (only the owner touches it) */
/* who took each lock level (glue_lock caller, game caller): the stall log */
static void *lock_callers[8], *lock_game_callers[8];
u32 glue_n_lock; /* calls per frame report (gx.c prof lines) */
static u32 big_lock_taken_at;
/* finding: a LwMutex does not stop preemption like OSDisableInterrupts. Device rapid route: outermost holds of
 * 3-7 ms in gameplay (cDvdQueue::Read caller) and 66 ms at a room change (OSWakeupThread), the AX callback (re4_ax)
 * waits that long. Boosting the holder to 0x12 hung the load in PPSSPP (main thread suspended for good): not used. */
/* longest outermost hold (snd.c 5 s line: the AX callback waits on it) */
u32 glue_lock_hold_max;
void *glue_lock_hold_ra;
/* locktime.txt (gx.c): the hold timing above; off by default (2 timer syscalls per outermost lock) */
int glue_lock_timing;
void glue_lock(void)
{
    glue_n_lock++;
    if (!big_lock_ready) {
        sceKernelCreateLwMutex(&big, "re4_intr", PSP_LW_MUTEX_ATTR_RECURSIVE, 0, 0);
        big_lock_ready = 1;
    }
    sceKernelLockLwMutex(&big, 1, 0);
    if (big_depth < 8) {
        lock_callers[big_depth] = __builtin_return_address(0);
        lock_game_callers[big_depth] = 0;
    }
    /* a pending suspend (thread.c) stops this thread here */
    if (++big_depth == 1) {
        if (glue_lock_timing) {
            big_lock_taken_at = sceKernelGetSystemTimeLow();
        }
        glue_suspend_point();
    }
}
/* the vblank thread's lock: after about a second without it, logs who holds it and where it was taken (a stuck lock
 * shows up in the log instead of as a silent hang) */
void glue_lock_vi(void)
{
    if (!big_lock_ready) {
        glue_lock();
        return;
    }
    for (int i = 0;; i++) {
        SceUInt timeout = 1000000;
        int r = sceKernelLockLwMutex(&big, 1, &timeout);
        if (r == 0) {
            if (++big_depth == 1 && glue_lock_timing) {
                big_lock_taken_at = sceKernelGetSystemTimeLow();
            }
            return;
        }
        if ((u32)r != (u32)SCE_KERNEL_ERROR_WAIT_TIMEOUT) {
            glue_fatal("VI lock failed: %08x\n", (unsigned)r);
        }
        if (i == 0) {
            glue_log("lock: held by thread %d depth %d, taken at %p/%p %p/%p %p/%p\n", ((int *)&big)[1], big_depth,
                     lock_callers[0], lock_game_callers[0], lock_callers[1], lock_game_callers[1], lock_callers[2],
                     lock_game_callers[2]);
        }
    }
}
int glue_lock_held_by_me(void)
{
    return big_lock_ready && ((int *)&big)[1] == sceKernelGetThreadId() && ((int *)&big)[0] > 0;
}
void glue_lock_dump(void)
{
    glue_log("hang: lock count %d owner %d depth %d, taken at %p/%p %p/%p %p/%p\n", ((int *)&big)[0], ((int *)&big)[1],
             big_depth, lock_callers[0], lock_game_callers[0], lock_callers[1], lock_game_callers[1], lock_callers[2],
             lock_game_callers[2]);
}
void glue_unlock(void)
{
    if (big_depth == 1 && glue_lock_timing) {
        u32 d = sceKernelGetSystemTimeLow() - big_lock_taken_at;
        if (d > glue_lock_hold_max) {
            glue_lock_hold_max = d;
            glue_lock_hold_ra = lock_game_callers[0] ? lock_game_callers[0] : lock_callers[0];
        }
    }
    big_depth--;
    sceKernelUnlockLwMutex(&big, 1);
    if (big_depth == 0) {
        glue_stress();
    }
}
/* test: random 0..2 ms delays or yields when gxdbg.txt has bit 0x1000 */
void glue_stress(void)
{
    static u32 r;
    if (!(gx_dbg & 0x1000)) {
        return;
    }
    if (!r) {
        r = 12345u + ((u32)gx_dbg >> 16) * 7919u;
    }
    r = r * 1103515245u + 12345u;
    u32 v = r >> 16;
    if ((v & 7) == 0) {
        sceKernelDelayThread(v % 2000);
    } else if ((v & 7) == 1) {
        sceKernelDelayThread(0);
    }
}

int glue_lock_uid(void) { return big_lock_ready ? ((volatile SceUID *)&big)[4] : -1; } /* the LwMutex's kernel id */

/* give the lock up completely (the caller holds it); returns the depth for glue_lock_restore */
int glue_lock_release_all(void)
{
    /* big_depth belongs to whoever owns the lock: a caller that does not hold it (OSWakeupThread calls glue_itask_wait
     * after its unlock) must not release another thread's levels, nor take them over in glue_lock_restore. That was the
     * load hang: the main thread came out of OSWakeupThread holding a lock level nobody released, and the vblank
     * thread (and with it the frame counter the main loop waits for) stopped. The owner's thread id is in the
     * LwMutex work area. */
    if (!big_lock_ready || ((volatile SceUID *)&big)[1] != sceKernelGetThreadId()) {
        return 0;
    }
    int d = big_depth;
    big_depth = 0;
    if (d > 0) {
        sceKernelUnlockLwMutex(&big, d);
    }
    return d;
}
void glue_lock_restore(int d)
{
    if (d > 0) {
        sceKernelLockLwMutex(&big, d, 0);
        big_depth = d;
        if (glue_lock_timing) {
            big_lock_taken_at = sceKernelGetSystemTimeLow();
        }
    }
}

/* level = 1 when this call took the lock (the SDK returns the previous MSR[EE]) */
BOOL OSDisableInterrupts(void)
{
    glue_lock();
    if (big_depth <= 8) {
        lock_game_callers[big_depth - 1] = __builtin_return_address(0);
    }
    return 1;
}
BOOL OSEnableInterrupts(void) { return 0; }
BOOL OSRestoreInterrupts(BOOL level)
{
    if (level) {
        glue_unlock();
    }
    return 0;
}

/* ------------------------------------------------------------------ reports */
/* Every line goes to stdout (PPSSPP's log, PSPLink) and to <root>log.txt on the memory stick. The file is written in
 * blocks, each with open / append / close (the card records a file's size on close, so a crash keeps what was
 * written). A thread does it (glue_log_request), 2 s after the last time or when the buffer is three quarters full:
 * opening a file on a memory stick takes 17-34 ms, the game must not wait for that. A fatal error and the exit write
 * at once (glue_log_flush). */
char glue_root[128] = "ms0:/PSP/GAME/RE4PSP/";

/* The switch files (*.txt) next to the EBOOT, listed once: opening one that is not there takes 17-34 ms on a memory
 * stick, and there are over a hundred of them. */
#define SWITCH_MAX 48
static char switch_names[SWITCH_MAX][24];
static int switch_count = -1; /* -1 not listed yet, -2 no list: every name is tried */
static void switches_list(void)
{
    char path[sizeof glue_root];
    snprintf(path, sizeof path, "%s", glue_root);
    path[strlen(path) - 1] = 0; /* the slash */
    SceUID folder = sceIoDopen(path);
    switch_count = folder < 0 ? -2 : 0;
    if (folder < 0) {
        return;
    }
    static SceIoDirent entry;
    for (;;) {
        memset(&entry, 0, sizeof entry);
        int result = sceIoDread(folder, &entry);
        if (result <= 0) {
            if (result < 0) {
                switch_count = -2;
            }
            break;
        }
        const char *type = strrchr(entry.d_name, '.');
        if (!type || strcasecmp(type, ".txt") || strlen(entry.d_name) >= sizeof switch_names[0]) {
            continue;
        }
        if (switch_count == SWITCH_MAX) {
            switch_count = -2;
            break;
        }
        strcpy(switch_names[switch_count++], entry.d_name);
    }
    sceIoDclose(folder);
}
static int switch_missing(const char *name)
{
    if (switch_count == -1) {
        switches_list();
    }
    const char *type = strrchr(name, '.');
    if (switch_count < 0 || !type || strcmp(type, ".txt") || strlen(name) >= sizeof switch_names[0]) {
        return 0;
    }
    for (int i = 0; i < switch_count; i++) {
        if (!strcasecmp(switch_names[i], name)) {
            return 0;
        }
    }
    return 1;
}

int glue_switch_open(const char *name)
{
    if (switch_missing(name)) {
        return -1;
    }
    char path[256];
    snprintf(path, sizeof path, "%s%s", glue_root, name);
    return sceIoOpen(path, PSP_O_RDONLY, 0);
}

int glue_switch_present(const char *name)
{
    SceUID file = glue_switch_open(name);
    if (file < 0) {
        return 0;
    }
    sceIoClose(file);
    return 1;
}

int glue_switch_text(const char *name, char *text, int size)
{
    SceUID file = glue_switch_open(name);
    if (file < 0) {
        return 0;
    }
    int length = sceIoRead(file, text, size - 1);
    text[length > 0 ? length : 0] = 0;
    sceIoClose(file);
    return 1;
}
static char log_buffer[32768];
static int log_length, log_lost, log_started;
int glue_log_sync = -1;
static SceUID log_request = -1; /* the log thread's semaphore; < 0 before it runs */
static void log_add(const char *fmt, va_list ap)
{
    char line[512];
    int n = vsnprintf(line, sizeof line, fmt, ap);
    if (n < 0) {
        return;
    }
    if (n >= (int)sizeof line) {
        n = sizeof line - 1;
    }
    fwrite(line, 1, (size_t)n, stdout);
    int full;
    int st = sceKernelCpuSuspendIntr();
    if (log_length + n <= (int)sizeof log_buffer) {
        memcpy(log_buffer + log_length, line, (size_t)n);
        log_length += n;
    } else {
        log_lost++;
    }
    full = log_length > (int)sizeof log_buffer * 3 / 4;
    sceKernelCpuResumeIntr(st);
    /* also every 2 s while lines come (loads), so a freeze keeps them */
    static u32 last;
    u32 now = sceKernelGetSystemTimeLow();
    /* logsync.txt: every line at once (a console freeze loses the rest) */
    int sync = glue_log_sync;
    if (sync < 0) {
        SceUID f = glue_switch_open("logsync.txt");
        sync = f >= 0;
        if (sync) {
            sceIoClose(f);
        }
        glue_log_sync = sync;
    }
    if (full || sync || now - last > 2000000u) {
        last = now;
        if (sync) {
            glue_log_flush();
        } else {
            glue_log_request();
        }
    }
}
void glue_log_request(void)
{
    if (log_request < 0) {
        glue_log_flush();
    } else {
        sceKernelSignalSema(log_request, 1);
    }
}
static int log_thread(SceSize args, void *argp)
{
    (void)args;
    (void)argp;
    for (;;) {
        sceKernelWaitSema(log_request, 1, 0);
        while (sceKernelPollSema(log_request, 1) >= 0) {
        }
        glue_log_flush();
    }
    return 0;
}
/* Above the game's threads (DVD task 0x18): most of its time is waiting for the card, and a game stuck in a loop still
 * gets its last lines written. */
void glue_log_thread_start(void)
{
    SceUID thread = sceKernelCreateThread("re4_log", log_thread, 0x16, 0x2000, PSP_THREAD_ATTR_USER, 0);
    SceUID request = sceKernelCreateSema("re4_log_request", 0, 0, 1000, 0);
    if (thread >= 0 && request >= 0) {
        log_request = request;
        sceKernelStartThread(thread, 0, 0);
    }
}
void glue_log_flush(void)
{
    static char out[sizeof log_buffer];
    static SceUID busy = -1;
    if (busy < 0) {
        busy = sceKernelCreateSema("re4_log", 0, 1, 1, 0);
    }
    glue_defer_suspend_begin();
    sceKernelWaitSema(busy, 1, 0);
    glue_stress();
    int st = sceKernelCpuSuspendIntr();
    int n = log_length, lost = log_lost;
    memcpy(out, log_buffer, (size_t)n);
    log_length = 0;
    log_lost = 0;
    sceKernelCpuResumeIntr(st);
    if (lost) {
        n += snprintf(out + n, sizeof out - n > 0 ? sizeof out - n : 0, "log: %d lines lost (buffer full)\n", lost);
    }
    if (n > (int)sizeof out) {
        n = sizeof out;
    }
    if (n > 0) {
        char path[160];
        snprintf(path, sizeof path, "%slog.txt", glue_root);
        if (!log_started) { /* the previous run's log becomes log_prev.txt */
            char prev[160];
            snprintf(prev, sizeof prev, "%slog_prev.txt", glue_root);
            sceIoRemove(prev);
            sceIoRename(path, prev);
        }
        SceUID f = sceIoOpen(path, PSP_O_WRONLY | PSP_O_CREAT | (log_started ? PSP_O_APPEND : PSP_O_TRUNC), 0777);
        if (f >= 0) {
            sceIoWrite(f, out, (SceSize)n);
            sceIoClose(f);
            log_started = 1;
        }
    }
    sceKernelSignalSema(busy, 1);
    glue_defer_suspend_end();
}
void glue_log(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    log_add(fmt, ap);
    va_end(ap);
}
int re4_scene_testing(void); /* port/src/psp/scene_test.cpp */
void re4_exit(const char *why);
void glue_fatal(const char *fmt, ...)
{
    char msg[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof msg, fmt, ap);
    va_end(ap);
    glue_log("re4 FATAL: %s", msg);
    glue_memmap("fatal");
    glue_log_flush();
    if (re4_scene_testing()) { /* a stopped game holds the Media Engine: the next start by psplink would freeze the PSP
                                */
        re4_exit("fatal error in a scene test");
    }
    pspDebugScreenInit(); /* say it on screen too: the console has no other output */
    pspDebugScreenPrintf("\n RE4 PSP stopped:\n\n %s\n The log is %slog.txt\n\n Press HOME to exit.\n", msg, glue_root);
    for (;;) {
        sceKernelDelayThread(1000000); /* the exit callback (psp_main.c) ends the program */
    }
}
void OSReport(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    log_add(fmt, ap);
    va_end(ap);
}
void OSPanic(const char *file, int line, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    char m[256];
    vsnprintf(m, sizeof m, fmt, ap);
    glue_log("re4 PANIC %s:%d: %s\n", file, line, m);
    va_end(ap);
    glue_fatal("OSPanic\n");
}
typedef void (*OSErrorHandler)(u16 error, void *ctx, ...);
OSErrorHandler OSSetErrorHandler(u16 error, OSErrorHandler h)
{
    (void)error;
    (void)h;
    return 0;
}

/* ------------------------------------------------------------------ arena (the game sets up its own heaps in
 * re4_m_main) */
unsigned char *re4_m_low, *re4_m_main;
#define RE4_HEAP_EXTRA 0x1A0000u /* = psp_prelude.h */
#define RE4_OPT_EXTRA 0x60000u   /* = psp_prelude.h */
#define RE4_CORE_BYTES 0x240000u /* = psp_prelude.h */
static void *arena_lo, *arena_hi;
void *OSGetArenaLo(void)
{
    if (!arena_lo) {
        arena_lo = re4_m_main;
    }
    return arena_lo;
}
void *OSGetArenaHi(void)
{
    if (!arena_hi) {
        arena_hi = re4_m_main + (0x817F4000u - 0x807AC000u) + RE4_HEAP_EXTRA;
    }
    return arena_hi;
}
void OSSetArenaLo(void *p) { arena_lo = p; }
void OSSetArenaHi(void *p) { arena_hi = p; }
u32 OSGetConsoleSimulatedMemSize(void) { return 0x01800000; }
void *OSGetSaveRegion_start, *OSGetSaveRegion_end;
void OSSetSaveRegion(void *start, void *end)
{
    OSGetSaveRegion_start = start;
    OSGetSaveRegion_end = end;
}

/* ------------------------------------------------------------------ console */
static void clock_init(void);
void OSInit(void)
{
    glue_lock();
    glue_unlock();
    clock_init();
}
u32 OSGetConsoleType(void) { return 0x00000003; } /* OS_CONSOLE_RETAIL3 */
BOOL DBIsDebuggerPresent(void) { return 0; }
u32 OSGetResetButtonState(void) { return 0; }
void OSResetSystem(int reset, u32 resetCode, BOOL forceMenu)
{
    (void)reset;
    (void)resetCode;
    (void)forceMenu;
    glue_fatal("OSResetSystem\n");
}
static u32 sound_mode = 1, prog_mode;
u32 OSGetSoundMode(void) { return sound_mode; }
void OSSetSoundMode(u32 m) { sound_mode = m; }
u32 OSGetProgressiveMode(void) { return prog_mode; }
void OSSetProgressiveMode(u32 m) { prog_mode = m; }
void OSInitAlarm(void) {}

/* fonts: no IPL ROM font on the PSP (the game uses it only for its error screens) */
u16 OSGetFontEncode(void) { return 0; } /* OS_FONT_ENCODE_ANSI */
BOOL OSInitFont(void *fontData)
{
    (void)fontData;
    return 0;
}
char *OSGetFontTexture(char *string, void **image, s32 *x, s32 *y, s32 *width)
{
    (void)image;
    (void)x;
    (void)y;
    if (width) {
        *width = 0;
    }
    return string && *string ? string + 1 : string;
}

/* ------------------------------------------------------------------ time (the GameCube timebase: 40.5 MHz) */
static OSTime rtc_time_base;
static u64 rtc_sys_us_base;
static int rtc_time_ready;
static int leap_year(int y) { return y % 4 == 0 && (y % 100 != 0 || y % 400 == 0); }
static OSTime psp_clock_ticks(const ScePspDateTime *d)
{
    s64 days = 0;
    if (d->year >= 2000) {
        for (int y = 2000; y < d->year; y++) {
            days += leap_year(y) ? 366 : 365;
        }
    } else {
        for (int y = d->year; y < 2000; y++) {
            days -= leap_year(y) ? 366 : 365;
        }
    }
    static const int md[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    for (int m = 1; m < d->month && m <= 12; m++) {
        days += md[m - 1] + (m == 2 && leap_year(d->year));
    }
    days += d->day - 1;
    s64 sec = days * 86400 + d->hour * 3600 + d->minute * 60 + d->second;
    return (OSTime)(sec * GC_TIMER_HZ + (s64)d->microsecond * (GC_TIMER_HZ / 1000000u) +
                    (s64)d->microsecond * (GC_TIMER_HZ % 1000000u) / 1000000u);
}
static void clock_init(void)
{
    ScePspDateTime now;
    if (sceRtcGetCurrentClockLocalTime(&now) == 0) {
        rtc_time_base = psp_clock_ticks(&now);
        rtc_sys_us_base = sceKernelGetSystemTimeWide();
        rtc_time_ready = 1;
    }
}
OSTime OSGetTime(void)
{
    u64 us = sceKernelGetSystemTimeWide();
    if (rtc_time_ready) {
        u64 elapsed = us - rtc_sys_us_base;
        return rtc_time_base +
               (OSTime)((elapsed / 1000000u) * GC_TIMER_HZ + ((elapsed % 1000000u) * GC_TIMER_HZ) / 1000000u);
    }
    return (OSTime)(us * (GC_TIMER_HZ / 1000000u) + (us * (GC_TIMER_HZ % 1000000u)) / 1000000u);
}
OSTick OSGetTick(void) { return (OSTick)OSGetTime(); }

void OSTicksToCalendarTime(OSTime ticks, OSCalendarTime *td)
{
    /* GameCube epoch 2000-01-01; good enough for save stamps */
    s64 us = (ticks / GC_TIMER_HZ) * 1000000 + ((ticks % GC_TIMER_HZ) * 1000000) / GC_TIMER_HZ;
    s64 secs = us / 1000000;
    memset(td, 0, sizeof *td);
    td->usec = (int)(us % 1000);
    td->msec = (int)((us / 1000) % 1000);
    td->sec = (int)(secs % 60);
    td->min = (int)((secs / 60) % 60);
    td->hour = (int)((secs / 3600) % 24);
    s64 days = secs / 86400;
    s64 epoch_days = days;
    int y = 2000;
    while (days < 0) {
        y--;
        days += leap_year(y) ? 366 : 365;
    }
    td->wday = (int)((epoch_days + 6) % 7);
    if (td->wday < 0) {
        td->wday += 7;
    }
    for (;;) {
        int dy = leap_year(y) ? 366 : 365;
        if (days < dy) {
            break;
        }
        days -= dy;
        y++;
    }
    td->year = y;
    td->yday = (int)days;
    static const int md[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    int leap = leap_year(y), m = 0;
    while (m < 11 && days >= md[m] + (m == 1 && leap)) {
        days -= md[m] + (m == 1 && leap);
        m++;
    }
    td->mon = m;
    td->mday = (int)days + 1;
}
OSTime OSCalendarTimeToTicks(OSCalendarTime *td)
{
    s64 days = 0;
    if (td->year >= 2000) {
        for (int y = 2000; y < td->year; y++) {
            days += leap_year(y) ? 366 : 365;
        }
    } else {
        for (int y = td->year; y < 2000; y++) {
            days -= leap_year(y) ? 366 : 365;
        }
    }
    days += td->yday;
    s64 secs = days * 86400 + td->hour * 3600 + td->min * 60 + td->sec;
    return (OSTime)secs * GC_TIMER_HZ + (OSTime)td->msec * (GC_TIMER_HZ / 1000) +
           (OSTime)((s64)td->usec * GC_TIMER_HZ / 1000000);
}

/* ------------------------------------------------------------------ stopwatches */
void OSInitStopwatch(OSStopwatch *sw, char *name)
{
    memset(sw, 0, sizeof *sw);
    sw->name = name;
    sw->min = 0x7FFFFFFFFFFFFFFFLL;
}
void OSStartStopwatch(OSStopwatch *sw)
{
    sw->running = 1;
    sw->last = OSGetTime();
}
void OSStopStopwatch(OSStopwatch *sw)
{
    if (!sw->running) {
        return;
    }
    OSTime d = OSGetTime() - sw->last;
    sw->total += d;
    sw->hits++;
    sw->running = 0;
    if (d < sw->min) {
        sw->min = d;
    }
    if (d > sw->max) {
        sw->max = d;
    }
}
void OSResetStopwatch(OSStopwatch *sw) { OSInitStopwatch(sw, sw->name); }

/* ------------------------------------------------------------------ caches, CPU registers: nothing to do on the PSP
 * CPU side */
/* the game calls this after every copy of a loaded file (dvd.cpp, datactrl.cpp, block.cpp) */
void DCFlushRange(void *p, u32 n)
{
    glue_wb(p, n);
    glue_tex_range_written(p, n);
}
void DCStoreRange(void *p, u32 n) { glue_wb(p, n); }
void DCStoreRangeNoSync(void *p, u32 n) { glue_wb(p, n); }
void DCInvalidateRange(void *p, u32 n) { sceKernelDcacheWritebackInvalidateRange(p, n); }
void LCEnable(void) {}
void PPCSync(void) {}
u32 PPCMfpmc1(void) { return 0; }
void PPCMtmmcr0(u32 v) { (void)v; }
void PPCMtmmcr1(u32 v) { (void)v; }
void PPCMtmsr(u32 v) { (void)v; }
void PPCMtpmc1(u32 v) { (void)v; }
void PPCMtpmc2(u32 v) { (void)v; }
void PPCMtpmc3(u32 v) { (void)v; }
void PPCMtpmc4(u32 v) { (void)v; }

/* The firmware refuses a PRX whose image (text + data + bss) is 32 MB or more (LoadModule 0x80020148, measured on a
 * PSP-2000 with ARK 6.61), so the three buffers above live in user-partition blocks taken at start. RE4_LATE_KB is
 * their total (port/src/psp/gcram.c declares the pointers): link.py adds it to the stub's memory need. */
#define RE4_LATE_KB 22956
#define CARD_SCREEN_BYTES 0x20000 /* etc/memcard.das, 82 KB: all that this buffer holds */
unsigned *ge_command_lists[2];    /* gx.c: 512 KB each */
extern unsigned char *re4_core_buf, *re4_snd_sub_buf;
static unsigned char *late_alloc(const char *name, unsigned size)
{
    SceUID id = sceKernelAllocPartitionMemory(PSP_MEMORY_PARTITION_USER, name, PSP_SMEM_Low, size, NULL);
    unsigned char *p = id >= 0 ? (unsigned char *)sceKernelGetBlockHeadAddr(id) : 0;
    if (!p) {
        glue_log("re4: cannot allocate %s (%u KB): %08x\n", name, size >> 10, (unsigned)id);
    }
    glue_mm_note(name, p, size);
    return p;
}
int re4_bufs_init(void)
{
    /* biggest first; +0xC000: the font address past the heap end */
    re4_m_main = late_alloc("re4_main", RE4_OPT_EXTRA + 0x817F4000u - 0x807AC000u + RE4_HEAP_EXTRA + 0xC000);
    re4_m_low = late_alloc("re4_low", 0xA0000);
    if (!re4_m_main || !re4_m_low) {
        return 0;
    }
    re4_m_main += RE4_OPT_EXTRA;
    re4_core_buf = late_alloc("re4_core", RE4_CORE_BYTES);
    re4_snd_sub_buf = late_alloc("re4_snd", CARD_SCREEN_BYTES);
    ge_command_lists[0] = (unsigned *)late_alloc("ge_list0", 0x80000);
    ge_command_lists[1] = (unsigned *)late_alloc("ge_list1", 0x80000);
    return re4_core_buf && re4_snd_sub_buf && ge_command_lists[0] && ge_command_lists[1];
}

/* Real PSP threads start with the FPU exceptions (invalid, divide by zero, overflow...) enabled; PPSSPP ignores them.
 * The game computes NaN / infinity on purpose (sofdec.cpp: __float_nan = 0.0f / 0.0f, run by a static constructor):
 * on the device that was "FPU Exception (V)" before main (measured: PSP-2000, ARK 6.61). Clear the enable bits in
 * every thread that runs game code; the constructor of priority 101 runs before the game's own constructors. */
void re4_fpu_noexc(void)
{
    unsigned f;
    __asm__ volatile("cfc1 %0, $31" : "=r"(f));
    f &= ~(0x0F80u | 0x3F000u);
    __asm__ volatile("ctc1 %0, $31" : : "r"(f));
}
__attribute__((constructor(101))) static void re4_fpu_ctor(void) { re4_fpu_noexc(); }
