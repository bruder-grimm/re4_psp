/* Runtime occlusion culling: GE depth pass from the predicted next camera, ME depth pyramid, CPU box test.
 *
 * Frame N, at the END of its GE list (occl_pass, gx frame_end; the next frame's clear wipes the target): on the PSP
 * the GE runs past the released stall address after a block transfer (the map freeze, devlog 2026-12-19), and at the
 * list head it then executed commands the CPU had not written yet: garbage triangles, GE hang at the first village
 * frame (dev_e_new, 2026-12-21). At the end everything behind the two copies is final. The room's occluders
 * (disc/occl/rNNN.occ, port/tools/occl.py: big opaque triangles, cutout parts left out) drawn into a 128 x 64 8888
 * target inside the main depth buffer (the frame's clear wipes it afterwards), from the camera predicted for frame N+1
 * (eye extrapolated from the last two frames, a 30 % wider field of view), with fog-encoded depth: vertex colour black,
 * fog white from 0 to `far`, so red = 255 x view depth / far (device probe: exact). The GE copies the target
 * to main RAM, then a stamp word. At the start of frame N+1 (occl_frame_end, gx frame_begin, after the wait for the
 * GE) the ME builds a max pyramid of the map when the stamp is there. Frame N+1's ModelTrans (trans.cpp) asks
 * re4_occl_hidden with the character's exact position: hidden when every line of sight to its box meets an occluder at
 * least 2 depth steps before it (occl_box.h). Conservative: no map, a room change, a box not wholly inside the map,
 * near the camera or an eye error over OCCL_EYE_MAX -> visible. The eye error also grows the box (2 x error + 50 mm): a
 * heuristic, checked in dry runs. View rotation does not change what is occluded (only what is in the map), so only the
 * eye is predicted. On by default since 2026-12-22 (big boss): characters, scenery parts and effect sprites. nooccl.txt
 * in the game folder: off. Rooms without an .occ file: nothing is tested. occldry.txt: computed, everything drawn
 * (trisdump logs `pvs 1` on hidden draws). */
#include <pspgu.h>
#include <pspgum.h>
#include <pspiofilemgr.h>
#include <pspkernel.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "glue.h"
#include "framebuffer.h"
#include "me.h"
#include "occl_box.h"

/* VRAM offsets: map colour (32 KB) and z (16 KB) inside the main z buffer */
#define OCC_FB RE4_FB_DEPTH
#define OCC_ZB (RE4_FB_DEPTH + OCCL_W * OCCL_H * 4)
#define OCCL_NEAR 200.0f    /* mm */
#define OCCL_WIDE 1.3f      /* map field of view: tan(half angle) x this */
#define OCCL_EYE_MAX 300.0f /* mm: eye prediction error past which the map is not used */
typedef char OcclFits[OCC_ZB + OCCL_W * OCCL_H * 2 <= RE4_FB_END ? 1 : -1];

typedef struct {
    u32 magic, nv, nchunks;
    f32 org[3], scale, far;
} OcclHead;
typedef struct {
    f32 c[3], radius;
    u32 first, count;
} OcclChunk;

static u8 *occluder_file; /* the room's file, user partition */
static SceUID occluder_block = -1;
static OcclHead *occluder_header;
static int occ_room = -1, occ_mode = -1; /* mode: 0 off, 1 on, 2 dry */
int re4_occl_dry;
int re4_static_occl_dry;
static u32 static_tested, static_hidden;

static u32 occ_map[OCCL_W * OCCL_H] __attribute__((aligned(64)));      /* GE copy of the target */
static u8 occ_pyr[(OCCL_PYR + 63) & ~63] __attribute__((aligned(64))); /* ME pyramid */
static u32 occ_done[16] __attribute__((aligned(64)));                  /* ME: pyramid stamp */
/* GE copies [0] (8 words) -> [1] */
static u32 occ_gstamp[2][16] __attribute__((aligned(64)));

/* cameras: the last two noted (ModelTrans), the one the map was drawn from */
static f32 camera_rotation[3][3], camera_eye[3], camera_eye_prev[3], camera_ty;
static u32 cam_frame, cam_frame1;
/* map: what the pyramid holds */
static struct {
    f32 r[3][3], e[3], ty, far;
    u32 stamp;
    int room;
} pass, map;
static u32 occ_stamp;
static int occ_cam_room = -1;
u32 re4_occl_tested_n, re4_occl_hidden_n;
/* visible because: near, outside the map, past far, not covered */
static u32 last_test; /* the stamp of the map the last test read */
static u32 us_wait, us_loop, stat_pass_tris, stat_no_cover, stat_passes, stat_pyramids, stat_no_map, stat_missed,
    stat_visible_reasons[4];
/* occldump.txt: the frame (decimal) whose map is written to run/occl_FRAME.pgm */
static u32 occ_pass_frame, occ_dump_frame, occ_dbg_frame;

static VramVertices chunk_vertices[1024];
static void occl_load(int room)
{
    vram_vertices_forget(chunk_vertices, sizeof chunk_vertices / sizeof *chunk_vertices);
    if (occluder_block >= 0) {
        sceKernelFreePartitionMemory(occluder_block);
    }
    occluder_block = -1;
    occluder_file = 0;
    occluder_header = 0;
    occ_room = room;
    char p[192];
    snprintf(p, sizeof p, "%sdisc/occl/r%03x.occ", glue_root, room & 0xFFF);
    SceUID f = sceIoOpen(p, PSP_O_RDONLY, 0);
    if (f < 0) {
        glue_log("occl: r%03x: no occluders\n", room & 0xFFF);
        return;
    }
    int n = (int)sceIoLseek(f, 0, PSP_SEEK_END);
    sceIoLseek(f, 0, PSP_SEEK_SET);
    occluder_block = n > (int)sizeof(OcclHead)
                         ? sceKernelAllocPartitionMemory(PSP_MEMORY_PARTITION_USER, "re4_occl", PSP_SMEM_Low, n, 0)
                         : -1;
    u8 *b = occluder_block >= 0 ? sceKernelGetBlockHeadAddr(occluder_block) : 0;
    if (b && sceIoRead(f, b, n) == n && ((OcclHead *)b)->magic == 0x3243434F &&
        sizeof(OcclHead) + ((OcclHead *)b)->nv * 8 + ((OcclHead *)b)->nchunks * sizeof(OcclChunk) <= (u32)n) {
        occluder_file = b;
        occluder_header = (OcclHead *)b;
        sceKernelDcacheWritebackRange(b, n);
        glue_log("occl: r%03x %u tris, %u chunks, far %.0f m, %d KB at %p\n", room & 0xFFF, occluder_header->nv / 3,
                 occluder_header->nchunks, occluder_header->far / 1000.0f, n >> 10, (void *)occluder_file);
    } else {
        glue_log("occl: r%03x: %s\n", room & 0xFFF, b ? "bad file" : "out of memory");
        if (occluder_block >= 0) {
            sceKernelFreePartitionMemory(occluder_block);
        }
        occluder_block = -1;
    }
    sceIoClose(f);
}

/* the VFPU form of the box test against the plain one: random walls and boxes, once at the start */
static void occl_box_selfcheck(void)
{
    static OcclView v;
    static f32 inv[256];
    u32 x = 12345, t[2] = {0, 0};
    int differ = 0, hidden = 0;
#define RND(n) ((x = x * 1664525u + 1013904223u) >> 8) % (n)
    u8 *full = occ_pyr + OCCL_LEVELS, *lv = occ_pyr;
    memset(full, 255, OCCL_W * OCCL_H);
    for (int k = 0; k < 14; k++) { /* flat walls */
        int x0 = RND(110), y0 = RND(50), w = 10 + RND(60), h = 6 + RND(40), d = 20 + RND(120);
        for (int j = y0; j < y0 + h && j < OCCL_H; j++) {
            for (int i = x0; i < x0 + w && i < OCCL_W; i++) {
                full[j * OCCL_W + i] = full[j * OCCL_W + i] < d ? full[j * OCCL_W + i] : (u8)d;
            }
        }
    }
    v.w = OCCL_W;
    v.h = OCCL_H;
    v.level[0] = full;
    for (int l = 1; l < 5; l++) {
        int w = OCCL_W >> l, h = OCCL_H >> l;
        const u8 *o = v.level[l - 1];
        for (int j = 0; j < h; j++) {
            for (int i = 0; i < w; i++) {
                const u8 *a = o + 4 * j * w + 2 * i, *b = a + 2 * w;
                u8 m = a[0] > a[1] ? a[0] : a[1], n = b[0] > b[1] ? b[0] : b[1];
                lv[j * w + i] = m > n ? m : n;
            }
        }
        v.level[l] = lv;
        lv += w * h;
    }
    for (int i = 0; i < 255; i++) {
        inv[i] = 255.0f / (24000.0f * (i + 2));
    }
    inv[255] = 0.0f;
    v.inv = inv;
    for (int k = 0; k < 400; k++) {
        if (k % 40 == 0) {
            f32 a = RND(628) * 0.01f, b = (int)(RND(80) - 40) * 0.01f, ca = cosf(a), sa = sinf(a), cb = cosf(b),
                sb = sinf(b);
            f32 r[3][3] = {{ca, 0.0f, -sa}, {-sa * sb, cb, -ca * sb}, {sa * cb, sb, ca * cb}};
            occl_view_set(&v, r, 1.2124f, 0.6062f);
        }
        f32 lo[3], hi[3];
        for (int i = 0; i < 3; i++) {
            f32 c = (int)(RND(24000)) - 12000, h = 100 + (int)(RND(4000));
            lo[i] = c - h;
            hi[i] = c + h;
        }
        u32 t0 = sceKernelGetSystemTimeLow();
        int a = occl_box_hidden(&v, lo, hi, 0, OCCL_W - 1, 0, OCCL_H - 1, 0);
        u32 t1 = sceKernelGetSystemTimeLow();
        int b = occl_box_hidden(&v, lo, hi, 0, OCCL_W - 1, 0, OCCL_H - 1, 1);
        t[0] += t1 - t0;
        t[1] += sceKernelGetSystemTimeLow() - t1;
        differ += a != b;
        hidden += a;
    }
#undef RND
    glue_log("occl: box test VFPU against C: %d of 400 differ (%d hidden), us each: C %u.%u, VFPU %u.%u\n", differ,
             hidden, t[0] / 400, t[0] / 40 % 10, t[1] / 400, t[1] / 40 % 10);
}

static int occl_on(void)
{
    if (__builtin_expect(occ_mode < 0, 0)) {
        SceUID f;
        occ_mode = !glue_switch_present("nooccl.txt");
        f = glue_switch_open("occldry.txt");
        if (f >= 0) {
            occ_mode = 2;
            sceIoClose(f);
        }
        if (glue_switch_present("occstaticdry.txt")) {
            re4_static_occl_dry = 1;
            occ_mode = 2;
        }
        re4_occl_dry = occ_mode == 2;
        f = glue_switch_open("occldump.txt");
        if (f >= 0) {
            char b[12] = {0};
            sceIoRead(f, b, 11);
            sceIoClose(f);
            occ_dump_frame = occ_dbg_frame = (u32)atoi(b) + 1;
        }
        if (occ_mode) {
            occl_box_selfcheck();
        }
        sceKernelDcacheWritebackInvalidateRange(occ_map, sizeof occ_map);
        sceKernelDcacheWritebackInvalidateRange(occ_pyr, sizeof occ_pyr);
        sceKernelDcacheWritebackInvalidateRange(occ_done, sizeof occ_done);
        glue_log("occl: %s\n", occ_mode == 0 ? "off (nooccl.txt)" : occ_mode == 2 ? "dry run (occldry.txt)" : "on");
    }
    return occ_mode;
}

static void eye_from_view(const f32 v[3][4], f32 e[3])
{
    for (int i = 0; i < 3; i++) {
        e[i] = -(v[0][i] * v[0][3] + v[1][i] * v[1][3] + v[2][i] * v[2][3]);
    }
}

/* ModelTrans, every character: the first call of a frame notes the camera (frame N's) */
void re4_occl_note(int room, const f32 v[3][4], const f32 proj11, u32 frame)
{
    if (frame == cam_frame && room == occ_cam_room) {
        return;
    }
    if (room != occ_cam_room) {
        cam_frame = cam_frame1 = 0;
    }
    occ_cam_room = room;
    cam_frame1 = cam_frame;
    memcpy(camera_eye_prev, camera_eye, sizeof camera_eye);
    cam_frame = frame;
    for (int i = 0; i < 3; i++) {
        for (int j = 0; j < 3; j++) {
            camera_rotation[i][j] = v[i][j];
        }
    }
    eye_from_view(v, camera_eye);
    camera_ty = proj11 > 0.01f ? OCCL_WIDE / proj11 : 1.0f;
}

void *list_mem(int size); /* gx.c: sceGuGetMemory without its stall update */
/* gx.c frame_begin, list open, before the clear: the depth pass from the predicted next camera */
extern u32 ge_ext_gen;
void occl_pass(void *draw_fb)
{
    ge_ext_gen++; /* nr_model_state: depth / fog / blend no longer known */
    if (occl_on() <= 0 || !cam_frame) {
        return;
    }
    if (occ_cam_room != occ_room) {
        occl_load(occ_cam_room);
    }
    /* one pass per game frame (frame_begin can run twice) */
    if (!occluder_header || cam_frame == occ_pass_frame) {
        return;
    }
    /* the ME still reads the last map */
    if (map.stamp && *(volatile u32 *)((u32)occ_done | 0x40000000u) != map.stamp) {
        return;
    }
    f32 e[3];
    int vel = cam_frame1 && cam_frame - cam_frame1 == 1;
    for (int i = 0; i < 3; i++) {
        e[i] = camera_eye[i] + (vel ? camera_eye[i] - camera_eye_prev[i] : 0.0f);
    }
    occ_stamp++;
    occ_pass_frame = cam_frame;
    memcpy(pass.r, camera_rotation, sizeof pass.r);
    memcpy(pass.e, e, sizeof pass.e);
    pass.ty = camera_ty;
    pass.far = occluder_header->far;
    pass.stamp = occ_stamp;
    pass.room = occ_room;

    sceGuDrawBufferList(GU_PSM_8888, (void *)OCC_FB, OCCL_W);
    sceGuDepthBuffer((void *)OCC_ZB, OCCL_W);
    sceGuOffset(2048 - OCCL_W / 2, 2048 - OCCL_H / 2);
    sceGuViewport(2048, 2048, OCCL_W, OCCL_H);
    sceGuScissor(0, 0, OCCL_W, OCCL_H);
    sceGuEnable(GU_SCISSOR_TEST);
    sceGuDisable(GU_BLEND);
    sceGuDisable(GU_ALPHA_TEST);
    sceGuDisable(GU_TEXTURE_2D);
    sceGuDisable(GU_LIGHTING);
    sceGuDisable(GU_CULL_FACE);
    sceGuDisable(GU_COLOR_LOGIC_OP);
    sceGuDisable(GU_DITHER);
    sceGuDisable(GU_FOG);
    sceGuPixelMask(0);
    sceGuEnable(GU_DEPTH_TEST);
    sceGuDepthFunc(GU_GEQUAL);
    sceGuDepthMask(GU_FALSE); /* GU_FALSE = depth writes on */
    struct C {
        u32 c;
        s16 x, y, z, pad;
    } *cv = list_mem(2 * sizeof(struct C));
    cv[0] = (struct C){0xFFFFFFFFu, 0, 0, 0, 0};
    cv[1] = (struct C){0xFFFFFFFFu, OCCL_W, OCCL_H, 0, 0};
    /* clear mode, this rectangle only */
    sceGuSendCommandi(211, ((GU_COLOR_BUFFER_BIT | GU_DEPTH_BUFFER_BIT) << 8) | 1);
    sceGuDrawArray(GU_SPRITES, GU_COLOR_8888 | GU_VERTEX_16BIT | GU_TRANSFORM_2D, 2, 0, cv);
    sceGuSendCommandi(211, 0);
    sceGuEnable(GU_FOG);
    sceGuFog(0.0f, occluder_header->far, 0x00FFFFFFu);
    ScePspFMatrix4 m;
    gumLoadIdentity(&m);
    gumPerspective(&m, 2.0f * atanf(camera_ty) * 57.29578f, (f32)OCCL_W / OCCL_H, OCCL_NEAR,
                   occluder_header->far * 4.0f);
    sceGuSetMatrix(GU_PROJECTION, &m);
    memset(&m, 0, sizeof m); /* view: the rotation only, the eye is in the model matrix */
    m.x.x = pass.r[0][0];
    m.x.y = pass.r[1][0];
    m.x.z = pass.r[2][0];
    m.y.x = pass.r[0][1];
    m.y.y = pass.r[1][1];
    m.y.z = pass.r[2][1];
    m.z.x = pass.r[0][2];
    m.z.y = pass.r[1][2];
    m.z.z = pass.r[2][2];
    m.w.w = 1.0f;
    sceGuSetMatrix(GU_VIEW, &m);
    f32 s = occluder_header->scale * 32768.0f; /* s16 positions are normalised (/ 32768) */
    memset(&m, 0, sizeof m);
    m.x.x = s;
    m.y.y = s;
    m.z.z = s;
    m.w.x = occluder_header->org[0] - e[0];
    m.w.y = occluder_header->org[1] - e[1];
    m.w.z = occluder_header->org[2] - e[2];
    m.w.w = 1.0f;
    sceGuSetMatrix(GU_MODEL, &m);
    /* One-sided, as the game draws them: the back of an outer wall is not there for the player, and as an occluder it
     * hid the house behind it (r101, village walk stop 2, 2026-12-22). A wall seen from both sides from its back only
     * hides less. */
    sceGuEnable(GU_CULL_FACE);
    sceGuFrontFace(GU_CCW);
    /* the chunks the map's frustum touches, neighbours as one draw */
    u32 tl = sceKernelGetSystemTimeLow();
    const OcclChunk *ch = (const OcclChunk *)(occluder_file + sizeof(OcclHead));
    const u8 *vb = (const u8 *)(ch + occluder_header->nchunks);
    f32 ty = pass.ty, tx = ty * ((f32)OCCL_W / OCCL_H), ny = sqrtf(1.0f + ty * ty), nx = sqrtf(1.0f + tx * tx);
    const u8 *first = 0;
    u32 count = 0;
    for (u32 i = 0; i <= occluder_header->nchunks; i++) {
        int in = 0;
        if (i < occluder_header->nchunks) {
            f32 d[3] = {ch[i].c[0] - e[0], ch[i].c[1] - e[1], ch[i].c[2] - e[2]}, r = ch[i].radius;
            f32 x = pass.r[0][0] * d[0] + pass.r[0][1] * d[1] + pass.r[0][2] * d[2];
            f32 y = pass.r[1][0] * d[0] + pass.r[1][1] * d[1] + pass.r[1][2] * d[2];
            f32 z = -(pass.r[2][0] * d[0] + pass.r[2][1] * d[1] + pass.r[2][2] * d[2]);
            in = z > -r && z < pass.far + r && fabsf(x) - z * tx < r * nx && fabsf(y) - z * ty < r * ny;
        }
        const u8 *at = 0;
        if (in) {
            at = vb + ch[i].first * 8;
            if (i < sizeof chunk_vertices / sizeof *chunk_vertices) {
                at = vram_vertices(&chunk_vertices[i], at, ch[i].count * 8);
            }
        }
        if (in && count && first + count * 8 == at) {
            count += ch[i].count;
            continue;
        }
        if (count) {
            sceGuDrawArray(GU_TRIANGLES, GU_COLOR_5650 | GU_VERTEX_16BIT | GU_TRANSFORM_3D, count, 0, first);
            stat_pass_tris += count / 3;
            count = 0;
        }
        if (in) {
            first = at;
            count = ch[i].count;
        }
    }
    sceGuDisable(GU_CULL_FACE);
    us_loop += sceKernelGetSystemTimeLow() - tl;
    sceGuCopyImage(GU_PSM_8888, 0, 0, OCCL_W, OCCL_H, OCCL_W, (void *)(0x04000000u + OCC_FB), 0, 0, OCCL_W, occ_map);
    sceGuTexSync();
    u32 *gs = (u32 *)((u32)occ_gstamp[0] | 0x40000000u);
    for (int i = 0; i < 8; i++) {
        gs[i] = occ_stamp;
    }
    sceGuCopyImage(GU_PSM_8888, 0, 0, 8, 1, 8, occ_gstamp[0], 0, 0, 8, occ_gstamp[1]);
    sceGuTexSync();

    sceGuDisable(GU_FOG);
    sceGuEnable(GU_DITHER);
    sceGuDrawBufferList(RE4_FB_PSM, draw_fb, RE4_FB_STRIDE);
    sceGuDepthBuffer((void *)RE4_FB_DEPTH, RE4_FB_STRIDE);
    sceGuOffset(2048 - RE4_FB_WIDTH / 2, 2048 - RE4_FB_HEIGHT / 2);
    sceGuViewport(2048, 2048, RE4_FB_WIDTH, RE4_FB_HEIGHT);
    sceGuScissor(0, 0, RE4_FB_WIDTH, RE4_FB_HEIGHT);
    stat_passes++;
}

/* gx.c kick_end (frame end): the map of this frame's pass is in RAM once the GE wrote the stamp: pyramid on the ME */
static void scenery_tests_update(void);
void occl_frame_end(void)
{
    scenery_tests_update();
    if (occ_mode <= 0 || !pass.stamp || map.stamp == pass.stamp) {
        return;
    }
    /* the GE is not there yet: no map for the next frame */
    if (*(volatile u32 *)((u32)occ_gstamp[1] | 0x40000000u) != pass.stamp) {
        return;
    }
    MeOccl o = {occ_map, occ_pyr, occ_done, pass.stamp};
    if (!me_occl_submit(&o)) {
        sceKernelDcacheInvalidateRange(occ_map, sizeof occ_map);
        me_occl_run(&o);
        sceKernelDcacheWritebackInvalidateRange(occ_pyr, sizeof occ_pyr);
        *(volatile u32 *)((u32)occ_done | 0x40000000u) = pass.stamp;
    }
    map = pass;
    stat_pyramids++;
    /* the map as a PGM (red byte), the camera in a comment */
    if (occ_dump_frame && cam_frame >= occ_dump_frame) {
        occ_dump_frame = 0;
        char p[192], h[320];
        snprintf(p, sizeof p, "%soccl_%u.pgm", glue_root, (unsigned)cam_frame);
        SceUID f = sceIoOpen(p, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
        if (f >= 0) {
            int n =
                snprintf(h, sizeof h,
                         "P5\n# eye %.0f %.0f %.0f far %.0f ty %.4f r %.5f %.5f %.5f %.5f %.5f %.5f %.5f %.5f %.5f\n%d "
                         "%d\n255\n",
                         map.e[0], map.e[1], map.e[2], map.far, map.ty, map.r[0][0], map.r[0][1], map.r[0][2],
                         map.r[1][0], map.r[1][1], map.r[1][2], map.r[2][0], map.r[2][1], map.r[2][2], OCCL_W, OCCL_H);
            sceIoWrite(f, h, n);
            u8 row[OCCL_W];
            const u32 *src = (const u32 *)((u32)occ_map | 0x40000000u);
            for (int y = 0; y < OCCL_H; y++) {
                for (int x = 0; x < OCCL_W; x++) {
                    row[x] = (u8)src[y * OCCL_W + x];
                }
                sceIoWrite(f, row, OCCL_W);
            }
            sceIoClose(f);
            glue_log("occl: map of frame %u -> %s\n", (unsigned)cam_frame, p);
        }
    }
}

/* 1: the box (centre c, half sizes h, world axes) cannot be seen from the camera v (frame N+1, exact) */
/* ModelTrans skips the bone box when off (smalloff 0x10 = old) */
/* nochar.txt (measurement): ModelTrans draws no character that the occlusion test may hide */
static int nochar(void)
{
    static int on = -1;
    if (on < 0) {
        on = glue_switch_present("nochar.txt");
    }
    return on;
}
int re4_occl_enabled(void) { return (occl_on() > 0 && occluder_header) || nochar(); }

int re4_occl_hidden(int room, const f32 v[3][4], const f32 c[3], const f32 h[3]);
int re4_occl_usable(const f32 v[3][4]);
int re4_occl_bone_hidden(const f32 p[3], f32 radius);
/* Scenery and effect tests only pay when the GE is what a frame waits for: outdoors in r101 they cost 3 ms of CPU a
 * frame with the GE already idle (29.5 -> 26.6 fps, PSP, 2026-12-22). On from the first frame that waited over 3 ms for
 * the GE; off after `hold` frames without such a wait. When the wait is back soon after that, the tests were what kept
 * it away: twice as long next time. Characters are always tested: a hidden one also saves its skinning. */
extern u32 ge_wait_total_us; /* gx/ge_command_list.inl */
static int scenery_tests, tests_on_frames;
static void scenery_tests_update(void) /* once a frame */
{
    static u32 last_us, quiet, off_frames, hold = 60;
    static int always = -1;
    if (always < 0) {
        always = glue_switch_present("occlforce.txt");
    }
    if (always) {
        scenery_tests = 1;
        tests_on_frames++;
        return;
    }
    u32 waited = ge_wait_total_us - last_us;
    last_us = ge_wait_total_us;
    if (waited > 3000) { /* us: less than the tests cost */
        if (!scenery_tests) {
            hold = off_frames < 60 ? (hold < 960 ? hold * 2 : hold) : 60;
            scenery_tests = 1;
        }
        quiet = 0;
    } else if (scenery_tests && ++quiet > hold) {
        scenery_tests = 0;
        off_frames = 0;
    }
    off_frames += !scenery_tests;
    tests_on_frames += scenery_tests;
}
/* esp.cpp: an effect sprite, a sphere in the world */
static u32 fx_tested, fx_hidden;
int re4_occl_effect_hidden(const f32 v[3][4], const f32 c[3], f32 radius)
{
    if (occl_on() <= 0 || !scenery_tests || !map.stamp) {
        return 0;
    }
    fx_tested++;
    int r = re4_occl_usable(v) && re4_occl_bone_hidden(c, radius + 50.0f);
    fx_hidden += r;
    return r && !re4_occl_dry;
}
/* mesh_draw.inl: 1 while the scenery tests run this frame (scenery_tests_update): asked once per model, not per part */
int re4_occl_scenery_on(void) { return scenery_tests && map.stamp && occl_on() > 0; }
/* mesh_draw.inl: scenery behind the room's occluders. pm maps the k-scaled model box to the world. */
static u32 scen_tested, scen_hidden;
int re4_occl_scenery_hidden(const f32 v[3][4], const f32 pm[3][4], const f32 lo[3], const f32 hi[3])
{
    /* What was visible is not tested again for 5-8 frames (most tests: 200 of 300 a frame, r101 house). Safe: a stale
     * or shared entry only draws too much. Keeping hidden results while the camera stands still gained nothing: it
     * always sways (2026-12-22). */
    static u8 again[2048];
    const u32 *k0 = (const u32 *)lo, *k1 = (const u32 *)hi, *k2 = (const u32 *)pm;
    u32 key = (k0[0] ^ k1[1] * 31 ^ k0[2] * 1033) * 2654435761u ^ (k1[0] ^ k2[3] * 7 ^ k2[11] * 131) * 73856093u ^
              k0[1] * 19349663u;
    key = (key ^ key >> 15) >> 4;
    u8 *e = &again[key & 2047];
    if ((u8)(*e - (u8)map.stamp - 1) < 8) {
        return 0;
    }
    f32 c[3], h[3], lc[3], lh[3];
    for (int a = 0; a < 3; a++) {
        lc[a] = (lo[a] + hi[a]) * 0.5f;
        lh[a] = (hi[a] - lo[a]) * 0.5f;
    }
    for (int i = 0; i < 3; i++) {
        c[i] = pm[i][0] * lc[0] + pm[i][1] * lc[1] + pm[i][2] * lc[2] + pm[i][3];
        h[i] = fabsf(pm[i][0]) * lh[0] + fabsf(pm[i][1]) * lh[1] + fabsf(pm[i][2]) * lh[2];
    }
    scen_tested++;
    int r = re4_occl_hidden(map.room, v, c, h);
    scen_hidden += r;
    *e = (u8)(map.stamp + (r ? 0 : 5 + (key >> 12 & 3))); /* hidden: again next frame */
    return r && !re4_occl_dry;
}

/* Is the whole current picture inside the map (view v against the map's rotation)? Then what lies outside the map is
 * off screen too, and a box over the map's edge needs only its part inside. Once per view. */
static int map_covers(const f32 v[3][4])
{
    static f32 last[3][3];
    static u32 stamp;
    static int ok;
    if (stamp == map.stamp && last[0][0] == v[0][0] && last[1][1] == v[1][1] && last[2][0] == v[2][0] &&
        last[2][1] == v[2][1] && last[2][2] == v[2][2]) {
        return ok;
    }
    stamp = map.stamp;
    for (int i = 0; i < 3; i++) {
        for (int j = 0; j < 3; j++) {
            last[i][j] = v[i][j];
        }
    }
    f32 ty = camera_ty / OCCL_WIDE, tx = ty * (16.0f / 9.0f), lx = map.ty * ((f32)OCCL_W / OCCL_H);
    ok = 1;
    for (int k = 0; k < 4; k++) {
        f32 a = k & 1 ? tx : -tx, b = k & 2 ? ty : -ty, w[3], m[3];
        for (int j = 0; j < 3; j++) {
            w[j] = v[0][j] * a + v[1][j] * b - v[2][j];
        }
        for (int i = 0; i < 3; i++) {
            m[i] = map.r[i][0] * w[0] + map.r[i][1] * w[1] + map.r[i][2] * w[2];
        }
        if (m[2] > -0.1f || fabsf(m[0]) > -m[2] * lx * 0.95f || fabsf(m[1]) > -m[2] * map.ty * 0.95f) {
            ok = 0;
        }
    }
    if (!ok) {
        stat_no_cover++;
    }
    return ok;
}

int re4_occl_hidden(int room, const f32 v[3][4], const f32 c[3], const f32 h[3])
{
    if (nochar()) {
        return 1;
    }
    if (occl_on() <= 0) {
        return 0;
    }
    re4_occl_tested_n++;
    last_test = 0;
    static u32 ready; /* the map whose pyramid is finished and no longer stale in the cache */
    if (map.stamp && map.room == room && ready != map.stamp) { /* once a map: the ME may need a moment more */
        static u32 waited;
        if (waited != map.stamp) {
            waited = map.stamp;
            u32 t0 = sceKernelGetSystemTimeLow(), dt = 0;
            while (*(volatile u32 *)((u32)occ_done | 0x40000000u) != map.stamp &&
                   (dt = sceKernelGetSystemTimeLow() - t0) < 1500) {
            }
            us_wait += dt;
        }
    }
    if (!map.stamp || map.room != room ||
        (ready != map.stamp && *(volatile u32 *)((u32)occ_done | 0x40000000u) != map.stamp)) {
        stat_no_map++;
        return 0;
    }
    if (ready != map.stamp) {
        sceKernelDcacheWritebackInvalidateRange(occ_pyr, sizeof occ_pyr); /* only the ME or occl_frame_end writes it */
        ready = map.stamp;
    }
    static u32 err_stamp; /* the same for every box of a view */
    static f32 err, err_view[4];
    if (err_stamp != map.stamp || err_view[0] != v[0][3] || err_view[1] != v[1][3] || err_view[2] != v[2][3] ||
        err_view[3] != v[0][0]) {
        f32 a[3];
        eye_from_view(v, a);
        f32 dx = a[0] - map.e[0], dy = a[1] - map.e[1], dz = a[2] - map.e[2];
        err = sqrtf(dx * dx + dy * dy + dz * dz);
        err_stamp = map.stamp;
        err_view[0] = v[0][3];
        err_view[1] = v[1][3];
        err_view[2] = v[2][3];
        err_view[3] = v[0][0];
    }
    if (err > OCCL_EYE_MAX) {
        stat_missed++;
        return 0;
    }
    last_test = map.stamp;
    f32 g = 2.0f * err + 50.0f, lo[3], hi[3];
    for (int i = 0; i < 3; i++) {
        lo[i] = c[i] - h[i] - g - map.e[i];
        hi[i] = c[i] + h[i] + g - map.e[i];
    }
    /* the pixels the box can touch, from its extent along the map's axes: all when it reaches behind the camera */
    f32 kx = (OCCL_W / 2) / (map.ty * ((f32)OCCL_W / OCCL_H)), ky = (OCCL_H / 2) / map.ty, m[3], x[3];
    for (int i = 0; i < 3; i++) {
        const f32 *r = map.r[i];
        m[i] = 0.5f * (r[0] * (lo[0] + hi[0]) + r[1] * (lo[1] + hi[1]) + r[2] * (lo[2] + hi[2]));
        x[i] = 0.5f * (fabsf(r[0]) * (hi[0] - lo[0]) + fabsf(r[1]) * (hi[1] - lo[1]) + fabsf(r[2]) * (hi[2] - lo[2]));
    }
    f32 zn = -m[2] - x[2], x0 = -1e9f, x1 = 1e9f, y0 = -1e9f, y1 = 1e9f;
    if (zn >= OCCL_NEAR) {
        f32 n = 1.0f / zn, w = 1.0f / (x[2] - m[2]), a0 = m[0] - x[0], a1 = m[0] + x[0], b0 = m[1] - x[1],
            b1 = m[1] + x[1];
        x0 = OCCL_W / 2 + a0 * (a0 < 0.0f ? n : w) * kx;
        x1 = OCCL_W / 2 + a1 * (a1 > 0.0f ? n : w) * kx;
        y0 = OCCL_H / 2 - b1 * (b1 > 0.0f ? n : w) * ky;
        y1 = OCCL_H / 2 - b0 * (b0 < 0.0f ? n : w) * ky;
    }
    x0 = x0 < -9.0f ? -9.0f : x0 > 999.0f ? 999.0f : x0;
    x1 = x1 < -9.0f ? -9.0f : x1 > 999.0f ? 999.0f : x1;
    y0 = y0 < -9.0f ? -9.0f : y0 > 999.0f ? 999.0f : y0;
    y1 = y1 < -9.0f ? -9.0f : y1 > 999.0f ? 999.0f : y1;
    int i0 = (int)(x0 + 16.0f) - 16, i1 = (int)(x1 + 16.0f) - 16, j0 = (int)(y0 + 16.0f) - 16,
        j1 = (int)(y1 + 16.0f) - 16;
    if (i0 < 0 || j0 < 0 || i1 >= OCCL_W || j1 >= OCCL_H) {
        /* over the edge: only when the map holds the whole picture, and not so near that the eye error moves it in */
        if ((zn > OCCL_NEAR ? zn : OCCL_NEAR) < 8.0f * err || !map_covers(v)) {
            stat_visible_reasons[1]++;
            return 0;
        }
        i0 = i0 < 0 ? 0 : i0;
        j0 = j0 < 0 ? 0 : j0;
        i1 = i1 >= OCCL_W ? OCCL_W - 1 : i1;
        j1 = j1 >= OCCL_H ? OCCL_H - 1 : j1;
        if (i0 > i1 || j0 > j1) { /* wholly off the map: the frustum culling's business */
            return 0;
        }
    }
    static OcclView view;
    static f32 inv[256];
    static u32 view_stamp;
    if (view_stamp != map.stamp) {
        view_stamp = map.stamp;
        const u8 *lv = occ_pyr;
        view.level[0] = occ_pyr + OCCL_LEVELS;
        for (int l = 1; l < 5; l++) {
            view.level[l] = lv;
            lv += (OCCL_W >> l) * (OCCL_H >> l);
        }
        view.w = OCCL_W;
        view.h = OCCL_H;
        occl_view_set(&view, map.r, map.ty * ((f32)OCCL_W / OCCL_H), map.ty);
        for (int i = 0; i < 255; i++) {
            inv[i] = 255.0f / (map.far * (i + 2)); /* 2 depth steps behind the wall */
        }
        view.inv = inv;
    }
    if (!occl_box_hidden(&view, lo, hi, i0, i1, j0, j1, 1)) {
        stat_visible_reasons[3]++;
        return 0;
    }
    re4_occl_hidden_n++;
    return 1;
}

/* The prediction and baked geometry can disagree with the main scene.
 * Count these candidates separately and leave the ordering table untouched. */
int re4_static_occl_test(int room, const f32 v[3][4], const f32 c[3], const f32 h[3])
{
    ++static_tested;
    int hidden = re4_occl_hidden(room, v, c, h);
    static_hidden += hidden;
    return hidden;
}

/* trans.cpp, a character whose box is not hidden: is this bone (a sphere)? Only after re4_occl_hidden found a map for
 * this frame. A box holds much air (arms stretched out): its corner in a window drew a whole character behind the wall.
 */
int re4_occl_bone_hidden(const f32 p[3], f32 radius)
{
    f32 d[3] = {p[0] - map.e[0], p[1] - map.e[1], p[2] - map.e[2]};
    f32 z = -(map.r[2][0] * d[0] + map.r[2][1] * d[1] + map.r[2][2] * d[2]);
    f32 vx = map.r[0][0] * d[0] + map.r[0][1] * d[1] + map.r[0][2] * d[2];
    f32 vy = map.r[1][0] * d[0] + map.r[1][1] * d[1] + map.r[1][2] * d[2];
    /* beside or behind the map's frustum: off the screen (the caller checked that the map holds the picture). Before
     * the near test: a Ganado behind the wall next to the camera was drawn in full (2026-12-22) */
    f32 ty = map.ty, tx = ty * ((f32)OCCL_W / OCCL_H);
    if (z < -radius || fabsf(vx) - z * tx > radius * (1.0f + tx) || fabsf(vy) - z * ty > radius * (1.0f + ty)) {
        return 1;
    }
    if (z - radius < OCCL_NEAR) {
        return 0;
    }
    f32 k = (OCCL_H / 2) / (ty * z), r = radius * k;
    f32 x = OCCL_W / 2 + vx * k, y = OCCL_H / 2 - vy * k;
    if (x + r < 0.0f || y + r < 0.0f || x - r >= OCCL_W || y - r >= OCCL_H) {
        return 1;
    }
    int code = (int)((z - radius) * 255.0f / map.far);
    if (code > 255) {
        code = 255;
    }
    int i0 = x - r < 0.0f ? 0 : (int)(x - r), i1 = x + r >= OCCL_W ? OCCL_W - 1 : (int)(x + r);
    int j0 = y - r < 0.0f ? 0 : (int)(y - r), j1 = y + r >= OCCL_H ? OCCL_H - 1 : (int)(y + r);
    const u8 *m = occ_pyr + OCCL_LEVELS;
    for (int j = j0; j <= j1; j++) {
        for (int i = i0; i <= i1; i++) {
            if (m[j * OCCL_W + i] + 2 > code) {
                return 0;
            }
        }
    }
    return 1;
}
/* the last re4_occl_hidden had a map to look at, and the map holds the whole picture */
int re4_occl_usable(const f32 v[3][4]) { return map.stamp && last_test == map.stamp && map_covers(v); }

/* gx.c, with the prof lines */
void occl_log(u32 frames)
{
    if (occ_mode > 0 && frames) {
        glue_log("occl: characters per frame tested %u hidden %u\n", (re4_occl_tested_n - scen_tested) / frames,
                 (re4_occl_hidden_n - scen_hidden) / frames);
    }
    if (occ_mode > 0 && frames) {
        glue_log("occl: scenery and effect tests on in %d of %u frames\n", tests_on_frames, frames);
        tests_on_frames = 0;
    }
    if (occ_mode > 0 && frames && fx_tested) {
        glue_log("occl: effects per frame tested %u hidden %u\n", fx_tested / frames, fx_hidden / frames);
        fx_tested = fx_hidden = 0;
    }
    if (occ_mode > 0 && frames && scen_tested) {
        glue_log("occl: pass %u tris a frame, us: chunks %u, wait for the map %u | map short of the picture %u times\n",
                 stat_pass_tris / frames, us_loop / frames, us_wait / frames, stat_no_cover);
        stat_pass_tris = stat_no_cover = us_loop = us_wait = 0;
        glue_log("occl: scenery per frame tested %u hidden %u%s\n", scen_tested / frames, scen_hidden / frames,
                 re4_occl_dry ? " (dry: drawn)" : "");
        scen_tested = scen_hidden = 0;
    }
    if (re4_static_occl_dry) {
        glue_log("static occ dry: %u candidates, %u depth rejects in %u frames\n", static_tested, static_hidden,
                 frames);
        static_tested = static_hidden = 0;
    }
    if (occ_mode > 0 && stat_passes && frames) {
        glue_log("occl: per frame tested %u hidden %u | in %u frames: passes %u maps %u, tests without map %u, eye "
                 "misses %u; visible: near %u, off map %u, past far %u, uncovered %u\n",
                 re4_occl_tested_n / frames, re4_occl_hidden_n / frames, frames, stat_passes, stat_pyramids,
                 stat_no_map, stat_missed, stat_visible_reasons[0], stat_visible_reasons[1], stat_visible_reasons[2],
                 stat_visible_reasons[3]);
    }
    re4_occl_tested_n = re4_occl_hidden_n = stat_passes = stat_pyramids = stat_no_map = stat_missed = 0;
    memset(stat_visible_reasons, 0, sizeof stat_visible_reasons);
}
