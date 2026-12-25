/* mov.c - movies on the PSP. The game's cSofdec (decomp sofdec.cpp) calls these instead of CRI Sofdec
 * (prep.py PATCHES). Offline, avconv.py turned every movie/NAME.sfd into disc/movie/NAME.pmf (H.264, no sound) and
 * NAME.vgs (VAG sound, played by mus.c on its movie slot). Here:
 *   - a decoder thread has the firmware decode the pictures in order into a ring of 4 (sceMpeg). That runs on the Media
 *     Engine, so me.c hands the ME over for the length of the movie; the sound is mixed on the CPU meanwhile;
 *   - re4_mov_tick picks the picture for the audio clock (samples played x 30000 / 1001 / 44100): the video waits for
 *     late audio, and a late decoder leaves the newest decoded picture on screen;
 *   - re4_mov_draw draws it as a textured quad (ge_imm) over the screen. */
#include <pspkernel.h>
#include <pspiofilemgr.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <malloc.h>
#include <psputility.h>
#include <pspmpeg.h>
#include "glue.h"
#include "ge_imm.h"
#include "me.h"

void mus_movie_start(const char *path);
int mus_movie_pos(int *ended);
void mus_movie_pause(int on);
void mus_movie_stop(void);
void GXInitTexObj(void *obj, void *image, u16 w, u16 h, int fmt, int ws, int wt, u8 mip);
void GXSetProjection(const float m[4][4], int type);

#define NRING 4
/* gx.c's layout, padded to GXTexObj's 0x20: GXInitTexObj writes all of it */
typedef struct {
    const u8 *img;
    u16 w, h;
    u8 fmt, ws, wt, ci, lv;
    u32 tlut, key, desc, pad;
} TexObj;

static struct {
    SceUID fd, th;
    u32 w, h, n, tsz; /* texels per row, rows, pictures, bytes per picture */
    u8 *ring[NRING];  /* decoded pictures, 16-bit 565 */
    u8 *packs, *work; /* the packet ring, the decoder's memory */
    u32 packs_left;   /* 2 KB packs not read yet */
    volatile int decoded, shown, quit, done;
    volatile int step, result, put, avail; /* decoder: the call it is in (0 between pictures), last results (log) */
    int open, audio, paused, late, ticks;  /* late: ticks whose due picture was not decoded yet */
    int stall, stall_at;                   /* ticks since the decoder's last picture, that picture */
    u32 t0, tpause;
    char sound[160]; /* the .vgs, started with the first picture; "" after that */
} movie;
static TexObj tob __attribute__((aligned(16)));
static int mov_lost;    /* a decoder thread never came back: no more movies until a restart */
#define STALL_TICKS 180 /* 3 s at 60 ticks */

#define PMF_PACKS 192 /* packet ring: 384 KB, seconds of film */
#define PMF_PACK 2048
/* the library writes more than pspsdk's structures hold */
static union {
    SceMpegRingbuffer r;
    u32 room[32];
} pmf_ring __attribute__((aligned(64)));
static union {
    SceMpegAu au;
    u32 room[32];
} pmf_au __attribute__((aligned(64)));

static SceInt32 pmf_read(ScePVoid data, SceInt32 packs, ScePVoid arg)
{
    (void)arg;
    if ((u32)packs > movie.packs_left) {
        packs = movie.packs_left;
    }
    int n = packs > 0 ? sceIoRead(movie.fd, data, packs * PMF_PACK) / PMF_PACK : 0;
    if (n < packs) {
        glue_log("mov: pmf read %d of %d packs\n", n, (int)packs);
        movie.packs_left = n > 0 ? n : 0; /* what is there still plays */
    }
    n = n > 0 ? n : 0;
    movie.packs_left -= n;
    return n;
}

static void pmf_decode(SceMpeg *mpeg, SceMpegStream *stream)
{
    u32 busy = 0, busy_max = 0;
    int k = 0;
    while (!movie.quit) {
        int avail = sceMpegRingbufferAvailableSize(&pmf_ring.r), put = 0;
        if (avail >= 32 && movie.packs_left) {
            movie.step = 1;
            put = sceMpegRingbufferPut(&pmf_ring.r, 32, avail);
            movie.put = put;
        }
        movie.avail = avail;
        movie.step = 0;
        /* slot k % 4 held picture k - 4: the GE may read shown and shown - 1 */
        if (k > movie.shown + 2) {
            sceKernelDelayThread(2000);
            continue;
        }
        SceInt32 unk = 0, got = 0;
        movie.step = 2;
        int r = sceMpegGetAvcAu(mpeg, stream, &pmf_au.au, &unk);
        void *picture = movie.ring[k % NRING];
        movie.result = r;
        movie.step = 3;
        u32 t0 = sceKernelGetSystemTimeLow();
        if (r == 0) {
            /* the decoder writes behind the cache */
            sceKernelDcacheWritebackInvalidateRange(picture, movie.tsz);
            r = sceMpegAvcDecode(mpeg, &pmf_au.au, 512, &picture, &got);
            if (r < 0) {
                glue_log("mov: pmf picture %d: decode %08x\n", k, r);
                break;
            }
        } else if (put <= 0 && !movie.packs_left) { /* the end: the decoder still holds one picture */
            sceKernelDcacheWritebackInvalidateRange(picture, movie.tsz);
            sceMpegAvcDecodeStop(mpeg, 512, &picture, &got);
            movie.quit = 2;
        } else if (put < 0) {
            glue_log("mov: pmf picture %d: put %08x\n", k, put);
            break;
        }
        if (got) {
            u32 dt = sceKernelGetSystemTimeLow() - t0;
            busy += dt;
            busy_max = dt > busy_max ? dt : busy_max;
            movie.decoded = k++;
        }
    }
    glue_log("mov: pmf: %d pictures, decode mean %u us, max %u us\n", k, k ? busy / k : 0, busy_max);
}

static void pmf_play(void)
{
    u32 t0 = sceKernelGetSystemTimeLow();
    int ready;
    while (!(ready = me_firmware_ready()) && !movie.quit && sceKernelGetSystemTimeLow() - t0 < 5000000) {
        sceKernelDelayThread(2000);
    }
    if (ready <= 0 || movie.quit) {
        glue_log("mov: pmf: no decoder (%d)\n", ready);
        return;
    }
    static int modules;
    if (!modules) {
        int a = sceUtilityLoadModule(PSP_MODULE_AV_AVCODEC), b = sceUtilityLoadModule(PSP_MODULE_AV_MPEGBASE);
        glue_log("mov: avcodec module %08x, mpegbase %08x\n", a, b);
        modules = 1;
    }
    SceMpeg mpeg = 0;
    SceMpegAvcMode mode = {-1, 0}; /* 0 = 16-bit 565 */
    int size = sceMpegRingbufferQueryMemSize(PMF_PACKS);
    int init = sceMpegInit(), need = init < 0 ? 0 : sceMpegQueryMemSize(0), made = -1;
    movie.packs = memalign(64, size);
    movie.work = need > 0 ? memalign(64, need) : 0;
    if (movie.packs && movie.work &&
        sceMpegRingbufferConstruct(&pmf_ring.r, PMF_PACKS, movie.packs, size, pmf_read, 0) >= 0) {
        made = sceMpegCreate(&mpeg, movie.work, need, &pmf_ring.r, 512, 0, 0);
    }
    glue_log("mov: pmf: init %08x, memory %d KB + %d KB, create %08x, ready after %u ms\n", init, size >> 10,
             need >> 10, made, (sceKernelGetSystemTimeLow() - t0) / 1000);
    if (made >= 0) {
        sceMpegAvcDecodeMode(&mpeg, &mode);
        SceMpegStream *stream = sceMpegRegistStream(&mpeg, 0, 0);
        void *es = stream ? sceMpegMallocAvcEsBuf(&mpeg) : 0;
        if (es && sceMpegInitAu(&mpeg, es, &pmf_au.au) >= 0) {
            pmf_decode(&mpeg, stream);
        } else {
            glue_log("mov: pmf: stream %p, buffer %p\n", stream, es);
        }
        if (es) {
            sceMpegFreeAvcEsBuf(&mpeg, es);
        }
        if (stream) {
            sceMpegUnRegistStream(&mpeg, stream);
        }
        sceMpegDelete(&mpeg);
        sceMpegRingbufferDestruct(&pmf_ring.r);
    }
    if (init >= 0) {
        sceMpegFinish();
    }
}

static int dec_thread(SceSize a, void *argp)
{
    (void)a;
    (void)argp;
    pmf_play();
    movie.done = 1;
    return 0;
}

void re4_mov_close(void);

static void movie_path(char *p, int n, const char *fname, const char *ext)
{
    char base[64];
    const char *s = strrchr(fname, '/');
    snprintf(base, sizeof base, "%s", s ? s + 1 : fname);
    char *dot = strrchr(base, '.');
    if (dot) {
        *dot = 0;
    }
    static char sub[32];
    static int sub_read;
    /* movsub.txt (test): play this movie in place of any other (in-game movies via the opening) */
    if (!sub_read) {
        sub_read = 1;
        SceUID f = glue_switch_open("movsub.txt");
        if (f >= 0) {
            int r = sceIoRead(f, sub, sizeof sub - 1);
            sceIoClose(f);
            sub[r > 0 ? r : 0] = 0;
            sub[strcspn(sub, "\r\n ")] = 0;
        }
    }
    snprintf(p, n, "%sdisc/movie/%s.%s", glue_root, sub[0] ? sub : base, ext);
}

/* sofdec.cpp initWork: is the converted movie there? */
int re4_mov_exists(const char *fname)
{
    char p[160];
    SceIoStat st;
    movie_path(p, sizeof p, fname, "pmf");
    return sceIoGetstat(p, &st) >= 0;
}

static u32 be32(const u8 *p) { return (u32)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }

/* the file's header (big endian) and the pictures' memory */
static int pmf_open(const char *path)
{
    u8 hd[PMF_PACK];
    movie.fd = sceIoOpen(path, PSP_O_RDONLY, 0);
    if (movie.fd < 0) {
        glue_log("mov: cannot open %s\n", path);
        return 0;
    }
    if (sceIoRead(movie.fd, hd, sizeof hd) != sizeof hd || memcmp(hd, "PSMF", 4) || be32(hd + 8) != PMF_PACK) {
        glue_log("mov: %s is not a movie we know\n", path);
        return 0;
    }
    movie.w = 512;
    movie.h = 272;
    movie.packs_left = be32(hd + 0xC) / PMF_PACK;
    movie.n = (be32(hd + 0x5C) - be32(hd + 0x56)) / 3003; /* last - first time stamp, 90 kHz */
    movie.tsz = movie.w * movie.h * 2;
    for (int i = 0; i < NRING; i++) {
        movie.ring[i] = memalign(64, movie.tsz);
    }
    if (!movie.ring[NRING - 1]) {
        glue_log("mov: no memory for %s\n", path);
        return 0;
    }
    return 1;
}

/* fname: the game's "movie/NAME.sfd"; 0 when the converted movie is missing */
int re4_mov_open(const char *fname)
{
    char p[160];
    re4_mov_close();
    if (mov_lost) {
        return 0;
    }
    memset(&movie, 0, sizeof movie);
    movie.fd = -1;
    movie.th = -1;
    movie.decoded = movie.shown = -1;
    movie_path(p, sizeof p, fname, "pmf");
    if (!pmf_open(p)) {
        re4_mov_close();
        return 0;
    }
    movie.open = 1;
    movie.th = sceKernelCreateThread("re4_mov", dec_thread, 0x19, 32 * 1024, PSP_THREAD_ATTR_USER, 0);
    if (movie.th < 0) {
        glue_log("mov: thread %08x\n", movie.th);
        re4_mov_close();
        return 0;
    }
    movie_path(movie.sound, sizeof movie.sound, fname, "vgs");
    me_request_firmware(1);
    sceKernelStartThread(movie.th, 0, 0);
    movie.t0 = sceKernelGetSystemTimeLow();
    glue_log("mov: %s: %u pictures\n", fname, movie.n);
    return 1;
}

/* event.cpp: waits until this picture is due, at most two vertical blanks. Without it the sound's clock and the game's
 * frames drift against each other, and a game frame without an event frame has no button prompt and drops the press */
void re4_mov_wait(int picture)
{
    for (int i = 0; i < 33 && movie.audio && !movie.paused && movie.shown >= 0 && picture < (int)movie.n; i++) {
        int ended, pos = mus_movie_pos(&ended);
        if (ended || pos < 0 || movie.done ||
            (movie.decoded >= picture && (long long)pos * 30000 / (1001LL * 44100) >= picture)) {
            return;
        }
        sceKernelDelayThread(1000);
    }
}

/* one game frame: 1 while playing, 0 at the end (or when nothing is open) */
int re4_mov_tick(void)
{
    if (!movie.open) {
        return 0;
    }
    if (!movie.audio && movie.sound[0]) { /* the sound starts with the first picture */
        if (movie.decoded < 0) {
            return !movie.done;
        }
        mus_movie_start(movie.sound);
        movie.sound[0] = 0;
        movie.audio = 1;
    }
    int ended = 0, pos = movie.audio ? mus_movie_pos(&ended) : -1;
    if (movie.audio && pos < 0 && ended) {
        movie.audio = 0;
        movie.t0 = sceKernelGetSystemTimeLow();
        glue_log("mov: no audio, timed by the clock\n");
    }
    long long t; /* frame due now */
    /* audio can end a frame before the video (opening: 2277.7 of 2278) */
    if (movie.audio) {
        t = ended ? (long long)movie.n - 1 : pos < 0 ? -1 : (long long)pos * 30000 / (1001LL * 44100);
    } else {
        t = movie.paused ? -1 : (long long)(sceKernelGetSystemTimeLow() - movie.t0) * 30 / 1001000;
    }
    if (t > movie.decoded) {
        if (!movie.done) {
            movie.late++;
        }
        t = movie.decoded;
    }
    if (t > movie.shown) {
        movie.shown = (int)t;
    }
    if (++movie.ticks % 600 == 0) {
        glue_log("mov: tick %d shown %d decoded %d audio %d pos %d ended %d paused %d | step %d au %08x put %d avail "
                 "%d left %u\n",
                 movie.ticks, movie.shown, movie.decoded, movie.audio, pos, ended, movie.paused, movie.step,
                 movie.result, movie.put, movie.avail, movie.packs_left);
    }
    if (movie.shown >= (int)movie.n - 1 && (!movie.audio || ended)) {
        return 0;
    }
    /* 2026-12-22: once in five runs the firmware decoder stopped at a picture without an error (opening, 1627 of 2278)
     * and the game waited for ever: give the movie up */
    if (movie.stall_at != movie.decoded || movie.paused || t < movie.decoded || movie.decoded < 0 ||
        movie.decoded >= (int)movie.n - 1) { /* the sound may run on after the last picture */
        movie.stall_at = movie.decoded;
        movie.stall = 0;
    } else if (++movie.stall >= STALL_TICKS) {
        glue_log("mov: decoder stalled at picture %d of %u: step %d au %08x put %d avail %d left %u\n", movie.decoded,
                 movie.n, movie.step, movie.result, movie.put, movie.avail, movie.packs_left);
        return 0;
    }
    /* decoder stopped on an error */
    if (movie.done && movie.decoded < (int)movie.n - 1 && movie.shown >= movie.decoded) {
        return 0;
    }
    return 1;
}

/* frame on screen (event.cpp: the event follows it) */
int re4_mov_frame(void) { return movie.open ? movie.shown : -1; }
int re4_mov_started(void) { return movie.open && movie.shown >= 0; }

void glue_band_force(void);
static void mov_draw(float top, float bottom)
{
    if (!movie.open || movie.shown < 0) {
        return;
    }
    /* GX row-major: x, y in -1..1 */
    static const float ortho[4][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, -1, -1}, {0, 0, 0, 1}};
    GXInitTexObj(&tob, movie.ring[movie.shown % NRING], (u16)movie.w, (u16)movie.h, 14, 0, 0, 0);
    /* gx/texture_binding.inl native descriptor: 565, rows of w texels, h rows; bit 30 = changes every frame:
     * sampled from RAM */
    tob.desc = 0x20 | (movie.w / 4) << 6 | (movie.h / 4) << 18 | 0x40000000u;
    GXSetProjection(ortho, 1);
    static const GeMode mode = {GE_NOBLEND, GE_NOZ, GE_NOAT, GE_T_REPLACE, 0};
    /* A 16-bit picture has long rows: drawn in strips of 32 texels, so a strip's rows stay in the GE's 8 KB texture
     * cache. The picture is the left 480 of 512 texels. */
    enum { STRIPS = 15 };
    GeVtx *v = ge_imm(&mode, GE_SPRITES, 2 * STRIPS, &tob, 0);
    const float u1 = 480.f / (float)movie.w;
    for (int i = 0; i < STRIPS; i++) {
        const float a = (float)i / STRIPS, b = (float)(i + 1) / STRIPS;
        ge_v(&v[2 * i], 2 * a - 1, top, -0.5f, u1 * a, 0, 0xFFFFFFFFu);
        ge_v(&v[2 * i + 1], 2 * b - 1, bottom, -0.5f, u1 * b, 1, 0xFFFFFFFFu);
    }
}

void re4_mov_draw(void) { mov_draw(1, -1); }
/* a cutscene (main.cpp): the gameplay mapping, where rows 56..392 of 448 fill the screen, so the subtitles keep their
 * shape and the game's letterbox bars fall outside */
void re4_mov_draw_band(void)
{
    glue_band_force();
    mov_draw(1 - 2 * 56.f / 448, 1 - 2 * 393.f / 448);
}

void re4_mov_pause(int on)
{
    if (!movie.open) {
        return;
    }
    movie.paused = on;
    if (movie.audio) {
        mus_movie_pause(on);
    } else if (on) {
        movie.tpause = sceKernelGetSystemTimeLow();
    } else {
        movie.t0 += sceKernelGetSystemTimeLow() - movie.tpause;
    }
}

void re4_mov_close(void)
{
    if (movie.th >= 0 && movie.open) {
        movie.quit = 1;
        SceUInt wait = 2000000;
        if (sceKernelWaitThreadEnd(movie.th, &wait) < 0) {
            glue_log("mov: the decoder thread does not end (step %d)\n", movie.step);
            mov_lost = 1;
        } else {
            sceKernelDeleteThread(movie.th);
        }
    }
    if (movie.open) {
        mus_movie_stop();
        me_request_firmware(0);
        glue_log("mov: closed after frame %d of %u (decoded %d, decoder late on %d ticks)\n", movie.shown, movie.n,
                 movie.decoded, movie.late);
    }
    if (mov_lost) { /* the thread may still use its memory and file: left alone */
        movie.open = 0;
        return;
    }
    if (movie.fd > 0) {
        sceIoClose(movie.fd); /* 0: the static start state, not a file */
    }
    free(movie.packs);
    free(movie.work);
    for (int i = 0; i < NRING; i++) {
        free(movie.ring[i]);
    }
    memset(&movie, 0, sizeof movie);
    movie.fd = -1;
    movie.th = -1;
}
