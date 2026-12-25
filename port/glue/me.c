/* me.c - main CPU side of the Media Engine jobs (see me.h).
 *
 * Flow per job: the renderer reserves a slot (me_clip_submit: job filled, sublist address known), emits its CALL to the
 * sublist, then me_commit publishes the job with the CALL's list position (the fence). The dispatcher thread
 * (re4_me, prio 0x11) triggers the MIST task while jobs are pending, holding the ME lock for the task's duration:
 * the firmware's own ME calls (sceSasCore in snd.c, sceAtrac decode in mus.c) take the same lock, so a trigger never
 * lands in the middle of one (MIST writes the firmware's syscall mailbox). kick() keeps the GE stall address before
 * the first unfinished job's CALL; kick_end drains the ring before the list is finished. */
#include <pspkernel.h>
#include <pspiofilemgr.h>
#include <pspgu.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <me-mist/me-mist-easy.h>
#include "glue.h"
#include "me.h"
#include "mefw.h"
#include "psp_bone_words.h"

int me_mode;
/* default (mist.txt = off): our own loop on the ME (me_worker.cpp), no firmware ME */
int me_worker;
int me_worker_boot(MeCtl *ctl);
u32 me_st_tris, me_st_kept, me_st_new;
/* meoff.txt (hex, round 2, docs/devlog.md): set bit = old path / measurement mode.
 * 0x1 mix only between job batches (old) | 0x4 clip inputs written back per submission (old) |
 * 0x8 bone palettes written back one range each (old) | 0x100 knockout: no skin palette math |
 * 0x200 measure: Hermite sampled twice | 0x400 measure: SAT line checks twice | 0x800 zero-load reference: no clip jobs
 */
u32 re4_meoff;
static u32 st_bone_all, st_bone_rng;
static u32 st_mix_n, st_mix_us, st_mix_max, st_mix_2ms, st_idle0, st_idle_t0;

static MeCtl ctl;
static MeJob jobs[ME_RING];
static u32 subs[2][ME_SUBS][ME_SUB_WORDS] __attribute__((aligned(64)));
static u32 *job_fences[ME_RING];
static u32 harvested_jobs; /* jobs whose results were read */
static int list_cur, frame_jobs, reset_pending;
static int lock_on;
static int clip_inputs_published;
static int coalesce_kicks;
static u32 coalesce_kicks_frame = ~0u;
extern u32 glue_frames_presented;
static SceUID sema_lock = -1, sema_kick = -1;
static MistTrigger mist_trigger = {MIST_SYSCALL_INDEX_13, &ctl};
static MeMix mix_request; /* the sound mixer request (snd.c through me_mix) */
static SceUID sema_mix = -1;
/* last done serial signalled; first wait of a mix task (us) */
static u32 mix_signalled, mix_wait_estimate_us;
#define MIX_U ((volatile MeMix *)(0x40000000u | (u32) & mix_request))
#define CTL_U ((volatile MeCtl *)(0x40000000u | (u32) & ctl))
#define JOB_U(i_) ((volatile MeJob *)(0x40000000u | (u32) & jobs[(i_) % ME_RING]))

/* inline mode (and the dead-ME fallback): the CPU's own scratch and cursor */
u8 me_cpu_oc[ME_OC_MAX];
MeCV me_cpu_poly[20];
static u32 cpu_cursor[2];

/* stats, logged every 120 drains */
static u32 stat_overflow, stat_jobs, stat_tasks, stat_busy_us, stat_busy_max_us, stat_drain_us, stat_drain_max_us,
    stat_queue_full, stat_frames;
static u32 st_stall_clamps;
static u32 st_publish_kicks, st_skipped_kicks;

static void me_dead(const char *why);
static u32 me_dead_at;
unsigned glue_gx_frame(void); /* gx.c */
/* bounded: the dispatcher holds the lock for one task (its own wait ends after 100 ms); 300 ms without it = the
 * dispatcher is stuck: ME off, the caller goes on without the lock */
void me_lock(void)
{
    if (!lock_on) {
        return;
    }
    SceUInt to = 300000;
    if (sceKernelWaitSema(sema_lock, 1, &to) < 0) {
        lock_on = 0;
        me_dead("lock timeout (300 ms)");
    }
}
void me_unlock(void)
{
    if (lock_on) {
        sceKernelSignalSema(sema_lock, 1);
    }
}

static void sync_mem(void) { __asm__ volatile("sync" ::: "memory"); }

static void harvest_results(void)
{
    u32 rd = me_mode == 1 ? CTL_U->rd : ctl.wr;
    for (; harvested_jobs != rd; harvested_jobs++) {
        volatile MeJob *j = me_mode == 1 ? JOB_U(harvested_jobs) : (volatile MeJob *)&jobs[harvested_jobs % ME_RING];
        if (j->kind != ME_JOB_CLIP) {
            continue;
        }
        if (!j->c.keep) {
            stat_overflow++;
        }
        me_st_kept += j->c.nk / 3;
        me_st_new += j->c.nn / 3;
        me_st_tris += j->c.nk / 3 + j->c.nn / 3;
    }
}

/* the ME stopped answering: every pending job draws its part unclipped, the CPU paths take over */
static void me_dead(const char *why)
{
    glue_log("me: %s: ME jobs off, CPU paths from now on (rd %u wr %u)\n", why, (unsigned)CTL_U->rd, (unsigned)ctl.wr);
    /* stop the worker before its pending sublists are overwritten (it could still write them) */
    if (me_worker) {
        /* the cached copy too: an eviction of ctl's CPU line must not write quit = 0 back */
        ctl.quit = 1;
        sceKernelDcacheWritebackRange(&ctl, 64);
        u32 t0 = sceKernelGetSystemTimeLow();
        while (!CTL_U->quit_ack && sceKernelGetSystemTimeLow() - t0 < 50000) {
            sceKernelDelayThread(100);
        }
        glue_log("me: worker stop %s\n",
                 CTL_U->quit_ack ? "acknowledged" : "NOT acknowledged (the ME may still write its pending sublists)");
        /* me_worker stays 1: mus.c / snd.c must not fall back to the firmware ME (it is gone) */
    }
    /* mode 2 (inline): the CPU wrote every sublist already */
    for (u32 s = CTL_U->rd; me_mode == 1 && s != ctl.wr; s++) {
        MeJob *j = &jobs[s % ME_RING];
        if (j->kind == ME_JOB_ROUTE || j->kind == ME_JOB_OT || j->kind == ME_JOB_SAT || j->kind == ME_JOB_LEAVES ||
            j->kind == ME_JOB_RIPPLES) {
            continue;
        }
        volatile u32 *w = (volatile u32 *)(0x40000000u | (u32)j->sub);
        int n = 0;
        if (j->kind == ME_JOB_CLIP) {
            w[n++] = (0x12u << 24) | j->vt | GU_INDEX_16BIT;
            w[n++] = (0x10u << 24) | (((u32)j->c.ix >> 8) & 0xf0000u);
            w[n++] = (0x02u << 24) | ((u32)j->c.ix & 0xffffffu);
            w[n++] = (0x10u << 24) | (((u32)j->c.ge_vb >> 8) & 0xf0000u);
            w[n++] = (0x01u << 24) | ((u32)j->c.ge_vb & 0xffffffu);
            w[n++] = (0x04u << 24) | (3u << 16) | j->c.ni;
        }
        w[n] = 0x0Bu << 24;
    }
    sync_mem();
    harvested_jobs = ctl.wr;
    CTL_U->rd = ctl.wr;
    me_mode = 0;
}

static int me_thread(SceSize a, void *p)
{
    (void)a;
    (void)p;
    while (me_mode == 1) {
        sceKernelWaitSema(sema_kick, 1, 0);
        while (me_mode == 1) {
            // Read completion first, so a concurrent publication cannot
            // strand work behind an older write index.
            u32 rd = CTL_U->rd;
            int mixp = MIX_U->req != MIX_U->done;
            if (rd == CTL_U->wr && !mixp) {
                break;
            }
            sceKernelWaitSema(sema_lock, 1, 0);
            u32 n0 = CTL_U->ntask, t0 = sceKernelGetSystemTimeLow(), dt = 0;
            meEasyMistTrigger(&mist_trigger);
            /* the mix takes ~1 ms: no 50 us polls meanwhile */
            if (mixp && mix_wait_estimate_us) {
                sceKernelDelayThread(mix_wait_estimate_us);
            }
            while (CTL_U->ntask == n0) {
                dt = sceKernelGetSystemTimeLow() - t0;
                if (dt > 100000) {
                    break;
                }
                /* a mix task: fewer wakes (each one preempts the game thread) */
                sceKernelDelayThread(mixp ? 250 : 50);
            }
            if (CTL_U->ntask == n0) {
                sceKernelSignalSema(sema_lock, 1);
                me_dead("task timeout (100 ms)");
                break;
            }
            /* the handler's own completion word: the firmware's next call sees a clean mailbox */
            meMistWait();
            dt = sceKernelGetSystemTimeLow() - t0;
            sceKernelSignalSema(sema_lock, 1);
            u32 d = MIX_U->done;
            if (d != mix_signalled) {
                mix_signalled = d;
                mix_wait_estimate_us = dt * 3 / 4 < 5000 ? dt * 3 / 4 : 5000;
                sceKernelSignalSema(sema_mix, 1);
            }
            stat_tasks++;
            stat_busy_us += dt;
            if (dt > stat_busy_max_us) {
                stat_busy_max_us = dt;
            }
        }
    }
    return 0;
}

static int is_emulator(void)
{
    u32 out = 0;
    /* PPSSPP answers its debug device; a PSP has none */
    return sceIoDevctl("kemulator:", 3, 0, 0, &out, 4) == 0;
}

/* The CPU reference uses MakeWeightPalette's VFPU operations. */
static void probe_blend_cpu(const f32 (*mat)[3][4], u32 (*out)[16], u32 count, float scale)
{
    for (u32 i = 0; i < count; ++i) {
        f32 m[3][4] __attribute__((aligned(16)));
        __asm__ volatile("vzero.q C200\n"
                         "vzero.q C210\n"
                         "vzero.q C220\n");
        float total = 0;
        for (int bone = 0; bone < 3; ++bone) {
            float rate = re4_probe_weight(i, bone, total);
            total += rate;
            const f32 *s = &mat[(i + 13 * bone) % count][0][0];
            __asm__ volatile("mtv %1, S300\n"
                             "ulv.q C100, 0(%0)\n"
                             "ulv.q C110, 16(%0)\n"
                             "ulv.q C120, 32(%0)\n"
                             "vscl.q C100, C100, S300\n"
                             "vscl.q C110, C110, S300\n"
                             "vscl.q C120, C120, S300\n"
                             "vadd.q C200, C200, C100\n"
                             "vadd.q C210, C210, C110\n"
                             "vadd.q C220, C220, C120\n" ::"r"(s),
                             "r"(rate)
                             : "memory");
        }
        __asm__ volatile("sv.q C200, 0(%0)\n"
                         "sv.q C210, 16(%0)\n"
                         "sv.q C220, 32(%0)\n" ::"r"(m)
                         : "memory");
        re4_pack_bone_words(m, out[i], i, scale);
    }
}

/* ---- the ME's owner: our worker, or the firmware (its H.264 decoder) while a movie plays ---- */
int snd_mix_on_me(int on);
void me_worker_reboot(void);
static MefwRequest mefw;
static volatile int want_firmware, firmware_state; /* firmware_state: 1 = the firmware has the ME, -1 = failed */

/* one job of the kernel helper (port/devtest/mefw); bounded, 0 = ok */
static int run_mefw(int op)
{
    char path[160];
    int start = 0;
    MefwRequest *arg = &mefw;
    snprintf(path, sizeof path, "%smefw.prx", glue_root);
    mefw.op = op;
    mefw.result = -10;
    mefw.done = 0;
    SceUID m = sceKernelLoadModule(path, 0, 0);
    int r = m < 0 ? m : sceKernelStartModule(m, sizeof arg, &arg, &start, 0);
    if (r >= 0 && !start) {
        for (int i = 0; i < 2000 && !mefw.done; i++) {
            sceKernelDelayThread(1000);
        }
    }
    glue_log("me: mefw op %d: module %08x start %08x done %d result %08x (boot type %d at %p)\n", op, (unsigned)m,
             (unsigned)r, mefw.done, (unsigned)mefw.result, mefw.boot_value, (void *)mefw.boot_type);
    if (!mefw.done) {
        return -1; /* its thread may still run: the module stays */
    }
    sceKernelDelayThread(1000);
    sceKernelStopModule(m, 0, 0, &start, 0);
    sceKernelUnloadModule(m);
    return mefw.result;
}

void me_request_firmware(int on) { want_firmware = on; }
int me_firmware_ready(void) { return is_emulator() ? 1 : firmware_state; }

static void give_me_away(void)
{
    u32 t0 = sceKernelGetSystemTimeLow();
    int state = -1; /* firmware_state stays 0 (not yet) until the end */
    if (me_mode != 1 || !me_worker || mefw.result < 0) {
        glue_log("me: no firmware decoder (mode %d, helper %08x)\n", me_mode, (unsigned)mefw.result);
        firmware_state = -1;
        return;
    }
    if (!snd_mix_on_me(0)) {
        glue_log("me: the sound thread keeps the ME\n");
        firmware_state = -1;
        return;
    }
    me_drain();
    ctl.quit = 1;
    sceKernelDcacheWritebackRange(&ctl, 64);
    sync_mem();
    u32 t1 = sceKernelGetSystemTimeLow();
    while (!CTL_U->quit_ack && sceKernelGetSystemTimeLow() - t1 < 50000) {
        sceKernelDelayThread(100);
    }
    me_mode = 2; /* ME jobs run on the CPU meanwhile */
    if (CTL_U->quit_ack && run_mefw(MEFW_FIRMWARE) >= 0) {
        state = 1;
    }
    firmware_state = state;
    glue_log("me: firmware has the ME: %s, %u us\n", firmware_state > 0 ? "yes" : "NO",
             (unsigned)(sceKernelGetSystemTimeLow() - t0));
}

static void take_me_back(void)
{
    u32 t0 = sceKernelGetSystemTimeLow();
    int had = firmware_state;
    firmware_state = 0;
    if (had < 0 || me_mode != 2 || !me_worker) {
        return; /* never left us, or lost: the CPU paths stay */
    }
    run_mefw(MEFW_GAME);
    ctl.quit = 0;
    ctl.quit_ack = 0;
    ctl.rd = harvested_jobs = ctl.wr;
    u32 idle = ctl.idle = 0;
    sceKernelDcacheWritebackInvalidateRange(&ctl, sizeof ctl);
    sceKernelDcacheWritebackInvalidateRange(jobs, sizeof jobs);
    for (int l = 0; l < 2; l++) {
        sceKernelDcacheWritebackInvalidateRange(ctl.arena[l], ME_ARENA);
    }
    sceKernelDcacheWritebackInvalidateRange(subs, sizeof subs);
    sceKernelDcacheWritebackInvalidateRange(&ctl, sizeof ctl);
    me_worker_reboot();
    u32 t1 = sceKernelGetSystemTimeLow();
    while (CTL_U->idle == idle && sceKernelGetSystemTimeLow() - t1 < 200000) {
        sceKernelDelayThread(100);
    }
    if (CTL_U->idle != idle) {
        me_mode = 1;
        snd_mix_on_me(1);
    }
    glue_log("me: worker back: %s, %u us\n", me_mode == 1 ? "yes" : "NO, jobs stay on the CPU",
             (unsigned)(sceKernelGetSystemTimeLow() - t0));
}

void me_init(void)
{
    char v[16];
    if (glue_switch_text("meoff.txt", v, sizeof v)) {
        re4_meoff = (u32)strtoul(v, NULL, 16);
    }
    glue_log("me: meoff %08x (round 2 ME switches: 1 mix batch, 4 clip input wb, 8 bone wb per range, 100 palette "
             "knockout, 200 Hermite x2, 400 SAT x2, 800 no clip jobs, 1000 no foot shadow, 2000 lights x2)\n",
             (unsigned)re4_meoff);
    ctl.flags = re4_meoff & 1 ? ME_CTL_MIX_BATCH : 0;
    /* round 2: the clip inputs' producers (sidecar load, prelight, nr_dyn) publish their writes already
     * (docs/me.md meclipwb: device -0.15 ms render CPU); the per-submission writebacks are the old path (meoff 0x4) */
    clip_inputs_published = !(re4_meoff & 4);
    if (glue_switch_present("nome.txt")) {
        glue_log("me: nome.txt: ME jobs off\n");
        return;
    }
    /* test: me_dead at that frame (the CPU fallback path) */
    int f = glue_switch_open("medead.txt");
    if (f >= 0) {
        char v[12] = {0};
        sceIoRead(f, v, sizeof v - 1);
        sceIoClose(f);
        me_dead_at = (u32)atoi(v);
        glue_log("me: medead.txt: ME off at frame %u\n", me_dead_at);
    }
    if (glue_switch_present("meclipwb.txt")) {
        clip_inputs_published = 1;
        glue_log("me: clip input writeback at asset producer\n");
    }
    f = glue_switch_open("mekick.txt");
    if (f >= 0) {
        char value[16] = {0};
        sceIoRead(f, value, sizeof value - 1);
        sceIoClose(f);
        coalesce_kicks_frame = (u32)strtoul(value, NULL, 10);
        glue_log("me: coalesced queue wakes from frame %u\n", coalesce_kicks_frame);
    }
    ctl.mix = &mix_request;
    sceKernelDcacheWritebackInvalidateRange(&mix_request, sizeof mix_request);
    ctl.jobs = jobs;
    ctl.arena[0] = gx_vpool_tail(0);
    ctl.arena[1] = gx_vpool_tail(1);
    ctl.wr = ctl.rd = ctl.ntask = ctl.nkern = 0;
    for (int i = 0; i < ME_RING; i++) {
        jobs[i].seq = ~0u;
    }
    sceKernelDcacheWritebackInvalidateRange(&ctl, sizeof ctl);
    sceKernelDcacheWritebackInvalidateRange(jobs, sizeof jobs);
    /* the CPU never writes them in mode 1 */
    for (int l = 0; l < 2; l++) {
        sceKernelDcacheWritebackInvalidateRange(ctl.arena[l], ME_ARENA);
    }
    sceKernelDcacheWritebackInvalidateRange(subs, sizeof subs);
    if (is_emulator()) {
        me_mode = 2;
        glue_log("me: emulator: jobs run inline on the CPU (same sublists)\n");
        return;
    }
    /* default (music as VGS): the worker; mist.txt = firmware ME + MIST */
    if (glue_switch_present("mist.txt")) {
    } else {
        jobs[0].kind = ME_JOB_PING;
        sceKernelDcacheWritebackRange(&jobs[0], sizeof jobs[0]);
        u32 t0 = sceKernelGetSystemTimeLow(), dt = 0;
        glue_log("me: saving the firmware's boot code\n");
        glue_log_flush();
        run_mefw(MEFW_SAVE); /* before the library replaces the firmware's sleep handler */
        glue_log("me: starting the worker\n");
        glue_log_flush();
        int rc = me_worker_boot(&ctl);
        if (rc < 0) {
            me_mode = 2;
            glue_log("me: worker boot %d: jobs inline on the CPU\n", rc);
            return;
        }
        sync_mem();
        CTL_U->wr = 1;
        ctl.wr = 1;
        for (int tries = 0;; tries++) {
            u32 t1 = sceKernelGetSystemTimeLow();
            while (CTL_U->rd != 1 && sceKernelGetSystemTimeLow() - t1 < 200000) {
                sceKernelDelayThread(100);
            }
            if (CTL_U->rd == 1 || tries == 2) {
                break;
            }
            glue_log("me: worker does not answer: reset %d\n", tries + 2);
            glue_log_flush();
            me_worker_reboot(); /* the ping is still in the ring */
        }
        dt = sceKernelGetSystemTimeLow() - t0;
        if (CTL_U->rd != 1) {
            me_mode = 2;
            harvested_jobs = ctl.wr;
            CTL_U->rd = ctl.wr;
            glue_log("me: worker ping timeout: jobs inline on the CPU\n");
            return;
        }
        harvested_jobs = 1;
        me_mode = 1;
        me_worker = 1;
        lock_on = 0;
        glue_log("me: worker loop on the ME (reset vector, table %d), boot + ping %u us\n", rc, (unsigned)dt);
        return;
    }
    int rc = meEasyMistRegisterTrigger(&mist_trigger, (u32)me_task);
    if (rc < 0) {
        me_mode = 2;
        glue_log("me: MIST register %d: jobs inline on the CPU\n", rc);
        return;
    }
    /* The opt-in batch exercises the same packing kernel used by the game. */
    enum { BONE_PROBE_COUNT = 64 };
    static f32 probe_mat[BONE_PROBE_COUNT][3][4] __attribute__((aligned(64)));
    static u32 probe_words[BONE_PROBE_COUNT][16] __attribute__((aligned(64)));
    f = glue_switch_open("mebone.txt");
    int pack_probe = f >= 0;
    if (pack_probe) {
        sceIoClose(f);
    }
    f = glue_switch_open("meblend.txt");
    int blend_probe = f >= 0;
    if (blend_probe) {
        sceIoClose(f);
    }
    jobs[0].kind = ME_JOB_PING;
    if (pack_probe || blend_probe) {
        for (int i = 0; i < BONE_PROBE_COUNT; ++i) {
            for (int row = 0; row < 3; ++row) {
                for (int col = 0; col < 4; ++col) {
                    probe_mat[i][row][col] = (i * 13 - row * 82 - col * 191) / 7.0f;
                }
            }
        }
        memset(probe_words, 0xff, sizeof probe_words);
        sceKernelDcacheWritebackRange(probe_mat, sizeof probe_mat);
        sceKernelDcacheWritebackInvalidateRange(probe_words, sizeof probe_words);
        jobs[0].kind = blend_probe ? ME_JOB_BLEND_PROBE : ME_JOB_BONE_PROBE;
        jobs[0].bones.mat = probe_mat;
        jobs[0].bones.words = probe_words;
        jobs[0].bones.count = BONE_PROBE_COUNT;
        jobs[0].bones.scale = 0.125f;
    }
    sceKernelDcacheWritebackRange(&jobs[0], sizeof jobs[0]);
    sync_mem();
    CTL_U->wr = 1;
    ctl.wr = 1;
    u32 t0 = sceKernelGetSystemTimeLow(), dt = 0;
    meEasyMistTrigger(&mist_trigger);
    while (CTL_U->rd != 1 && (dt = sceKernelGetSystemTimeLow() - t0) < 50000) {
        sceKernelDelayThread(100);
    }
    if (CTL_U->rd != 1) {
        me_mode = 2;
        harvested_jobs = ctl.wr;
        CTL_U->rd = ctl.wr;
        glue_log("me: ping timeout: jobs inline on the CPU\n");
        return;
    }
    meMistWait();
    if (blend_probe) {
        u32 expected[BONE_PROBE_COUNT][16];
        sceKernelDcacheInvalidateRange(probe_words, sizeof probe_words);
        u32 start = sceKernelGetSystemTimeLow();
        probe_blend_cpu(probe_mat, expected, BONE_PROBE_COUNT, jobs[0].bones.scale);
        u32 cpu_us = sceKernelGetSystemTimeLow() - start;
        u32 mismatches = 0;
        for (int i = 0; i < BONE_PROBE_COUNT; ++i) {
            mismatches += memcmp(probe_words[i], expected[i], sizeof expected[i]) != 0;
        }
        glue_log(
            "me: blend probe %u matrices, %u mismatches, %u us trigger-to-observed, %u us CPU VFPU pack and blend\n",
            BONE_PROBE_COUNT, mismatches, dt, cpu_us);
    } else if (jobs[0].kind == ME_JOB_BONE_PROBE) {
        u32 mismatches = 0;
        sceKernelDcacheInvalidateRange(probe_words, sizeof probe_words);
        u32 start = sceKernelGetSystemTimeLow();
        for (u32 i = 0; i < BONE_PROBE_COUNT; ++i) {
            u32 expected[16];
            re4_pack_bone_words(probe_mat[i], expected, i, jobs[0].bones.scale);
            mismatches += memcmp(probe_words[i], expected, sizeof expected) != 0;
        }
        glue_log("me: bone probe %u matrices, %u mismatches, %u us round trip, %u us CPU pack + compare\n",
                 BONE_PROBE_COUNT, mismatches, dt, sceKernelGetSystemTimeLow() - start);
    }
    harvested_jobs = 1;
    sema_lock = sceKernelCreateSema("re4_me_lock", 0, 1, 1, 0);
    sema_kick = sceKernelCreateSema("re4_me_kick", 0, 0, 100000, 0);
    sema_mix = sceKernelCreateSema("re4_me_mix", 0, 0, 1000, 0);
    me_mode = 1;
    lock_on = 1;
    SceUID th = sceKernelCreateThread("re4_me", me_thread, 0x11, 16 * 1024, PSP_THREAD_ATTR_USER, 0);
    sceKernelStartThread(th, 0, 0);
    glue_log("me: MIST task on the ME, ping %u us, thread %08x\n", (unsigned)(sceKernelGetSystemTimeLow() - t0), th);
}

/* the sound mix (snd.c): on the ME in mode 1 (the caller's thread sleeps meanwhile), else here. The ME owns j->st in
 * mode 1 (the CPU reads it uncached only); j->in and j->out are written back / invalidated here. */
static s32 mix_acc_me[2 * 2048] __attribute__((aligned(64)));
static u32 st_mix_timeout;
void me_mix(const MeMixJob *j)
{
    if (me_mode == 1) {
        mix_request.job = *j;
        mix_request.job.me = 1;
        mix_request.job.acc = mix_acc_me;
        u32 r = mix_request.req + 1;
        mix_request.req = r;
        sceKernelDcacheWritebackRange(j->in, j->nv * sizeof *j->in);
        if (j->nmus) {
            sceKernelDcacheWritebackRange(j->mus_in, j->nmus * sizeof *j->mus_in);
        }
        sceKernelDcacheWritebackInvalidateRange(j->out, j->n * 4);
        sceKernelDcacheWritebackRange(&mix_request, 64);
        sync_mem();
        /* the ME polls the request: sleep for most of the mix, then poll */
        if (me_worker) {
            u32 t0 = sceKernelGetSystemTimeLow(), dt = 0;
            if (mix_wait_estimate_us) {
                sceKernelDelayThread(mix_wait_estimate_us);
            }
            while (MIX_U->done != r && (dt = sceKernelGetSystemTimeLow() - t0) < 100000) {
                sceKernelDelayThread(100);
            }
            dt = sceKernelGetSystemTimeLow() - t0;
            if (MIX_U->done == r) {
                mix_wait_estimate_us = dt * 3 / 4 < 5000 ? dt * 3 / 4 : 5000;
            }
            /* mix latency (request to done) */
            st_mix_n++;
            st_mix_us += dt;
            if (dt > st_mix_max) {
                st_mix_max = dt;
            }
            if (dt > 2000) {
                st_mix_2ms++;
            }
        } else {
            sceKernelSignalSema(sema_kick, 1);
            SceUInt to = 100000;
            while (MIX_U->done != r && me_mode == 1) {
                if (sceKernelWaitSema(sema_mix, 1, &to) < 0) {
                    break;
                }
            }
        }
        if (MIX_U->done == r) {
            sceKernelDcacheInvalidateRange(j->out, j->n * 4);
            return;
        }
        /* the ME may still mix: do not race it */
        if (me_mode == 1) {
            memset(j->out, 0, j->n * 4);
            if (st_mix_timeout++ < 4) {
                glue_log("me: mix timeout\n");
            }
            return;
        }
    }
    me_mix_run(j);
}

void me_use_published_clip_inputs(void) { clip_inputs_published = 1; }

void me_list_begin(int list)
{
    if (want_firmware && !firmware_state) {
        if (!is_emulator()) {
            give_me_away();
        }
    } else if (!want_firmware && firmware_state) {
        take_me_back();
    }
    list_cur = list;
    frame_jobs = 0;
    reset_pending = 1;
    coalesce_kicks = glue_frames_presented >= coalesce_kicks_frame;
    if (me_mode == 2) {
        cpu_cursor[list] = 0;
    }
}

u32 *me_clip_submit(const MeClip *c, u32 vt, int *slot)
{
    if (!me_mode || (re4_meoff & 0x800)) {
        return 0; /* 0x800: the zero-load reference (clips on the CPU) */
    }
    /* W0 off: the old 32 / 32 */
    u32 cap = re4_worldoff & 1 ? 32 : ME_RING, scap = re4_worldoff & 1 ? 32 : ME_SUBS;
    if (ctl.wr - harvested_jobs >= cap) {
        harvest_results();
    }
    if (ctl.wr - harvested_jobs >= cap || frame_jobs >= (int)scap) {
        stat_queue_full++;
        return 0;
    }
    MeJob *j = &jobs[ctl.wr % ME_RING];
    j->kind = ME_JOB_CLIP;
    j->seq = ctl.wr;
    j->list = list_cur;
    j->reset = reset_pending;
    j->vt = vt;
    j->sub = subs[list_cur][frame_jobs++];
    j->c = *c;
    reset_pending = 0;
    *slot = (int)(ctl.wr % ME_RING);
    /* Sidecar loading, prelighting and nr_dyn already publish their writes
     * for the GE. Keep the submission writebacks as the device A/B control. */
    if (me_mode == 1 && !clip_inputs_published) {
        sceKernelDcacheWritebackRange(c->vb, c->nv * c->vs);
        sceKernelDcacheWritebackRange(c->ix, c->ni * 2);
    }
    if (me_mode == 2) { /* inline: run now, outputs written back for the GE */
        j->c.oc = me_cpu_oc;
        j->c.poly = me_cpu_poly;
        me_job_run(j, cpu_cursor, ctl.arena);
        if (j->c.keep) {
            sceKernelDcacheWritebackRange(j->c.keep, j->c.nk * 2);
        }
        if (j->c.out) {
            sceKernelDcacheWritebackRange(j->c.out, j->c.nn * j->c.vs);
        }
        sceKernelDcacheWritebackRange(j->sub, ME_SUB_WORDS * 4);
    }
    return j->sub;
}

static inline void publish_job(MeJob *job)
{
    sceKernelDcacheWritebackRange(job, sizeof *job);
    sync_mem();
    u32 seq = ctl.wr++;
    CTL_U->wr = ctl.wr;
    if (me_worker) {
        return; /* the ME polls the write index */
    }
    if (coalesce_kicks) {
        // Publish first. If a previous job is still pending, the dispatcher
        // loops after it and sees the new write index. Otherwise wake it.
        sync_mem();
        if (CTL_U->rd != seq) {
            st_skipped_kicks++;
            return;
        }
    }
    st_publish_kicks++;
    sceKernelSignalSema(sema_kick, 1);
}

void me_commit(int slot, u32 *f)
{
    stat_jobs++;
    if (me_mode == 2) {
        ctl.wr++;
        harvest_results();
        return;
    }
    if (me_mode != 1) {
        return;
    }
    job_fences[slot] = (u32 *)((u32)f & ~0x40000000u);
    publish_job(&jobs[slot]);
}

/* me_dead writes a RET into every pending job's sublist */
static u32 occl_sub[ME_SUB_WORDS] __attribute__((aligned(64)));
int me_occl_submit(const MeOccl *o)
{
    if (!me_mode) {
        return 0;
    }
    if (ctl.wr - harvested_jobs >= ME_RING) {
        harvest_results();
    }
    if (ctl.wr - harvested_jobs >= ME_RING) {
        return 0;
    }
    int slot = (int)(ctl.wr % ME_RING);
    MeJob *j = &jobs[slot];
    j->kind = ME_JOB_OCCL;
    j->seq = ctl.wr;
    j->list = list_cur;
    j->reset = 0;
    j->sub = occl_sub;
    j->o = *o;
    /* src was written by the GE: drop stale CPU lines; dst read uncached */
    if (me_mode == 2) {
        sceKernelDcacheInvalidateRange((void *)o->src, OCCL_W * OCCL_H * 4);
        me_occl_run(o);
        sceKernelDcacheWritebackInvalidateRange(o->dst, OCCL_PYR);
        *(volatile u32 *)((u32)o->done | 0x40000000u) = o->stamp;
        ctl.wr++;
        harvest_results();
        return 1;
    }
    job_fences[slot] = NULL; /* the GE list does not wait for this job */
    publish_job(j);
    return 1;
}

/* the next step of the falling leaves. Without an ME (or with a full ring) the CPU makes it here */
void me_leaves_submit(MeLeaves *b)
{
    ++b->ticket;
    if (me_mode == 1 && ctl.wr - harvested_jobs >= ME_RING) {
        harvest_results();
    }
    if (me_mode != 1 || ctl.wr - harvested_jobs >= ME_RING) {
        sceKernelDcacheInvalidateRange(b->leaf, sizeof *b - offsetof(MeLeaves, leaf));
        me_leaves_run(b);
        b->done = b->ticket;
        sceKernelDcacheWritebackInvalidateRange(b, sizeof *b);
        sceKernelDcacheWritebackInvalidateRange(b->out, LEAF_MAX * LEAF_VERTICES * sizeof *b->out);
        return;
    }
    sceKernelDcacheWritebackRange(b, offsetof(MeLeaves, leaf));
    int slot = (int)(ctl.wr % ME_RING);
    MeJob *j = &jobs[slot];
    j->kind = ME_JOB_LEAVES;
    j->seq = ctl.wr;
    j->leaves = b;
    j->sub = NULL;
    job_fences[slot] = NULL; /* the GE list does not wait for this job */
    publish_job(j);
}
int me_leaves_ready(const MeLeaves *b)
{
    return *(const volatile u32 *)((u32)&b->done | 0x40000000u) == b->ticket || me_mode != 1;
}

/* the next step of the water's waves; without an ME (or with a full ring) the CPU makes it here */
void me_ripples_submit(MeRipples *b)
{
    ++b->ticket;
    if (me_mode == 1 && ctl.wr - harvested_jobs >= ME_RING) {
        harvest_results();
    }
    if (me_mode != 1 || ctl.wr - harvested_jobs >= ME_RING) {
        sceKernelDcacheInvalidateRange(&b->quads, 64);
        me_ripples_run(b);
        b->done = b->ticket;
        sceKernelDcacheWritebackInvalidateRange(b, sizeof *b);
        sceKernelDcacheWritebackInvalidateRange(b->height[0], RIPPLE_CELLS * RIPPLE_CELLS * sizeof(f32));
        sceKernelDcacheWritebackInvalidateRange(b->height[1], RIPPLE_CELLS * RIPPLE_CELLS * sizeof(f32));
        sceKernelDcacheWritebackInvalidateRange(b->out, RIPPLE_QUADS * 6 * sizeof *b->out);
        return;
    }
    sceKernelDcacheWritebackRange(b, offsetof(MeRipples, quads));
    int slot = (int)(ctl.wr % ME_RING);
    MeJob *j = &jobs[slot];
    j->kind = ME_JOB_RIPPLES;
    j->seq = ctl.wr;
    j->ripples = b;
    j->sub = NULL;
    job_fences[slot] = NULL; /* the GE list does not wait for this job */
    publish_job(j);
}
int me_ripples_ready(const MeRipples *b)
{
    return *(const volatile u32 *)((u32)&b->done | 0x40000000u) == b->ticket || me_mode != 1;
}

static MeRouteBatch route_batch;
static u32 route_end;
static int route_enabled = -1;

MeRouteBatch *me_route_begin(void)
{
    if (!me_mode) {
        return NULL;
    }
    if (route_enabled < 0) {
        SceUID fd = glue_switch_open("meroute.txt");
        route_enabled = fd >= 0;
        if (fd >= 0) {
            sceIoClose(fd);
            glue_log("meroute: route shortlist jobs enabled (ME mode %d)\n", me_mode);
        }
    }
    if (!route_enabled || (me_mode == 1 && (s32)(CTL_U->rd - route_end) < 0)) {
        return NULL;
    }
    return &route_batch;
}

int me_route_submit(MeRouteBatch *batch)
{
    if (!me_mode || batch != &route_batch || !batch->pointCount || !batch->queryCount ||
        batch->pointCount > ROUTE_BATCH_POINTS || batch->queryCount > ROUTE_BATCH_QUERIES) {
        return 0;
    }
    if (me_mode == 1 && (s32)(CTL_U->rd - route_end) < 0) {
        return 0;
    }
    if (ctl.wr - harvested_jobs >= ME_RING) {
        harvest_results();
    }
    if (ctl.wr - harvested_jobs >= ME_RING) {
        return 0;
    }
    if (!++batch->ticket) {
        ++batch->ticket;
    }
    if (me_mode == 2) {
        for (u32 i = 0; i < batch->queryCount; ++i) {
            me_route_rank(batch->points, batch->pointCount, &batch->queries[i], batch->result[i]);
        }
        batch->done = batch->ticket;
        return 1;
    }
    sceKernelDcacheWritebackRange(batch, (u32)batch->result - (u32)batch);
    int slot = (int)(ctl.wr % ME_RING);
    MeJob *job = &jobs[slot];
    job->kind = ME_JOB_ROUTE;
    job->seq = ctl.wr;
    job->route = batch;
    job->sub = NULL;
    job_fences[slot] = NULL;
    route_end = ctl.wr + 1;
    publish_job(job);
    return 1;
}

int me_route_ready(const MeRouteBatch *batch)
{
    if (!me_mode) {
        return 0;
    }
    if (me_mode == 2) {
        return batch->done == batch->ticket;
    }
    const volatile u32 *done = (const volatile u32 *)((u32)&batch->done | 0x40000000u);
    if (*done != batch->ticket) {
        return 0;
    }
    sync_mem();
    sceKernelDcacheInvalidateRange((void *)batch->result, (u32)&batch->done - (u32)batch->result);
    return 1;
}

static MeOtBatch ot_batch;
static u32 draw_list_jobs_end;
static int ot_enabled = -1;

MeOtBatch *me_ot_begin(void)
{
    if (!me_mode) {
        return NULL;
    }
    if (ot_enabled < 0) {
        SceUID fd = glue_switch_open("meesp.txt");
        ot_enabled = fd >= 0;
        if (fd >= 0) {
            sceIoClose(fd);
            glue_log("meesp: world sprite queue enabled (ME mode %d)\n", me_mode);
        }
    }
    if (!ot_enabled || (me_mode == 1 && (s32)(CTL_U->rd - draw_list_jobs_end) < 0)) {
        return NULL;
    }
    return &ot_batch;
}

int me_ot_submit(MeOtBatch *batch)
{
    if (!me_mode || batch != &ot_batch || !batch->count || batch->count > OT_BATCH_MAX || !batch->bucketCount ||
        batch->bucketCount >= OT_BATCH_CULLED) {
        return 0;
    }
    if (me_mode == 1 && (s32)(CTL_U->rd - draw_list_jobs_end) < 0) {
        return 0;
    }
    if (ctl.wr - harvested_jobs >= ME_RING) {
        harvest_results();
    }
    if (ctl.wr - harvested_jobs >= ME_RING) {
        return 0;
    }
    if (!++batch->ticket) {
        ++batch->ticket;
    }
    if (me_mode == 2) {
        for (u32 i = 0; i < batch->count; ++i) {
            batch->bucket[i] = me_ot_bucket(batch, i);
        }
        batch->done = batch->ticket;
        return 1;
    }
    sceKernelDcacheWritebackRange(batch, (u32)batch->bucket - (u32)batch);
    int slot = (int)(ctl.wr % ME_RING);
    MeJob *job = &jobs[slot];
    job->kind = ME_JOB_OT;
    job->seq = ctl.wr;
    job->ot = batch;
    job->sub = NULL;
    job_fences[slot] = NULL;
    draw_list_jobs_end = ctl.wr + 1;
    publish_job(job);
    return 1;
}

int me_ot_ready(const MeOtBatch *batch)
{
    if (!me_mode) {
        return 0;
    }
    if (me_mode == 2) {
        return batch->done == batch->ticket;
    }
    const volatile u32 *done = (const volatile u32 *)((u32)&batch->done | 0x40000000u);
    if (*done != batch->ticket) {
        return 0;
    }
    sync_mem();
    sceKernelDcacheInvalidateRange((void *)batch->bucket, (u32)&batch->done - (u32)batch->bucket);
    return 1;
}

static MeSatBatch sat_batch;
static u32 collision_jobs_end;
static int sat_enabled = -1;

MeSatBatch *me_sat_begin(void)
{
    if (!me_mode) {
        return NULL;
    }
    if (sat_enabled < 0) {
        SceUID fd = glue_switch_open("mesat.txt");
        sat_enabled = fd >= 0;
        if (fd >= 0) {
            sceIoClose(fd);
            glue_log("mesat: static SAT candidates enabled (ME mode %d)\n", me_mode);
        }
    }
    if (!sat_enabled || (me_mode == 1 && (s32)(CTL_U->rd - collision_jobs_end) < 0)) {
        return NULL;
    }
    return &sat_batch;
}

int me_sat_submit(MeSatBatch *batch, int geometryChanged)
{
    if (!me_mode || batch != &sat_batch || !batch->nodeCount || batch->nodeCount > SAT_BATCH_NODES ||
        !batch->regionCount || batch->regionCount > SAT_BATCH_REGIONS) {
        return 0;
    }
    if (me_mode == 1 && (s32)(CTL_U->rd - collision_jobs_end) < 0) {
        return 0;
    }
    if (ctl.wr - harvested_jobs >= ME_RING) {
        harvest_results();
    }
    if (ctl.wr - harvested_jobs >= ME_RING) {
        return 0;
    }
    if (!++batch->ticket) {
        ++batch->ticket;
    }
    if (me_mode == 2) {
        for (u32 i = 0; i < batch->regionCount; ++i) {
            me_sat_candidates(batch, i);
        }
        batch->done = batch->ticket;
        return 1;
    }
    u32 inputBytes = (u32)batch->node - (u32)batch;
    if (geometryChanged) {
        inputBytes += batch->nodeCount * sizeof *batch->node;
    }
    sceKernelDcacheWritebackRange(batch, inputBytes);
    int slot = (int)(ctl.wr % ME_RING);
    MeJob *job = &jobs[slot];
    job->kind = ME_JOB_SAT;
    job->seq = ctl.wr;
    job->sat = batch;
    job->sub = NULL;
    job_fences[slot] = NULL;
    collision_jobs_end = ctl.wr + 1;
    publish_job(job);
    return 1;
}

int me_sat_ready(const MeSatBatch *batch)
{
    if (!me_mode) {
        return 0;
    }
    if (me_mode == 2) {
        return batch->done == batch->ticket;
    }
    const volatile u32 *done = (const volatile u32 *)((u32)&batch->done | 0x40000000u);
    if (*done != batch->ticket) {
        return 0;
    }
    sync_mem();
    const u32 resultBytes = batch->regionCount * sizeof *batch->next;
    sceKernelDcacheInvalidateRange((void *)batch->next, (resultBytes + 63) & ~63u);
    return 1;
}

/* ---- enemy pose batch (mepose.txt; decomp motion.cpp MotionPoseFlush, me.h MePoseBatch) ---- */
static MePoseBatch pose_batch;
static int pose_enabled = -1;
static u32 pose_n[6], pose_calls, pose_wait_us, pose_wait_max;

int me_pose_open(void)
{
    if (pose_enabled < 0) {
        SceUID fd = glue_switch_open("mepose.txt");
        pose_enabled = fd >= 0;
        if (fd >= 0) {
            sceIoClose(fd);
            glue_log("mepose: enemy poses on the ME (mode %d)\n", me_mode);
        }
    }
    pose_batch.count = pose_batch.ranges = 0;
    return pose_enabled && me_mode;
}

void me_pose_add(void *model, u32 model_bytes, void *parts, u32 parts_bytes)
{
    MePoseBatch *b = &pose_batch;
    if (b->count >= ME_POSE_MAX) {
        return;
    }
    b->model[b->count++] = model;
    void *p[2] = {model, parts};
    u32 n[2] = {model_bytes, parts_bytes};
    for (int i = 0; i < 2; i++) { /* whole cache lines */
        u32 a = (u32)p[i] & ~63u;
        b->range[b->ranges].p = (void *)a;
        b->range[b->ranges++].n = (((u32)p[i] + n[i] + 63u) & ~63u) - a;
    }
}

static void pose_drop_lines(void)
{
    for (u32 i = 0; i < pose_batch.ranges; i++) {
        sceKernelDcacheInvalidateRange(pose_batch.range[i].p, pose_batch.range[i].n);
    }
}

int me_pose_kick(void)
{
    MePoseBatch *b = &pose_batch;
    if (!b->count) {
        return 0;
    }
    if (!++b->ticket) {
        ++b->ticket;
    }
    if (me_mode == 2) { /* inline: the ME's copy of the code on the CPU */
        me_MotionPoseBatch(b->model, (int)b->count);
        b->done = b->ticket;
        return 1;
    }
    if (ctl.wr - harvested_jobs >= ME_RING) {
        harvest_results();
    }
    if (ctl.wr - harvested_jobs >= ME_RING) {
        return 0;
    }
    /* everything the CPU wrote must be in memory for the ME (the models, their parents, the game's variables) */
    sceKernelDcacheWritebackAll();
    int slot = (int)(ctl.wr % ME_RING);
    MeJob *job = &jobs[slot];
    job->kind = ME_JOB_POSE;
    job->seq = ctl.wr;
    job->pose = b;
    job->sub = NULL;
    job_fences[slot] = NULL;
    publish_job(job);
    return 1;
}

/* 1: the ME posed them (the CPU's stale lines of the models are dropped); 0: pose them on the CPU */
int me_pose_join(void)
{
    MePoseBatch *b = &pose_batch;
    if (me_mode == 2) {
        return b->done == b->ticket;
    }
    const volatile u32 *done = (const volatile u32 *)((u32)&b->done | 0x40000000u);
    u32 t0 = sceKernelGetSystemTimeLow(), dt = 0;
    while (me_mode == 1 && *done != b->ticket) {
        dt = sceKernelGetSystemTimeLow() - t0;
        if (dt > 100000) {
            me_dead("pose timeout (100 ms)"); /* stops the worker: nothing writes the models any more */
            break;
        }
    }
    pose_wait_us += dt;
    if (dt > pose_wait_max) {
        pose_wait_max = dt;
    }
    int ok = *done == b->ticket;
    sync_mem();
    pose_drop_lines();
    return ok;
}

void me_pose_count(int me, int cpu, int blend, int hokan, int layout, int line)
{
    int v[6] = {me, cpu, blend, hokan, layout, line};
    for (int i = 0; i < 6; i++) {
        pose_n[i] += (u32)v[i];
    }
    if (++pose_calls == 600) {
        glue_log("mepose: 600 frames: %u on the ME, %u on the CPU (blend %u, hokan %u, layout %u, shared line %u), "
                 "wait %u us "
                 "a frame, max %u\n",
                 pose_n[0], pose_n[1], pose_n[2], pose_n[3], pose_n[4], pose_n[5], pose_wait_us / 600, pose_wait_max);
        pose_calls = pose_wait_us = pose_wait_max = 0;
        for (int i = 0; i < 6; i++) {
            pose_n[i] = 0;
        }
    }
}

u32 *me_stall_limit(u32 *cur)
{
    if (me_mode != 1) {
        return cur;
    }
    u32 addr = (u32)cur & ~0x40000000u;
    for (u32 rd = CTL_U->rd; rd != ctl.wr; rd++) {
        u32 boundary = (u32)job_fences[rd % ME_RING];
        if (!boundary) {
            continue;
        }
        if (boundary >= addr) {
            break;
        }
        st_stall_clamps++;
        return (u32 *)(boundary | ((u32)cur & 0x40000000u));
    }
    return cur;
}

void me_drain(void)
{
    if (me_dead_at && me_mode && glue_gx_frame() >= me_dead_at) {
        me_dead_at = 0;
        me_dead("forced (medead.txt)");
    }
    if (me_mode == 1 && CTL_U->rd != ctl.wr) {
        u32 t0 = sceKernelGetSystemTimeLow(), dt = 0;
        if (!me_worker) {
            sceKernelSignalSema(sema_kick, 1);
        }
        while (me_mode == 1 && CTL_U->rd != ctl.wr) {
            dt = sceKernelGetSystemTimeLow() - t0;
            if (dt > 200000) {
                me_dead("drain timeout (200 ms)");
                break;
            }
            sceKernelDelayThread(50);
        }
        stat_drain_us += dt;
        if (dt > stat_drain_max_us) {
            stat_drain_max_us = dt;
        }
    }
    if (me_mode) {
        harvest_results();
    }
    if (++stat_frames == 120) {
        if (glue_stats && (me_mode || stat_jobs)) {
            glue_log("me: mode %d | per frame: %u jobs, %u tasks, ME round trip %u us (task max %u) | drain wait %u "
                     "us/f max %u | ring full %u arena full %u | ME jobs run %u | GE stall clamps %u | publish wakes "
                     "%u skipped %u | ME bad jobs %u\n",
                     me_mode, stat_jobs / 120, stat_tasks / 120, stat_busy_us / 120, stat_busy_max_us,
                     stat_drain_us / 120, stat_drain_max_us, stat_queue_full, stat_overflow,
                     me_mode == 1 ? (unsigned)CTL_U->nkern : 0u, st_stall_clamps, st_publish_kicks, st_skipped_kicks,
                     (unsigned)CTL_U->bad);
        }
        /* round 2: ME idle passes per second (load = 1 - rate / zero-load rate) and the mix latency */
        if (me_worker) {
            u32 now = sceKernelGetSystemTimeLow(), idle = CTL_U->idle, us = now - st_idle_t0;
            if (st_idle_t0 && us && glue_stats) {
                glue_log("me: idle %u passes/s | mix %u waits, mean %u us, max %u, over 2 ms %u | mixes %u, between "
                         "jobs %u\n",
                         (unsigned)((u64)(idle - st_idle0) * 1000000u / us), st_mix_n,
                         st_mix_n ? st_mix_us / st_mix_n : 0u, st_mix_max, st_mix_2ms, (unsigned)CTL_U->mixes,
                         (unsigned)CTL_U->mix_between);
            }
            st_idle0 = idle;
            st_idle_t0 = now;
            st_mix_n = st_mix_us = st_mix_max = st_mix_2ms = 0;
        }
        glue_stat("me: bone palette writeback per 120 drains: %u WritebackAll, %u ranges\n", st_bone_all, st_bone_rng);
        st_bone_all = st_bone_rng = 0;
        st_stall_clamps = 0;
        st_publish_kicks = st_skipped_kicks = 0;
        stat_frames = stat_jobs = stat_tasks = stat_busy_us = stat_busy_max_us = stat_drain_us = stat_drain_max_us =
            stat_queue_full = stat_overflow = 0;
    }
}

/* before the game exits (or another program takes the ME): the worker loop ends and halts the ME */
void me_exit(void)
{
    if (!me_worker) {
        return;
    }
    me_drain();
    /* cached + written back: a later eviction of ctl's CPU line keeps quit = 1 */
    ctl.quit = 1;
    sceKernelDcacheWritebackRange(&ctl, 64);
    sync_mem();
    u32 t0 = sceKernelGetSystemTimeLow();
    while (!CTL_U->quit_ack && sceKernelGetSystemTimeLow() - t0 < 50000) {
        sceKernelDelayThread(100);
    }
    glue_log("me: worker exit %s\n", CTL_U->quit_ack ? "acknowledged" : "timeout");
    me_worker = 0;
    me_mode = 0;
}

/* round 2: the GE-skinned models' palettes (prep.py trans.cpp commonScreenMatSub, ~34 a frame) are written
 * back once at the end of objTrans / before Render instead of one range call each: WritebackAll (~9 us) when the total
 * passes 8 KB (one range of 1 KB ~1.5 us). meoff 0x8 = the old per-palette range. */
static struct {
    void *p;
    u32 n;
} bone_wb_r[64];
static u32 bone_wb_n, bone_wb_bytes;
void re4_bone_wb(void *p, u32 n)
{
    if ((re4_meoff & 8) || bone_wb_n == 64) {
        glue_wb(p, n);
        return;
    }
    bone_wb_r[bone_wb_n].p = p;
    bone_wb_r[bone_wb_n].n = n;
    bone_wb_n++;
    bone_wb_bytes += n;
}
int re4_bone_wb_flush(void) /* 1: the whole dcache was written back */
{
    if (!bone_wb_n) {
        return 0;
    }
    int all = bone_wb_bytes > 8192;
    if (all) {
        sceKernelDcacheWritebackAll();
        st_bone_all++;
    } else {
        for (u32 i = 0; i < bone_wb_n; i++) {
            sceKernelDcacheWritebackRange(bone_wb_r[i].p, bone_wb_r[i].n);
            st_bone_rng++;
        }
    }
    bone_wb_n = bone_wb_bytes = 0;
    return all;
}
