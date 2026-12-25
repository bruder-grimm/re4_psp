/* thread.c - OSThread / OSSemaphore on PSP threads. The GameCube runs one core with strict priorities, like the PSP:
 * GameCube priority p (0 highest .. 31) -> PSP 0x18 + p, so the game's coroutine-style task scheduler
 * (game/scheduler.cpp: resume a higher-priority task thread, the task suspends its parent, sleeps on its queue when it
 * yields) keeps its order. Suspend counts are kept here (the PSP's suspend does not count). Each OSThread gets a real
 * PSP stack (the game's 8-12 KB task stacks are not used). */
#include <pspkernel.h>
#include <pspthreadman.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include "glue.h"

#define MAXT 96
#define PSP_STACK (32 * 1024) /* was 128 KB; peak 3 KB measured (memmap.c, village) */

typedef struct {
    void *os;         /* the game's OSThread */
    SceUID uid, wake; /* PSP thread, its wake semaphore (sleep / self-suspend) */
    int suspend, started, selfwait, used;
    volatile int pending; /* suspended by another thread, not stopped yet (glue_suspend_point) */
    void *(*func)(void *);
    void *param;
    void *queue; /* the OSThreadQueue it sleeps on */
    void *op_ra;
    int op;
    /* PSP priority from OSCreateThread (never changed later); 0 = unknown */ /* hang dump: the last OS call made on
                                                                                 this thread (1 suspend 2 resume 3 sleep
                                                                                 4 wakeup) and its caller */
    int prio;
} GThread;

static GThread threads[MAXT];
static volatile int pending_any; /* threads with a pending suspend (glue_suspend_point's fast path) */
static unsigned char main_os[0x320] __attribute__((aligned(8))); /* sizeof(OSThread) = 0x318 */
static SceUID main_uid;

/* the SDK's view in the game's OSThread (game code reads it: scheduler.cpp iTaskSuspend tests state == RUNNING) */
enum { OS_READY = 1, OS_RUNNING = 2, OS_WAITING = 4, OS_MORIBUND = 8 };
static void os_state(GThread *g, u16 state)
{
    *(u16 *)((u8 *)g->os + 0x2C8) = state;
    *(s32 *)((u8 *)g->os + 0x2CC) = g->suspend;
}

static int psp_prio(s32 p)
{
    int q = 0x18 + (int)p;
    return q < 0x11 ? 0x11 : q > 0x6F ? 0x6F : q;
}

static GThread *thread_by_os(void *os)
{
    for (int i = 0; i < MAXT; i++) {
        if (threads[i].used && threads[i].os == os) {
            return &threads[i];
        }
    }
    return 0;
}
static GThread *thread_by_uid(SceUID uid)
{
    for (int i = 0; i < MAXT; i++) {
        if (threads[i].used && threads[i].uid == uid) {
            return &threads[i];
        }
    }
    return 0;
}
static GThread *slot(void *os)
{
    GThread *g = thread_by_os(os);
    if (g) {
        return g;
    }
    for (int i = 0; i < MAXT; i++) {
        if (!threads[i].used) {
            memset(&threads[i], 0, sizeof threads[i]);
            threads[i].used = 1;
            threads[i].os = os;
            return &threads[i];
        }
    }
    glue_fatal("thread table full\n");
    return 0;
}

static struct LibcSp *libc_register(void);
static void libc_unregister(void);
/* the game's main thread: registered by the PSP entry before re4_game_main */
void glue_thread_init_main(void)
{
    main_uid = sceKernelGetThreadId();
    GThread *g = slot(main_os);
    g->uid = main_uid;
    g->started = 1;
    g->wake = sceKernelCreateSema("re4_main_wake", 0, 0, 0x7FFFFFFF, 0);
    os_state(g, OS_RUNNING);
    libc_register();
}

void *OSGetCurrentThread(void)
{
    SceUID me = sceKernelGetThreadId();
    glue_lock();
    GThread *g = thread_by_uid(me);
    if (!g) { /* a glue thread (DVD, VI): give it an identity */
        static unsigned char extra[8][0x320];
        static int nextra;
        g = slot(extra[nextra++ & 7]);
        g->uid = me;
        g->started = 1;
        g->wake = sceKernelCreateSema("re4_wake", 0, 0, 0x7FFFFFFF, 0);
    }
    void *os = g->os;
    glue_unlock();
    return os;
}

void re4_fpu_noexc(void);
static int entry(SceSize args, void *argp)
{
    (void)args;
    re4_fpu_noexc();
    libc_register(); /* replaces a dead thread's entry on this stack */
    GThread *g = *(GThread **)argp;
    glue_suspend_point(); /* suspended before it ran (suspend_other) */
    void *r = g->func(g->param);
    (void)r;
    glue_lock();
    if (g->pending) {
        g->pending = 0;
        pending_any--;
    }
    os_state(g, OS_MORIBUND);
    sceKernelDeleteSema(g->wake);
    g->used = 0;
    glue_unlock();
    libc_unregister();
    sceKernelExitDeleteThread(0);
    return 0;
}

BOOL OSCreateThread(void *t, void *(*func)(void *), void *param, void *stack, u32 stackSize, s32 priority, u16 attr)
{
    (void)attr;
    /* the SDK's stack-end guard */
    if (stack && stackSize >= 4) {
        *(u32 *)((u8 *)stack - stackSize) = 0xDEADBABE;
    }
    glue_lock();
    GThread *g = thread_by_os(t);
    if (g && g->uid > 0 && g->uid != main_uid) { /* an old thread of this OSThread still around */
        if (g->pending) {
            g->pending = 0;
            pending_any--;
        }
        sceKernelTerminateDeleteThread(g->uid);
        sceKernelDeleteSema(g->wake);
        g->used = 0;
    }
    g = slot(t);
    g->prio = psp_prio(priority);
    g->func = func;
    g->param = param;
    g->suspend = 1;
    g->started = 0;
    g->queue = 0;
    g->selfwait = 0;
    g->uid = sceKernelCreateThread("re4_task", entry, psp_prio(priority), PSP_STACK,
                                   PSP_THREAD_ATTR_USER | PSP_THREAD_ATTR_VFPU, 0);
    g->wake = sceKernelCreateSema("re4_wake", 0, 0, 0x7FFFFFFF, 0);
    os_state(g, OS_READY);
    glue_unlock();
    if (g->uid < 0) {
        glue_fatal("OSCreateThread: %08x\n", g->uid);
    }
    return 1;
}

void glue_itask_wait(void *t);
static void suspend_other(GThread *g);

/* is thread u of higher priority (lower PSP number) than the caller? */
static int outranks(SceUID u)
{
    /* K-prio: the priority known from OSCreateThread, no ReferThreadStatus (3 us) */
    if (!(re4_kernoff & 8)) {
        GThread *g = thread_by_uid(u);
        if (g && g->prio) {
            return g->prio < sceKernelGetThreadCurrentPriority();
        }
    }
    SceKernelThreadInfo ti;
    ti.size = sizeof ti;
    if (sceKernelReferThreadStatus(u, &ti) < 0) {
        return 0;
    }
    return ti.currentPriority < sceKernelGetThreadCurrentPriority();
}

/* The GameCube switches to a resumed higher-priority thread at once and only comes back when that thread sleeps,
 * suspends, waits on an OS object or exits, interrupts off or not. Here the caller would get the CPU back as soon
 * as the thread blocks on anything (the lock, a DVD wait), so it waits for one of those states (glue_itask_wait). */
s32 OSResumeThread(void *t)
{
    glue_lock();
    GThread *g = thread_by_os(t);
    if (!g) {
        glue_unlock();
        return 0;
    }
    g->op = 2;
    g->op_ra = __builtin_return_address(0);
    s32 prev = g->suspend;
    if (g->suspend > 0 && --g->suspend == 0) {
        os_state(g, g->queue ? OS_WAITING : OS_RUNNING);
        if (!g->started) {
            g->started = 1;
            GThread *arg = g;
            int d = glue_lock_release_all();
            glue_stress();
            sceKernelStartThread(g->uid, sizeof arg, &arg);
            glue_lock_restore(d);
        } else if (g->pending) { /* never stopped (glue_suspend_point not reached) */
            g->pending = 0;
            pending_any--;
        } else {
            /* a higher-priority thread runs at once: the caller's "interrupts off" (the lock) is its own, as on the
             * GameCube, so give it up across the wake-up (else the woken thread can spin on work that needs the lock
             * while the caller, preempted, holds it: the room load hung so with the DVD task in interrupt mode) */
            int sw = g->selfwait;
            g->selfwait = 0;
            int d = glue_lock_release_all();
            glue_stress();
            if (sw) {
                sceKernelSignalSema(g->wake, 1);
            } else {
                sceKernelResumeThread(g->uid);
            }
            glue_lock_restore(d);
            /* suspended again in that gap (the vblank thread suspends interrupt tasks): its kernel suspend came while
             * the thread was still suspended (a no-op), so the resume above undid it; suspend it for real now */
            if (!sw && g->suspend > 0 && !g->pending) {
                suspend_other(g);
            }
        }
        if (!g->queue && outranks(g->uid)) {
            glue_unlock();
            glue_itask_wait(t);
            return prev;
        }
    }
    glue_unlock();
    return prev;
}

/* suspends another thread now, or (when it waits for the big lock) once it has the lock: see OSSuspendThread */
/* newlib's locks (malloc, stdio: LwMutexes, pspsdk libcglue) wrapped with a per-thread count, taken before the mutex.
 * A thread kernel-suspended while it held one froze every later malloc / printf: on a real PSP the task that suspended
 * the main thread then blocked on that lock for good (PPSSPP never hit it). suspend_other defers the
 * suspend of a thread inside libc to the moment it leaves (libc_leave), when it holds none. */
#define NLIBC (MAXT + 16) /* all OSThreads plus main/VI/DVD/music/audio glue threads */
static struct {
    SceUID uid;
    volatile int depth;
} libc_threads[NLIBC];
static volatile int *libc_depth_of(SceUID u, int add)
{
    int st = sceKernelCpuSuspendIntr();
    for (int i = 0; i < NLIBC; i++) {
        if (libc_threads[i].uid == u) {
            volatile int *d = &libc_threads[i].depth;
            sceKernelCpuResumeIntr(st);
            return d;
        }
    }
    if (!add) {
        sceKernelCpuResumeIntr(st);
        return 0;
    }
    for (int i = 0; i < NLIBC; i++) {
        if (!libc_threads[i].uid) {
            libc_threads[i].uid = u;
            sceKernelCpuResumeIntr(st);
            return &libc_threads[i].depth;
        }
    }
    sceKernelCpuResumeIntr(st);
    return 0;
}
u32 glue_n_libc; /* libc lock takes (gx.c prof calls line) */
/* K-libc (kernoff bit 2 = old path): the depth by stack range. The thread is found from $sp in a small
 * table, so a libc lock costs no GetThreadId / CpuSuspendIntr syscalls (~100 + 85 pairs a frame). Each entry is only
 * written by its own thread (depth++ before the mutex, depth-- after it): suspend_other, with interrupts off, sees
 * depth 0 only while the thread holds no libc mutex. Task threads register at start (a dead thread's stack may be
 * reused: the stale entry is replaced); other threads on first use. Interrupt context (no thread id): old path. */
typedef struct LibcSp {
    u32 lo, hi;
    SceUID uid;
    volatile int depth;
} LibcSp;
static LibcSp libc_lock_stacks[NLIBC];
static LibcSp *libc_register(void)
{
    SceUID u = sceKernelGetThreadId();
    SceKernelThreadInfo ti;
    ti.size = sizeof ti;
    if (u < 0 || sceKernelReferThreadStatus(u, &ti) < 0 || !ti.stack || ti.stackSize <= 0) {
        return 0;
    }
    u32 lo = (u32)ti.stack, hi = lo + (u32)ti.stackSize;
    LibcSp *e = 0;
    int st = sceKernelCpuSuspendIntr();
    for (int i = 0; i < NLIBC; i++) {
        /* an old thread's stack, or our own old entry */
        if (libc_lock_stacks[i].hi && libc_lock_stacks[i].lo < hi && lo < libc_lock_stacks[i].hi) {
            libc_lock_stacks[i].hi = 0;
        }
        if (!libc_lock_stacks[i].hi && !e) {
            e = &libc_lock_stacks[i];
        }
    }
    if (e) {
        e->uid = u;
        e->depth = 0;
        e->lo = lo;
        e->hi = hi;
    }
    sceKernelCpuResumeIntr(st);
    return e;
}
static void libc_unregister(void)
{
    u32 sp;
    __asm__ volatile("move %0, $sp" : "=r"(sp));
    for (int i = 0; i < NLIBC; i++) {
        if (libc_lock_stacks[i].hi && sp - libc_lock_stacks[i].lo < libc_lock_stacks[i].hi - libc_lock_stacks[i].lo) {
            libc_lock_stacks[i].hi = 0;
        }
    }
}
static inline LibcSp *libc_self(void)
{
    u32 sp;
    __asm__ volatile("move %0, $sp" : "=r"(sp));
    for (int i = 0; i < NLIBC; i++) {
        if (libc_lock_stacks[i].hi && sp - libc_lock_stacks[i].lo < libc_lock_stacks[i].hi - libc_lock_stacks[i].lo) {
            return &libc_lock_stacks[i];
        }
    }
    return 0;
}
static int libc_sp_depth(SceUID u)
{
    for (int i = 0; i < NLIBC; i++) {
        if (libc_lock_stacks[i].hi && libc_lock_stacks[i].uid == u) {
            return libc_lock_stacks[i].depth;
        }
    }
    return 0;
}
static void libc_enter(void)
{
    glue_n_libc++;
    if (!(re4_kernoff & 2)) {
        LibcSp *e = libc_self();
        if (!e) {
            e = libc_register();
        }
        if (e) {
            e->depth++;
            return;
        }
    }
    SceUID u = sceKernelGetThreadId();
    int st = sceKernelCpuSuspendIntr();
    for (int i = 0; i < NLIBC; i++) {
        if (libc_threads[i].uid == u) {
            ++libc_threads[i].depth;
            sceKernelCpuResumeIntr(st);
            return;
        }
    }
    for (int i = 0; i < NLIBC; i++) {
        if (!libc_threads[i].uid) {
            libc_threads[i].uid = u;
            libc_threads[i].depth = 1;
            sceKernelCpuResumeIntr(st);
            return;
        }
    }
    sceKernelCpuResumeIntr(st);
    glue_fatal("libc lock table full\n");
}
static void libc_leave(void)
{
    LibcSp *e = libc_self();
    if (e && e->depth > 0) {
        if (--e->depth == 0 && pending_any) {
            extern int glue_lock_held_by_me(void);
            if (!glue_lock_held_by_me()) {
                glue_suspend_point();
            }
        }
        return;
    }
    SceUID u = sceKernelGetThreadId();
    int st = sceKernelCpuSuspendIntr(), zero = 0;
    for (int i = 0; i < NLIBC; i++) {
        if (libc_threads[i].uid == u) {
            if (--libc_threads[i].depth == 0) {
                libc_threads[i].uid = 0;
                zero = 1;
            }
            break;
        }
    }
    sceKernelCpuResumeIntr(st);
    if (zero && pending_any) {
        extern int glue_lock_held_by_me(void);
        /* a suspend that came while it was inside libc */
        if (!glue_lock_held_by_me()) {
            glue_suspend_point();
        }
    }
}
/* The glue's own locks (log, files, sound, music) need the same: a task suspended at vblank inside one blocked the main
 * thread, which then never resumed the task. Call begin before taking the lock and end after giving it back. */
void glue_defer_suspend_begin(void) { libc_enter(); }
void glue_defer_suspend_end(void) { libc_leave(); }
int sceKernelLockLwMutex(SceLwMutexWorkarea *w, int c, unsigned int *t);
int sceKernelTryLockLwMutex(SceLwMutexWorkarea *w, int c);
int sceKernelUnlockLwMutex(SceLwMutexWorkarea *w, int c);
void __retarget_lock_acquire(struct __lock *l)
{
    libc_enter();
    sceKernelLockLwMutex((SceLwMutexWorkarea *)l, 1, 0);
}
void __retarget_lock_acquire_recursive(struct __lock *l)
{
    libc_enter();
    sceKernelLockLwMutex((SceLwMutexWorkarea *)l, 1, 0);
}
int __retarget_lock_try_acquire(struct __lock *l)
{
    libc_enter();
    int r = sceKernelTryLockLwMutex((SceLwMutexWorkarea *)l, 1);
    if (r) {
        libc_leave();
    }
    return r;
}
int __retarget_lock_try_acquire_recursive(struct __lock *l)
{
    libc_enter();
    int r = sceKernelTryLockLwMutex((SceLwMutexWorkarea *)l, 1);
    if (r) {
        libc_leave();
    }
    return r;
}
void __retarget_lock_release(struct __lock *l)
{
    sceKernelUnlockLwMutex((SceLwMutexWorkarea *)l, 1);
    libc_leave();
}
void __retarget_lock_release_recursive(struct __lock *l)
{
    sceKernelUnlockLwMutex((SceLwMutexWorkarea *)l, 1);
    libc_leave();
}

/* suspends another thread now (the GameCube switches away from it at once), unless it waits for the big lock or is
 * inside libc: then it stops itself (glue_suspend_point) once it has the lock / has left libc. A thread that
 * OSResumeThread is about to start is still dormant and the kernel refuses to suspend it: it stops itself in entry().
 * Without that the DVD task ran on although it counted as suspended, and the main thread never got the CPU back
 * (2026-12-23) */
static void suspend_other(GThread *g)
{
    SceKernelThreadInfo ti;
    ti.size = sizeof ti;
    int st = sceKernelCpuSuspendIntr(); /* the check and the suspend in one piece */
    volatile int *d = libc_depth_of(g->uid, 0);
    if ((d && *d > 0) || libc_sp_depth(g->uid) > 0 ||
        (sceKernelReferThreadStatus(g->uid, &ti) >= 0 &&
         ((ti.status & PSP_THREAD_STOPPED) || ((ti.status & PSP_THREAD_WAITING) && ti.waitId == glue_lock_uid())))) {
        if (!g->pending) {
            g->pending = 1;
            pending_any++;
        }
    } else {
        sceKernelSuspendThread(g->uid);
    }
    sceKernelCpuResumeIntr(st);
}

s32 OSSuspendThread(void *t)
{
    glue_lock();
    GThread *g = thread_by_os(t);
    if (!g) {
        glue_unlock();
        return 0;
    }
    g->op = 1;
    g->op_ra = __builtin_return_address(0);
    s32 prev = g->suspend++;
    os_state(g, OS_READY);
    if (prev == 0 && g->started) {
        /* suspending itself: wait for the resume, the lock given up */
        if (g->uid == sceKernelGetThreadId()) {
            g->selfwait = 1;
            SceUID w = g->wake;
            int d = glue_lock_release_all();
            sceKernelWaitSema(w, 1, 0);
            glue_lock_restore(d);
            glue_unlock();
            return prev;
        }
        /* Another thread: stopped at once (the GameCube switches away from it at once), unless it waits for the big
         * lock: a thread suspended there is handed the lock when it is released and keeps it while suspended, and
         * everyone else then waits for it. That one is marked and stops itself as soon as it has the lock
         * (glue_suspend_point), between two locked sections. */
        suspend_other(g);
    }
    glue_unlock();
    return prev;
}

/* os.c glue_lock, on taking the lock with nothing held: a pending suspend of this thread takes effect here */
void glue_suspend_point(void)
{
    if (!pending_any) {
        return;
    }
    GThread *g = thread_by_uid(sceKernelGetThreadId());
    if (!g || !g->pending) {
        return;
    }
    g->pending = 0;
    pending_any--;
    g->selfwait = 1;
    SceUID w = g->wake;
    int d = glue_lock_release_all();
    sceKernelWaitSema(w, 1, 0);
    glue_lock_restore(d);
}

void OSInitThreadQueue(void *q) { memset(q, 0, 8); }

void OSSleepThread(void *q)
{
    SceUID me = sceKernelGetThreadId();
    glue_lock();
    GThread *g = thread_by_uid(me);
    if (!g) {
        glue_unlock();
        OSGetCurrentThread();
        glue_lock();
        g = thread_by_uid(me);
    }
    g->queue = q;
    g->op = 3;
    g->op_ra = __builtin_return_address(0);
    os_state(g, OS_WAITING);
    SceUID w = g->wake;
    glue_unlock();
    /* the GameCube keeps the interrupt state per thread: a caller inside OSDisableInterrupts may sleep, and other
     * threads run meanwhile. Sleeping with the big lock still held stopped the vblank thread (tour r226 -> r227,
     * ): give every level up while asleep. */
    int d = glue_lock_release_all();
    sceKernelWaitSema(w, 1, 0);
    glue_lock_restore(d);
}

void OSWakeupThread(void *q)
{
    void *run[MAXT];
    int nrun = 0;
    glue_lock();
    for (int i = 0; i < MAXT; i++) {
        if (threads[i].used && threads[i].queue == q) {
            threads[i].queue = 0;
            os_state(&threads[i], threads[i].suspend ? OS_READY : OS_RUNNING);
            sceKernelSignalSema(threads[i].wake, 1);
            if (!threads[i].suspend && threads[i].uid != sceKernelGetThreadId() && outranks(threads[i].uid)) {
                run[nrun++] = threads[i].os;
            }
        }
    }
    glue_unlock();
    /* as OSResumeThread: a woken higher-priority thread runs until it waits */
    for (int i = 0; i < nrun; i++) {
        glue_itask_wait(run[i]);
    }
}

void OSExitThread(void *val)
{
    (void)val;
    SceUID me = sceKernelGetThreadId();
    glue_lock();
    GThread *g = thread_by_uid(me);
    if (g) {
        if (g->pending) {
            g->pending = 0;
            pending_any--;
        }
        os_state(g, OS_MORIBUND);
        sceKernelDeleteSema(g->wake);
        g->used = 0;
    }
    glue_unlock();
    libc_unregister();
    sceKernelExitDeleteThread(0);
}

void OSCancelThread(void *t)
{
    glue_lock();
    GThread *g = thread_by_os(t);
    if (!g) {
        glue_unlock();
        return;
    }
    if (g->uid == sceKernelGetThreadId()) {
        glue_unlock();
        OSExitThread(0);
        return;
    }
    if (g->pending) {
        g->pending = 0;
        pending_any--;
    }
    if (g->started) {
        sceKernelTerminateDeleteThread(g->uid);
    } else {
        sceKernelDeleteThread(g->uid);
    }
    sceKernelDeleteSema(g->wake);
    g->used = 0;
    glue_unlock();
}

s32 OSEnableScheduler(void) { return 0; }

/* ------------------------------------------------------------------ semaphores */
/* Woken in priority order: the GameCube wakes every waiter and the highest-priority one takes the count. The task
 * scheduler relies on it: the main thread and the game task both wait on scheduler.cpp's Sema, and a scenario task's
 * TaskSleep must wake the game task (higher priority), not the main thread that has waited longer (FIFO). */
typedef struct {
    void *os;
    SceUID uid;
} GSema;
static GSema *semaphores;
static u32 semaphore_count;
static SceUID semaphore_for(void *s)
{
    for (u32 i = 0; i < semaphore_count; i++) {
        if (semaphores[i].os == s) {
            return semaphores[i].uid;
        }
    }
    return -1;
}
void OSInitSemaphore(void *s, s32 count)
{
    glue_lock();
    SceUID u = semaphore_for(s);
    if (u >= 0) {
        sceKernelDeleteSema(u);
    }
    u32 i;
    for (i = 0; i < semaphore_count; i++) {
        if (semaphores[i].os == s) {
            break;
        }
    }
    if (i == semaphore_count) {
        GSema *p = realloc(semaphores, (semaphore_count + 1) * sizeof *semaphores);
        if (!p) {
            glue_unlock();
            glue_fatal("OSInitSemaphore: registry allocation failed\n");
            return;
        }
        semaphores = p;
        semaphore_count++;
    }
    semaphores[i].os = s;
    semaphores[i].uid = sceKernelCreateSema("re4_sema", 0x100 /* priority order */, count, 0x7FFFFFFF, 0);
    if (semaphores[i].uid < 0) {
        glue_unlock();
        glue_fatal("OSInitSemaphore: create failed %08x\n", semaphores[i].uid);
        return;
    }
    *(s32 *)s = count;
    glue_unlock();
}
s32 OSWaitSemaphore(void *s)
{
    glue_lock();
    SceUID u = semaphore_for(s);
    glue_unlock();
    if (u < 0) {
        return -1;
    }
    glue_lock();
    GThread *g = thread_by_uid(sceKernelGetThreadId());
    /* a thread that resumed us may go on (glue_itask_wait) */
    if (g) {
        os_state(g, OS_WAITING);
    }
    glue_unlock();
    /* a caller inside OSDisableInterrupts: see OSSleepThread */
    int d = glue_lock_release_all();
    int r = sceKernelWaitSema(u, 1, 0);
    glue_lock_restore(d);
    if (g) {
        glue_lock();
        os_state(g, OS_RUNNING);
        glue_unlock();
    }
    if (r < 0) {
        return -1;
    }
    glue_lock();
    s32 c = --*(s32 *)s;
    glue_unlock();
    return c + 1; /* SDK returns the value before the successful wait */
}
s32 OSSignalSemaphore(void *s)
{
    glue_lock();
    SceUID u = semaphore_for(s);
    if (u < 0) {
        glue_unlock();
        return -1;
    }
    int r = sceKernelSignalSema(u, 1);
    if (r < 0) {
        glue_unlock();
        return -1;
    }
    s32 c = (*(s32 *)s)++;
    glue_unlock();
    return c;
}

/* scheduler.cpp iTaskScheduler (prep.py): on the GameCube the main thread only gets the CPU back once the interrupt
 * task has been suspended at vblank, gone to sleep or exited. Here it could also run while that task waits for the
 * interrupt lock, so it waits for one of those states. */
void glue_itask_wait(void *t)
{
    int d = glue_lock_release_all(); /* called with the lock held: the task needs it */
    for (int n = 0; n < 200000; n++) {
        u16 st = *(volatile u16 *)((u8 *)t + 0x2C8);
        if (st != OS_RUNNING) {
            break;
        }
        glue_lock();
        GThread *g = thread_by_os(t);
        int live = g && g->started && !g->suspend;
        glue_unlock();
        if (!live) {
            break;
        }
        sceKernelDelayThread(100);
    }
    glue_lock_restore(d);
}

/* hang dump (io.c watchdog): every game thread's glue state and kernel state */
void glue_lock_dump(void);
void glue_ge_hang_dump(void);
void glue_thread_dump(void)
{
    glue_log("hang: no frame for 8 s; main uid %08x; threads:\n", main_uid);
    for (int i = 0; i < MAXT; i++) {
        GThread *g = &threads[i];
        if (!g->used) {
            continue;
        }
        SceKernelThreadInfo ti;
        ti.size = sizeof ti;
        int r = g->uid > 0 ? sceKernelReferThreadStatus(g->uid, &ti) : -1;
        SceKernelSemaInfo si;
        si.size = sizeof si;
        int rs = g->wake > 0 ? sceKernelReferSemaStatus(g->wake, &si) : -1;
        glue_log("hang: %d uid %08x %s os %p susp %d started %d selfwait %d pending %d queue %p op %d at %p | kstatus "
                 "%x wait %d id %08x prio %d | wake %d waiters %d\n",
                 i, g->uid, r >= 0 ? ti.name : "?", g->os, g->suspend, g->started, g->selfwait, g->pending, g->queue,
                 g->op, g->op_ra, r >= 0 ? ti.status : -1, r >= 0 ? ti.waitType : -1, r >= 0 ? ti.waitId : 0,
                 r >= 0 ? ti.currentPriority : -1, rs >= 0 ? si.currentCount : -1, rs >= 0 ? si.numWaitThreads : -1);
    }
    { /* the game's task table (scheduler.h TASK, 0x348 bytes: Status +4, Task_no +6, pFunc +0x33C, arg +0x10): which
       * task ran last (pCTask) and what each slot runs; a task spinning without TaskSleep starves the main thread */
        extern u8 Task[];
        extern u8 *pCTask;
        glue_log("hang: current task %p\n", pCTask);
        for (int i = 0; i < 18; i++) { /* TASK_NUM */
            u8 *t = Task + 0x348 * i;
            if (t[4]) {
                glue_log("hang: task %d status %02x func %p arg %p%s\n", i, t[4], *(void **)(t + 0x33C),
                         *(void **)(t + 0x10), t == pCTask ? " (current)" : "");
            }
        }
    }
    { /* every kernel thread (device-only title hang): who waits on what */
        SceUID ids[64];
        int cnt = 0;
        sceKernelGetThreadmanIdList(SCE_KERNEL_TMID_Thread, ids, 64, &cnt);
        for (int i = 0; i < cnt && i < 64; i++) {
            SceKernelThreadInfo ti;
            ti.size = sizeof ti;
            if (sceKernelReferThreadStatus(ids[i], &ti) < 0) {
                continue;
            }
            char wn[32] = "";
            SceKernelSemaInfo si;
            si.size = sizeof si;
            if (ti.waitType == 3 && sceKernelReferSemaStatus(ti.waitId, &si) >= 0) {
                snprintf(wn, sizeof wn, "%s cnt %d", si.name, si.currentCount);
            }
            glue_log("hang: k %08x %-16s status %x wait %d id %08x %s prio %d\n", ids[i], ti.name, ti.status,
                     ti.waitType, ti.waitId, wn, ti.currentPriority);
        }
    }
    glue_lock_dump();
    glue_ge_hang_dump();
    glue_log_flush();
}

/* datactrl.cpp busy waits (load / ARAM transfer done): on the GameCube an interrupt preempts the loop; here a spinning
 * higher-priority task starved the task holding the big lock that the load needed (tour r226 -> r227). */
void glue_spin_yield(void)
{
    int d = glue_lock_release_all();
    sceKernelDelayThread(100);
    glue_lock_restore(d);
}
