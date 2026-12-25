/* gx/immediate_draw.inl: draws the vertices the game sends one by one (2D, text, effects). Part of gx.c (included
 * there, uses its statics). */
/* ------------------------------------------------------------------ immediate path
 * GXBegin batches (2D: manual, HUD, codec frame, text; screen filters, effects, shadows): the vertices the game writes
 * to the FIFO are captured big-endian (psp_prelude.h re4_wg), decoded here with the CPU position matrix, the TEV
 * reduced to texture x one colour, drawn with the GE's 3D transform (VIEW, MODEL identity). Textures: the offline GE
 * data only (tex_bind_pair / tex_bind_native); a texture without one is counted (imm: line) and the batch is not drawn.
 */
#define GE_IMM_NO_VTX /* gx.c has GeVtx */
#include "ge_imm.h"
#define IMM_CAP_LO (480 * 272 / 4)
#define IMM_CAP_HI (480 * 272 * 3 / 5)
static u32 imm_draws_folded, imm_draws_capped;
u32 imm_fill[3];
static u32 imm_draws, imm_verts, imm_texture_misses, imm_copies_skipped;

/* binds texture t (mask mk, alpha from the texture when tcc) for immediate draws: 1, or -1 (no GE texture: skip the
 * draw) */
static int imm_bind(const TexObj *t, const TexObj *mk, int tcc)
{
    if (!t || !t->img) {
        return -1;
    }
    /* the EFB copy made this (or the last) frame: the VRAM target */
    if (t->img == efb_copy_owner && stat_frames - efb_copy_frame < 2) {
        sceGuEnable(GU_TEXTURE_2D);
        ge_tex_mode(EFB_COPY_PSM, 0, 0);
        tex_img(0, 256, 256, EFB_COPY_STRIDE, (void *)(0x04000000u + efb_copy_vram_offset));
        sceGuTexFlush();
        sceGuTexFunc(GU_TFX_MODULATE, GU_TCC_RGB);
        sceGuTexFilter(GU_LINEAR, GU_LINEAR);
        sceGuTexWrap(GU_CLAMP, GU_CLAMP);
        sceGuTexScale((f32)EFB_COPY_WIDTH / 256, (f32)EFB_COPY_HEIGHT / 256);
        sceGuTexOffset(0.0f, 0.0f);
        imm_tex_ok = 0;
        ge_clut = 0;
        return 1;
    }
    /* an EFB copy (never made): stale memory, the draw is skipped (screen blur / glow passes) */
    for (int i = 0; i < 8 && copy_dst[i]; i++) {
        if (copy_dst[i] == t->img && stat_frames - copy_frame[i] < 4) {
            imm_copies_skipped++;
            return -1;
        }
    }
    static TexObj lt, lm;
    static int ltcc = -1;
    if (imm_tex_ok && words_equal(&lt, t, sizeof lt) && (mk ? words_equal(&lm, mk, sizeof lm) : !lm.img) &&
        ltcc == tcc) {
        return 1;
    }
    vt_imm = 1; /* VRAM: the immediate path's own ring (vram_imm) */
    int okb = (mk && mk->img && tex_bind_pair(t, mk)) || tex_bind_native(t) || tex_bind_side(t);
    vt_imm = 0;
    if (!okb) {
        if (imm_texture_misses++ < 8) {
            glue_log("imm: no GE texture: fmt %d %dx%d img %08x\n", t->fmt, t->w, t->h, (u32)t->img);
        }
        return -1;
    }
    sceGuEnable(GU_TEXTURE_2D);
    sceGuTexFunc(GU_TFX_MODULATE, tcc ? GU_TCC_RGBA : GU_TCC_RGB);
    sceGuTexFilter(GU_LINEAR, GU_LINEAR);
    sceGuTexWrap(t->ws == 0 ? GU_CLAMP : GU_REPEAT, t->wt == 0 ? GU_CLAMP : GU_REPEAT);
    sceGuTexScale((f32)t->w / pow2(t->w), (f32)t->h / pow2(t->h));
    sceGuTexOffset(0.0f, 0.0f);
    lt = *t;
    if (mk) {
        lm = *mk;
    } else {
        memset(&lm, 0, sizeof lm);
    }
    ltcc = tcc;
    imm_tex_ok = 1;
    return 1;
}
static void imm_frame_begin(void)
{
    clear_defer = 1;
    frame_begin();
    clear_defer = 0;
}
static void imm_batch_flush(void);
static void imm_forget(void) /* the native paths set their own state again */
{
    imm_batch_flush(); /* the open ge_imm batch is drawn before them */
    mesh_forget();
    model_shadow_valid = 0;
    matrix_epoch++;
    imm_state_ok = imm_tex_ok = 0;
}
static GeMode ge_mode_last;
static int ge_mode_valid; /* the GE holds ge_mode_last */
static void imm_enter(void)
{
    if (nr_billboard_queue_count) {
        nr_billboard_flush();
    }
    /* the first of a run of immediate draws: the native paths left their state */
    if (imm_state_ok) {
        return;
    }
    /* their blend / depth / alpha test / mask too (ge_mode_set sends it all) */
    ge_mode_valid = 0;
    mesh_forget();
    ge_lighting_off();
    if (!ge_view_id) {
        ScePspFMatrix4 id;
        gumLoadIdentity(&id);
        sceGuSetMatrix(GU_VIEW, &id);
        ge_view_id = 1;
    }
    ScePspFMatrix4 id;
    gumLoadIdentity(&id);
    sceGuSetMatrix(GU_MODEL, &id);
    imm_state_ok = 1;
}
/* ------------------------------------------------------------------ GE-native immediate draws (ge_imm.h)
 * Game code fills GE vertices; the state is the site's GeMode. Draws with the same mode and textures whose vertices
 * follow each other in the pool go out as one GE draw at the next other draw, GX call (GX_ENTER) or native draw
 * (imm_forget). */
#define GE_QMAX 256 /* quads per draw (the index table) */
/* vertices per call at most; a dropped draw is written here */
#define GE_SCRATCH 4096
static u16 ge_quad_indices[GE_QMAX * 6] __attribute__((aligned(16)));
static GeVtx ge_scratch[GE_SCRATCH] __attribute__((aligned(16)));
static struct {
    GeMode m;
    int prim, n, tex, mask;
    TexObj t, k;
    GeVtx *v;
} imm_batch;
static void ge_mode_set(const GeMode *m)
{
    ge_ext_gen++; /* nr_model_state: depth / fog / blend no longer known */
    if (!ge_mode_valid || m->op != ge_mode_last.op || m->src != ge_mode_last.src || m->dst != ge_mode_last.dst) {
        if (m->op) {
            static const u32 fix[2] = {0xFFFFFF, 0};
            int s = m->src >= GE_ONE ? GU_FIX : m->src, d = m->dst >= GE_ONE ? GU_FIX : m->dst;
            sceGuEnable(GU_BLEND);
            sceGuBlendFunc(m->op - 1, s, d, m->src >= GE_ONE ? fix[m->src - GE_ONE] : 0,
                           m->dst >= GE_ONE ? fix[m->dst - GE_ONE] : 0);
        } else {
            sceGuDisable(GU_BLEND);
        }
    }
    if (!ge_mode_valid || m->zf != ge_mode_last.zf || (m->fl ^ ge_mode_last.fl) & GE_ZW) {
        if (m->zf) {
            sceGuEnable(GU_DEPTH_TEST);
            sceGuDepthFunc(m->zf - 1);
        } else {
            sceGuDisable(GU_DEPTH_TEST);
        }
        sceGuDepthMask(m->fl & GE_ZW ? GU_FALSE : GU_TRUE);
    }
    if (!ge_mode_valid || m->at != ge_mode_last.at || m->aref != ge_mode_last.aref) {
        if (m->at) {
            sceGuEnable(GU_ALPHA_TEST);
            sceGuAlphaFunc(m->at - 1, m->aref, 0xFF);
        } else {
            sceGuDisable(GU_ALPHA_TEST);
        }
    }
    if (!ge_mode_valid || (m->fl ^ ge_mode_last.fl) & (GE_CULL | GE_NOCOL | GE_AW)) {
        if (m->fl & GE_CULL) {
            sceGuEnable(GU_CULL_FACE);
            sceGuFrontFace(cull_flip ? GU_CCW : GU_CW);
        } else {
            sceGuDisable(GU_CULL_FACE);
        }
        sceGuPixelMask(m->fl & GE_NOCOL ? (m->fl & GE_AW ? 0x00FFFFFFu : 0xFFFFFFFFu)
                       : m->fl & GE_AW  ? 0
                                        : 0xFF000000u);
    }
    /* the room's fog, every time (it moves with the camera) */
    if (m->fl & GE_FOG && fog_on && projection_type == 0) {
        /* additive: to black */
        sceGuEnable(GU_FOG);
        sceGuFog(fog_start, fog_end, m->op == 1 && m->dst == GE_ONE ? 0 : fog_color);
    } else if (!ge_mode_valid || ge_mode_last.fl & GE_FOG) {
        sceGuDisable(GU_FOG);
    }
    ge_mode_last = *m;
    ge_mode_valid = 1;
    state_shadow_valid = 0; /* apply_state sends its whole state again */
}
/* Off by default since 2026-12-24 (fillcap.txt = on, tests): a quad with a corner behind the camera counted as the
 * whole screen and was dropped for that frame, so r118's mist blinked while walking. GE_CAP: a blended 3D quad over a
 * quarter of the screen (smoke or fire at the camera) fades out by IMM_CAP_HI. The GE fills ~1 pixel a clock; the
 * GameCube had 4. Alpha blends fade by alpha, additive by colour. */
static void ge_cap(GeVtx *v, int n, const GeMode *m)
{
    if (!letterbox_now || projection_type != 0) {
        return; /* gameplay frames only (not codec, menus) */
    }
    int alpha = m->src == GE_F_SA, add = m->src == GE_ONE && m->dst == GE_ONE;
    for (int q = 0; q + 3 < n; q += 4) {
        GeVtx *p = v + q;
        f32 x0 = 2, y0 = 2, x1 = -2, y1 = -2;
        for (int i = 0; i < 4; i++) {
            f32 w = -p[i].z;
            if (w <= 0.01f) {
                x0 = y0 = -1;
                x1 = y1 = 1;
                break;
            }
            f32 rw = 1.0f / w; /* one divide per corner, not two */
            f32 sx = (proj[0][0] * p[i].x + proj[0][2] * p[i].z + proj[0][3]) * rw,
                sy = (proj[1][1] * p[i].y + proj[1][2] * p[i].z + proj[1][3]) * rw;
            if (sx < x0) {
                x0 = sx;
            }
            if (sx > x1) {
                x1 = sx;
            }
            if (sy < y0) {
                y0 = sy;
            }
            if (sy > y1) {
                y1 = sy;
            }
        }
        if (x0 < -1) {
            x0 = -1;
        }
        if (y0 < -1) {
            y0 = -1;
        }
        if (x1 > 1) {
            x1 = 1;
        }
        if (y1 > 1) {
            y1 = 1;
        }
        u32 px = x1 > x0 && y1 > y0 ? (u32)((x1 - x0) * (y1 - y0) * 0.25f * 480 * 272) : 0;
        imm_fill[0] += px;
        /* gxdbg 20: the big particle quads (fill work) */
        if ((gx_dbg & 0x20) && px > 480 * 272 / 16 && stat_frames % 120 == 7) {
            f32 u0 = 9, v0 = 9, u1 = -9, v1 = -9;
            for (int i = 0; i < 4; i++) {
                if (p[i].u < u0) {
                    u0 = p[i].u;
                }
                if (p[i].u > u1) {
                    u1 = p[i].u;
                }
                if (p[i].v < v0) {
                    v0 = p[i].v;
                }
                if (p[i].v > v1) {
                    v1 = p[i].v;
                }
            }
            glue_log("bigq: px %u key %08x %ux%u fmt %u uv %.3f %.3f %.3f %.3f blend %d %d a %u\n", px,
                     imm_batch.tex ? imm_batch.t.key : 0, imm_batch.t.w, imm_batch.t.h, imm_batch.t.fmt, u0, v0, u1, v1,
                     m->src, m->dst, p[0].c >> 24);
        }
        if (px <= IMM_CAP_LO || !(alpha || add)) {
            continue;
        }
        imm_fill[2]++;
        imm_draws_capped++;
        f32 k = (f32)(IMM_CAP_HI - (s32)px) / (f32)(IMM_CAP_HI - IMM_CAP_LO);
        /* degenerate: no fill (not counted) */
        if (k <= 0.0f) {
            for (int i = 1; i < 4; i++) {
                p[i] = p[0];
            }
            imm_fill[0] -= px;
            continue;
        }
        for (int i = 0; i < 4; i++) {
            u32 c = p[i].c;
            p[i].c = alpha ? (c & 0xffffffu) | (u32)((c >> 24) * k) << 24
                           : (c & 0xff000000u) | (u32)((c & 255) * k) | (u32)(((c >> 8) & 255) * k) << 8 |
                                 (u32)(((c >> 16) & 255) * k) << 16;
        }
    }
}
static u32 sheet_color(u32 a, u32 b, f32 t)
{
    u32 r = 0;
    for (int s = 0; s < 32; s += 8) {
        s32 x = a >> s & 255, y = b >> s & 255;
        r |= (u32)(x + (s32)((f32)(y - x) * t)) << s;
    }
    return r;
}
/* polygon p (n corners) cut by plane a.xyz + a.w >= 0 into o; corners out */
#define SHEET_VERTS 12 /* 4 corners + 1 for each of the 7 planes at most */
static int sheet_cut(const GeVtx *p, int n, const f32 a[4], GeVtx *o)
{
    int k = 0;
    for (int i = 0; i < n; i++) {
        const GeVtx *b = p + i, *c = p + (i + 1) % n;
        f32 db = a[0] * b->x + a[1] * b->y + a[2] * b->z + a[3], dc = a[0] * c->x + a[1] * c->y + a[2] * c->z + a[3];
        if (db >= 0.0f) {
            o[k++] = *b;
        }
        if ((db >= 0.0f) != (dc >= 0.0f)) {
            f32 t = db / (db - dc);
            GeVtx *v = o + k++;
            v->u = b->u + (c->u - b->u) * t;
            v->v = b->v + (c->v - b->v) * t;
            v->c = b->c == c->c ? b->c : sheet_color(b->c, c->c, t);
            v->x = b->x + (c->x - b->x) * t;
            v->y = b->y + (c->y - b->y) * t;
            v->z = b->z + (c->z - b->z) * t;
        }
    }
    return k;
}
#define SHEET_NEAR 50.0f /* in front of every near plane in use */
/* p (4 corners) cut to the screen's sides (2 % margin) and the near plane, into o; corners out */
static int screen_cut(GeVtx p[SHEET_VERTS], int n, GeVtx o[SHEET_VERTS])
{
    for (int s = 0; s < 4 && n; s++) {
        int axis = s / 2;
        f32 sign = s & 1 ? -1.0f : 1.0f, a[4] = {0.0f, 0.0f, sign * proj[axis][2] - 1.02f, 0.0f};
        a[axis] = sign * proj[axis][axis];
        n = sheet_cut(p, n, a, o);
        memcpy(p, o, (u32)n * sizeof *p);
    }
    return sheet_cut(p, n, (const f32[4]){0.0f, 0.0f, -1.0f, -SHEET_NEAR}, o);
}
/* The GE drops a whole triangle with a corner outside its 4096-pixel window (PPSSPP draws it): a light shaft's quad
 * beside the camera came and went while walking (r310, 2026-12-25). */
#define IMM_GUARD 8.0f /* half screens: 8 x 240 pixels of the 2048 */
static u32 imm_cut_count;
static int imm_outside(const GeVtx *v)
{
    f32 w = -v->z, g = w * IMM_GUARD;
    return w < SHEET_NEAR || fabsf(proj[0][0] * v->x + proj[0][2] * v->z) > g ||
           fabsf(proj[1][1] * v->y + proj[1][2] * v->z) > g;
}
/* c: n corners (3 or 4) of a polygon that leaves the window: only what the screen shows of it */
static void imm_draw_cut(const GeVtx *c, int n, int vt)
{
    GeVtx p[SHEET_VERTS], o[SHEET_VERTS];
    memcpy(p, c, (u32)n * sizeof *p);
    imm_cut_count++;
    n = screen_cut(p, n, o);
    if (n < 3 || vpool_used + sizeof o + 64 > VP_CAP) {
        return;
    }
    GeVtx *v = ge_vmem((u32)n * sizeof *v);
    memcpy(v, o, (u32)n * sizeof *v);
    sceGuDrawArray(GU_TRIANGLE_FAN, vt, n, 0, v);
}
static void imm_draw_quads(const GeVtx *v, int quads, int vt)
{
    for (int i = 0; i < quads; i += GE_QMAX) { /* the index table covers GE_QMAX quads */
        sceGuDrawArray(GU_TRIANGLES, vt | GU_INDEX_16BIT, (quads - i < GE_QMAX ? quads - i : GE_QMAX) * 6,
                       ge_quad_indices, v + i * 4);
    }
}
static void imm_batch_flush(void)
{
    if (!imm_batch.n) {
        return;
    }
    int n = imm_batch.n;
    imm_batch.n = 0;
    if (fill_cap_on && imm_batch.m.fl & GE_CAP) {
        ge_cap(imm_batch.v, n, &imm_batch.m);
    }
    imm_enter();
    if (proj_dirty | vp_dirty) {
        apply_view_slow();
    }
    ge_mode_set(&imm_batch.m);
    if (imm_batch.tex) {
        if (imm_bind(&imm_batch.t, imm_batch.mask ? &imm_batch.k : 0, 1) < 0) {
            return;
        }
        /* bit 16 of the command: colour doubling */
        sceGuTexFunc(imm_batch.m.tfx & 7, (imm_batch.m.tfx >> 3 & 1) | (imm_batch.m.tfx & GE_DBL) << 4);
    } else {
        sceGuDisable(GU_TEXTURE_2D);
        imm_tex_ok = 0;
    }
    ge_mark_kind(4);
    const int vt = GU_TEXTURE_32BITF | GU_COLOR_8888 | GU_VERTEX_32BITF | GU_TRANSFORM_3D;
    static int cut_on = -1;
    if (cut_on < 0) {
        cut_on = !glue_switch_present("noquadcut.txt"); /* test: as before 2026-12-25 */
    }
    int cut = cut_on && projection_type == 0, done = 0;
    if (imm_batch.prim == GE_QUADS) {
        for (int i = 0; cut && i + 3 < n; i += 4) { /* in order: blended quads must stay behind each other */
            const GeVtx *q = imm_batch.v + i;
            if (imm_outside(q) || imm_outside(q + 1) || imm_outside(q + 2) || imm_outside(q + 3)) {
                imm_draw_quads(imm_batch.v + done, (i - done) / 4, vt);
                imm_draw_cut(q, 4, vt);
                done = i + 4;
            }
        }
        imm_draw_quads(imm_batch.v + done, (n - done) / 4, vt);
    } else {
        int out = 0;
        for (int i = 0; cut && imm_batch.prim == GE_STRIP && i < n && !out; i++) {
            out = imm_outside(imm_batch.v + i);
        }
        if (out) {
            for (int i = 0; i + 2 < n; i++) {
                imm_draw_cut(imm_batch.v + i, 3, vt);
            }
        } else {
            sceGuDrawArray(imm_batch.prim, vt, n, 0, imm_batch.v);
        }
    }
    imm_draws++;
    imm_verts += n;
}
void ge_imm_flush(void) { imm_batch_flush(); }
void ge_imm_tlut(const void *t, int slot)
{
    if (!words_equal(&tluts[slot], t, sizeof(TlutObj))) {
        GXLoadTlut((void *)t, slot);
    }
}
GeVtx *ge_imm(const GeMode *m, int prim, int n, const void *tex, const void *mask)
{
    /* gxdbg 10: no immediate draws */
    if (n <= 0 || n > GE_SCRATCH || (gx_dbg & 0x10) || nr_draw_id_on) {
        return ge_scratch;
    }
    if (!ge_quad_indices[1]) {
        for (int i = 0; i < GE_QMAX; i++) {
            u16 *q = ge_quad_indices + i * 6, b = (u16)(i * 4);
            q[0] = b;
            q[1] = b + 1;
            q[2] = b + 2;
            q[3] = b;
            q[4] = b + 2;
            q[5] = b + 3;
        }
    }
    if (m->fl & GE_NT) {
        tex = mask = 0;
    }
    u32 sz = (u32)n * sizeof(GeVtx);
    int same = imm_batch.n && prim == imm_batch.prim &&
               (prim == GE_QUADS || prim == GE_TRIS || prim == GE_LINES || prim == GE_POINTS || prim == GE_SPRITES) &&
               words_equal(m, &imm_batch.m, sizeof *m) && !tex == !imm_batch.tex && !mask == !imm_batch.mask &&
               (!tex || words_equal(tex, &imm_batch.t, sizeof imm_batch.t)) &&
               (!mask || words_equal(mask, &imm_batch.k, sizeof imm_batch.k)) &&
               (u8 *)(imm_batch.v + imm_batch.n) == vpool[current_list] + vpool_used &&
               (prim != GE_QUADS || (imm_batch.n + n) / 4 <= GE_QMAX) &&
               /* ge_room below cannot restart the list under the batch */
               (u32)sceGuCheckList() + 66 * 1024 <= GE_LIST_BYTES;
    if (!same) {
        imm_batch_flush();
    }
    imm_frame_begin();
    if (clear_pending) {
        frame_clear();
    }
    if (!ge_room(1024) || vpool_used + ((sz + 15) & ~15u) > VP_CAP) {
        static int w;
        if (!w++) {
            glue_log("imm: ge_imm: no room for %d vertices (pool %u)\n", n, vpool_used);
        }
        return ge_scratch;
    }
    imm_enter();
    GeVtx *v = ge_vmem(sz);
    if (same) {
        imm_batch.n += n;
    } else {
        imm_batch.m = *m;
        imm_batch.prim = prim;
        imm_batch.n = n;
        imm_batch.v = v;
        imm_batch.tex = tex != 0;
        imm_batch.mask = mask != 0;
        if (tex) {
            imm_batch.t = *(const TexObj *)tex;
        }
        if (mask) {
            imm_batch.k = *(const TexObj *)mask;
        }
    }
    imm_pending = 1; /* the next GX call draws it */
    return v;
}
/* a GX line strip `width` sixths of an EFB pixel wide (GXSetLineWidth). The GE's lines are always 1 pixel: a wider one
 * is drawn as quads across the screen direction; neighbours share their corners, so blended ones do not overlap. */
#define LINE_POINTS 64
void ge_imm_line_strip(const GeMode *m, int n, const GeVtx *p, int width)
{
    f32 half = width / 12.0f * SCR_W / efb_width; /* PSP pixels */
    if (n < 2 || n > LINE_POINTS) {
        return;
    }
    if (half <= 0.5f) {
        memcpy(ge_imm(m, GE_LINE_STRIP, n, 0, 0), p, (u32)n * sizeof *p);
        return;
    }
    /* pixels per unit at depth 1 */
    f32 ux = fabsf(proj[0][0]) * viewport_half_width, uy = fabsf(proj[1][1]) * viewport_half_height;
    f32 sx[LINE_POINTS], sy[LINE_POINTS], ox[LINE_POINTS], oy[LINE_POINTS];
    for (int i = 0; i < n; i++) {
        f32 d = projection_type != 0 ? 1.0f : p[i].z < -near_plane_min ? -p[i].z : near_plane_min;
        ox[i] = ux / d;
        oy[i] = uy / d;
        sx[i] = p[i].x * ox[i];
        sy[i] = p[i].y * oy[i];
    }
    for (int i = 0; i < n; i++) {
        int a = i ? i - 1 : 0, b = i < n - 1 ? i + 1 : i;
        f32 dx = sx[b] - sx[a], dy = sy[b] - sy[a], l = dx * dx + dy * dy;
        l = l > 0.0f ? half / sqrtf(l) : 0.0f;
        ox[i] = -dy * l / ox[i];
        oy[i] = dx * l / oy[i];
    }
    GeVtx *v = ge_imm(m, GE_QUADS, 4 * (n - 1), 0, 0);
    for (int i = 0; i < 4 * (n - 1); i++) {
        int k = i / 4 + ((0x6 >> (i & 3)) & 1); /* corners: start, end, end, start */
        f32 side = i & 2 ? -1.0f : 1.0f;
        v[i] = p[k];
        v[i].x += side * ox[k];
        v[i].y += side * oy[k];
    }
}
#define SHEET_STEP \
    1.5f /* depth of a step's far end / near end: fog and texture are not perspective-exact across a triangle */
int ge_imm_sheet(const GeMode *m, const GeVtx *q, const void *tex)
{
    TexObj rep = *(const TexObj *)tex;
    if ((rep.w & (rep.w - 1)) | (rep.h & (rep.h - 1))) {
        return 0;
    }
    rep.ws = rep.wt = 1; /* GX_REPEAT */
    GeVtx p[SHEET_VERTS], o[SHEET_VERTS];
    memcpy(p, q, 4 * sizeof *p);
    f32 near = SHEET_NEAR;
    int n = screen_cut(p, 4, o);
    while (n >= 3) {
        f32 far = near * SHEET_STEP;
        int k = sheet_cut(o, n, (const f32[4]){0.0f, 0.0f, 1.0f, far}, p); /* this step */
        if (k >= 3) {
            GeVtx *v = ge_imm(m, GE_TRIS, (k - 2) * 3, &rep, 0);
            for (int i = 2; i < k; i++) {
                *v++ = p[0];
                *v++ = p[i - 1];
                *v++ = p[i];
            }
        }
        n = sheet_cut(o, n, (const f32[4]){0.0f, 0.0f, -1.0f, -far}, p); /* the rest */
        memcpy(o, p, (u32)n * sizeof *p);
        near = far;
    }
    return 1;
}
/* a full-screen untextured quad of colour c at view depth z (orthographic projection): before any other draw of the
 * frame it goes into the clear when the result is the same (the sky fill: fog colour added; the depth reset: z ALWAYS)
 */
void ge_imm_fill(const GeMode *m, unsigned c, float z)
{
    if ((gx_dbg & 0x10) || nr_draw_id_on || projection_type != 1) {
        return;
    }
    imm_batch_flush();
    imm_frame_begin();
    if (clear_pending) {
        /* gameplay frames only: codec, manual and menus clear inside a scissor box */
        int ok = letterbox_prev;
        u32 d = clear_color, dep = clear_depth;
        if (ok && !(m->fl & GE_NOCOL)) {
            u32 o = 0;
            for (int sh = 0; sh < 24 && ok; sh += 8) {
                u32 sc = (c >> sh) & 255, dc = (d >> sh) & 255, r = sc;
                if (m->op == 1 && m->src == GE_ONE && m->dst == GE_ONE) {
                    r = sc + dc;
                } else if (m->op) {
                    ok = 0;
                }
                o |= (r > 255 ? 255 : r) << sh;
            }
            d = (d & 0xff000000u) | o;
        }
        if (ok && m->fl & GE_ZW) {
            if (m->zf != GE_Z_ALWAYS) {
                ok = 0; /* the clear's own depth would decide otherwise */
            }
            f32 zc = 2 * proj[2][2] * z + 2 * proj[2][3] + proj[3][2] * z + proj[3][3], w = proj[3][3] + proj[3][2] * z;
            if (w <= 0.0f) {
                ok = 0;
            } else {
                f32 g = 32767.5f - 32767.5f * zc / w;
                dep = g < 0 ? 0 : g > 65535 ? 65535 : (u32)(g + 0.5f);
            }
        }
        if (ok) {
            clear_color = d;
            clear_depth = dep;
            imm_draws_folded++;
            return;
        }
        frame_clear();
    }
    f32 x0 = (-1 - proj[0][3]) / proj[0][0], x1 = (1 - proj[0][3]) / proj[0][0], y0 = (-1 - proj[1][3]) / proj[1][1],
        y1 = (1 - proj[1][3]) / proj[1][1];
    GeVtx *v = ge_imm(m, GE_QUADS, 4, 0, 0);
    ge_v(v, x0, y0, z, 0, 0, c);
    ge_v(v + 1, x1, y0, z, 0, 0, c);
    ge_v(v + 2, x1, y1, z, 0, 0, c);
    ge_v(v + 3, x0, y1, z, 0, 0, c);
}
static void imm_flush(void)
{
    imm_pending = 0;
    imm_batch_flush();
}
/* the imm: line, every 120 frames (gx_frame_end) */
static u32 haze_drawn; /* haze.inl */
static void imm_report(void)
{
    if (haze_drawn) {
        glue_log("haze: %u drawn (120 frames)\n", haze_drawn);
        haze_drawn = 0;
    }
    if (imm_draws || imm_texture_misses) {
        glue_log("imm: per frame %u draws %u verts, fill 3D %u px 2D %u px, %u over 1/4 screen, %u skipped (EFB "
                 "copy, sky fill), %u folded into the clear, %u particles capped, %u quads cut, EFB copies %u | no GE texture %u "
                 "(120 frames)\n",
                 imm_draws / 120, imm_verts / 120, imm_fill[0] / 120, imm_fill[1] / 120, imm_fill[2] / 120,
                 imm_copies_skipped / 120, imm_draws_folded / 120, imm_draws_capped / 120, imm_cut_count / 120,
                 efb_copies_made,
                 imm_texture_misses);
    }
    efb_copies_made = 0;
    imm_draws_folded = imm_draws_capped = imm_cut_count = 0;
    imm_draws = imm_verts = imm_copies_skipped = imm_fill[0] = imm_fill[1] = imm_fill[2] = 0;
}
/* GX-shaped draws are gone: every live site emits GE vertices (ge_imm.h). The dead / debug users left
 * (dbmodule, sofdec, filter00/02/04) still compile: GXBegin drops their draw, their FIFO stores go to a sink
 * (psp_prelude.h). */
void GXBegin(int type, int fmt, u16 n)
{
    GX_ENTER();
    static int nl;
    if (n && nl++ < 4) {
        glue_log("gx: GX-shaped draw dropped (type %x, %u vertices) from %08x\n", type, n,
                 (unsigned)__builtin_return_address(0));
    }
    (void)fmt;
}
void GXBeginDisplayList(void *list, u32 size)
{
    GX_ENTER();
    (void)list;
    (void)size;
}
u32 GXEndDisplayList(void)
{
    GX_ENTER();
    return 0;
}

/* PSP: no GX renderer (models: gx/model_renderer.inl) */
void GXCallDisplayList(void *list, u32 nbytes)
{
    GX_ENTER();
    (void)list;
    (void)nbytes;
}
