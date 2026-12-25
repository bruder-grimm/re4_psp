/* mus.c - streamed music on the PSP: the game's stream player (decomp snd_str*.cpp, run as is) is wired to ATRAC3
 * files. Offline, conv.py --bgm turned every music stream (bgm/bio4bgm.sbb, bio4evt.sbb) into
 * disc/bgm/bio4{bgm,evt}_sNNN.at3 (ATRAC3 LP2 132 kbps, 44.1 kHz). Here:
 *   - prep.py patches replace the stream's DVD reads, ARAM DMA and AX voices: the game calls re4_mus_prep / _ready /
 *     _voice, and the AX/MIX shim in snd.c forwards AXSetVoiceState / MIXSetInput / AXFreeVoice of the fake stream
 * voices here (mus_state / mus_vol / mus_free). Fades, volumes and status bits stay the game's own.
 *   - decoder thread (prio 0x18 as on the device test, sleeps): opens the .at3 (one handle kept until the stream ends),
 * feeds sceAtrac (streaming buffer ABUF), decodes (ME) one frame at a time into a PCM ring per player, and loops by
 * jumping the play position (sceAtracGetBufferInfoForReseting + ResetPlayPosition) at the loop end from the stream
 * header.
 *   - mus_mix: the SAS thread (snd.c, prio 0x10) adds the playing rings into its buffer each round
 *     (gain from the game's MIX input, Q15, ramped per round): one audio channel. RAM only: a card stall cannot stutter
 *     it (psp-developer audio.md section 2). musthread.txt: the old feeder thread on its own channel (control).
 * Players are separate from the game's 4 stream works (slot -> player map), buffers are allocated on first use. */
#include <pspkernel.h>
#include <pspaudio.h>
#include <pspatrac3.h>
#include <psputility_avmodules.h>
#include <stdlib.h>
#include <malloc.h>
#include <string.h>
#include <stdio.h>
#include <math.h>
#include "glue.h"
#include "me.h"

extern int re4_snd_str;
/* snd.c: the fake voice's pb.state the game polls */
void snd_mus_vstate(int slot, int st);
/* movie audio (mov.c): a slot after the game's 4, no fake voice */
#define MOV 4
static void set_voice_state(int slot, int st)
{
    if (slot < MOV) {
        snd_mus_vstate(slot, st);
    }
}
static char mov_path[160];

#define NS 4 /* the game's stream works */
#define NP 6 /* players (a PSP has 6 ATRAC3 ids) */
#define OUT_RATE 44100
#define FRAME 1024  /* samples per ATRAC3 frame */
#define BLK 1024    /* feeder block, frames */
#define RING 8192   /* PCM ring per player, frames (186 ms) */
#define ABUF 0x8000 /* compressed stream buffer (about 2 s) */
/* VGS blocks read at once (4 x 4 KB, 448 ms at 32 kHz) */
#define VB_BLK 4
/* play position of original sample 0 (measured, see README) */
#define MUS_DELAY 57

enum { ST_FREE, ST_PREP, ST_PRIME, ST_READY, ST_DEAD, ST_PLAY, ST_FADE, ST_ENDED, ST_CLOSE };

typedef struct {
    volatile int st, slot;
    int blk, str_no, looped, loops;
    u32 rate;                 /* native rate of the stream (start offsets) */
    u32 ls, le, total, start; /* 44.1 kHz samples in play-position units */
    SceUID fd;
    u32 fsize;
    int id, skip;
    volatile int dec_end, close_req;
    u8 *abuf;
    s16 *ring;
    volatile u32 wr, rd;
    float g; /* gain of the last block */
    u32 frames, under;
    /* VGS path (bgm/NAME.vgs, no ATRAC): 44.1 kHz sample units from the file header */
    int vgs;
    volatile int paused; /* movie pause (mov.c) */
    /* loop start / end (exclusive), samples, frames, next sample */
    u32 nls, nle, ntot, nfr, vpos;
    u32 vblk; /* first 128-frame block in vb, or ~0 */
    /* decoder history (s1, s2) per channel; h0 = at the loop frame */
    int vh[2][2], h0[2][2];
    int sn; /* decoded stereo samples in sb */
    u8 *vb; /* VB_BLK blocks of the file */
    /* 8 decoded frames, copied to the ring as u32 pairs */
    s16 sb[2 * 224] __attribute__((aligned(4)));
    /* P2 raw path (mus_raw_ok): VAG frames for the mixer (me.h MeMusIn), no PCM ring */
    /* mark: history flag of the next frame; jst: state the last job used */
    int raw, mark, jst;
    u8 *rb; /* RAWN entries of 32 bytes */
    u32 rw; /* entries written */
    /* entries written back (the mixer may read them) */
    volatile u32 rw_pub;
    u32 on;      /* stream serial (MeMusIn.on) */
    float gnext; /* gain at the end of the last job */
} Mus;

static Mus players[NP];
#define RAWN 512 /* raw ring entries (28 samples each: 325 ms) */
static MeMusIn MI[NP] __attribute__((aligned(64)));
/* written by the mixer only (uncached reads in ME mode) */
static MeMusSt MS[NP] __attribute__((aligned(64)));
static int music_state_uncached; /* the mixer runs on the ME: read MS uncached */
static u32 mus_serial;
/* mixer rounds with music (close waits for one) */
static volatile u32 mus_round;
extern int mus_own_thread;
/* snd.c: own mixer on and smalloff bit 4 clear */
int mus_raw_ok;
static const volatile MeMusSt *mixer_state_of(Mus *m)
{
    const MeMusSt *p = &MS[m - players];
    return music_state_uncached ? (const volatile MeMusSt *)(0x40000000u | (u32)p) : p;
}
/* snd.c init: the mixer owns MS */
void mus_ms_own(void) { sceKernelDcacheWritebackInvalidateRange(MS, sizeof MS); }
static u32 raw_read_position(Mus *m)
{
    const volatile MeMusSt *t = mixer_state_of(m);
    return t->on == m->on ? t->rd : 0;
}
static volatile int map[NS + 1] = {-1, -1, -1, -1, -1};
static volatile int cB[NS + 1];
static SceLwMutexWorkarea music_mutex;
static volatile int run;
static s16 *decoded_frames; /* 1024 stereo frames */
static u32 probe_blk, probe_no, probe_sec, probe_ls, probe_le;
static int probe_pl = -1;
static u32 probe_t0;

/* K-mus (kernoff bit 1 = old 3 ms poll): the decoder thread waits on this semaphore while only raw streams play; the
 * mixer (mus_post, each round) and the game's requests signal it. ~15 timer wakes of re4_mus a frame -> ~2. */
static SceUID mus_kick = -1;
static void kick(void)
{
    if (mus_kick >= 0) {
        sceKernelSignalSema(mus_kick, 1);
    }
}
static void music_lock(void)
{
    glue_defer_suspend_begin();
    sceKernelLockLwMutex(&music_mutex, 1, 0);
}
static void music_unlock(void)
{
    sceKernelUnlockLwMutex(&music_mutex, 1);
    glue_defer_suspend_end();
}
static u32 to44(u32 n, u32 rate) { return (u32)(((u64)n * OUT_RATE + rate / 2) / rate); }

/* ---- game side (called from the game's audio frame / SndStrReq under the big lock) ---- */
static void prepare_stream(int slot, int blk, int str_no, u32 rate, u32 flag, u32 samples, u32 lp, u32 le)
{
    int i, pl = -1;
    music_lock();
    for (i = 0; i < NP; i++) {
        if (players[i].st == ST_FREE) {
            pl = i;
            break;
        }
    }
    if (pl < 0) {
        music_unlock();
        glue_log("mus: no free player for slot %d\n", slot);
        return;
    }
    /* stream prepared again without a free */
    if (map[slot] >= 0) {
        players[map[slot]].close_req = 1;
        players[map[slot]].st = ST_CLOSE;
    }
    Mus *m = &players[pl];
    m->blk = blk;
    m->rate = rate;
    m->str_no = str_no;
    m->slot = slot;
    m->loops = 0;
    m->skip = 0;
    m->start = 0;
    m->total = to44(samples, rate);
    /* shd_flag 0x4 = loop (snd_str2.cpp: loop to top) */
    m->looped = (flag & 4) != 0;
    m->ls = to44(lp, rate) + MUS_DELAY;
    m->le = to44(le, rate) + MUS_DELAY;
    if (m->le <= m->ls) {
        m->looped = 0;
    }
    m->wr = m->rd = 0;
    m->dec_end = 0;
    m->g = 0.f;
    m->frames = m->under = 0;
    m->close_req = 0;
    m->st = ST_PREP;
    map[slot] = pl;
    music_unlock();
    kick();
}

void re4_mus_prep(int slot, int blk, int str_no, unsigned rate, unsigned flag, unsigned samples, unsigned lptop_nbl,
                  unsigned lpend_nbl)
{
    if (slot < 0 || slot >= NS || !rate) {
        return;
    }
    /* SHD nibble offsets (the header's 2 nibbles counted) -> sample index; the end is inclusive */
    u32 lp = lptop_nbl / 16 * 14 + (lptop_nbl % 16 > 2 ? lptop_nbl % 16 - 2 : 0);
    u32 le = lpend_nbl / 16 * 14 + (lpend_nbl % 16 > 2 ? lpend_nbl % 16 - 2 : 0) + 1;
    prepare_stream(slot, blk, str_no, rate, flag, samples, lp, le);
    glue_log("mus: prep slot %d blk %d str %d rate %u flag %x samples %u loop %u..%u\n", slot, blk, str_no, rate, flag,
             samples, lp, le);
}

int re4_mus_ready(int slot)
{
    int pl = slot >= 0 && slot < NS ? map[slot] : -1;
    /* no player: "ready" and silent (the voice stays at state 0) */
    return pl < 0 || players[pl].st >= ST_READY;
}

void re4_mus_seek(int slot, unsigned native_sample)
{
    int pl = slot >= 0 && slot < NS ? map[slot] : -1;
    if (pl >= 0 && native_sample) {
        players[pl].start = to44(native_sample, players[pl].rate);
    }
}

/* snd.c AX shim: voice state of the left voice (1 = start, 0 = stop), MIX input in 1/10 dB, free */
void mus_state(int slot, int on)
{
    int pl = map[slot];
    if (pl < 0) {
        return;
    }
    Mus *m = &players[pl];
    music_lock();
    if (on && m->st == ST_READY) {
        m->st = ST_PLAY;
        set_voice_state(slot, 1);
    } else if (!on && m->st == ST_PLAY) {
        m->st = ST_FADE;
        set_voice_state(slot, 0);
    } /* the feeder ramps down */
    music_unlock();
    kick();
}
void mus_vol(int slot, int c) { cB[slot] = c; }
void mus_free(int slot)
{
    music_lock();
    int pl = map[slot];
    if (pl < 0) {
        music_unlock();
        return;
    }
    map[slot] = -1;
    /* decoder transitions must preserve this request */
    players[pl].close_req = 1;
    players[pl].st = ST_CLOSE;
    music_unlock();
    set_voice_state(slot, 0);
    kick();
}

/* ---- decoder thread ---- */
static int ring_free(Mus *m) { return RING - (int)(m->wr - m->rd); }

static void refill_stream(Mus *m)
{
    for (int k = 0; k < 2; k++) {
        u8 *wp;
        u32 avail, off;
        if (sceAtracGetStreamDataInfo(m->id, &wp, &avail, &off) < 0) {
            return;
        }
        u32 left = off < m->fsize ? m->fsize - off : 0;
        /* no threshold: a gap below one frame must be filled too (device: 0x80630023) */
        if (!left || !avail) {
            return;
        }
        u32 n = avail < left ? avail : left;
        sceIoLseek(m->fd, off, PSP_SEEK_SET);
        int r = sceIoRead(m->fd, wp, n);
        if (r <= 0) {
            glue_log("mus: read %d at %u\n", r, off);
            m->dec_end = 1;
            return;
        }
        sceAtracAddStreamData(m->id, r);
    }
}

static void seek_stream(Mus *m, u32 sample)
{
    PspBufferInfo bi;
    int r = sceAtracGetBufferInfoForReseting(m->id, sample, &bi);
    if (r < 0) {
        glue_log("mus: BufferInfoForReseting %08x\n", r);
        m->dec_end = 1;
        return;
    }
    u32 n = bi.uiWritableByteFirstBuf;
    if (bi.uiReadPositionFirstBuf >= m->fsize) {
        n = 0;
    } else if (n > m->fsize - bi.uiReadPositionFirstBuf) {
        n = m->fsize - bi.uiReadPositionFirstBuf;
    }
    if (n) {
        sceIoLseek(m->fd, bi.uiReadPositionFirstBuf, PSP_SEEK_SET);
        int rd = sceIoRead(m->fd, bi.pucWritePositionFirstBuf, n);
        n = rd > 0 ? (u32)rd : 0;
    }
    me_lock();
    r = sceAtracResetPlayPosition(m->id, sample, n, 0);
    me_unlock();
    if (r < 0) {
        glue_log("mus: ResetPlayPosition %u %08x\n", sample, r);
        m->dec_end = 1;
        return;
    }
    u32 pos = sample;
    sceAtracGetNextDecodePosition(m->id, &pos);
    m->skip = pos < sample ? (int)(sample - pos) : 0;
    static int nlog;
    if (nlog++ < 12) {
        glue_log("mus: jump to %u: next position %u (skip %d), read %u at %u\n", sample, pos, m->skip, n,
                 bi.uiReadPositionFirstBuf);
    }
}

/* ---- VGS (sndconv.c vgs_main): VAG at 44.1 kHz (resampled offline), decoded here into the ring ---- */
extern int me_worker;
/* atrac.txt: the .at3 files even when .vgs exist (control) */
static int vgs_atrac;
static const s8 VF0[5] = {0, 60, 115, 98, 122}, VF1[5] = {0, 0, -52, -55, -60};

/* position the decoder at native sample n: the exact history from the header at the loop start; elsewhere (a start
 * offset) history 0, whose error decays within a few frames (shortcut: exact would decode from frame 0) */
static void vgs_seek(Mus *m, u32 n)
{
    int lp = n == m->nls;
    for (int c = 0; c < 2; c++) {
        m->vh[c][0] = lp ? m->h0[c][0] : 0;
        m->vh[c][1] = lp ? m->h0[c][1] : 0;
    }
    m->vpos = n / 28 * 28;
    m->skip = (int)(n - m->vpos); /* samples of the first frame dropped */
    m->mark = lp ? 0x80 : 0x40;
}

/* decode up to 8 VAG frames (224 samples per channel) into sb; 0 at the end of the data */
static int vgs_decode(Mus *m)
{
    u32 lim = m->looped ? m->nle : m->ntot;
    int got = 0;
    while (got < 8 && m->vpos < lim) {
        u32 f = m->vpos / 28, b = f / 128;
        if (m->vblk == ~0u || b < m->vblk || b >= m->vblk + VB_BLK) {
            sceIoLseek(m->fd, 64 + b * 4096, PSP_SEEK_SET);
            int r = sceIoRead(m->fd, m->vb, VB_BLK * 4096);
            if (r < 4096) {
                glue_log("mus: vgs read %d at block %u\n", r, b);
                m->dec_end = 1;
                return 0;
            }
            m->vblk = b;
        }
        const u8 *base = m->vb + (b - m->vblk) * 4096 + (f % 128) * 16;
        int k0 = m->skip > 0 ? (m->skip < 28 ? m->skip : 28) : 0, kn = 28;
        if (m->vpos + 28 > lim) {
            kn = (int)(lim - m->vpos);
        }
        for (int c = 0; c < 2; c++) {
            const u8 *fr = base + c * 2048;
            int sh = 12 - (fr[0] & 15), fl = fr[0] >> 4, s1 = m->vh[c][0], s2 = m->vh[c][1];
            if (fl > 4) {
                fl = 0;
            }
            int a = VF0[fl], bb = VF1[fl];
            s16 *o = m->sb + 2 * m->sn + c;
            for (int k = 0; k < 28; k++) {
                int nib = (k & 1) ? (fr[2 + k / 2] >> 4) : (fr[2 + k / 2] & 15);
                int y = ((a * s1 + bb * s2 + 32) >> 6) + ((((nib ^ 8) - 8) << 12) >> (12 - sh));
                y = y > 32767 ? 32767 : y < -32768 ? -32768 : y;
                s2 = s1;
                s1 = y;
                if (k >= k0 && k < kn) {
                    *o = (s16)y;
                    o += 2;
                }
            }
            m->vh[c][0] = s1;
            m->vh[c][1] = s2;
        }
        int n = kn > k0 ? kn - k0 : 0;
        m->sn += n;
        m->skip -= k0;
        m->vpos += 28;
        got++;
        if (m->vpos >= lim) {
            if (m->looped) {
                m->loops++;
                vgs_seek(m, m->nls);
            } else {
                break;
            }
        }
    }
    return got;
}

static int pump_vgs(Mus *m)
{
    int done = 0;
    while (ring_free(m) >= 256 && !m->dec_end && done < 8) { /* 8 frames = 224 samples */
        int got = vgs_decode(m);
        u32 w = m->wr;
        for (int i = 0; i < m->sn; i++, w++) {
            ((u32 *)m->ring)[w & (RING - 1)] = ((const u32 *)m->sb)[i];
        }
        m->frames += (u32)m->sn;
        m->wr = w;
        m->sn = 0;
        done++;
        if (!got) {
            m->dec_end = 1;
            break;
        }
    }
    return done;
}

/* P2: copy up to 64 frames into the raw ring (the mixer decodes them), then write them back and publish */
static void raw_writeback(u8 *p, u32 n)
{
    u32 a = (u32)p & ~63u;
    sceKernelDcacheWritebackRange((void *)a, ((u32)p + n - a + 63) & ~63u);
}
static int pump_raw(Mus *m)
{
    u32 lim = m->looped ? m->nle : m->ntot, w0 = m->rw;
    int done = 0;
    while (!m->dec_end && m->rw - raw_read_position(m) < RAWN && done < 64) {
        if (m->vpos >= lim) {
            m->dec_end = 1;
            break;
        }
        u32 f = m->vpos / 28, b = f / 128;
        if (m->vblk == ~0u || b < m->vblk || b >= m->vblk + VB_BLK) {
            sceIoLseek(m->fd, 64 + b * 4096, PSP_SEEK_SET);
            int r = sceIoRead(m->fd, m->vb, VB_BLK * 4096);
            if (r < 4096) {
                glue_log("mus: vgs read %d at block %u\n", r, b);
                m->dec_end = 1;
                break;
            }
            m->vblk = b;
        }
        const u8 *base = m->vb + (b - m->vblk) * 4096 + (f % 128) * 16;
        int k0 = m->skip > 0 ? (m->skip < 28 ? m->skip : 28) : 0, kn = 28;
        if (m->vpos + 28 > lim) {
            kn = (int)(lim - m->vpos);
        }
        u8 *e = m->rb + (m->rw & (RAWN - 1)) * 32;
        memcpy(e, base, 16);
        memcpy(e + 16, base + 2048, 16);
        e[1] = (u8)(k0 | m->mark);
        e[17] = (u8)kn;
        m->mark = 0;
        m->rw++;
        int n = kn > k0 ? kn - k0 : 0;
        m->wr += (u32)n;
        m->frames += (u32)n;
        m->skip -= k0;
        m->vpos += 28;
        done++;
        if (m->vpos >= lim) {
            if (m->looped) {
                m->loops++;
                vgs_seek(m, m->nls);
            } else {
                m->dec_end = 1;
                break;
            }
        }
    }
    if (m->rw != w0) {
        u32 a = w0 & (RAWN - 1), z = m->rw & (RAWN - 1);
        if (a < z) {
            raw_writeback(m->rb + a * 32, (z - a) * 32);
        } else {
            raw_writeback(m->rb + a * 32, (RAWN - a) * 32);
            if (z) {
                raw_writeback(m->rb, z * 32);
            }
        }
        __asm__ volatile("sync" ::: "memory");
        m->rw_pub = m->rw;
    }
    return done;
}

static int open_vgs(Mus *m)
{
    char p[160];
    u8 h[64];
    if (m->slot == MOV) {
        snprintf(p, sizeof p, "%s", mov_path);
    } else {
        snprintf(p, sizeof p, "%sdisc/bgm/bio4%s_s%03d.vgs", glue_root, m->blk ? "evt" : "bgm", m->str_no);
    }
    SceUID fd = sceIoOpen(p, PSP_O_RDONLY, 0);
    if (fd < 0) {
        return 0;
    }
    if (sceIoRead(fd, h, 64) != 64 || memcmp(h, "RE4V", 4)) {
        sceIoClose(fd);
        glue_log("mus: bad %s\n", p);
        return 0;
    }
#define RD32(o) (h[o] | h[o + 1] << 8 | h[o + 2] << 16 | (u32)h[o + 3] << 24)
    u32 rate = RD32(4), lsv = RD32(12);
    m->ntot = RD32(8);
    m->nfr = RD32(20);
    m->looped = lsv != 0xFFFFFFFFu;
    m->nls = m->looped ? lsv : 0;
    m->nle = RD32(16);
#undef RD32
    for (int c = 0; c < 2; c++) {
        m->h0[c][0] = (s16)(h[24 + 2 * c] | h[25 + 2 * c] << 8);
        m->h0[c][1] = (s16)(h[28 + 2 * c] | h[29 + 2 * c] << 8);
    }
    m->raw = mus_raw_ok && !mus_own_thread;
    if (!m->vb) {
        m->vb = memalign(64, VB_BLK * 4096);
    }
    if (m->raw) {
        if (!m->rb) {
            m->rb = memalign(64, RAWN * 32);
        }
    } else if (!m->ring) {
        m->ring = memalign(64, RING * 4);
    }
    if (!m->vb || (m->raw ? !m->rb : !m->ring)) {
        sceIoClose(fd);
        return 0;
    }
    m->rw = m->rw_pub = 0;
    m->on = ++mus_serial;
    m->fd = fd;
    m->vgs = 1;
    m->id = -1;
    m->vblk = ~0u;
    if (m->ntot > m->nfr * 28) {
        m->ntot = m->nfr * 28;
    }
    if (m->looped && m->nle > m->ntot) {
        m->nle = m->ntot;
    }
    if (m->nle <= m->nls) {
        m->looped = 0;
    }
    m->sn = 0;
    vgs_seek(m, m->start < m->ntot ? m->start : 0);
    glue_log("mus: open %s rate %u frames %u loop %d %u..%u start %u\n", p, rate, m->nfr, m->looped, m->nls, m->nle,
             m->start);
    if (!m->close_req) {
        m->st = ST_PRIME;
    }
    return 1;
}

static void open_stream(Mus *m)
{
    m->vgs = 0;
    if (!vgs_atrac && open_vgs(m)) {
        return;
    }
    if (me_worker) {
        glue_log("mus: no .vgs for str %d (ATRAC is off with the ME worker)\n", m->str_no);
        if (!m->close_req) {
            m->st = ST_DEAD;
        }
        return;
    }
    char p[160];
    snprintf(p, sizeof p, "%sdisc/bgm/bio4%s_s%03d.at3", glue_root, m->blk ? "evt" : "bgm", m->str_no);
    if (!m->abuf) {
        m->abuf = memalign(64, ABUF);
    }
    if (!m->ring) {
        m->ring = memalign(64, RING * 4);
    }
    m->fd = sceIoOpen(p, PSP_O_RDONLY, 0);
    m->id = -1;
    if (m->fd >= 0 && m->abuf && m->ring) {
        m->fsize = (u32)sceIoLseek(m->fd, 0, PSP_SEEK_END);
        u32 n = m->fsize < ABUF ? m->fsize : ABUF;
        sceIoLseek(m->fd, 0, PSP_SEEK_SET);
        int r = sceIoRead(m->fd, m->abuf, n);
        if (r == (int)n) {
            /* a partial buffer = streaming (verified on a PSP) */
            me_lock();
            m->id = sceAtracSetDataAndGetID(m->abuf, n);
            me_unlock();
        }
        glue_log("mus: open %s size %u read %d -> atrac id %d\n", p, m->fsize, r, m->id);
    } else {
        glue_log("mus: cannot open %s (%08x)\n", p, m->fd);
    }
    if (m->id < 0) {
        if (m->fd >= 0) {
            sceIoClose(m->fd);
        }
        m->fd = -1;
        if (!m->close_req) {
            m->st = ST_DEAD;
        }
        return;
    }
    sceAtracSetLoopNum(m->id, 0);
    if (m->start) {
        seek_stream(m, m->start + MUS_DELAY);
    }
    /* pump() primes the ring, then READY: the game's "ready" */
    if (!m->close_req) {
        m->st = ST_PRIME;
    }
}

static void close_stream(Mus *m)
{
    int str_no = m->str_no;
    u32 frames = m->frames, loops = m->loops, under = m->under;
    if (m->id >= 0) {
        sceAtracReleaseAtracID(m->id);
    }
    if (m->fd >= 0) {
        sceIoClose(m->fd);
    }
    /* the mixer may still read the raw ring: one more round first (bounded) */
    if (m->raw) {
        u32 r0 = mus_round, t0 = sceKernelGetSystemTimeLow();
        while (mus_round - r0 < 2 && sceKernelGetSystemTimeLow() - t0 < 100000) {
            sceKernelDelayThread(2000);
        }
    }
    /* 64 KB per player: kept, 6 players starved the partition (OSCreateThread 80020190) */
    free(m->abuf);
    free(m->ring);
    free(m->vb);
    free(m->rb);
    music_lock();
    m->abuf = 0;
    m->ring = 0;
    m->vb = 0;
    m->vgs = 0;
    m->rb = 0;
    m->raw = 0;
    m->id = -1;
    m->fd = -1;
    m->close_req = 0;
    m->st = ST_FREE;
    music_unlock();
    glue_log("mus: closed str %d: %u frames, %d loops, %u underruns\n", str_no, frames, loops, under);
}

static int pump_raw_ring(Mus *m)
{
    int done = 0;
    while (ring_free(m) >= FRAME && !m->dec_end && done < 4) {
        u32 pos = 0;
        int n = 0, end = 0, rem = 0;
        refill_stream(m);
        sceAtracGetNextDecodePosition(m->id, &pos);
        /* ATRAC decodes on the ME: no MIST task in between (me.c) */
        me_lock();
        int r = sceAtracDecodeData(m->id, (u16 *)decoded_frames, &n, &end, &rem);
        me_unlock();
        if (r < 0) {
            if ((u32)r == PSP_ATRAC_ERROR_NODATA_IN_BUFFER) {
                break; /* the card is late: retry next round */
            }
            if ((u32)r != PSP_ATRAC_ERROR_ALLDATA_WAS_DECODED) {
                glue_log("mus: DecodeData %08x\n", r);
            }
            m->dec_end = 1;
            break;
        }
        int first = 0, take = n;
        if (m->skip > 0) {
            first = m->skip < take ? m->skip : take;
            m->skip -= first;
            take -= first;
        }
        int jmp = 0;
        /* the loop end falls in this frame: keep the samples before it */
        if (m->looped && pos + n > m->le) {
            int keep = pos < m->le ? (int)(m->le - pos) - first : 0;
            take = keep < 0 ? 0 : keep < take ? keep : take;
            jmp = 1;
        } else if (end && m->looped) {
            jmp = 1;
        }
        for (int i = 0; i < take; i++) {
            u32 w = (m->wr + i) & (RING - 1);
            m->ring[2 * w] = decoded_frames[2 * (first + i)];
            m->ring[2 * w + 1] = decoded_frames[2 * (first + i) + 1];
        }
        m->wr += take;
        m->frames += take;
        done++;
        if (jmp) {
            m->loops++;
            seek_stream(m, m->ls);
        } else if (end) {
            m->dec_end = 1;
        }
    }
    return done;
}

static int dec_thread(SceSize a, void *argp)
{
    (void)a;
    (void)argp;
    while (run) {
        int worked = 0;
        for (int i = 0; i < NP; i++) {
            Mus *m = &players[i];
            if (m->close_req) {
                close_stream(m);
                worked = 1;
                continue;
            }
            switch (m->st) {
            case ST_PREP:
                open_stream(m);
                worked = 1;
                break;
            case ST_PRIME:
            case ST_READY:
            case ST_PLAY:
            case ST_FADE:
                if (m->raw ? pump_raw(m) : m->vgs ? pump_vgs(m) : pump_raw_ring(m)) {
                    worked = 1;
                }
                if (!m->close_req && m->st == ST_PRIME && (m->wr - m->rd >= RING / 2 || m->dec_end)) {
                    m->st = ST_READY;
                }
                break;
            case ST_CLOSE:
                close_stream(m);
                worked = 1;
                break;
            }
        }
        /* sound.txt "probe BLK STR SEC [LS LE]": a stream without the game */
        if (probe_sec && probe_pl < 0) {
            probe_pl = 0;
            prepare_stream(NS - 1, probe_blk, probe_no, OUT_RATE, probe_le > probe_ls ? 4 : 0, probe_le, probe_ls,
                           probe_le);
            probe_t0 = sceKernelGetSystemTimeLow();
        }
        if (probe_pl == 0 && map[NS - 1] >= 0) {
            Mus *m = &players[map[NS - 1]];
            if (m->st == ST_READY) {
                cB[NS - 1] = 0;
                mus_state(NS - 1, 1);
            }
            if (sceKernelGetSystemTimeLow() - probe_t0 > probe_sec * 1000000u) {
                mus_state(NS - 1, 0);
                mus_free(NS - 1);
                probe_pl = 1;
            }
        }
        if (!worked) {
            int nonraw = 0;
            for (int i = 0; i < NP; i++) {
                if (players[i].st != ST_FREE && players[i].st != ST_ENDED && players[i].st != ST_DEAD &&
                    !players[i].raw) {
                    nonraw = 1;
                }
            }
            if (!(re4_kernoff & 1) && mus_kick >= 0 && !nonraw) {
                SceUInt to = 50000;
                sceKernelWaitSema(mus_kick, 1, &to);
            } else {
                sceKernelDelayThread(3000);
            }
        }
    }
    for (int i = 0; i < NP; i++) {
        if (players[i].id >= 0 || players[i].fd >= 0) {
            close_stream(&players[i]);
        }
    }
    return 0;
}

/* ---- feeder thread ---- */
static float slot_gain(int slot)
{
    int c = cB[slot];
    return c <= -904 ? 0.f : 0.75f * powf(10.f, c / 200.f);
}

/* the streams' mix of n frames (n <= BLK) added into out with saturation: the SAS thread calls it on its buffer
 * (snd.c), so music needs no audio channel of its own (device: the audio driver mixes every channel in
 * software in its interrupt, and the separate feeder thread cost ~0.5 ms a frame). Returns the active streams. */
static u32 mix_rounds, mix_underruns, mix_peak, mix_sample_count;
static u64 mix_square_sum, mix_square_count;
/* raw streams mixed this round (mus_post), for the level stats */
static int raw_active;

/* P2: the raw streams' part of the mixer job (snd.c, before the mix; unc = the mixer runs on the ME) */
void mus_job(MeMixJob *j, int unc)
{
    music_state_uncached = unc;
    if (!run || !mus_raw_ok) {
        return;
    }
    for (int i = 0; i < NP; i++) {
        Mus *m = &players[i];
        MeMusIn *in = &MI[i];
        int st = m->st;
        m->jst = st;
        in->play = m->raw && (st == ST_PLAY || st == ST_FADE) && !m->paused;
        if (!m->raw) {
            continue;
        }
        in->raw = m->rb;
        in->mask = RAWN - 1;
        in->wr = m->rw_pub;
        in->on = m->on;
        for (int c = 0; c < 2; c++) {
            in->h0[c][0] = m->h0[c][0];
            in->h0[c][1] = m->h0[c][1];
        }
        float g1 = st == ST_FADE ? 0.f : slot_gain(m->slot);
        in->g0 = (s32)(m->g * 32768.f);
        in->g1 = (s32)(g1 * 32768.f);
        m->gnext = g1;
    }
    j->mus_in = MI;
    j->mus_st = MS;
    j->nmus = NP;
}

/* P2: after the mix: play position, the end of a stream, underruns (mus_mix's bookkeeping for the raw streams) */
void mus_post(void)
{
    raw_active = 0;
    if (!run || !mus_raw_ok) {
        return;
    }
    for (int i = 0; i < NP; i++) {
        Mus *m = &players[i];
        int st = m->jst;
        if (!MI[i].play || !m->raw) {
            continue;
        }
        const volatile MeMusSt *t = mixer_state_of(m);
        if (t->on != m->on) {
            continue;
        }
        raw_active++;
        m->rd = t->played;
        m->g = m->gnext;
        /* changed meanwhile (mus_state / mus_free): theirs wins */
        if (m->st != st) {
            continue;
        }
        if (t->miss) {
            if (m->dec_end && st == ST_PLAY) {
                m->st = ST_ENDED;
                set_voice_state(m->slot, 0);
            } else if (st == ST_PLAY) {
                m->under++;
                mix_underruns++;
            }
        }
        if (st == ST_FADE) {
            m->st = ST_ENDED;
        }
    }
    mus_round++;
    if (raw_active) {
        kick();
    }
}

int mus_mix(s16 *out, int n)
{
    int active = 0;
    if (!run) {
        return 0;
    }
    for (int i = 0; i < NP; i++) {
        Mus *m = &players[i];
        int st = m->st;
        if ((st != ST_PLAY && st != ST_FADE) || m->paused || m->raw) {
            continue;
        }
        active++;
        float g1 = st == ST_FADE ? 0.f : slot_gain(m->slot), g0 = m->g;
        int avail = (int)(m->wr - m->rd), k = avail < n ? avail : n;
        /* gain ramp in Q15 integers (the float lerp with a divide per sample was ~0.9 ms a frame on the device) */
        {
            int gq = (int)(g0 * 32768.f), dq = ((int)(g1 * 32768.f) - gq) / n;
            const s16 *ring = m->ring;
            u32 rd = m->rd;
            for (int j = 0; j < k; j++, gq += dq) {
                u32 rp = (rd + j) & (RING - 1);
                int l = out[2 * j] + ((ring[2 * rp] * gq) >> 15), r = out[2 * j + 1] + ((ring[2 * rp + 1] * gq) >> 15);
                out[2 * j] = (s16)(l > 32767 ? 32767 : l < -32768 ? -32768 : l);
                out[2 * j + 1] = (s16)(r > 32767 ? 32767 : r < -32768 ? -32768 : r);
            }
        }
        m->rd += k;
        m->g = g1;
        if (k < n) {
            /* the game sees the voice end */
            if (m->dec_end && st == ST_PLAY) {
                m->st = ST_ENDED;
                set_voice_state(m->slot, 0);
            } else if (st == ST_PLAY) {
                m->under++;
                mix_underruns++;
            }
        }
        if (st == ST_FADE) {
            m->st = ST_ENDED; /* ramped to 0 over this block */
        }
    }
    /* the level stats (with the SAS mix) on every 8th call only */
    if ((active || raw_active) && (mix_rounds & 7) == 0) {
        for (int k = 0; k < n * 2; k++) {
            int v = out[k];
            u32 mg = v < 0 ? -v : v;
            mix_square_sum += (u64)(v * v);
            if (mg > mix_peak) {
                mix_peak = mg;
            }
        }
        mix_square_count += n * 2;
    }
    mix_rounds++;
    if ((mix_sample_count += n) >= 5 * 44100) {
        int pl = 0;
        for (int i = 0; i < NP; i++) {
            pl += players[i].st == ST_PLAY;
        }
        glue_stat("mus: 5s: playing %d | rms %u peak %u (with SAS) | underruns %u | cB %d %d %d %d\n", pl,
                  mix_square_count ? (u32)sqrt((double)mix_square_sum / (double)mix_square_count) : 0, mix_peak,
                  mix_underruns, cB[0], cB[1], cB[2], cB[3]);
        mix_sample_count = 0;
        mix_square_sum = mix_square_count = 0;
        mix_peak = mix_underruns = 0;
    }
    return active;
}

/* ---- movie audio (mov.c): one .vgs on slot MOV, gain 0 dB of the MIX scale ---- */
void mus_movie_start(const char *path)
{
    snprintf(mov_path, sizeof mov_path, "%s", path);
    cB[MOV] = 0;
    prepare_stream(MOV, 0, -1, OUT_RATE, 0, 0, 0, 0);
    if (map[MOV] >= 0) {
        players[map[MOV]].paused = 0;
    }
}
/* samples played so far, or -1 before the start; *ended = the stream ran out (or never opened) */
int mus_movie_pos(int *ended)
{
    int pl = map[MOV];
    *ended = pl < 0 || players[pl].st == ST_DEAD || players[pl].st == ST_ENDED;
    if (pl < 0) {
        return -1;
    }
    if (players[pl].st == ST_READY) {
        mus_state(MOV, 1);
    }
    return players[pl].st >= ST_PLAY ? (int)players[pl].rd : -1;
}
void mus_movie_pause(int on)
{
    int pl = map[MOV];
    if (pl >= 0) {
        players[pl].paused = on;
    }
}
void mus_movie_stop(void)
{
    if (map[MOV] >= 0) {
        mus_free(MOV);
    }
}

/* control (musthread.txt): the stream on its own audio channel and feeder thread, as */
static int out_thread(SceSize a, void *argp)
{
    static s16 out[2][BLK * 2] __attribute__((aligned(64)));
    int ch = sceAudioChReserve(PSP_AUDIO_NEXT_CHANNEL, BLK, PSP_AUDIO_FORMAT_STEREO), b = 0;
    (void)a;
    (void)argp;
    glue_log("mus: audio channel %d\n", ch);
    if (ch < 0) {
        glue_log("mus: no audio channel; disabling streamed music\n");
        re4_snd_str = 0;
        run = 0;
        return 0;
    }
    while (run) {
        memset(out[b], 0, sizeof out[b]);
        if (!mus_mix(out[b], BLK)) {
            sceKernelDelayThread(8000);
            continue;
        }
        sceAudioOutputBlocking(ch, PSP_AUDIO_VOLUME_MAX, out[b]);
        b ^= 1;
    }
    return 0;
}

/* sound.txt may hold one line "probe BLK STR SECONDS [LOOP_START LOOP_END]" (44.1 kHz samples): plays that stream
 * without the game (test). */
/* musthread.txt: the old feeder thread (control) */
int mus_own_thread;
int mus_init(void)
{
    char line[96] = "";
    /* the ME worker owns the ME: no firmware codec modules, .vgs only */
    if (!me_worker) {
        int m = sceUtilityLoadAvModule(PSP_AV_MODULE_AVCODEC), m2 = sceUtilityLoadAvModule(PSP_AV_MODULE_ATRAC3PLUS);
        glue_log("mus: load avcodec %08x atrac3plus %08x\n", m, m2);
        if (m2 < 0) {
            return 0;
        }
    }
    sceKernelCreateLwMutex(&music_mutex, "re4_mus", PSP_LW_MUTEX_ATTR_RECURSIVE, 0, 0);
    decoded_frames = memalign(64, FRAME * 4);
    if (!decoded_frames) {
        return 0;
    }
    for (int i = 0; i < NP; i++) {
        players[i].fd = -1;
        players[i].id = -1;
    }
    SceUID f = glue_switch_open("sound.txt");
    if (f >= 0) {
        int n = sceIoRead(f, line, sizeof line - 1);
        sceIoClose(f);
        line[n > 0 ? n : 0] = 0;
    }
    if (glue_switch_present("atrac.txt")) {
        vgs_atrac = 1;
    }
    if (sscanf(line, "probe %u %u %u %u %u", &probe_blk, &probe_no, &probe_sec, &probe_ls, &probe_le) < 3) {
        probe_sec = 0;
    }
    run = 1;
    mus_kick = sceKernelCreateSema("re4_mus_kick", 0, 0, 1, 0);
    SceUID t1 = sceKernelCreateThread("re4_mus", dec_thread, 0x18, 16 * 1024, PSP_THREAD_ATTR_USER, 0);
    if (glue_switch_present("musthread.txt")) {
        mus_own_thread = 1;
    }
    SceUID t2 = mus_own_thread ? sceKernelCreateThread("re4_mus_out", out_thread, 0x10, 16 * 1024,
                                                       PSP_THREAD_ATTR_USER | PSP_THREAD_ATTR_VFPU, 0)
                               : 0;
    glue_log("mus: threads %08x %08x, probe %u s\n", t1, t2, probe_sec);
    if (t1 < 0 || t2 < 0) {
        return 0;
    }
    sceKernelStartThread(t1, 0, 0);
    if (mus_own_thread) {
        sceKernelStartThread(t2, 0, 0);
    }
    re4_snd_str = 1;
    return 1;
}
