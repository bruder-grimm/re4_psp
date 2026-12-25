/* me_worker.cpp - the ME worker (default; mist.txt = off): the Media Engine runs our own loop from its reset vector.
 *
 * psp-media-engine-custom-core (~/pspdev, mcidclan, MIT) resets the ME into meLibHandler, which jumps to
 * meLibOnProcess: here the ring worker (me_task.c me_worker_loop). The firmware's ME program does not run any more, so
 * sceSasCore and sceAtrac do not work in this mode (snd.c mixes on the ME ring, mus.c music is off until ATRAC is
 * converted offline). Sleep / resume: own bounded handlers below (the library's default ones spin without a timeout).
 * C++ only because the library's handler macros declare extern "C". */
/* the video hardware's bus setup in the start code: not used here, and it waits for that hardware without a limit */
#define DISABLE_AVC_CONFIG
#include <me-core-mapper/me-core.h>

extern "C" {
#include "glue.h"
#include "me.h"
}

static MeCtl *volatile worker_ctl;

/* Sleep / wake: our own bounded handlers instead of ME_LIB_SETUP_DEFAULT_SUSPEND_HANDLER, whose meLibOnSleep /
 * meLibOnWake spin with no timeout on an SRAM flag the ME must clear (a dead ME hung the sleep). They run on the CPU
 * from the library's sysevent handler (0x402 sleep, 0x10005 wake). No context save: the worker keeps its state in RAM
 * (ctl, ring), so on wake the ME cold-boots into meLibOnProcess and the loop resumes at ctl->rd (a job cut off by the
 * reset runs again). Sleep: ask the loop to stop (quit), wait a bounded time for quit_ack, then hold the ME in reset
 * either way. If the sleep is cancelled after 0x402 the ME stays in reset: the CPU's drain timeout (me_dead) then takes
 * over on the CPU. */
#define ME_SLEEP_SPINS 400000 /* ~tens of ms of uncached polls */
/* the quit came from meLibOnSleep (not me_dead / me_exit): wake clears it */
static int sleep_quit;
static void ctl_set_quit(u32 v)
{
    MeCtl *c = worker_ctl;
    /* cached copy and uncached store (me.c rule: an eviction must not undo it) */
    c->quit = v;
    ((volatile MeCtl *)(0x40000000u | (u32)c))->quit = v;
    sceKernelDcacheWritebackRange(c, 64);
}
extern "C" __attribute__((noinline, aligned(4))) void meLibOnSleep(void)
{
    if (worker_ctl) {
        volatile MeCtl *u = (volatile MeCtl *)(0x40000000u | (u32)worker_ctl);
        sleep_quit = !u->quit;
        if (sleep_quit) {
            u->quit_ack = 0;
            ctl_set_quit(1);
        }
        for (int i = 0; i < ME_SLEEP_SPINS && !u->quit_ack; i++) {
            meLibDelayPipeline();
        }
    }
    HW_SYS_RESET_ENABLE = SC_HW_RESET;
    meLibSync();
}
extern "C" __attribute__((noinline, aligned(4))) void meLibOnWake(void)
{
    /* the worker had been stopped on purpose: it stays in reset */
    if (!sleep_quit) {
        return;
    }
    sleep_quit = 0;
    ((volatile MeCtl *)(0x40000000u | (u32)worker_ctl))->quit_ack = 0;
    ctl_set_quit(0);
    HW_SYS_RESET_ENABLE = SC_HW_RESET;
    HW_SYS_RESET_ENABLE = 0;
    meLibSync();
}

__attribute__((noinline, aligned(4))) void meLibOnProcess(void)
{
    meLibExceptionHandlerInit(0);
    /* a wrong address would let the ME write anywhere (no memory protection): then rather no worker (the ping fails,
     * me_init tries again) */
    MeCtl *c = *(MeCtl *volatile *)(0xA0000000u | ((u32)&worker_ctl & 0x1FFFFFFFu));
    if ((u32)c >= 0x08800000u && (u32)c < 0x0C000000u && !((u32)c & 63) &&
        ((volatile MeCtl *)(0xA0000000u | (u32)c))->magic == ME_CTL_MAGIC) {
        me_worker_loop(c);
    }
    meLibHalt();
}

/* <0: the library's error (the PRX could not be written or loaded, unknown ME image); MIST stays usable */
extern "C" int me_worker_boot(MeCtl *ctl)
{
    worker_ctl = ctl;
    ctl->magic = ME_CTL_MAGIC;
    sceKernelDcacheWritebackRange(ctl, 64);
    sceKernelDcacheWritebackRange((void *)&worker_ctl, 4);
    return meLibDefaultInit();
}

/* the worker again after the firmware had the ME (me.c take_me_back); the library is loaded already */
static int worker_reset(void)
{
    meLibReset();
    return 0;
}
extern "C" void me_worker_reboot(void) { kcall(worker_reset, 0); }

/* GE position for gx.c's hang dump (kernel registers: list address, stall address, the two return addresses, status).
 * kcall: me-core-mapper, by mcidclan (MIT) */
static volatile u32 ge_hw[5];
extern "C" int me_worker;
static int ge_hw_read(void)
{
    static const u32 reg[5] = {0xBD400108u, 0xBD40010Cu, 0xBD400110u, 0xBD400114u, 0xBD400100u};
    for (int i = 0; i < 5; i++) {
        ge_hw[i] = *(volatile u32 *)reg[i];
    }
    return 0;
}
extern "C" const volatile u32 *glue_ge_hw(void)
{
    if (me_mode != 1 || !me_worker) {
        return 0; /* kcall.prx is loaded by the worker boot only */
    }
    kcall(ge_hw_read, 0x80000000u);
    return ge_hw;
}
