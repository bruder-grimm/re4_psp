/* me_task.c - code that runs on the Media Engine (and, for the same results, on the main CPU): the MIST task and the
 * job kernels. Rules for everything here (the ME has no libc, no VFPU, no syscalls, and the firmware's $gp):
 *   - no calls out of this file except the me-core-mapper inline cache ops in me_task;
 *   - no memset/memcpy, no struct copies (gcc turns them into libc calls): word loops;
 *   - -G0 (link.py), no jump tables, no loop-to-memset rewrites (pragma below);
 *   - check: psp-objdump -dr build/link/me_task.o | grep jal  -> nothing but the cache helpers.
 * The ME's cache is not coherent with the main CPU's: me_task invalidates what it reads (job, mesh data) and writes
 * back what it writes (outputs, sublist, done counter). Mesh data is written back by the CPU when it is built (the GE
 * reads it too); the arena and sublists are never touched by the main CPU's cache. */
#include <stddef.h>
#pragma GCC optimize("no-tree-loop-distribute-patterns", "no-jump-tables")
#include <pspgu.h>
#include <me-mist/me-mist-easy.h>
#include "me.h"
#include "psp_bone_words.h"

#define GECMD(c_, a_) (((u32)(c_) << 24) | ((u32)(a_) & 0xffffffu))
#define GEBASE(p_) GECMD(0x10, ((u32)(p_) >> 8) & 0xf0000u)

static inline f32 pd(const f32 *pl, const f32 *p) { return pl[0] * p[0] + pl[1] * p[1] + pl[2] * p[2] + pl[3]; }

static void clip_vertex_read(MeCV *o, const u8 *vb, u32 v, int col, int nrm, int vs, int po, f32 k)
{
    const u8 *q = vb + v * vs;
    const s16 *ps = (const s16 *)(q + po);
    for (int a = 0; a < 3; a++) {
        o->p[a] = ps[a] * k;
    }
    o->uv[0] = *(const u16 *)q;
    o->uv[1] = *(const u16 *)(q + 2);
    if (col) {
        for (int a = 0; a < 4; a++) {
            o->c[a] = q[4 + a];
        }
    }
    if (nrm) {
        for (int a = 0; a < 3; a++) {
            o->n[a] = (s8)q[po - 4 + a];
        }
    }
}

static void clip_vertex_write(u8 *q, const MeCV *o, int col, int nrm, int vs, int po, f32 k)
{
    for (int i = 0; i < vs; i++) {
        q[i] = 0;
    }
    f32 ik = 1.0f / k;
    s16 *ps = (s16 *)(q + po);
    for (int a = 0; a < 3; a++) {
        f32 x = o->p[a] * ik;
        ps[a] = (s16)(x > 32767.0f ? 32767 : x < -32768.0f ? -32768 : x + (x < 0 ? -0.5f : 0.5f));
    }
    *(u16 *)q = (u16)(o->uv[0] + 0.5f);
    *(u16 *)(q + 2) = (u16)(o->uv[1] + 0.5f);
    if (col) {
        for (int a = 0; a < 4; a++) {
            q[4 + a] = (u8)(o->c[a] < 0 ? 0 : o->c[a] > 255 ? 255 : o->c[a] + 0.5f);
        }
    }
    if (nrm) {
        for (int a = 0; a < 3; a++) {
            q[po - 4 + a] = (u8)(s8)(o->n[a] < -127  ? -127
                                     : o->n[a] > 127 ? 127
                                                     : (int)(o->n[a] + (o->n[a] < 0 ? -0.5f : 0.5f)));
        }
    }
}

static inline void clip_vertex_copy(MeCV *d, const MeCV *s)
{
    const u32 *a = (const u32 *)s;
    u32 *b = (u32 *)d;
    for (unsigned i = 0; i < sizeof(MeCV) / 4; i++) {
        b[i] = a[i];
    }
}

/* nr_clip_part's loop, moved here unchanged: same math, same order, same results */
void me_clip_run(MeClip *c)
{
    const u8 *vb = c->vb;
    const u16 *ix = c->ix;
    const u32 ni = c->ni, nvtx = c->nv;
    const int vs = c->vs, po = c->po, col = c->col, nrm = c->nrm;
    const f32 k = c->k;
    const f32(*pl)[4] = (const f32(*)[4])c->pl;
    u16 *keep = c->keep;
    u8 *nv = c->out, *oc = c->oc;
    MeCV *poly = c->poly;
    u32 nk = 0, nn = 0;
    const int use_oc = nvtx <= ME_OC_MAX;
    f32 pk[5][4]; /* the planes in the stream's s16 units (k folded in) */
    for (int q = 0; q < 5; q++) {
        for (int a = 0; a < 3; a++) {
            pk[q][a] = pl[q][a] * k;
        }
        pk[q][3] = pl[q][3];
    }
    const f32 a0 = pk[0][0], b0 = pk[0][1], c0 = pk[0][2], d0 = pk[0][3], a1 = pk[1][0], b1 = pk[1][1], c1 = pk[1][2],
              d1 = pk[1][3];
    const f32 a2 = pk[2][0], b2 = pk[2][1], c2 = pk[2][2], d2 = pk[2][3], a3 = pk[3][0], b3 = pk[3][1], c3 = pk[3][2],
              d3 = pk[3][3];
    const f32 a4 = pk[4][0], b4 = pk[4][1], c4 = pk[4][2], d4 = pk[4][3];
#define ME_OC(ps)                                                                                            \
    ({                                                                                                       \
        f32 x_ = (ps)[0], y_ = (ps)[1], z_ = (ps)[2];                                                        \
        union {                                                                                              \
            f32 f;                                                                                           \
            u32 u;                                                                                           \
        } e0, e1, e2, e3, e4;                                                                                \
        e0.f = a0 * x_ + b0 * y_ + c0 * z_ + d0;                                                             \
        e1.f = a1 * x_ + b1 * y_ + c1 * z_ + d1;                                                             \
        e2.f = a2 * x_ + b2 * y_ + c2 * z_ + d2;                                                             \
        e3.f = a3 * x_ + b3 * y_ + c3 * z_ + d3;                                                             \
        e4.f = a4 * x_ + b4 * y_ + c4 * z_ + d4;                                                             \
        (u32)((e0.u >> 31) | (e1.u >> 31) << 1 | (e2.u >> 31) << 2 | (e3.u >> 31) << 3 | (e4.u >> 31) << 4); \
    })
    if (use_oc) {
        const u8 *vp = vb + po;
        for (u32 v = 0; v < nvtx; v++, vp += vs) {
            oc[v] = (u8)ME_OC((const s16 *)vp);
        }
    }
    for (u32 t = 0; t + 2 < ni; t += 3) {
        u32 o0, o1, o2;
        if (use_oc && ix[t] < nvtx && ix[t + 1] < nvtx && ix[t + 2] < nvtx) {
            o0 = oc[ix[t]];
            o1 = oc[ix[t + 1]];
            o2 = oc[ix[t + 2]];
            /* clip cells (nv 0) and stray indices: the same codes inline (pd was 1.4 % on the device) */
        } else {
            o0 = ME_OC((const s16 *)(vb + ix[t] * vs + po));
            o1 = ME_OC((const s16 *)(vb + ix[t + 1] * vs + po));
            o2 = ME_OC((const s16 *)(vb + ix[t + 2] * vs + po));
        }
        if (o0 & o1 & o2) {
            continue; /* outside one plane entirely */
        }
        if (!(o0 | o1 | o2)) {
            keep[nk++] = ix[t];
            keep[nk++] = ix[t + 1];
            keep[nk++] = ix[t + 2];
            continue;
        }
        f32 pp[3][3], d[3][5];
        int bad[5] = {0, 0, 0, 0, 0};
        unsigned outside = 0;
        for (int a = 0; a < 3; a++) {
            const s16 *ps = (const s16 *)(vb + ix[t + a] * vs + po);
            for (int q = 0; q < 3; q++) {
                pp[a][q] = ps[q] * k;
            }
            for (int q = 0; q < 5; q++) {
                d[a][q] = pd(pl[q], pp[a]);
                if (d[a][q] < 0.0f) {
                    bad[q]++;
                    outside |= 1u << q;
                }
            }
        }
        int rej = 0;
        for (int q = 0; q < 5; q++) {
            if (bad[q] == 3) {
                rej = 1;
            }
        }
        if (rej) {
            continue; /* outside one plane entirely */
        }
        for (int q = 0; q < 4 && !rej; q++) {
            if (pd(c->sp[q], pp[0]) < 0.0f && pd(c->sp[q], pp[1]) < 0.0f && pd(c->sp[q], pp[2]) < 0.0f) {
                rej = 1;
            }
        }
        if (rej) {
            continue; /* not on the screen: no cutting, no drawing */
        }
        if (!outside || nn + 18 > c->out_cap) {
            keep[nk++] = ix[t];
            keep[nk++] = ix[t + 1];
            keep[nk++] = ix[t + 2];
            continue;
        }
        int cnt = 3, cur = 0;
        for (int a = 0; a < 3; a++) {
            clip_vertex_read(&poly[a], vb, ix[t + a], col, nrm, vs, po, k);
        }
        /* Planes containing the original triangle only copy it. Start at
         * the first cut, then retain the original order for new vertices. */
        for (int q = 31 - __builtin_clz(outside); q >= 0 && cnt >= 3; q--) {
            int nc = 0;
            MeCV *src = poly + cur * 10, *dst = poly + (cur ^ 1) * 10;
            f32 da = pd(pl[q], src[0].p);
            for (int a = 0; a < cnt; a++) {
                const MeCV *A = &src[a], *B = a + 1 == cnt ? src : A + 1;
                f32 db = pd(pl[q], B->p);
                if (da >= 0.0f) {
                    clip_vertex_copy(&dst[nc++], A);
                }
                if ((da >= 0.0f) != (db >= 0.0f)) {
                    f32 u = da / (da - db);
                    MeCV *o = &dst[nc++];
                    for (int a2 = 0; a2 < 3; a2++) {
                        o->p[a2] = A->p[a2] + (B->p[a2] - A->p[a2]) * u;
                        o->n[a2] = A->n[a2] + (B->n[a2] - A->n[a2]) * u;
                    }
                    for (int a2 = 0; a2 < 2; a2++) {
                        o->uv[a2] = A->uv[a2] + (B->uv[a2] - A->uv[a2]) * u;
                    }
                    for (int a2 = 0; a2 < 4; a2++) {
                        o->c[a2] = A->c[a2] + (B->c[a2] - A->c[a2]) * u;
                    }
                }
                da = db;
            }
            cnt = nc;
            cur ^= 1;
        }
        MeCV *res = poly + cur * 10;
        for (int a = 1; a + 1 < cnt; a++) {
            clip_vertex_write(nv + (nn++) * vs, &res[0], col, nrm, vs, po, k);
            clip_vertex_write(nv + (nn++) * vs, &res[a], col, nrm, vs, po, k);
            clip_vertex_write(nv + (nn++) * vs, &res[a + 1], col, nrm, vs, po, k);
        }
    }
    c->nk = nk;
    c->nn = nn;
    c->use_oc = use_oc;
}
#undef ME_OC

/* a clip job: outputs from the list's arena half, then the sublist the CPU's CALL points at. No room: the part is
 * drawn unclipped (as nr_clip_part's caller does when the vertex pool is full). */
/* The red bytes, with holes of a single pixel closed: at most the farthest neighbour's depth (cracks between wall
 * pieces kept whole houses visible, r101; such a hole is ~5 screen pixels). Must be quick: the characters are tested
 * right after the frame starts, and a test before the pyramid is ready counts as visible (2026-12-22: 19 a frame did).
 */
static u8 occl_red[OCCL_H][OCCL_W] __attribute__((aligned(64)));
void me_occl_run(const MeOccl *o)
{
    const u32 *s = o->src;
    u8 *d = o->dst;
    for (int y = 0; y < OCCL_H; y++) {
        for (int x = 0; x < OCCL_W; x++) {
            occl_red[y][x] = (u8)*s++;
        }
    }
    for (int y = 1; y < OCCL_H - 1; y++) {
        const u8 *a = occl_red[y - 1], *c = occl_red[y + 1];
        u8 *b = occl_red[y];
        for (int x = 1; x < OCCL_W - 1; x++) {
            u32 v = b[x];
            if (v <= b[x - 1] || v <= b[x + 1] || v <= a[x] || v <= c[x]) {
                continue;
            }
            u32 m = 0;
            const u8 nb[8] = {a[x - 1], a[x], a[x + 1], b[x - 1], b[x + 1], c[x - 1], c[x], c[x + 1]};
            for (int k = 0; k < 8; k++) {
                m = nb[k] > m ? nb[k] : m;
            }
            if (m < v) {
                b[x] = (u8)m;
            }
        }
    }
    {
        u32 *f = (u32 *)(o->dst + OCCL_LEVELS);
        const u32 *r = (const u32 *)occl_red[0];
        for (int i = 0; i < OCCL_W * OCCL_H / 4; i++) {
            f[i] = r[i];
        }
    }
    for (int y = 0; y < OCCL_H / 2; y++) {
        const u8 *a = occl_red[2 * y], *b = occl_red[2 * y + 1];
        for (int x = 0; x < OCCL_W / 2; x++, a += 2, b += 2) {
            u8 m = a[0] > a[1] ? a[0] : a[1], n = b[0] > b[1] ? b[0] : b[1];
            d[y * (OCCL_W / 2) + x] = m > n ? m : n;
        }
    }
    for (int w = OCCL_W / 2, h = OCCL_H / 2; w > 8; w >>= 1, h >>= 1) {
        u8 *n = d + w * h;
        for (int y = 0; y < h / 2; y++) {
            for (int x = 0; x < w / 2; x++) {
                const u8 *a = d + 2 * y * w + 2 * x, *b = a + w;
                u8 m = a[0];
                if (a[1] > m) {
                    m = a[1];
                }
                if (b[0] > m) {
                    m = b[0];
                }
                if (b[1] > m) {
                    m = b[1];
                }
                n[y * (w / 2) + x] = m;
            }
        }
        d = n;
    }
}

void me_job_run(MeJob *j, u32 *cursor, u8 *const *arena)
{
    MeClip *c = &j->c;
    u8 *base = arena[j->list];
    if (j->reset) {
        cursor[j->list] = 0;
    }
    u32 cur = cursor[j->list], kb = (c->ni * 2 + 15) & ~15u;
    u32 *s = j->sub;
    int w = 0;
    if (cur + kb + 18 * (u32)c->vs > ME_ARENA) {
        c->keep = 0;
        c->out = 0;
        c->nk = c->ni;
        c->nn = 0;
        c->use_oc = 0;
        s[w++] = GECMD(0x12, j->vt | GU_INDEX_16BIT);
        s[w++] = GEBASE(c->ix);
        s[w++] = GECMD(0x02, c->ix);
        s[w++] = GEBASE(c->ge_vb);
        s[w++] = GECMD(0x01, c->ge_vb);
        s[w++] = GECMD(0x04, (GU_TRIANGLES << 16) | c->ni);
    } else {
        u32 cap = (ME_ARENA - cur - kb) / (u32)c->vs;
        c->keep = (u16 *)(base + cur);
        c->out = base + cur + kb;
        c->out_cap = cap < ME_CLIP_VERTS ? cap : ME_CLIP_VERTS;
        me_clip_run(c);
        cursor[j->list] = cur + kb + ((c->nn * (u32)c->vs + 15) & ~15u);
        if (c->nk) {
            s[w++] = GECMD(0x12, j->vt | GU_INDEX_16BIT);
            s[w++] = GEBASE(c->keep);
            s[w++] = GECMD(0x02, c->keep);
            s[w++] = GEBASE(c->ge_vb);
            s[w++] = GECMD(0x01, c->ge_vb);
            s[w++] = GECMD(0x04, (GU_TRIANGLES << 16) | c->nk);
        }
        if (c->nn) {
            s[w++] = GECMD(0x12, j->vt);
            s[w++] = GEBASE(c->out);
            s[w++] = GECMD(0x01, c->out);
            s[w++] = GECMD(0x04, (GU_TRIANGLES << 16) | c->nn);
        }
    }
    s[w++] = GECMD(0x0B, 0); /* RET */
}

/* ---- falling leaves (gx/leaves.inl) ---- */
#define LEAF_BOX 5000.0f  /* half the box ahead of the camera; vertically half of that */
#define LEAF_LENGTH 48.0f /* half */
#define LEAF_WIDTH 24.0f
/* sine of t turns (t >= 0), a parabola per half: off by at most 6 % */
static inline f32 leaf_wave(f32 t)
{
    t -= (f32)(int)t;
    return t < 0.5f ? 16.0f * t * (0.5f - t) : -16.0f * (t - 0.5f) * (1.0f - t);
}
static inline f32 leaf_random(MeLeaves *b) /* 0..1 */
{
    b->random = b->random * 0x19660Du + 0x3C6EF35Fu;
    return (f32)(b->random >> 16) * (1.0f / 65536.0f);
}
/* areaHitCheck_xz4 (area.cpp), the check of the game's rain */
static int leaf_indoors(const MeLeaves *b, const f32 *p)
{
    for (u32 i = 0; i < b->rooms; i++) {
        const f32 *r = b->room[i], *q = r + 2;
        if (p[1] >= r[0] && p[1] < r[1] && (q[6] - q[0]) * (p[2] - q[1]) <= (q[7] - q[1]) * (p[0] - q[0]) &&
            (q[2] - q[0]) * (p[2] - q[1]) >= (q[3] - q[1]) * (p[0] - q[0]) &&
            (q[6] - q[4]) * (p[2] - q[5]) >= (q[7] - q[5]) * (p[0] - q[4]) &&
            (q[2] - q[4]) * (p[2] - q[5]) <= (q[3] - q[5]) * (p[0] - q[4])) {
            return 1;
        }
    }
    return 0;
}
void me_leaves_run(MeLeaves *b)
{
    static const f32 tint[4][3] = {{205, 130, 60}, {165, 95, 45}, {195, 160, 85}, {130, 85, 50}};
    int scatter = b->made != b->serial;
    b->made = b->serial;
    LeafVertex *v = b->out;
    for (int i = 0; i < LEAF_MAX; i++) {
        f32 *p = b->leaf[i].p;
        if (scatter) {
            for (int a = 0; a < 3; a++) {
                p[a] = b->center[a] + (leaf_random(b) * 2.0f - 1.0f) * (a == 1 ? LEAF_BOX * 0.5f : LEAF_BOX);
            }
            b->leaf[i].turn = leaf_random(b);
            b->leaf[i].tumble = leaf_random(b);
            b->leaf[i].speed = 0.7f + 0.6f * leaf_random(b);
        }
        f32 speed = b->leaf[i].speed, turn = b->leaf[i].turn + 0.006f * speed,
            tumble = b->leaf[i].tumble + 0.017f * speed;
        turn -= (f32)(int)turn;
        tumble -= (f32)(int)tumble;
        b->leaf[i].turn = turn;
        b->leaf[i].tumble = tumble;
        /* a glide to and fro across the turn, slower at its ends; a light wind along +x */
        f32 st = leaf_wave(turn), ct = leaf_wave(turn + 0.25f), sway = leaf_wave(tumble),
            flat = leaf_wave(tumble + 0.25f);
        p[0] += 6.0f + 16.0f * sway * ct * speed;
        p[1] -= (13.0f + 9.0f * sway * sway) * speed;
        p[2] += 16.0f * sway * st * speed;
        f32 d[3], size = 1.0f;
        for (int a = 0; a < 3; a++) {
            f32 half = a == 1 ? LEAF_BOX * 0.5f : LEAF_BOX;
            d[a] = p[a] - b->center[a];
            if (d[a] > half || d[a] < -half) { /* back in on the other side; after a camera jump anywhere */
                d[a] += d[a] > 0.0f ? -2.0f * half : 2.0f * half;
                if (d[a] > half || d[a] < -half) {
                    d[a] = (leaf_random(b) * 2.0f - 1.0f) * half;
                }
                p[a] = b->center[a] + d[a];
            }
            f32 edge = (half - (d[a] < 0.0f ? -d[a] : d[a])) * (1.0f / 600.0f); /* grows in from the sides */
            size = edge < size ? edge : size;
        }
        f32 ex = p[0] - b->eye[0], ey = p[1] - b->eye[1], ez = p[2] - b->eye[2];
        size *= b->grow;
        if (ex * ex + ey * ey + ez * ez < 600.0f * 600.0f || leaf_indoors(b, p)) {
            size = 0.0f; /* not as a wall in front of the lens, not under a roof */
        }
        /* along the leaf, across it (rolled by the sway), its normal */
        f32 tilt = 0.5f * flat, level = 1.0f - 0.5f * tilt * tilt, roll = 0.8f * sway,
            even = 1.0f - 0.45f * roll * roll;
        f32 along[3] = {ct * level, tilt, st * level}, up[3] = {-ct * tilt, level, -st * tilt},
            side[3] = {-st, 0.0f, ct};
        f32 length = LEAF_LENGTH * size, width = LEAF_WIDTH * size;
        s16 corner[4][3]; /* tip, stem, left, right */
        for (int a = 0; a < 3; a++) {
            f32 across = (side[a] * even + up[a] * roll) * width, fold = up[a] * width * 0.35f;
            corner[0][a] = (s16)(d[a] + along[a] * length);
            corner[1][a] = (s16)(d[a] - along[a] * length);
            corner[2][a] = (s16)(d[a] + across + fold);
            corner[3][a] = (s16)(d[a] - across + fold);
        }
        for (int half = 0; half < 2; half++) { /* the halves catch the light differently */
            f32 shade = 0.75f + (half ? 0.25f : -0.25f) * roll * 1.2f;
            u32 color = 0xFF000000u;
            for (int a = 0; a < 3; a++) {
                f32 c = tint[i & 3][a] * b->light[a] * shade;
                color |= (u32)(c > 255.0f ? 255.0f : c) << (8 * a);
            }
            for (int k = 0; k < 3; k++, v++) {
                const s16 *c = corner[k == 2 ? 2 + half : k];
                v->color = color;
                v->x = c[0];
                v->y = c[1];
                v->z = c[2];
            }
        }
    }
}

/* ---- waves on water (gx/water_ripples.inl) ----
 * The wave equation on a torus: a cell's place in the field is its world cell modulo the size, so the field moves with
 * the camera without copying; cells that come in start still. */
#define RIPPLE_MASK (RIPPLE_CELLS - 1)
#define RIPPLE_AT(h, x, z) ((h)[((z) & RIPPLE_MASK) * RIPPLE_CELLS + ((x) & RIPPLE_MASK)])
void me_ripples_run(MeRipples *b)
{
    int still = b->made != b->serial, first_x = b->x, first_z = b->z;
    if (still) {
        b->turn = 0;
        b->old_x = first_x;
        b->old_z = first_z;
    }
    /* after the reset: with the turn before it the next step read the two fields the wrong way round */
    f32 *now = b->height[b->turn & 1], *next = b->height[~b->turn & 1];
    int dx = first_x - b->old_x;
    for (int z = first_z; z < first_z + RIPPLE_CELLS; z++) {
        int new_row = still || z < b->old_z || z >= b->old_z + RIPPLE_CELLS;
        if (!new_row && !dx) {
            continue;
        }
        for (int x = first_x; x < first_x + RIPPLE_CELLS; x++) {
            if (new_row || x < b->old_x || x >= b->old_x + RIPPLE_CELLS) {
                RIPPLE_AT(now, x, z) = 0.0f;
                RIPPLE_AT(next, x, z) = 0.0f;
            }
        }
    }
    b->made = b->serial;
    b->old_x = first_x;
    b->old_z = first_z;
    b->turn++;
    for (u32 i = 0; i < b->pushes && i < RIPPLE_PUSHES; i++) { /* a soft dent of 3 x 3 cells */
        for (int z = -1; z <= 1; z++) {
            for (int x = -1; x <= 1; x++) {
                RIPPLE_AT(now, b->push[i].x + x, b->push[i].z + z) -= b->push[i].power * (x && z   ? 0.25f
                                                                                          : x || z ? 0.5f
                                                                                                   : 1.0f);
            }
        }
    }
    for (int z = first_z + 1; z < first_z + RIPPLE_CELLS - 1; z++) {
        const f32 *row = &now[(z & RIPPLE_MASK) * RIPPLE_CELLS], *up = &now[((z - 1) & RIPPLE_MASK) * RIPPLE_CELLS],
                  *down = &now[((z + 1) & RIPPLE_MASK) * RIPPLE_CELLS];
        f32 *to = &next[(z & RIPPLE_MASK) * RIPPLE_CELLS];
        for (int x = first_x + 1; x < first_x + RIPPLE_CELLS - 1; x++) {
            int i = x & RIPPLE_MASK;
            f32 h =
                0.25f * (row[(x - 1) & RIPPLE_MASK] + row[(x + 1) & RIPPLE_MASK] + up[i] + down[i]) + row[i] - to[i];
            to[i] = h * 0.95f;
        }
    }
    /* a vertex is a cell; colour: the slope toward the eye, light or dark. Fades out toward the field's edge */
    RippleVertex *v = b->out;
    u32 quads = 0;
    static const u8 corner[6][2] = {{0, 0}, {1, 0}, {0, 1}, {0, 1}, {1, 0}, {1, 1}};
    u32 color[2][RIPPLE_CELLS];
    s16 lift[2][RIPPLE_CELLS];
    for (int z = 1; z < RIPPLE_CELLS - 1; z++) {
        int wz = first_z + z;
        const f32 *row = &next[(wz & RIPPLE_MASK) * RIPPLE_CELLS], *up = &next[((wz - 1) & RIPPLE_MASK) * RIPPLE_CELLS],
                  *down = &next[((wz + 1) & RIPPLE_MASK) * RIPPLE_CELLS];
        u32 *c = color[z & 1];
        s16 *l = lift[z & 1];
        int edge_z = z < RIPPLE_CELLS - 1 - z ? z : RIPPLE_CELLS - 1 - z;
        for (int x = 1; x < RIPPLE_CELLS - 1; x++) {
            int wx = first_x + x, i = wx & RIPPLE_MASK, edge = x < RIPPLE_CELLS - 1 - x ? x : RIPPLE_CELLS - 1 - x;
            edge = edge < edge_z ? edge : edge_z;
            f32 slope = (row[(wx - 1) & RIPPLE_MASK] - row[(wx + 1) & RIPPLE_MASK]) * b->toward[0] +
                        (up[i] - down[i]) * b->toward[1];
            f32 steep = slope < 0.0f ? -slope : slope;
            f32 a = 150.0f * (steep - 0.008f) / (steep + 0.05f); /* wading: slopes of 0.02 to 0.2, a splash up to 0.4 */
            a *= edge > 8 ? 1.0f : (f32)(edge - 1) * (1.0f / 8.0f);
            c[x] = a < 1.0f ? 0 : (u32)a << 24 | (slope > 0.0f ? b->light : 0);
            f32 h = row[i] * 30.0f;
            l[x] = (s16)(15.0f + (h > 40.0f ? 40.0f : h < -10.0f ? -10.0f : h));
        }
        for (int x = 1; z > 1 && x < RIPPLE_CELLS - 2; x++) { /* the row of cells between z - 1 and z */
            const u32 *c0 = color[~z & 1], *c1 = color[z & 1];
            if (!((c0[x] | c0[x + 1] | c1[x] | c1[x + 1]) >> 24)) {
                continue;
            }
            if (quads == RIPPLE_QUADS) {
                break;
            }
            quads++;
            for (int k = 0; k < 6; k++, v++) {
                int px = x + corner[k][0], pz = z - 1 + corner[k][1];
                v->color = color[pz & 1][px];
                v->x = (s16)(px * RIPPLE_SIZE);
                v->y = lift[pz & 1][px];
                v->z = (s16)(pz * RIPPLE_SIZE);
            }
        }
    }
    b->quads = quads;
}

/* ---- the sound mixer: replaces __sceSasCore ----
 * VAG as sndconv.c decodes it (low nibble first), the frame flags as SAS reads them (4 loop start, bit 1 repeat, bit 0
 * end), linear interpolation for the pitch, the SAS SimpleADSR attack 0x80FF (exponential, rate 0: full in 6 samples),
 * sustain at full, and a short exponential release (~7 ms; AX key-off is immediate on the GameCube, this only avoids
 * the click). */
static const s32 VF0[5] = {0, 60, 115, 98, 122}, VF1[5] = {0, 0, -52, -55, -60};

static s32 decode_voice_block(MeVoiceSt *s, u32 me, u32 loop)
{
    if (s->end) {
        return 0;
    }
    if (s->nib == 28) {
        if (s->fl & 1) { /* the frame just played was the last one */
            if ((s->fl & 2) && loop && s->lp) {
                s->fp = s->lp; /* a one-shot ends at the loop-end frame */
            } else {
                s->end = 1;
                return 0;
            }
        }
        if (s->fp >= s->ep) {
            s->end = 1;
            return 0;
        }
        if (me && !((u32)s->fp & 63)) {
            meCoreDcacheInvalidateRange((void *)s->fp, 64);
        }
        u32 h = s->fp[0];
        s->shift = 12 - (s32)(h & 15);
        s->filt = (s32)(h >> 4);
        if (s->filt > 4) {
            s->filt = 0;
        }
        s->fl = s->fp[1];
        if (s->fl & 4) {
            s->lp = s->fp;
        }
        s->nib = 0;
        s->fp += 16;
    }
    u32 b = s->fp[-14 + (s->nib >> 1)];
    s32 n = (s32)((s->nib & 1) ? b >> 4 : b & 15);
    n = (n ^ 8) - 8;
    s->nib++;
    s32 y =
        ((VF0[s->filt] * s->s1 + VF1[s->filt] * s->s2 + 32) >> 6) + (s->shift >= 0 ? n << s->shift : n >> -s->shift);
    y = y > 32767 ? 32767 : y < -32768 ? -32768 : y;
    s->s2 = s->s1;
    s->s1 = y;
    return y;
}

/* music (P2): one raw ring entry (left + right VAG frame) decoded into s->buf */
static void mus_frame(MeMusSt *s, const MeMusIn *in, u32 me)
{
    const u8 *e = in->raw + (s->rd & in->mask) * 32;
    /* every entry: the CPU may have filled the other half of the line since */
    if (me) {
        meCoreDcacheInvalidateRange((void *)((u32)e & ~63u), 64);
    }
    u32 m = e[1], k0 = m & 31, kn = e[17];
    if (kn > 28) {
        kn = 28;
    }
    if (m & 0x80) {
        s->h[0][0] = in->h0[0][0];
        s->h[0][1] = in->h0[0][1];
        s->h[1][0] = in->h0[1][0];
        s->h[1][1] = in->h0[1][1];
    } else if (m & 0x40) {
        s->h[0][0] = s->h[0][1] = s->h[1][0] = s->h[1][1] = 0;
    }
    for (u32 c = 0; c < 2; c++) {
        const u8 *fr = e + c * 16;
        s32 sh = 12 - (fr[0] & 15), fl = fr[0] >> 4, s1 = s->h[c][0], s2 = s->h[c][1];
        if (fl > 4) {
            fl = 0;
        }
        s32 a = VF0[fl], bb = VF1[fl];
        s16 *o = s->buf + c;
        for (u32 k = 0; k < 28; k++) {
            u32 b = fr[2 + (k >> 1)];
            s32 nib = (s32)((k & 1) ? b >> 4 : b & 15);
            s32 y = ((a * s1 + bb * s2 + 32) >> 6) + ((((nib ^ 8) - 8) << 12) >> (12 - sh));
            y = y > 32767 ? 32767 : y < -32768 ? -32768 : y;
            s2 = s1;
            s1 = y;
            if (k >= k0 && k < kn) {
                *o = (s16)y;
                o += 2;
            }
        }
        s->h[c][0] = s1;
        s->h[c][1] = s2;
    }
    s->nl = kn > k0 ? kn - k0 : 0;
    s->pl = 0;
    s->rd++;
}

static void mix_music(const MeMixJob *j)
{
    const u32 n = j->n;
    for (u32 i = 0; i < j->nmus; i++) {
        const MeMusIn *in = &j->mus_in[i];
        MeMusSt *s = &j->mus_st[i];
        if (s->on != in->on) {
            s->on = in->on;
            s->rd = s->played = s->nl = s->pl = 0;
            s->h[0][0] = s->h[0][1] = s->h[1][0] = s->h[1][1] = 0;
        }
        s->miss = 0;
        if (!in->play) {
            continue;
        }
        s32 gq = in->g0, dq = (in->g1 - in->g0) / (s32)n;
        s16 *o = j->out;
        u32 k = 0;
        for (; k < n; k++, gq += dq) {
            while (s->pl >= s->nl && s->rd != in->wr) {
                mus_frame(s, in, j->me);
            }
            if (s->pl >= s->nl) {
                break; /* the ring ran dry */
            }
            s32 l = o[2 * k] + ((s->buf[2 * s->pl] * gq) >> 15),
                r = o[2 * k + 1] + ((s->buf[2 * s->pl + 1] * gq) >> 15);
            o[2 * k] = (s16)(l > 32767 ? 32767 : l < -32768 ? -32768 : l);
            o[2 * k + 1] = (s16)(r > 32767 ? 32767 : r < -32768 ? -32768 : r);
            s->pl++;
        }
        s->played += k;
        s->miss = n - k;
    }
}

/* stereo frames per pass: the s32 accumulator (1 KB) stays in the cache */
#define MIX_BLK 128
void me_mix_run(const MeMixJob *j)
{
    const u32 n = j->n, me = j->me, nv = j->nv;
    s32 *acc = j->acc;
    for (u32 v = 0; v < nv; v++) {
        const MeVoiceIn *in = &j->in[v];
        MeVoiceSt *s = &j->st[v];
        if (s->on != in->on) { /* key on */
            s->on = in->on;
            s->end = 0;
            s->phase = 1;
            s->env = 0;
            s->fp = in->vag;
            s->ep = in->vag + in->frames * 16;
            s->lp = 0;
            s->fl = 0;
            s->nib = 28;
            s->s1 = s->s2 = 0;
            s->frac = 0;
            if (me && ((u32)s->fp & 63)) {
                meCoreDcacheInvalidateRange((void *)((u32)s->fp & ~63u), 64);
            }
            s->cur = decode_voice_block(s, me, in->loop);
            s->nxt = decode_voice_block(s, me, in->loop);
        }
        if (s->phase && in->off) {
            s->phase = 3;
        }
    }
    for (u32 b0 = 0; b0 < n; b0 += MIX_BLK) {
        const u32 bn = n - b0 < MIX_BLK ? n - b0 : MIX_BLK;
        for (u32 k = 0; k < 2 * bn; k++) {
            acc[k] = 0;
        }
        for (u32 v = 0; v < nv; v++) {
            MeVoiceSt *s = &j->st[v];
            u32 ph = s->phase;
            const MeVoiceIn *in = &j->in[v];
            if (!ph || !in->pitch) { /* pitch 0: paused (snd.c voice_pause) */
                continue;
            }
            const s32 pitch = in->pitch, vl = in->vl, vr = in->vr;
            const u32 loop = in->loop;
            s32 cur = s->cur, nxt = s->nxt, frac = s->frac, env = s->env;
            u32 k = 0;
            if (ph == 2) { /* sustain: no envelope */
                for (; k < bn; k++) {
                    s32 x = cur + (((nxt - cur) * frac) >> 12);
                    acc[2 * k] += (x * vl) >> 12;
                    acc[2 * k + 1] += (x * vr) >> 12;
                    for (frac += pitch; frac >= 0x1000; frac -= 0x1000) {
                        cur = nxt;
                        nxt = decode_voice_block(s, me, loop);
                    }
                    if (s->end && cur == 0 && nxt == 0) {
                        ph = 0;
                        break;
                    }
                }
            } else {
                for (; k < bn; k++) {
                    if (ph == 1) {
                        env += env < 0x6000 ? 0x3800 : 0xE00;
                        if (env >= 0x7FFF) {
                            env = 0x7FFF;
                            ph = 2;
                        }
                    } else if (ph == 3) {
                        env -= (env >> 5) + 1;
                        if (env <= 0) {
                            env = 0;
                            ph = 0;
                            break;
                        }
                    }
                    s32 x = cur + (((nxt - cur) * frac) >> 12);
                    x = (x * env) >> 15;
                    acc[2 * k] += (x * vl) >> 12;
                    acc[2 * k + 1] += (x * vr) >> 12;
                    for (frac += pitch; frac >= 0x1000; frac -= 0x1000) {
                        cur = nxt;
                        nxt = decode_voice_block(s, me, loop);
                    }
                    if (s->end && cur == 0 && nxt == 0) {
                        ph = 0;
                        break;
                    }
                }
            }
            s->cur = cur;
            s->nxt = nxt;
            s->frac = frac;
            s->env = env;
            s->phase = ph;
            if (!ph) {
                s->end = 1;
            }
        }
        s16 *o = j->out + 2 * b0;
        for (u32 k = 0; k < 2 * bn; k++) {
            s32 x = acc[k];
            o[k] = (s16)(x > 32767 ? 32767 : x < -32768 ? -32768 : x);
        }
    }
    if (j->nmus) {
        mix_music(j);
    }
}

/* ---- the ME side ---- */
static u8 me_oc[ME_OC_MAX] __attribute__((aligned(64)));
static MeCV me_poly[20] __attribute__((aligned(64)));
/* [0..1] used; a whole cache line: as u32[2] it shared a line with CPU globals (me_mode, me_st_tris): the ME's
 * write-back of that line put stale CPU values back (OSD tris grew to 200k/frame) and the CPU's could rewind the ME's
 * arena cursor */
static u32 me_cursor[16] __attribute__((aligned(64)));
/* ~0.25 ms each: the firmware's SAS/ATRAC calls wait for the task */
#define ME_JOBS_PER_TASK 3

static inline void dcache_invalidate(const void *p, u32 n)
{
    if (n) {
        meCoreDcacheInvalidateRange((void *)((u32)p & ~63u), (((u32)p & 63u) + n + 63u) & ~63u);
    }
}
static inline void dcache_writeback(const void *p, u32 n)
{
    if (n) {
        meCoreDcacheWritebackRange((void *)((u32)p & ~63u), (((u32)p & 63u) + n + 63u) & ~63u);
    }
}

/* ME-side address guard: the custom core lifts the ME's RAM / register limits, so a bad pointer in a job
 * would let the ME write kernel memory or hardware registers. Every output range must lie in VRAM or user RAM. */
static inline int me_addr_ok(const void *p, u32 n)
{
    u32 a = (u32)p & 0x1FFFFFFFu; /* cached / uncached alias alike */
    return (a >= 0x04000000u && a + n <= 0x04200000u) || (a >= 0x08800000u && a + n <= 0x0C000000u);
}
static int me_job_ok(const MeCtl *ctl, const MeJob *j)
{
    if (j->kind == ME_JOB_CLIP) {
        return j->list < 2 && me_addr_ok(j->sub, ME_SUB_WORDS * 4) && me_addr_ok(ctl->arena[j->list], ME_ARENA);
    }
    if (j->kind == ME_JOB_SAT) {
        return me_addr_ok(j->sat, sizeof *j->sat) && !((u32)j->sat & 63);
    }
    if (j->kind == ME_JOB_OT) {
        return me_addr_ok(j->ot, sizeof *j->ot) && !((u32)j->ot & 63);
    }
    if (j->kind == ME_JOB_ROUTE) {
        return me_addr_ok(j->route, sizeof *j->route) && !((u32)j->route & 63);
    }
    if (j->kind == ME_JOB_OCCL) {
        return me_addr_ok(j->o.dst, OCCL_PYR) && me_addr_ok(j->o.done, 4);
    }
    if (j->kind == ME_JOB_POSE) {
        return me_addr_ok(j->pose, sizeof *j->pose) && !((u32)j->pose & 63);
    }
    if (j->kind == ME_JOB_LEAVES) {
        return me_addr_ok(j->leaves, sizeof *j->leaves) && !((u32)j->leaves & 63);
    }
    if (j->kind == ME_JOB_RIPPLES) {
        return me_addr_ok(j->ripples, sizeof *j->ripples) && !((u32)j->ripples & 63);
    }
    if (j->kind == ME_JOB_BONE_PROBE || j->kind == ME_JOB_BLEND_PROBE) {
        return j->bones.count <= 4096 && me_addr_ok(j->bones.words, j->bones.count * sizeof *j->bones.words);
    }
    return 1;
}

/* one pass over the mixer request and up to max ring jobs; 1 when it did any work. The MIST task (me_task) and the
 * reset-vector worker (me_worker_loop, the default) share it. */
/* the sound mix request: served when pending (the audio thread sleeps on it). 1 when it mixed. */
static int me_pass_mix(MeCtl *ctl)
{
    int did = 0;
    MeMix *mx = ctl->mix;
    if (mx) { /* the sound mix first: the audio thread waits for it */
        dcache_invalidate(mx, sizeof *mx);
        if (mx->req != mx->done &&
            !(me_addr_ok(mx->job.out, mx->job.n * 4) && me_addr_ok(mx->job.st, mx->job.nv * sizeof *mx->job.st) &&
              (!mx->job.nmus || me_addr_ok(mx->job.mus_st, mx->job.nmus * sizeof *mx->job.mus_st)))) {
            /* bad mix request: served empty, the CPU's timeout path does not fire */
            ctl->bad++;
            mx->done = mx->req;
            dcache_writeback((const void *)&mx->done, 64);
        } else if (mx->req != mx->done) {
            const MeMixJob *mj = &mx->job;
            dcache_invalidate(mj->in, mj->nv * sizeof *mj->in);
            dcache_invalidate(mj->st, mj->nv * sizeof *mj->st);
            dcache_invalidate(mj->mus_in, mj->nmus * sizeof *mj->mus_in);
            dcache_invalidate(mj->mus_st, mj->nmus * sizeof *mj->mus_st);
            me_mix_run(mj);
            dcache_writeback(mj->st, mj->nv * sizeof *mj->st);
            dcache_writeback(mj->mus_st, mj->nmus * sizeof *mj->mus_st);
            dcache_writeback(mj->out, mj->n * 4);
            mx->done = mx->req;
            dcache_writeback((const void *)&mx->done, 64);
            ctl->mixes++;
            did = 1;
        }
    }
    return did;
}

static int run_pending_jobs(MeCtl *ctl, int max)
{
    dcache_invalidate(ctl, sizeof *ctl);
    int did = me_pass_mix(ctl);
    u32 rd = ctl->rd, wr = ctl->wr;
    for (int n = 0; rd != wr && n < max; n++) {
        /* meoff round 2: the mix request between two jobs too, not only before a batch (a 16-job clip burst
         * held the audio thread for the whole batch). ME_CTL_MIX_BATCH (meoff 0x1): the old order. */
        if (n && !(ctl->flags & ME_CTL_MIX_BATCH)) {
            MeMix *mx = ctl->mix;
            if (mx) {
                dcache_invalidate(mx, sizeof *mx);
                if (mx->req != mx->done && me_pass_mix(ctl)) {
                    ctl->mix_between++;
                }
            }
        }
        did = 1;
        MeJob *j = &ctl->jobs[rd % ME_RING];
        dcache_invalidate(j, sizeof *j);
        /* skipped and counted (the CPU logs ctl->bad); a clip job's sublist (if it is valid) returns at once */
        if (!me_job_ok(ctl, j)) {
            ctl->bad++;
            if (j->kind == ME_JOB_CLIP && me_addr_ok(j->sub, 4)) {
                j->sub[0] = 0x0Bu << 24;
                dcache_writeback(j->sub, 4);
            }
        } else if (j->kind == ME_JOB_CLIP) {
            MeClip *c = &j->c;
            dcache_invalidate(c->vb, c->nv * (u32)c->vs);
            dcache_invalidate(c->ix, c->ni * 2);
            c->oc = me_oc;
            c->poly = me_poly;
            me_job_run(j, me_cursor, ctl->arena);
            if (c->keep) {
                dcache_writeback(c->keep, c->nk * 2);
            }
            if (c->out) {
                dcache_writeback(c->out, c->nn * (u32)c->vs);
            }
            dcache_writeback(j->sub, ME_SUB_WORDS * 4);
            dcache_writeback(j, sizeof *j);
        } else if (j->kind == ME_JOB_SAT) {
            MeSatBatch *batch = j->sat;
            dcache_invalidate(batch, offsetof(MeSatBatch, node));
            if (batch->nodeCount <= SAT_BATCH_NODES && batch->regionCount <= SAT_BATCH_REGIONS) {
                dcache_invalidate(batch->node, batch->nodeCount * sizeof *batch->node);
                for (u32 i = 0; i < batch->regionCount; ++i) {
                    me_sat_candidates(batch, i);
                }
                dcache_writeback(batch->next, batch->regionCount * sizeof *batch->next);
                __asm__ volatile("sync" ::: "memory");
                batch->done = batch->ticket;
                dcache_writeback(&batch->done, 64);
            } else {
                ctl->bad++;
            }
        } else if (j->kind == ME_JOB_OT) {
            MeOtBatch *batch = j->ot;
            dcache_invalidate(batch, sizeof *batch);
            if (batch->count <= OT_BATCH_MAX && batch->bucketCount > 0 && batch->bucketCount < OT_BATCH_CULLED) {
                for (u32 i = 0; i < batch->count; ++i) {
                    batch->bucket[i] = me_ot_bucket(batch, i);
                }
                dcache_writeback(batch->bucket, sizeof batch->bucket);
                __asm__ volatile("sync" ::: "memory");
                batch->done = batch->ticket;
                dcache_writeback(&batch->done, 64);
            } else {
                ctl->bad++;
            }
        } else if (j->kind == ME_JOB_ROUTE) {
            MeRouteBatch *batch = j->route;
            dcache_invalidate(batch, sizeof *batch);
            if (batch->pointCount <= ROUTE_BATCH_POINTS && batch->queryCount <= ROUTE_BATCH_QUERIES) {
                for (u32 i = 0; i < batch->queryCount; ++i) {
                    me_route_rank(batch->points, batch->pointCount, &batch->queries[i], batch->result[i]);
                }
                dcache_writeback(batch->result, sizeof batch->result);
                __asm__ volatile("sync" ::: "memory");
                batch->done = batch->ticket;
                dcache_writeback(&batch->done, 64);
            } else {
                ctl->bad++;
            }
        } else if (j->kind == ME_JOB_POSE) {
            /* The one job that calls out of this file: the game's pose code (build.py me_pose: no VFPU, no calls
             * to CPU code, checked at build time). It reads and writes game memory, so nothing stale may be in this
             * cache before and nothing dirty after: the whole cache both times. */
            MePoseBatch *b = j->pose;
            meCoreDcacheWritebackInvalidateAll();
            u32 n = b->count;
            int ok = n <= ME_POSE_MAX;
            for (u32 i = 0; ok && i < n; i++) {
                ok = me_addr_ok(b->model[i], 0x400) && !((u32)b->model[i] & 3);
            }
            if (ok) {
                me_MotionPoseBatch(b->model, (int)n);
                meCoreDcacheWritebackInvalidateAll();
                __asm__ volatile("sync" ::: "memory");
                ((volatile MePoseBatch *)((u32)b | 0x40000000u))->done = b->ticket;
            } else {
                ctl->bad++; /* the CPU's join times out and poses them */
            }
        } else if (j->kind == ME_JOB_LEAVES) {
            MeLeaves *b = j->leaves;
            dcache_invalidate(b, sizeof *b);
            u32 bytes = LEAF_MAX * LEAF_VERTICES * sizeof *b->out;
            if (me_addr_ok(b->out, bytes)) {
                me_leaves_run(b);
                dcache_writeback(b->out, bytes);
                __asm__ volatile("sync" ::: "memory");
                b->done = b->ticket;
                dcache_writeback(b->leaf, sizeof *b - offsetof(MeLeaves, leaf));
            } else {
                ctl->bad++;
            }
        } else if (j->kind == ME_JOB_RIPPLES) {
            MeRipples *b = j->ripples;
            dcache_invalidate(b, sizeof *b);
            u32 grid = RIPPLE_CELLS * RIPPLE_CELLS * sizeof(f32), bytes = RIPPLE_QUADS * 6 * sizeof *b->out;
            if (me_addr_ok(b->out, bytes) && me_addr_ok(b->height[0], grid) && me_addr_ok(b->height[1], grid)) {
                /* written back below: none of these lines is dirty here */
                dcache_invalidate(b->height[0], grid);
                dcache_invalidate(b->height[1], grid);
                me_ripples_run(b);
                dcache_writeback(b->out, b->quads * 6 * sizeof *b->out);
                dcache_writeback(b->height[0], grid);
                dcache_writeback(b->height[1], grid);
                __asm__ volatile("sync" ::: "memory");
                b->done = b->ticket;
                dcache_writeback(&b->quads, sizeof *b - offsetof(MeRipples, quads));
            } else {
                ctl->bad++;
            }
        } else if (j->kind == ME_JOB_OCCL) {
            dcache_invalidate(j->o.src, OCCL_W * OCCL_H * 4);
            me_occl_run(&j->o);
            dcache_writeback(j->o.dst, OCCL_PYR);
            *j->o.done = j->o.stamp;
            dcache_writeback(j->o.done, 4);
        } else if (j->kind == ME_JOB_BONE_PROBE || j->kind == ME_JOB_BLEND_PROBE) {
            dcache_invalidate(j->bones.mat, j->bones.count * sizeof *j->bones.mat);
            dcache_invalidate(j->bones.words, j->bones.count * sizeof *j->bones.words);
            for (u32 i = 0; i < j->bones.count; ++i) {
                if (j->kind == ME_JOB_BONE_PROBE) {
                    re4_pack_bone_words(j->bones.mat[i], j->bones.words[i], i, j->bones.scale);
                    continue;
                }
                f32 m[3][4] = {{0}};
                float total = 0;
                for (int bone = 0; bone < 3; ++bone) {
                    float rate = re4_probe_weight(i, bone, total);
                    total += rate;
                    const f32(*src)[4] = j->bones.mat[(i + 13 * bone) % j->bones.count];
                    for (int row = 0; row < 3; ++row) {
                        for (int col = 0; col < 4; ++col) {
                            m[row][col] += src[row][col] * rate;
                        }
                    }
                }
                re4_pack_bone_words(m, j->bones.words[i], i, j->bones.scale);
            }
            dcache_writeback(j->bones.words, j->bones.count * sizeof *j->bones.words);
        }
        rd++;
        ctl->rd = rd;
        ctl->nkern++;
        dcache_writeback((const void *)&ctl->rd, 64);
    }
    return did;
}

MIST_TASK(me_task, index, param, {
    MeCtl *ctl = (MeCtl *)param;
    run_pending_jobs(ctl, ME_JOBS_PER_TASK);
    ctl->ntask++;
    dcache_writeback((const void *)&ctl->rd, 64);
});

/* ME worker (default; mist.txt = off): the ME runs this loop from the reset vector (psp-media-engine-custom-core)
 * instead of the firmware's ME program: no trigger, no CPU thread. It polls the ring and the mixer request until
 * ctl->quit. */
void me_worker_loop(MeCtl *ctl)
{
    u32 idle = 0;
    for (;;) {
        if (!run_pending_jobs(ctl, 1 << 30)) {
            if (ctl->quit) {
                break; /* inv in run_pending_jobs read it fresh */
            }
            /* ~2 us idle: fewer bus reads while the ring is empty */
            for (volatile int i = 0; i < 400; i++) {
            }
            /* ME load probe (round 2): the CPU logs passes per second */
            if ((++idle & 63) == 0) {
                ctl->idle = idle;
                dcache_writeback((const void *)&ctl->rd, 64);
            }
        } else {
            ctl->ntask++;
            dcache_writeback((const void *)&ctl->rd, 64);
        }
    }
    ctl->quit_ack = 1;
    dcache_writeback((const void *)&ctl->rd, 64);
}
