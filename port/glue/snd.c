/* snd.c - the game's sound driver on the PSP. The driver (decomp/src/game/snd*.cpp) programs GameCube AX voices and the
 * MIX library; this file implements the subset it uses on sceSasCore (32 voices, mixing in the firmware; it costs the
 * main CPU ~1.4 ms per 1024-sample call with interrupts off, device). On by default (glue_snd_init clears
 * re4_sound_off); nosound.txt next to the EBOOT keeps the driver stubbed (prep.py sound_off) and nothing here runs.
 *
 * Data: the converted sound banks (conv.py --snd) hold PS-ADPCM (VAG) in the PCM part of each nest, so the game's own
 * ARAM upload (ARQ, io.c) puts VAG frames at pcm_adrs, byte for byte where the GameCube had DSP-ADPCM.
 * An AX voice address is a nibble address: frame start = (cur - 2) / 2, the sample's VAG frames follow.
 *
 * Threads: one audio thread mixes GRAIN (1024, sas.txt) samples per round (sceSasCore, the music streams added by
 * mus_mix, sceAudioOutputBlocking) and runs the game's
 * AX frame callback 200 times a second under the big lock (like the AX interrupt). AX/MIX calls from the game
 * threads take only sound_mutex; the thread takes big lock, then sound_mutex, never the other way round. */
#include <pspkernel.h>
#include <pspaudio.h>
#include <pspsascore.h>
#include <psputility_avmodules.h>
#include <stdlib.h>
#include <malloc.h>
#include <string.h>
#include <stdio.h>
#include <math.h>
#include "glue.h"
#include "me.h"

extern int re4_sound_off;
/* io.c: host pointer of an ARAM range (0 = unmapped / crosses a page) */
u8 *glue_aram_ptr(u32 a, u32 len);
void glue_aram_read(u32 a, u8 *dst, u32 len); /* io.c */
int glue_aram_valid(u32 a, u32 len);

#define NV 32 /* voice arrays; sas_voice_count voices are used (sas.txt) */
#define GRAIN_MAX 2048
/* sas.txt "NV GRAIN"; 1024 (device: __sceSasCore costs ~0.4 ms per call on the CPU, 256 -> 1024 saved 2.3 ms a frame)
 */
static int sas_voice_count = NV, GRAIN = 1024;
#define OUT_RATE 44100

/* include/dolphin/ax.h AXVPB (pointers are 32 bit on both machines): the game reads pb.state and pb.addr */
typedef struct {
    u32 next, prev, next1, priority, callback, userContext, index, sync, depop, updateMS, updateCounter, updateTotal,
        updateWrite;
    u16 updateData[128];
    u32 itd;
    /* AXPB: state at +0x0E, addr at +0x6E (loop, fmt, loop hi/lo, end hi/lo, cur hi/lo) */
    u16 pb[0x7A];
} VPB;
#define PB_STATE 7
#define PB_ADDR 0x37

typedef struct {
    int used, running, age;
    int paused; /* by the game's pause: the voice keeps its place in the sample */
    void (*drop)(void *);
    u32 cur, end, loop; /* nibble addresses as programmed */
    int loopflag;
    u32 ratio;   /* 16.16, relative to 32 kHz */
    int cB, pan; /* MIX input (1/10 dB), pan 0..127 */
    u8 *tmp;     /* copy of a sample that crosses an ARAM page */
} Voice;

static SceSasCore sas __attribute__((aligned(64)));
/* own mixer, opt-in: ownmix.txt = me_mix on the Media Engine (me.c; inline on this thread when the ME is
 * off, PPSSPP), mixcpu.txt = on this thread, nomix.txt = silence (the floor). Device rapid route: no-mix floor is only
 * 0.2-0.4 ms a frame under __sceSasCore, own-ME +0.8 ms over it (dispatcher wakes), own-CPU +1.7 ms: SAS stays the
 * default. VI = the voices as the game set them, VJ = the round's copy. */
static int own_mixer;
static volatile int mixer_request; /* snd_mix_on_me: 1 = to the ME, 2 = to this CPU, 0 = done */
static MeVoiceIn voice_inputs[NV], voice_inputs_round[NV] __attribute__((aligned(64)));
static MeVoiceSt VS[NV] __attribute__((aligned(64)));
static s32 mix_accumulator[GRAIN_MAX * 2];
static short outbuf[2][GRAIN_MAX * 2] __attribute__((aligned(64)));
static VPB voice_blocks[NV];
static Voice voices[NV];
static u8 *retired_tmp[NV];
static void (*frame_cb)(void);
static SceLwMutexWorkarea sound_mutex;
static volatile int sound_running;
static u32 stat_key_on, stat_ended, stat_callbacks, stat_no_free_voice, stat_unmapped, stat_copied, stat_acquired,
    stat_on_requests;

static void sound_lock(void)
{
    glue_defer_suspend_begin();
    sceKernelLockLwMutex(&sound_mutex, 1, 0);
}
static void sound_unlock(void)
{
    sceKernelUnlockLwMutex(&sound_mutex, 1);
    glue_defer_suspend_end();
}
static int voice_index(void *p)
{
    int i = (int)((VPB *)p - voice_blocks);
    return i >= 0 && i < NV ? i : -1;
}

/* ---- streamed music (mus.c): the game's stream player gets fake AX voices (left, right per stream work) whose
 * state / MIX input / free calls go to the music player; the game polls pb.state of the left one ---- */
static VPB music_voice_blocks[8];
void mus_state(int slot, int on);
void mus_vol(int slot, int cB);
void mus_free(int slot);
int mus_init(void);
int mus_mix(s16 *out, int n); /* mus.c: the music streams into the SAS buffer */
/* mus.c (P2): the raw streams into the mixer job */
void mus_job(MeMixJob *j, int unc);
void mus_post(void);
void mus_ms_own(void);
extern int mus_raw_ok;
extern int mus_own_thread, re4_snd_str;
void *re4_mus_voice(int slot, int ch)
{
    if (slot < 0 || slot > 3) {
        return 0;
    }
    memset(&music_voice_blocks[slot * 2 + ch], 0, sizeof(VPB));
    music_voice_blocks[slot * 2 + ch].userContext = 0x4D55;
    return &music_voice_blocks[slot * 2 + ch];
}
void snd_mus_vstate(int slot, int st) { music_voice_blocks[slot * 2].pb[PB_STATE] = (u16)st; }
static int music_voice_index(void *p)
{
    int i = (int)((VPB *)p - music_voice_blocks);
    return i >= 0 && i < 8 ? i : -1;
}

/* MIX input / pan -> SAS left / right volume (0x1000 = unity); constant-power pan like the AX mixer */
static void apply_vol(int i)
{
    Voice *v = &voices[i];
    float lin = v->cB <= -904 ? 0.f : powf(10.f, v->cB / 200.f);
    float a = v->pan * 1.5707964f / 127.f;
    /* 3/4 of unity: eight loud voices clipped */
    int l = (int)(0xC00 * lin * cosf(a)), r = (int)(0xC00 * lin * sinf(a));
    voice_inputs[i].vl = l;
    voice_inputs[i].vr = r;
    if (!own_mixer) {
        __sceSasSetVolume(&sas, i, l, r, 0, 0);
    }
}

static void apply_pitch(int i)
{
    u32 p = (u32)(((u64)voices[i].ratio * 32000u * 0x1000u / OUT_RATE) >> 16);
    voice_inputs[i].pitch = p < 1 ? 1 : p > 0x4000 ? 0x4000 : (int)p;
    if (own_mixer && voices[i].paused) {
        voice_inputs[i].pitch = 0; /* me_mix_run leaves the voice where it is */
    }
    if (!own_mixer) {
        __sceSasSetPitch(&sas, i, voice_inputs[i].pitch);
    }
}

static void voice_pause(int i, int on)
{
    if (voices[i].paused == on) {
        return;
    }
    voices[i].paused = on;
    if (own_mixer) {
        apply_pitch(i);
    } else {
        __sceSasSetPause(&sas, 1u << i, on);
    }
}

static void voice_off(int i)
{
    Voice *v = &voices[i];
    voice_pause(i, 0); /* a paused voice would never reach its end */
    if (v->running) {
        if (own_mixer) {
            voice_inputs[i].off = 1;
        } else {
            __sceSasSetKeyOff(&sas, i);
        }
        if (v->tmp) {
            free(retired_tmp[i]);
            retired_tmp[i] = v->tmp;
            v->tmp = 0;
        }
    } else {
        free(v->tmp);
        v->tmp = 0;
    }
    voice_blocks[i].pb[PB_STATE] = 0;
}

static void voice_on(int i)
{
    Voice *v = &voices[i];
    if (v->cur < 2) {
        voice_blocks[i].pb[PB_STATE] = 0;
        return;
    }
    u32 span = v->end > v->cur ? v->end - v->cur : 0, samples = span / 16 * 14 + span % 16,
        frames = (samples + 27) / 28;
    /* byte address of the sample's first VAG frame */
    u32 from = (v->cur - 2) / 2;
    if (!frames) {
        frames = 1;
    }
    if (frames > 0x20000) {
        frames = 0x20000;
    }
    u32 bytes = frames * 16;
    if (!glue_aram_valid(from, bytes)) {
        stat_unmapped++;
        voice_blocks[i].pb[PB_STATE] = 0;
        return;
    }
    u8 *tmp = 0;
    u8 *p = glue_aram_ptr(from, bytes);
    if (!p) { /* its ARAM pages do not lie next to each other: copy */
        stat_copied++;
        tmp = memalign(64, bytes);
        /* the ME reads it */
        if (tmp) {
            glue_aram_read(from, tmp, bytes);
            sceKernelDcacheWritebackRange(tmp, bytes);
            p = tmp;
        }
    }
    /* never loaded: the game sees a finished voice */
    if (!p) {
        free(tmp);
        stat_unmapped++;
        voice_blocks[i].pb[PB_STATE] = 0;
        return;
    }
    int r = own_mixer ? 0 : __sceSasSetVoice(&sas, i, p, bytes, v->loopflag ? 1 : 0);
    if (r) {
        free(tmp);
        static int nerr;
        if (nerr++ < 8) {
            glue_log("snd: SetVoice %d %p %u bytes -> %08x\n", i, p, bytes, r);
        }
        voice_blocks[i].pb[PB_STATE] = 0;
        return;
    }
    free(v->tmp);
    v->tmp = tmp;
    free(retired_tmp[i]);
    retired_tmp[i] = 0;
    apply_pitch(i);
    apply_vol(i);
    {
        static int nlog;
        if (nlog++ < 40) {
            glue_log("snd: on %d from %08x frames %u loop %d ratio %x cB %d pan %d\n", i, from, frames, v->loopflag,
                     v->ratio, v->cB, v->pan);
        }
    }
    if (own_mixer) {
        voice_inputs[i].vag = p;
        voice_inputs[i].frames = frames;
        voice_inputs[i].loop = v->loopflag ? 1 : 0;
        voice_inputs[i].off = 0;
        voice_inputs[i].on++;
    } else {
        __sceSasSetSimpleADSR(&sas, i, 0x80FF, 0x1FEE);
        __sceSasSetKeyOn(&sas, i);
    }
    v->running = 1;
    v->age = 0;
    voice_blocks[i].pb[PB_STATE] = 1;
    stat_key_on++;
}

/* ---- AX ---- */
void AXInitEx(u32 mode) { (void)mode; }
void AXQuit(void)
{
    sound_lock();
    for (int i = 0; i < NV; i++) {
        if (voices[i].used) {
            voice_off(i);
            voices[i].used = 0;
        }
    }
    sound_unlock();
}
void AXSetMode(u32 m) { (void)m; }
void AXSetCompressor(u32 c) { (void)c; }
void *AXRegisterCallback(void (*cb)(void))
{
    void *o = (void *)frame_cb;
    frame_cb = cb;
    return o;
}
u32 AXGetDspCycles(void) { return 0; }
u32 AXGetMaxDspCycles(void) { return 1; }

void *AXAcquireVoice(u32 prio, void (*cb)(void *), u32 user)
{
    void *r = 0;
    sound_lock();
    for (int i = 0; i < sas_voice_count; i++) {
        if (voices[i].used) {
            continue;
        }
        memset(&voices[i], 0, sizeof voices[i]);
        memset(&voice_blocks[i], 0, sizeof voice_blocks[i]);
        voices[i].used = 1;
        voices[i].drop = cb;
        voices[i].pan = 64;
        voice_blocks[i].priority = prio;
        voice_blocks[i].userContext = user;
        voice_blocks[i].index = i;
        r = &voice_blocks[i];
        break;
    }
    if (!r) {
        stat_no_free_voice++;
    } else {
        stat_acquired++;
    }
    sound_unlock();
    return r;
}
void AXFreeVoice(void *p)
{
    int m = music_voice_index(p), i = voice_index(p);
    if (m >= 0) {
        if (!(m & 1)) {
            mus_free(m >> 1);
        }
        return;
    }
    if (i < 0) {
        return;
    }
    sound_lock();
    voice_off(i);
    /* voice_off moves a live temporary sample to retired_tmp; the SAS core
     * can still reference it until this voice is replaced or ends. */
    free(voices[i].tmp);
    voices[i].tmp = 0;
    voices[i].used = 0;
    sound_unlock();
}
void AXSetVoicePriority(void *p, u32 prio)
{
    int i = voice_index(p);
    if (i >= 0) {
        voice_blocks[i].priority = prio;
    }
}
void AXSetVoiceType(void *p, u16 t)
{
    (void)p;
    (void)t;
}
void AXSetVoiceSrcType(void *p, u32 t)
{
    (void)p;
    (void)t;
}
void AXSetVoiceAdpcm(void *p, void *a)
{
    (void)p;
    (void)a;
}
void AXSetVoiceAdpcmLoop(void *p, void *a)
{
    (void)p;
    (void)a;
}
void AXSetVoiceLpf(void *p, void *l)
{
    (void)p;
    (void)l;
}
void AXSetVoiceLpfCoefs(void *p, u16 a, u16 b)
{
    (void)p;
    (void)a;
    (void)b;
}

/* AXPBADDR: loopFlag, format, loop hi/lo, end hi/lo, cur hi/lo */
void AXSetVoiceAddr(void *p, const u16 *a)
{
    int i = voice_index(p);
    if (i < 0) {
        return;
    }
    voices[i].loopflag = a[0];
    voices[i].loop = a[2] << 16 | a[3];
    voices[i].end = a[4] << 16 | a[5];
    voices[i].cur = a[6] << 16 | a[7];
    /* the game reads these as u32 (GameCube order); a big "end" keeps one-shots pausable */
    u16 *pa = &voice_blocks[i].pb[PB_ADDR];
    pa[0] = a[0];
    pa[1] = a[1];
    pa[6] = pa[7] = 0;
    pa[4] = 0xFFFF;
    pa[5] = 0x7FFF;
}
void AXSetVoiceLoop(void *p, u16 l)
{
    int i = voice_index(p);
    if (i >= 0) {
        voices[i].loopflag = l;
    }
}
void AXSetVoiceLoopAddr(void *p, u32 a)
{
    int i = voice_index(p);
    if (i >= 0) {
        voices[i].loop = a;
    }
}
void AXSetVoiceEndAddr(void *p, u32 a)
{
    int i = voice_index(p);
    if (i >= 0) {
        voices[i].end = a;
    }
}
/* AXPBSRC: ratio hi/lo */
void AXSetVoiceSrc(void *p, const u16 *s)
{
    int i = voice_index(p);
    if (i >= 0) {
        voices[i].ratio = s[0] << 16 | s[1];
    }
}
void AXSetVoiceSrcRatio(void *p, float ratio)
{
    int i = voice_index(p);
    if (i < 0) {
        return;
    }
    voices[i].ratio = (u32)(ratio * 65536.0f);
    if (voices[i].running) {
        sound_lock();
        apply_pitch(i);
        sound_unlock();
    }
}
void AXSetVoiceState(void *p, u16 state)
{
    int m = music_voice_index(p), i = voice_index(p);
    if (m >= 0) {
        if (!(m & 1)) {
            mus_state(m >> 1, state);
        }
        return;
    }
    if (i < 0) {
        return;
    }
    if (state) {
        stat_on_requests++;
    }
    sound_lock();
    if (state && !voices[i].running) {
        voice_on(i);
    } else if (!state) {
        voice_off(i);
    }
    sound_unlock();
}

/* The game's pause (snd_iss4.cpp axv_work_update). An AX voice stopped with state 0 goes on from its current address
 * with state 1; voice_off / voice_on would play the sample from its start again. A voice that ended meanwhile stays 0.
 */
void glue_voice_pause(void *p, int on)
{
    int i = voice_index(p);
    if (i < 0) {
        return;
    }
    sound_lock();
    if (voices[i].running) {
        voice_pause(i, on);
        voice_blocks[i].pb[PB_STATE] = !on;
    }
    sound_unlock();
}

/* ---- MIX ---- */
void MIXInit(void) {}
void MIXQuit(void) {}
void MIXSetSoundMode(u32 m) { (void)m; }
void MIXUpdateSettings(void) {}
void MIXInitChannel(void *p, u32 mode, int input, int auxA, int auxB, int pan, int span, int fader)
{
    int i = voice_index(p), m = music_voice_index(p);
    (void)mode;
    (void)auxA;
    (void)auxB;
    (void)span;
    (void)fader;
    if (m >= 0) {
        if (!(m & 1)) {
            mus_vol(m >> 1, input);
        }
        return;
    }
    if (i < 0) {
        return;
    }
    voices[i].cB = input;
    voices[i].pan = pan;
}
void MIXReleaseChannel(void *p) { (void)p; }
void MIXSetInput(void *p, int cB)
{
    int i = voice_index(p), m = music_voice_index(p);
    if (m >= 0) {
        if (!(m & 1)) {
            mus_vol(m >> 1, cB);
        }
        return;
    }
    if (i < 0) {
        return;
    }
    voices[i].cB = cB;
    if (voices[i].running) {
        sound_lock();
        apply_vol(i);
        sound_unlock();
    }
}
void MIXSetPan(void *p, int pan)
{
    int i = voice_index(p);
    if (i < 0) {
        return;
    }
    voices[i].pan = pan;
    if (voices[i].running) {
        sound_lock();
        apply_vol(i);
        sound_unlock();
    }
}
void MIXSetSPan(void *p, int s)
{
    (void)p;
    (void)s;
}
void MIXSetAuxA(void *p, int d)
{
    (void)p;
    (void)d;
}
void MIXSetAuxB(void *p, int d)
{
    (void)p;
    (void)d;
}

/* ---- audio threads ----
 * re4_snd mixes and outputs only; it never waits for the big lock (a game frame can hold it for 20 ms, longer than the
 * two queued 5.8 ms blocks: the output ran dry and crackled). Each round it signals re4_ax, which runs the
 * game's AX frame callback under the big lock (the AX interrupt, 200 Hz); a late re4_ax catches up from the semaphore
 * count. */
void re4_fpu_noexc(void);
static SceUID ax_frame_sema = -1;
extern u32 glue_lock_hold_max;
extern void *glue_lock_hold_ra;
/* 5 s maxima: AX wake to callbacks done, wait for the big lock, callbacks in one wake */
static volatile u32 st_axmax, st_axwait, st_axburst;
static int ax_thread(SceSize a, void *p)
{
    u32 acc = 0;
    (void)a;
    (void)p;
    re4_fpu_noexc();
    while (sound_running) {
        if (sceKernelWaitSema(ax_frame_sema, 1, 0) < 0) {
            break;
        }
        u32 t0 = sceKernelGetSystemTimeLow();
        glue_lock();
        u32 tw = sceKernelGetSystemTimeLow() - t0, nb = 0;
        if (tw > st_axwait) {
            st_axwait = tw;
        }
        acc += GRAIN * 200;
        for (; acc >= OUT_RATE; acc -= OUT_RATE) {
            if (frame_cb) {
                frame_cb();
                stat_callbacks++;
                nb++;
            }
        }
        if (nb > st_axburst) {
            st_axburst = nb;
        }
        glue_unlock();
        u32 dt = sceKernelGetSystemTimeLow() - t0;
        if (dt > st_axmax) {
            st_axmax = dt;
        }
    }
    return 0;
}
static int snd_thread(SceSize a, void *p)
{
    re4_fpu_noexc();
    /* K-src (kernoff bit 4 = old PCM channel): the SRC channel's DMA reads our buffer directly. A PCM
     * channel goes through the firmware's SceAudioMixer thread, which wakes every 64 samples (~30 times a frame) and
     * cost 1.64 ms of CPU a frame on the device (kprobe, dev_kern_p1). */
    int src = !(re4_kernoff & 4) && sceAudioSRCChReserve(GRAIN, OUT_RATE, 2) >= 0;
    int ch = src ? 0 : sceAudioChReserve(PSP_AUDIO_NEXT_CHANNEL, GRAIN, PSP_AUDIO_FORMAT_STEREO), n = 0, b = 0;
    u32 rounds = 0, t_sum = 0, t_max = 0, peak = 0, gap_max = 0, late = 0, t_prev = 0;
    u64 sq = 0, cnt = 0;
    (void)a;
    (void)p;
    glue_log("snd: audio channel %d%s\n", ch, src ? " (SRC)" : "");
    if (ch < 0) {
        sound_running = 0;
        if (ax_frame_sema >= 0) {
            sceKernelSignalSema(ax_frame_sema, 1);
        }
        return 0;
    }
    while (sound_running) {
        if (mixer_request) { /* between two rounds: nobody mixes now */
            if (mixer_request == 2 && own_mixer == 1) {
                sceKernelDcacheInvalidateRange(VS, sizeof VS); /* the ME wrote it back */
                own_mixer = 2;
            } else if (mixer_request == 1 && own_mixer == 2) {
                sceKernelDcacheWritebackInvalidateRange(VS, sizeof VS);
                own_mixer = 1;
            }
            mus_ms_own();
            mixer_request = 0;
        }
        u32 t0 = sceKernelGetSystemTimeLow();
        if (t_prev) {
            u32 g = t0 - t_prev;
            if (g > gap_max) {
                gap_max = g;
            }
            if (g > 2u * GRAIN * 1000000u / OUT_RATE) {
                late++;
            }
        }
        t_prev = t0;
        int r = 0;
        if (own_mixer) {
            sound_lock();
            memcpy(voice_inputs_round, voice_inputs, sas_voice_count * sizeof *voice_inputs_round);
            sound_unlock();
            MeMixJob j = {voice_inputs_round, VS, outbuf[b], mix_accumulator, (u32)GRAIN, (u32)sas_voice_count, 0};
            if (re4_snd_str && own_mixer != 3) {
                mus_job(&j, me_mode == 1 && own_mixer == 1);
            }
            /* nomix.txt: silence, every voice ends at once (the floor of any mixer) */
            if (own_mixer == 3) {
                memset(outbuf[b], 0, GRAIN * 4);
                for (int i = 0; i < sas_voice_count; i++) {
                    VS[i].on = voice_inputs_round[i].on;
                    VS[i].end = 1;
                }
            } else if (own_mixer == 2) {
                me_mix_run(&j); /* mixcpu.txt: on this thread */
            } else {
                me_mix(&j); /* the ME mixes while this thread sleeps */
            }
            sound_lock();
            const volatile MeVoiceSt *vs =
                me_mode == 1 && own_mixer == 1 ? (const volatile MeVoiceSt *)(0x40000000u | (u32)VS) : VS;
            if (j.nmus) {
                mus_post();
            }
            for (int i = 0; i < sas_voice_count; i++) {
                if (voices[i].running && vs[i].on == voice_inputs[i].on && vs[i].end) {
                    voices[i].running = 0;
                    voice_blocks[i].pb[PB_STATE] = 0;
                    stat_ended++;
                }
                if (!voices[i].running && retired_tmp[i]) {
                    free(retired_tmp[i]);
                    retired_tmp[i] = 0;
                }
            }
        } else {
            sound_lock();
            me_lock(); /* the ME runs sceSasCore: no MIST task in between (me.c) */
            r = __sceSasCore(&sas, outbuf[b]);
            me_unlock();
            u32 endf = __sceSasGetEndFlag(&sas);
            for (int i = 0; i < sas_voice_count; i++) {
                if (voices[i].running && voices[i].age++ >= 2 && (endf >> i & 1)) {
                    voices[i].running = 0;
                    voice_blocks[i].pb[PB_STATE] = 0;
                    stat_ended++;
                }
                if (!voices[i].running && retired_tmp[i]) {
                    free(retired_tmp[i]);
                    retired_tmp[i] = 0;
                }
            }
        }
        /* one audio channel for the voices and music */
        if (re4_snd_str && !mus_own_thread) {
            mus_mix(outbuf[b], GRAIN);
        }
        sound_unlock();
        if (r && n++ < 3) {
            glue_log("snd: sceSasCore %08x\n", r);
        }
        sceKernelSignalSema(ax_frame_sema, 1);
        u32 dt = sceKernelGetSystemTimeLow() - t0;
        t_sum += dt;
        if (dt > t_max) {
            t_max = dt;
        }
        if ((rounds & 15) == 0) { /* the level stats on every 16th round only */
            for (int k = 0; k < GRAIN * 2; k++) {
                int s = outbuf[b][k];
                u32 m = s < 0 ? -s : s;
                sq += (u64)s * s;
                if (m > peak) {
                    peak = m;
                }
            }
            cnt += GRAIN * 2;
        }
        /* DMA: no cache snoop */
        if (src) {
            sceKernelDcacheWritebackRange(outbuf[b], GRAIN * 4);
            sceAudioSRCOutputBlocking(PSP_AUDIO_VOLUME_MAX, outbuf[b]);
        } else {
            sceAudioOutputBlocking(ch, PSP_AUDIO_VOLUME_MAX, outbuf[b]);
        }
        b ^= 1;
        if (++rounds == 860 * 256 / GRAIN) { /* about 5 s */
            /* output rate check: samples played per wall second */
            static u32 t_5s;
            u32 now = sceKernelGetSystemTimeLow();
            if (t_5s && glue_stats) {
                glue_log("snd: output rate %u Hz (%u rounds in %u us)\n",
                         (u32)((u64)rounds * GRAIN * 1000000u / (now - t_5s)), rounds, now - t_5s);
            }
            t_5s = now;
            int act = 0;
            for (int i = 0; i < NV; i++) {
                act += voices[i].running;
            }
            glue_stat("snd: 5s: acquire %u on-req %u keyon %u end %u cb %u active %d nofree %u unmapped %u copied %u | "
                      "mix rms %u "
                      "peak %u | thread us avg %u max %u gap max %u late %u | ax max %u lock wait %u burst %u | big "
                      "lock hold max %u at %p | stack free %d\n",
                      stat_acquired, stat_on_requests, stat_key_on, stat_ended, stat_callbacks, act, stat_no_free_voice,
                      stat_unmapped, stat_copied, cnt ? (u32)sqrt((double)sq / (double)cnt) : 0, peak, t_sum / rounds,
                      t_max, gap_max, late, st_axmax, st_axwait, st_axburst, glue_lock_hold_max, glue_lock_hold_ra,
                      sceKernelGetThreadStackFreeSize(0));
            glue_lock_hold_max = 0;
            rounds = t_sum = t_max = peak = gap_max = late = 0;
            sq = cnt = 0;
            st_axmax = st_axwait = st_axburst = 0;
        }
    }
    return 0;
}

/* me.c, when the ME changes its owner: who mixes from now on. 0 = the sound thread did not answer */
int snd_mix_on_me(int on)
{
    if (!sound_running || !own_mixer || own_mixer == 3) {
        return 1;
    }
    mixer_request = on ? 1 : 2;
    for (int i = 0; i < 300 && mixer_request; i++) {
        sceKernelDelayThread(1000);
    }
    return !mixer_request;
}

/* sound is on by default; nosound.txt next to the EBOOT turns it off (called once from main) */
void glue_snd_init(void)
{
    if (glue_switch_present("nosound.txt")) {
        glue_log("snd: nosound.txt: sound off\n");
        return;
    }
    /* own_mixer 1, 2, 3 (A/B) */
    static const char *const mixf[3] = {"ownmix.txt", "mixcpu.txt", "nomix.txt"};
    for (int k = 0; k < 3; k++) {
        if (glue_switch_present(mixf[k])) {
            own_mixer = k + 1;
        }
    }
    extern int me_worker;
    /* ME worker: no firmware ME, so no sceSasCore: the own mixer on the ME ring */
    if (me_worker && !own_mixer) {
        own_mixer = 1;
    }
    glue_dbg_flags(); /* reads smalloff.txt (gx.c) once */
    /* P2: music decoded and mixed by the own mixer */
    mus_raw_ok = (own_mixer == 1 || own_mixer == 2) && !(re4_smalloff & 4);
    sceKernelCreateLwMutex(&sound_mutex, "re4_sas", PSP_LW_MUTEX_ATTR_RECURSIVE, 0, 0);
    char t[32];
    if (glue_switch_text("sas.txt", t, sizeof t)) {
        int nv = 0, gr = 0;
        sscanf(t, "%d %d", &nv, &gr);
        if (nv >= 8 && nv <= NV) {
            sas_voice_count = nv;
        }
        if (gr >= 64 && gr <= GRAIN_MAX && !(gr & 63)) {
            GRAIN = gr;
        }
    }
    glue_log("snd: voices %d grain %d, mixer %s\n", sas_voice_count, GRAIN,
             own_mixer == 3 ? "none (nomix.txt)"
             : own_mixer    ? (me_mode == 1 && own_mixer == 1 ? "own (ME)" : "own (CPU)")
                            : "sceSasCore");
    if (!own_mixer) {
        /* the firmware's sceSasCore library; PPSSPP needs no load */
        int m = sceUtilityLoadAvModule(PSP_AV_MODULE_SASCORE);
        int r = __sceSasInit(&sas, GRAIN, sas_voice_count, PSP_SAS_OUTPUTMODE_STEREO, OUT_RATE);
        glue_log("snd: load sascore module %08x, SasInit %08x\n", m, r);
        if (r) {
            return;
        }
    }
    sceKernelDcacheWritebackInvalidateRange(VS, sizeof VS); /* the ME owns VS from here on */
    mus_ms_own();                                           /* and the music states (P2) */
    re4_sound_off = 0;
    /* A/B: the streamed music off */
    if (glue_switch_present("nomusic.txt")) {
        glue_log("snd: nomusic.txt: streamed music off\n");
    } else {
        glue_log("snd: streamed music %s\n", mus_init() ? "on" : "off (ATRAC3 module or threads failed)");
    }
    sound_running = 1;
    ax_frame_sema = sceKernelCreateSema("re4_ax", 0, 0, 64, 0);
    sceKernelStartThread(
        sceKernelCreateThread("re4_ax", ax_thread, 0x14, 16 * 1024, PSP_THREAD_ATTR_USER | PSP_THREAD_ATTR_VFPU, 0), 0,
        0);
    sceKernelStartThread(
        sceKernelCreateThread("re4_snd", snd_thread, 0x10, 16 * 1024, PSP_THREAD_ATTR_USER | PSP_THREAD_ATTR_VFPU, 0),
        0, 0);
}
