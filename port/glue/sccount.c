/* Syscall counter (probe): RE4_SCCOUNT=1 link.py wraps these imports (-Wl,--wrap) and counts the calls;
 * gx.c logs the counts per frame every 120 frames ("sc:"). The device sampler put ~6% of the frame on the instruction
 * after sceInterruptManager's mtic (time inside kernel calls with interrupts off); this says which calls and how many.
 * All wrapped calls take integer / pointer arguments only (EABI: a0-a3, t0-t3), so one generic forwarder per name.
 * (kern round 2): counts only (the per-call clock reads were most of the measured cost), callers of every
 * kind ("sccall" lines, return address minus the logged module base = ELF address), more names; Every build: "sysstat:"
 * thread switches per frame. */
#include <pspkernel.h>
#include <pspthreadman.h>
#include <string.h>
#include <stdio.h>
#include "glue.h"

static u32 status_switches, status_idle_lo, status_out; /* sceKernelReferSystemStatus at the last report */
static void sysstat_report(int frames)
{
    SceKernelSystemStatus s;
    memset(&s, 0, sizeof s);
    s.size = sizeof s;
    if (sceKernelReferSystemStatus(&s) < 0) {
        return;
    }
    if (status_switches) {
        glue_log("sysstat: per frame %u thread switches, %u out of idle, idle %u us\n",
                 (s.threadSwitchCount - status_switches) / frames, (s.comesOutOfIdleCount - status_out) / frames,
                 (s.idleClocks.low - status_idle_lo) / frames);
    }
    status_switches = s.threadSwitchCount;
    status_out = s.comesOutOfIdleCount;
    status_idle_lo = s.idleClocks.low;
}

#ifdef RE4_SCCOUNT
/* clang-format off */
#define SC_LIST(X) X(sceKernelGetSystemTimeLow) X(sceKernelDcacheWritebackRange) X(sceKernelDcacheWritebackInvalidateRange) \
    X(sceKernelDcacheInvalidateRange) X(sceKernelDcacheWritebackAll) X(sceKernelDcacheWritebackInvalidateAll) \
    X(sceGeListUpdateStallAddr) X(sceGeListSync) X(sceGeDrawSync) X(sceGeListEnQueue) X(sceGeListEnQueueHead) \
    X(sceKernelWaitSema) X(sceKernelSignalSema) X(sceKernelPollSema) X(sceKernelDelayThread) \
    X(sceKernelLockMutex) X(sceKernelUnlockMutex) X(sceKernelCpuSuspendIntr) X(sceKernelCpuResumeIntr) \
    X(sceKernelWaitEventFlag) X(sceKernelSetEventFlag) X(sceKernelClearEventFlag) X(sceKernelPollEventFlag) \
    X(sceKernelGetThreadId) X(sceKernelRotateThreadReadyQueue) X(sceIoWrite) X(sceIoRead) X(sceIoOpen) X(sceIoClose) X(sceIoLseek) \
    X(sceDisplayWaitVblankStart) X(sceDisplaySetFrameBuf) X(sceCtrlPeekBufferPositive) X(sceCtrlReadBufferPositive) \
    X(sceAudioOutputPannedBlocking) X(sceAudioSRCOutputBlocking) X(sceAudioOutputBlocking) \
    X(sceKernelReferThreadStatus) X(sceKernelSuspendThread) X(sceKernelResumeThread) X(sceKernelWakeupThread) X(sceKernelSleepThread) \
    X(sceKernelLockLwMutex) X(sceKernelUnlockLwMutex) X(sceKernelTryLockLwMutex) X(sceKernelGetThreadStackFreeSize) \
    X(sceAtracDecodeData) X(sceAtracGetNextDecodePosition)
/* clang-format on */
enum {
#define SC_E(n) SC_##n,
    SC_LIST(SC_E) SC_N
};
static const char *const sc_name[SC_N] = {
#define SC_S(n) #n,
    SC_LIST(SC_S)};
#define NRA 24
static u32 call_counts[SC_N], writeback_bytes, callers_lost[SC_N];
static void *caller_addresses[SC_N][NRA];
static u32 caller_counts[SC_N][NRA];
static void sc_ra_add(int k, void *ra)
{
    for (int i = 0; i < NRA; i++) {
        if (caller_addresses[k][i] == ra) {
            caller_counts[k][i]++;
            return;
        }
        if (!caller_addresses[k][i]) {
            caller_addresses[k][i] = ra;
            caller_counts[k][i] = 1;
            return;
        }
    }
    callers_lost[k]++;
}
#define SC_W(n)                                                            \
    int __real_##n(int, int, int, int, int, int, int, int);                \
    int __wrap_##n(int a, int b, int c, int d, int e, int f, int g, int h) \
    {                                                                      \
        if (SC_##n == SC_sceKernelDcacheWritebackRange)                    \
            writeback_bytes += (u32)b;                                     \
        call_counts[SC_##n]++;                                             \
        sc_ra_add(SC_##n, __builtin_return_address(0));                    \
        return __real_##n(a, b, c, d, e, f, g, h);                         \
    }
SC_LIST(SC_W)
u64 __real_sceKernelGetSystemTimeWide(void);
static u32 wide_time_calls;
u64 __wrap_sceKernelGetSystemTimeWide(void)
{
    wide_time_calls++;
    return __real_sceKernelGetSystemTimeWide();
}

void glue_sc_report(int frames)
{
    static int first = 1;
    if (first) {
        first = 0;
        glue_log("sc: module base: glue_sc_report at %p\n", (void *)glue_sc_report);
        for (int i = 0; i < SC_N; i++) {
            call_counts[i] = 0;
            callers_lost[i] = 0;
            memset(caller_addresses[i], 0, sizeof caller_addresses[i]);
            memset(caller_counts[i], 0, sizeof caller_counts[i]);
        }
        writeback_bytes = wide_time_calls = 0;
        sysstat_report(frames);
        return;
    }
    sysstat_report(frames);
    u32 tot = wide_time_calls;
    for (int i = 0; i < SC_N; i++) {
        tot += call_counts[i];
    }
    glue_log("sc: per frame %u calls:", tot / frames);
    for (int i = 0; i < SC_N; i++) {
        if (call_counts[i] >= (u32)frames / 4) {
            glue_log(" %s %u.%u", sc_name[i] + 3, call_counts[i] / frames, call_counts[i] * 10 / frames % 10);
        }
    }
    glue_log(" | writeback %u KB/frame | GetSystemTimeWide %u\n", writeback_bytes / frames >> 10,
             wide_time_calls / frames);
    for (int k = 0; k < SC_N; k++) {
        if (call_counts[k] < (u32)frames / 4) {
            continue;
        }
        glue_log("sccall %s:", sc_name[k] + 3);
        for (int i = 0; i < NRA && caller_addresses[k][i]; i++) {
            if (caller_counts[k][i] * 10 >= (u32)frames) {
                glue_log(" %p:%u.%u", caller_addresses[k][i], caller_counts[k][i] / frames,
                         caller_counts[k][i] * 10 / frames % 10);
            }
        }
        glue_log(callers_lost[k] ? " lost %u\n" : "\n", callers_lost[k] / frames);
    }
    for (int i = 0; i < SC_N; i++) {
        call_counts[i] = 0;
        callers_lost[i] = 0;
        memset(caller_addresses[i], 0, sizeof caller_addresses[i]);
        memset(caller_counts[i], 0, sizeof caller_counts[i]);
    }
    writeback_bytes = wide_time_calls = 0;
}
#else
void glue_sc_report(int frames) { sysstat_report(frames); }
#endif
