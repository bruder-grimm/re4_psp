/* me.h - work on the Media Engine through psp-media-engine-mist.
 *
 * The firmware's ME program stays (sceSas, sceAtrac, sleep keep working); our task is injected as ME syscall 13 and
 * started per trigger. me.c (main CPU): MIST init, the job ring, the dispatcher thread, the GE fences, the audio lock.
 * me_task.c (runs on the ME as well): the task and the job kernels; no libc, no VFPU, no syscalls, -G0.
 *
 * Modes (me_mode): 0 off (the old CPU paths), 1 ME, 2 inline (the CPU runs each job at submit time and emits the same
 * GE sublist: PPSSPP has no ME, so it checks the job encoding). nome.txt next to the EBOOT forces 0. */
#ifndef RE4_ME_H
#define RE4_ME_H
#include <psptypes.h>
#include "psp_route_batch.h"
#include "psp_ot_batch.h"
#include "psp_sat_batch.h"

typedef float f32;

/* ME output (indices, vertices) per GE list: the tail of gx.c's vertex pool. When it is full a part is drawn unclipped
 * and the GE drops its triangles that leave the 4096-pixel window. 64 KB overflowed on big rooms; 512 KB was slower. */
#define ME_ARENA (256 * 1024)
/* jobs in flight (power of two); also the cap of sublists per list */
#define ME_RING 64
/* clip sublists per list and frame; past it the CPU clips (about 2 ms a frame at 32) */
#define ME_SUBS 128
#define ME_SUB_WORDS 16    /* GE sublist per job */
#define ME_CLIP_VERTS 3000 /* = NR_CLIP_VERTS */
#define ME_OC_MAX 16384    /* = NR_OC_MAX */

typedef struct {
    f32 p[3], uv[2], c[4], n[3];
} MeCV; /* = NrCV */

/* guard-band clip of one model part (nr_clip_part's loop): triangles inside every plane -> keep[] (indices into vb),
 * outside one plane -> dropped, crossing -> clipped into out[] (new vertices, vs bytes each, at most out_cap) */
typedef struct {
    const u8 *vb;
    const void *ge_vb; /* where the GE reads vb: there or a copy in eDRAM */
    const u16 *ix;
    u32 ni, nv;
    s32 vs, po, col, nrm;
    f32 k;
    f32 pl[5][4];
    /* the visible screen: a straddling triangle outside one plane is dropped */
    f32 sp[4][4];
    u16 *keep;
    u8 *out;
    u32 out_cap;
    u8 *oc;             /* ME_OC_MAX scratch */
    MeCV *poly;         /* 20 scratch */
    u32 nk, nn, use_oc; /* results */
} MeClip;

/* occlusion depth pyramid (occl.c): the GE's fog-depth map (OCCL_W x OCCL_H 8888, red = 255 x depth / far) -> max
 * levels 64x32, 32x16, 16x8, 8x4 of the red byte, OCCL_PYR bytes */
#define OCCL_W 128
#define OCCL_H 64
#define OCCL_LEVELS (64 * 32 + 32 * 16 + 16 * 8 + 8 * 4)
#define OCCL_PYR (OCCL_LEVELS + OCCL_W * OCCL_H) /* then the full map, holes closed */
/* *done = stamp once dst is written back */
typedef struct {
    const u32 *src;
    u8 *dst;
    u32 *done, stamp;
} MeOccl;

/* the sound mixer (snd.c's own mixer, replaces __sceSasCore): VAG decode, pitch, envelope, volume,
 * stereo mix of n samples. MeVoiceIn is written by the CPU (copied under the sound lock each round), MeVoiceSt only by
 * the mixer (the CPU reads end flags through an uncached pointer in ME mode). */
typedef struct {
    const u8 *vag; /* first VAG frame (16 bytes per 28 samples) */
    u32 frames;
    u32 on;     /* key-on serial: a change restarts the voice */
    u32 off;    /* key off (release) */
    u32 loop;   /* follow the frames' loop flags */
    s32 pitch;  /* 0x1000 = 1.0 at the output rate, 1..0x4000 */
    s32 vl, vr; /* 0x1000 = unity */
} MeVoiceIn;
typedef struct {
    const u8 *fp, *lp, *ep; /* current frame, loop start frame, end */
    /* serial seen, ended, frame flags, next nibble (28 = need a frame), 0 off 1 attack 2 sustain 3 release */
    u32 on, end, fl, nib, phase;
    s32 s1, s2, cur, nxt, frac, env, shift, filt;
} MeVoiceSt; /* 64 bytes */
/* music (P2; smalloff 0x4 = old CPU decode + mus_mix): mus.c's decoder thread only reads the .vgs and copies
 * its VAG frames into a raw ring (32-byte entries: left frame, right frame); the mixer decodes and adds them. Byte 1 of
 * the left frame: first sample kept (0..27) | 0x80 history from h0 (loop start) | 0x40 history 0 (a seek); byte 1 of
 * the right frame: end sample (exclusive, 1..28). MeMusIn is written by the CPU, MeMusSt only by the mixer. */
typedef struct {
    const u8 *raw; /* ring of mask + 1 entries */
    u32 mask, wr;  /* entries written (written back before wr is published) */
    u32 on;        /* stream serial: a change resets the state */
    u32 play;      /* 0: paused / not playing (nothing consumed) */
    s32 g0, g1;    /* gain Q15 at the start and the end of the block */
    s32 h0[2][2];  /* history (s1, s2) per channel at the loop start */
} MeMusIn;         /* 52 bytes */
typedef struct {
    /* serial seen, entries consumed, samples output, samples short in the last block */
    u32 on, rd, played, miss;
    s32 h[2][2];
    u32 nl, pl; /* decoded samples in buf, next one */
    s16 buf[2 * 28];
    u32 pad[10];
} MeMusSt; /* 192 bytes */
typedef struct {
    const MeVoiceIn *in;
    MeVoiceSt *st;
    s16 *out;              /* n stereo frames */
    s32 *acc;              /* 2n scratch */
    u32 n, nv, me;         /* me: on the ME (invalidate sample lines before reading) */
    const MeMusIn *mus_in; /* music streams added after the voices (P2) */
    MeMusSt *mus_st;
    u32 nmus;
} MeMixJob;
typedef struct {
    MeMixJob job;
    u32 pad0[16 - sizeof(MeMixJob) / 4 - 1];
    volatile u32 req;  /* CPU line: request serial */
    volatile u32 done; /* ME line: request served */
    u32 pad1[15];
} __attribute__((aligned(64))) MeMix;
void me_mix_run(const MeMixJob *j); /* the kernel (CPU and ME) */
/* me.c: on the ME when it runs, else on the calling CPU thread; returns when done */
void me_mix(const MeMixJob *j);

enum {
    ME_JOB_PING = 0,
    ME_JOB_CLIP = 1,
    ME_JOB_OCCL = 2,
    ME_JOB_BONE_PROBE = 3,
    ME_JOB_BLEND_PROBE = 4,
    ME_JOB_ROUTE = 5,
    ME_JOB_OT = 6,
    ME_JOB_SAT = 7,
    ME_JOB_POSE = 8,
    ME_JOB_LEAVES = 9,
    ME_JOB_RIPPLES = 10
};

/* enemy pose batch (mepose.txt; decomp motion.cpp MotionPoseFlush): the ME runs the game's own pose code on these
 * models (me_MotionPoseBatch: build.py's VFPU-free copy, functions prefixed me_) while the CPU poses the others. The ME
 * writes the models themselves, so the CPU writes its whole cache back before the kick, touches none of them until the
 * job is done, then drops its lines of every range (model object, parts array). count / model / range: CPU; done: ME.
 */
#define ME_POSE_MAX 64
typedef struct {
    void *model[ME_POSE_MAX];
    struct {
        void *p;
        u32 n;
    } range[ME_POSE_MAX * 2];
    u32 count, ranges, ticket;
    u32 pad0[13];
    volatile u32 done; /* ME line */
    u32 pad1[15];
} __attribute__((aligned(64))) MePoseBatch;
void me_MotionPoseBatch(void **model, int n); /* game_all.o: the ME copy of motion.cpp MotionPoseBatch */

/* falling leaves (gx/leaves.inl): the ME moves them in a box ahead of the camera and writes their triangles; the CPU
 * only asks for the next frame's and draws the last ones. Units mm, vertices relative to center. */
#define LEAF_MAX 96
#define LEAF_VERTICES 6
#define LEAF_ROOMS 8 /* indoor areas; r100 and r103 have 5 each */
typedef struct {
    u32 color;
    s16 x, y, z, pad;
} LeafVertex;
typedef struct {
    f32 center[3], eye[3], light[3]; /* center: of the box; light: the scene's colour, 0..1 */
    u32 serial, ticket;              /* serial: a change scatters the leaves anew */
    LeafVertex *out;                 /* LEAF_MAX * LEAF_VERTICES, 64-byte aligned */
    u32 rooms;                       /* indoor areas in room[] */
    f32 grow;                        /* 0..1, 0 while the player is indoors */
    u32 pad0[2];
    f32 room[LEAF_ROOMS]
            [10]; /* floor, top, four corners x z: no leaf in there. The size keeps leaf[] on a cache line */
    /* from here on written by the ME only */
    struct {
        f32 p[3], turn, tumble, speed; /* turn, tumble: 0..1 */
    } leaf[LEAF_MAX];
    u32 made, random;
    volatile u32 done;
    u32 pad1[13];
} __attribute__((aligned(64))) MeLeaves;
void me_leaves_run(MeLeaves *b); /* the kernel (CPU and ME) */
void me_leaves_submit(MeLeaves *b);
int me_leaves_ready(const MeLeaves *b);

/* waves on water (gx/water_ripples.inl): a field of heights that moves with the camera, its cells fixed to the world */
#define RIPPLE_CELLS 64
#define RIPPLE_SIZE 150 /* mm */
#define RIPPLE_QUADS 768
#define RIPPLE_PUSHES 16
typedef struct {
    u32 color;
    s16 x, y, z, pad;
} RippleVertex;
typedef struct {
    s32 x, z;           /* the field's first cell */
    f32 toward[2];      /* flat direction to the eye */
    u32 serial, ticket; /* serial: a change starts with still water */
    RippleVertex *out;  /* RIPPLE_QUADS * 6 */
    f32 *height[2];     /* now, before: the ME's own */
    u32 light, pushes;
    struct {
        s32 x, z;
        f32 power;
    } push[RIPPLE_PUSHES];
    u32 pad0[5];
    /* from here on written by the ME only */
    u32 quads, made, turn;
    s32 old_x, old_z;
    volatile u32 done;
    u32 pad1[10];
} __attribute__((aligned(64))) MeRipples;
void me_ripples_run(MeRipples *b); /* the kernel (CPU and ME) */
void me_ripples_submit(MeRipples *b);
int me_ripples_ready(const MeRipples *b);

typedef struct {
    u32 kind, seq;
    u32 list;  /* GE list (arena half) */
    u32 reset; /* first job of the list's frame: arena cursor to 0 */
    /* vertex type for the sublist (sceGuDrawArray's vtype, no index bits) */
    u32 vt;
    u32 *sub; /* ME_SUB_WORDS: VTYPE/BASE/IADDR/VADDR/PRIM ... RET */
    MeClip c;
    union {
        MeOccl o;
        MeRouteBatch *route;
        MeOtBatch *ot;
        MeSatBatch *sat;
        MePoseBatch *pose;
        MeLeaves *leaves;
        MeRipples *ripples;
        struct {
            const f32 (*mat)[3][4];
            u32 (*words)[16];
            u32 count;
            f32 scale;
        } bones;
    };
} __attribute__((aligned(64))) MeJob;

/* me_task.c */
void me_clip_run(MeClip *c);       /* the kernel (CPU and ME) */
void me_occl_run(const MeOccl *o); /* the pyramid (CPU and ME) */
/* arena allocation + kernel + sublist; cursor per list */
void me_job_run(MeJob *j, u32 *cursor, u8 *const *arena);
int me_task(int index, void *param); /* the MIST task: param = MeCtl */

#define ME_CTL_MAGIC 0x4D454354u
typedef struct {
    MeJob *jobs;       /* ME_RING */
    u8 *arena[2];      /* ME_ARENA per GE list (vertex pool tails, gx.c) */
    volatile u32 wr;   /* jobs submitted (CPU) */
    MeMix *mix;        /* the sound mixer request (set once at init) */
    volatile u32 quit; /* ME worker: 1 = the worker loop ends (CPU) */
    /* CPU, set before the worker boots: ME_CTL_MIX_BATCH = the mix is served only between job batches (old, meoff 0x1)
     */
    u32 flags;
    u32 magic; /* ME_CTL_MAGIC: me_worker.cpp, the ME checks it before it uses this */
    u32 pad0[8];
    volatile u32 rd;           /* jobs done (ME) */
    volatile u32 ntask, nkern; /* tasks run, jobs run (ME) */
    volatile u32 quit_ack;     /* ME worker: the worker loop ended (ME) */
    /* jobs the ME skipped: an output address outside user RAM / VRAM (ME) */
    volatile u32 bad;
    /* worker idle passes (ME, published every 64 passes; meoff round 2: ME load = 1 - rate / zero-load rate) */
    volatile u32 idle;
    volatile u32 mixes, mix_between; /* mixes served, of them between two ring jobs (ME) */
    u32 pad1[8];
} __attribute__((aligned(64))) MeCtl;
#define ME_CTL_MIX_BATCH 1u
void me_worker_loop(MeCtl *ctl); /* ME worker: the ME's loop from the reset vector */
void me_exit(void);              /* before the game exits: the worker loop ends */

/* me.c */
extern int me_mode;
/* gx.c: ME_ARENA bytes at the end of the list's vertex pool */
u8 *gx_vpool_tail(int list);
void me_init(void); /* before the AV modules are loaded (MIST resets the ME) */
void me_lock(void); /* around firmware ME calls (sceSasCore, sceAtrac decode) */
void me_unlock(void);
void me_use_published_clip_inputs(void);
void me_list_begin(int list); /* kick_begin: the list's arena starts over */
/* NULL: ring full or mode 0 (caller clips on the CPU) */
u32 *me_clip_submit(const MeClip *c, u32 vt, int *slot);
void me_commit(int slot, u32 *fence); /* after the CALL to the sublist was emitted at fence */
u32 *me_stall_limit(u32 *cur);        /* kick(): not past the first unfinished job's CALL */
void me_drain(void);
/* H.264 movies (mov.c): 1 = give the ME to the firmware's decoder, 0 = take it back. The change happens at the next
 * me_list_begin, on the game thread. me_firmware_ready: 1 = the decoder can run, 0 = not yet, -1 = not possible */
void me_request_firmware(int on);
int me_firmware_ready(void);
/* the pyramid as an ME job; 0: not taken (mode 0 or ring full: caller runs it) */ /* kick_end: every job done before
                                                                                      the list is finished */
int me_occl_submit(const MeOccl *o);
extern u32 me_st_tris, me_st_kept, me_st_new;
extern u8 me_cpu_oc[ME_OC_MAX]; /* CPU clip scratch, shared with nr_clip_part's CPU path */
extern MeCV me_cpu_poly[20];    /* clip results harvested at me_drain (for the nr: line) */
#endif
