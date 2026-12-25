/* PSP port: program entry. The game's main() (game/main.cpp, renamed re4_game_main by prep.py) runs in its own
 * thread with a large stack; the GameCube program ran on the boot thread with the stack of its linker script. */
#include <pspkernel.h>
#include <pspdebug.h>
#include <psppower.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void glue_log(const char *fmt, ...);
void glue_log_flush(void);
void glue_log_thread_start(void);
void ge_store_init(void); /* port/glue/ge_store.c */
void glue_volatile_release(void);
extern char glue_root[128];

PSP_MODULE_INFO("re4", 0, 1, 0);
PSP_MAIN_THREAD_ATTR(PSP_THREAD_ATTR_USER | PSP_THREAD_ATTR_VFPU);
PSP_MAIN_THREAD_STACK_SIZE_KB(64); /* default 256; peak 2 KB measured (memmap.c) */
#include "heap_kb.h"
/* the C heap (operator new, newlib); the rest stays free for the SDK glue (OSAlloc arena, ARAM, ...) */
PSP_HEAP_SIZE_KB(RE4_HEAP_KB);

int re4_game_main(void);
void glue_thread_init_main(void); /* port/glue/thread.c: the game's main thread as an OSThread */

void re4_fpu_noexc(void); /* port/glue/os.c */
void me_exit(void);       /* port/glue/me.c: the ME worker loop ends */
static int game_thread(SceSize args, void *argp)
{
    (void)args;
    (void)argp;
    re4_fpu_noexc();
    glue_log("re4: game thread started\n");
    glue_thread_init_main();
    int r = re4_game_main();
    glue_log("re4: re4_game_main returned %d\n", r);
    me_exit();
    glue_log_flush();
    sceKernelExitGame();
    return 0;
}

void re4_exit(const char *why)
{
    glue_log("re4: exit (%s)\n", why);
    glue_log_flush();
    glue_volatile_release();
    me_exit();
    glue_log_flush();
    sceKernelExitGame();
}
/* HOME -> Exit: the system calls this on the callback thread */
static int exit_cb(int a, int b, void *c)
{
    (void)a;
    (void)b;
    (void)c;
    re4_exit("HOME menu");
    return 0;
}
static int cb_thread(SceSize args, void *argp)
{
    (void)args;
    (void)argp;
    sceKernelRegisterExitCallback(sceKernelCreateCallback("re4_exit", exit_cb, 0));
    sceKernelSleepThreadCB();
    return 0;
}

int main(int argc, char **argv)
{
    /* full speed; keep a CFW overclock (e.g. 405 MHz) */
    if (scePowerGetCpuClockFrequency() < 333) {
        scePowerSetClockFrequency(333, 333, 166);
    }
    /* the EBOOT's folder (ms0: on a memory stick, ef0: on a PSP Go) */
    if (argc > 0 && argv[0]) {
        const char *sl = strrchr(argv[0], '/');
        size_t n = sl ? (size_t)(sl - argv[0] + 1) : 0;
        if (n > 4 && n < sizeof glue_root) {
            memcpy(glue_root, argv[0], n);
            glue_root[n] = 0;
        }
    }
    glue_log("re4: PSP port starting, build " __DATE__ " " __TIME__
             ", folder %s, %u KB free (largest %u KB), clock %d MHz\n",
             glue_root, (unsigned)(sceKernelTotalFreeMemSize() >> 10), (unsigned)(sceKernelMaxFreeMemSize() >> 10),
             scePowerGetCpuClockFrequency());
    glue_log_flush(); /* the first lines reach the card even if the boot freezes */
    { /* memhold.txt: KB taken away, so PPSSPP (33555 KB free here) has no more than a PSP (28152 KB: 5403) */
        int glue_switch_text(const char *name, char *text, int size);
        char kb[16];
        if (glue_switch_text("memhold.txt", kb, sizeof kb)) {
            SceUID block = sceKernelAllocPartitionMemory(2, "re4_hold", PSP_SMEM_High, atoi(kb) * 1024, 0);
            glue_log("re4: %s KB held back (%08x), %u KB free\n", kb, block,
                     (unsigned)(sceKernelTotalFreeMemSize() >> 10));
        }
    }
    { /* the real clock without touching it (the old check set 222 MHz and restored the getter's value, which could
       * lower a CFW overclock). 64 dependent addu per pass + 3 loop instructions = 67 cycles at 1 instruction per cycle
       * (pipeline forwarding, no memory access); gx.c prof_report logs the exact value from the COP0 cycle counter. */
        u64 t0 = sceKernelGetSystemTimeWide();
        u32 x = 0;
        for (int i = 0; i < 20000; i++) {
            __asm__ volatile(".rept 64\n addu %0, %0, %0\n .endr" : "+r"(x));
        }
        u32 us = (u32)(sceKernelGetSystemTimeWide() - t0);
        glue_log("re4: clock getter cpu %d bus %d MHz; timed loop %u us = ~%u MHz\n", scePowerGetCpuClockFrequency(),
                 scePowerGetBusClockFrequency(), (unsigned)us, us ? (unsigned)(20000u * 67u / us) : 0u);
    }
    /* port/src/psp/gcram.c: 9.4 MB of buffers, outside the 32 MB PRX image limit */
    {
        int re4_bufs_init(void);
        if (!re4_bufs_init()) {
            glue_log_flush();
            return 1;
        }
    }
    /* MIST first: it restarts the ME; the AV modules load after it (me.c) */
    {
        void me_init(void);
        glue_log_flush(); /* two boots froze the console in here (2026-12-22): the log must name the step */
        me_init();
        glue_log_flush();
    }
    {
        void glue_snd_init(void);
        glue_snd_init();
    } /* sound on unless nosound.txt (snd.c) */
    glue_log_thread_start();
    ge_store_init();
    SceUID cb = sceKernelCreateThread("re4_exit_cb", cb_thread, 0x11, 0x1000, PSP_THREAD_ATTR_USER, 0);
    if (cb >= 0) {
        sceKernelStartThread(cb, 0, 0);
    }
    SceUID th = sceKernelCreateThread("re4_game", game_thread, 0x28 /* GameCube priority 16 */,
                                      256 * 1024 /* was 1 MB; peak 4 KB measured (memmap.c) */,
                                      PSP_THREAD_ATTR_USER | PSP_THREAD_ATTR_VFPU, 0);
    if (th < 0) {
        glue_log("re4: cannot create the game thread (%08x)\n", th);
        glue_log_flush();
        return 1;
    }
    sceKernelStartThread(th, 0, 0);
    sceKernelWaitThreadEnd(th, 0);
    return 0;
}
