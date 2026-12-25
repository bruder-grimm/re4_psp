/* billboards.inl: flat stand-ins for far models (off by default). Part of gx.c. */
/* Billboards: far away a room model is one textured quad, the one of its baked views (port/tools/viewpaths.py:
 * directions seen on the walks through the room; bbbake.py: LOD tool bake, T4 atlas) closest to the camera direction.
 */
#define BB_K1 0xB111B0A2u
#define CROWN_K1 0xB111B0A3u
/* (was 160, swapped in too close) switch when the model is under this many pixels: the 64-texel cell then is never
 * magnified */
#define BB_PX 64.0f
/* (was 3600) and never nearer than this (mm, viewpaths.py BB_MIN: no view was baked for less) */
#define BB_MIN 10000.0f
/* bbdensity.txt: keep percentage of far static billboards, selected by world transform + model key. */
static u32 nr_billboard_density_hash(const NrMesh *m, const f32 pm[3][4])
{
    u32 h = 2166136261u ^ m->k2;
    for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 4; ++c) {
            s32 q = (s32)floorf(pm[r][c] * 256.0f);
            h = (h ^ (u32)q) * 16777619u;
        }
    }
    return h;
}
static int nr_billboard_density_drop_instance(const NrMesh *m, const f32 pm[3][4])
{
    if (nr_billboard_density_keep >= 100 || m->skin || m->dyn) {
        return 0;
    }
    return nr_billboard_density_hash(m, pm) % 100 >= nr_billboard_density_keep;
}
static u32 billboard_vertex_offset(u32 n) { return 32 + ((12 * n + 15) & ~15u); }
/* BB_K1: the whole model; CROWN_K1: its crown (same layout) */
static u8 *nr_billboard_load(NrMesh *m, u32 k1)
{
    void *b;
    u32 sz;
    /* gxdbg 2000000: no billboards (and no crowns: the far lists lack the twigs, so the */
    if (gx_dbg & 0x2000000 || !ge_store_find(k1, dl_model_key, &b, &sz)) {
        return 0;
    }
    const u16 *h = b; /* converter must run with GEMODEL_HYBRID=0 for a fair A/B) */
    u32 n = h[2], w = h[3], hh = h[4];
    if (*(const u32 *)b != 0x31444242u || !n || sz < billboard_vertex_offset(n) + 80 * n + 64 + w * hh / 2) {
        free(b);
        return 0;
    }
    /* the GE model matrix (dl_matrices) is M x 32768 / 2^frac for s16 positions (read as s / 32768); float positions
     * are not normalised, so model mm x 2^frac / 32768. the / 32768 was missing, billboards 32768x too big (never seen)
     */
    f32 *v = (f32 *)((u8 *)b + billboard_vertex_offset(n)), sc = (f32)(1 << m->frac) / 32768.0f;
    for (u32 i = 0; i < 4 * n; i++) {
        v[i * 5 + 2] *= sc;
        v[i * 5 + 3] *= sc;
        v[i * 5 + 4] *= sc;
    }
    sceKernelDcacheWritebackRange(b, sz);
    nr_billboard_bytes += sz;
    if (k1 == BB_K1) {
        nr_billboard_count++;
    } else {
        nr_crown_count++;
    }
    return b;
}
static u32 nr_billboard_best_view; /* the view nr_billboard_pick_view picked (nr_billboard_draw draws it) */
/* a baked view within 30 degrees of the camera direction */
static int nr_billboard_pick_view(const u8 *b, const f32 mv[3][4])
{
    f32 sc = mv[0][0] * mv[0][0] + mv[1][0] * mv[1][0] + mv[2][0] * mv[2][0];
    u32 n = ((const u16 *)b)[2];
    const f32 *c = (const f32 *)(b + 16), *dir = (const f32 *)(b + 32);
    f32 p[3];
    /* the camera in model space: -M^T t / scale^2, from the model's centre */
    for (int a = 0; a < 3; a++) {
        p[a] = -(mv[0][a] * mv[0][3] + mv[1][a] * mv[1][3] + mv[2][a] * mv[2][3]) / sc - c[a];
    }
    f32 bd = -1e30f;
    for (u32 k = 0; k < n; k++) {
        f32 d = dir[3 * k] * p[0] + dir[3 * k + 1] * p[1] + dir[3 * k + 2] * p[2];
        if (d > bd) {
            bd = d;
            nr_billboard_best_view = k;
        }
    }
    /* a view the bake never saw (the quad of the nearest one is seen edge-on: the model vanished, village tower): the
     * mesh */
    return bd > 0.0f && bd * bd > 0.75f * (p[0] * p[0] + p[1] * p[1] + p[2] * p[2]);
}
/* under BB_PX on screen, past BB_MIN, and a baked view within 30 degrees */
static int nr_billboard_is_far(const NrMesh *m, const f32 mv[3][4], f32 depth)
{
    f32 sc = mv[0][0] * mv[0][0] + mv[1][0] * mv[1][0] + mv[2][0] * mv[2][0], size = ((const f32 *)m->bb)[3];
    if (!(depth > BB_MIN && depth * depth * (BB_PX * BB_PX) > size * size * sc * (235.0f * 235.0f))) {
        return 0;
    }
    return nr_billboard_pick_view(m->bb, mv);
}
static inline void nr_billboard_texture_state(const void *clut, const void *tex, u32 w, u32 hh)
{
    ge_clut_pre();
    sceGuClutMode(GU_PSM_8888, 0, 0xFF, 0);
    sceGuClutLoad(2, clut);
    ge_tex_mode(GU_PSM_T4, 0, 0);
    sceGuTexImage(0, w, hh, w, tex);
    sceGuTexFilter(GU_LINEAR, GU_LINEAR);
    sceGuTexWrap(GU_CLAMP, GU_CLAMP);
    sceGuTexScale(1.0f, 1.0f);
    sceGuTexOffset(0.0f, 0.0f);
}

static __attribute__((noinline)) void nr_billboard_texture_list(u32 **cached, const void *clut, const void *tex, u32 w,
                                                                u32 hh)
{
    if (!*cached) {
        u32 *list = memalign(64, 256);
        if (!list) {
            nr_billboard_texture_state(clut, tex, w, hh);
            return;
        }
        sceKernelDcacheWritebackInvalidateRange(list, 256);
        int outer_dxt = ge_tex_dxt;
        ge_tex_dxt = 0;
        sceGuStart(GU_CALL, list);
        nr_billboard_texture_state(clut, tex, w, hh);
        sceGuFinish();
        ge_tex_dxt = outer_dxt;
        *cached = list;
    }
    ge_clut_pre();
    sceGuCallList(*cached);
}

/* the billboard's colour: needs the model's lights (lights_select) */
static u32 nr_billboard_color(NrMesh *m, int vcol, u32 color, f32 s)
{
    /* baked with the vertex colours (PS2 baked: x the cut's factor, doubled) */
    if (vcol) {
        return (m->col & 2) && re4_bake_l > 0.0f && re4_bake_l < 0.999f ? color_scale(0xFFFFFFFFu, re4_bake_l)
                                                                        : 0xFFFFFFFFu;
    }
    /* ambient + 0.7 x the lights at the model (the old rigid shortcut) */
    int nsel = m->nrm && channel_lighting_on[0] ? lights_select(&m->box) : 0,
        a[3] = {ambient_colors[0].r, ambient_colors[0].g, ambient_colors[0].b};
    for (int j = 0; j < nsel; j++) {
        u32 lc = selected_lights[j].col;
        f32 at = selected_lights[j].att * selected_lights[j].over * 0.7f;
        a[0] += (int)((lc & 0xFF) * at);
        a[1] += (int)((lc >> 8 & 0xFF) * at);
        a[2] += (int)((lc >> 16 & 0xFF) * at);
    }
    for (int k = 0; k < 3; k++) { /* clamped after the factor, as the lights of a model */
        a[k] = (int)(a[k] * s);
    }
    GXColor est = {(u8)(a[0] > 255 ? 255 : a[0]), (u8)(a[1] > 255 ? 255 : a[1]), (u8)(a[2] > 255 ? 255 : a[2]), 255};
    return color_scale_ambient(color, est);
}
/* These fields describe only the immediately preceding draw in a contiguous
 * billboard run. Reset at every model-state change and at the end of the run. */
typedef struct {
    const u8 *blob;
    u32 color;
    int x2;
} NrBillboardState;
static int nr_billboard_run_state, nr_billboard_run_state_pending;
static u32 nr_billboard_run_state_frame;

static __attribute__((noinline)) void nr_billboard_draw_view(NrMesh *m, const u8 *b, const f32 mv[3][4], u32 col,
                                                             int x2, NrBillboardState *previous)
{
    const u16 *h = (const u16 *)b;
    u32 n = h[2], w = h[3], hh = h[4];
    const f32 *v = (const f32 *)(b + billboard_vertex_offset(n));
    u32 best = nr_billboard_best_view;
    int first = !previous || !previous->blob;
    if (first) {
        ge_lighting_off();
        sceGuEnable(GU_TEXTURE_2D);
        sceGuEnable(GU_ALPHA_TEST);
        sceGuAlphaFunc(GU_GREATER, 0x14, 0xFF); /* coverage alpha, blended (bbbake.py ALPHA_MIN) */
        sceGuDisable(GU_CULL_FACE);
        if (gx_state_groups) {
            cull_state_dirty = 1;
        } else {
            state_shadow_valid = 0;
        }
        bound_mip_levels = 1;
    }
    if (first || previous->color != col) {
        sceGuColor(col);
    }
    if (first || previous->blob != b) {
        const void *clut = v + 20 * n, *tex = (const u8 *)clut + 64;
        if (stat_frames >= nr_billboard_texlist_frame) {
            nr_billboard_texture_list(&m->billboard_state[b == m->crown], clut, tex, w, hh);
        } else {
            nr_billboard_texture_state(clut, tex, w, hh);
        }
        ge_clut = 0;
    }
    if (first || previous->x2 != x2) {
        set_double_color(x2);
        sceGuSendCommandi(201, GU_TCC_RGBA << 8 | GU_TFX_MODULATE | (x2 ? 0x10000 : 0));
    }
    if (previous) {
        previous->blob = b;
        previous->color = col;
        previous->x2 = x2;
    }
    { /* self-check (checks/R1-billboards.json): the quad's view-space size as the GE sees it (GU_MODEL = M x 32768 /
       * 2^frac, dl_matrices) over the model's own size. ~1 when the blob's scaling matches; the bug gave 32768 */
        static u32 lf;
        if (stat_frames - lf >= 120) {
            lf = stat_frames;
            f32 g = power_of_two(15 - m->frac), q[4][3], d = 0.0f,
                sc = mv[0][0] * mv[0][0] + mv[1][0] * mv[1][0] + mv[2][0] * mv[2][0];
            for (int i = 0; i < 4; i++) {
                for (int a = 0; a < 3; a++) {
                    const f32 *p = v + 20 * best + 5 * i + 2;
                    q[i][a] = (mv[a][0] * p[0] + mv[a][1] * p[1] + mv[a][2] * p[2]) * g;
                }
            }
            for (int i = 0; i < 4; i++) {
                for (int j = i + 1; j < 4; j++) {
                    f32 x = q[i][0] - q[j][0], y = q[i][1] - q[j][1], z = q[i][2] - q[j][2], l = x * x + y * y + z * z;
                    if (l > d) {
                        d = l;
                    }
                }
            }
            glue_log("nr: bbchk ratio %.2f (quad %.0f model %.0f view mm)\n", sqrtf(d / sc) / ((const f32 *)b)[3],
                     sqrtf(d), ((const f32 *)b)[3] * sqrtf(sc));
        }
    }
    sceGuDrawArray(GU_TRIANGLE_FAN, GU_TEXTURE_32BITF | GU_VERTEX_32BITF | GU_TRANSFORM_3D, 4, 0, v + 20 * best);
    stat_tris += 2;
    nr_billboard_draws++;
}
static void nr_billboard_draw(NrMesh *m, const u8 *b, const f32 mv[3][4], int vcol, u32 color, f32 s, int dbl)
{
    u32 col = nr_billboard_color(m, vcol, color, s);
    nr_billboard_draw_view(m, b, mv, col, vcol && dbl, NULL);
}

/* Billboard queue: the far billboards of opaque models (blend 0) are queued by nr_draw with their colour (the model's
 * lights are current then) and drawn in one loop (nr_billboard_flush): no per-draw front end, the billboard code stays
 * in the I-cache. their soft edges blend and write depth, so everything solid behind must be drawn first (else a fringe
 * of the sky stays around them: r109's posts, user "ghosting"). The queue waits until a blended or depthless draw, an
 * immediate draw or the run's end (nr_shadow_flush) and is drawn far to near. Crowns (twigs of a nearer mesh) go
 * through it too. r2off bit 0x20000: drawn in place (old). */
#define NR_BBQ 96
static struct {
    NrMesh *m;
    const u8 *b;
    const f32 (*v)[4];
    f32 pm[3][4], mv[3][4], depth;
    u32 col;
    u8 x2, best;
    s8 z;
} nr_billboard_queue[NR_BBQ];
static f32 nr_culled_depth;
static int nr_billboard_queue_count;
static void nr_billboard_flush(void)
{
    if (!nr_billboard_queue_count) {
        return;
    }
    nr_billboard_queue_runs++;
    int n = nr_billboard_queue_count, z = -100, zc = model_state_depth, cc = model_state_cull, bc = model_state_blend,
        nat = nr_state_native;
    NrBillboardState state = {0};
    nr_billboard_queue_count = 0;
    u8 ord[NR_BBQ]; /* far to near */
    for (int i = 0; i < n; i++) {
        int j = i;
        for (; j > 0 && nr_billboard_queue[ord[j - 1]].depth < nr_billboard_queue[i].depth; j--) {
            ord[j] = ord[j - 1];
        }
        ord[j] = (u8)i;
    }
    frame_begin();
    imm_leave();
    for (int i = 0; i < n; i++) {
        NrMesh *m = nr_billboard_queue[ord[i]].m;
        if (nr_billboard_queue[ord[i]].z != z) {
            z = nr_billboard_queue[ord[i]].z;
            nr_model_state(z, 0, 0);
            state.blob = NULL;
        }
        if (proj_dirty | vp_dirty) {
            apply_view_slow();
        }
        /* Interior draws sharing a camera only need a new GU_MODEL. The
         * first and last full loads establish and restore the matrix shadows. */
        if (nr_billboard_run_state >= 2 && i > 0 && i + 1 < n &&
            nr_billboard_queue[ord[i]].v == nr_billboard_queue[ord[i - 1]].v) {
            ScePspFMatrix4 model;
            dl_model_matrix(&model, split_now() ? nr_billboard_queue[ord[i]].pm : nr_billboard_queue[ord[i]].mv,
                            power_of_two(15 - m->frac));
            ge_matrix43(0x3A, GU_MODEL, &model);
            model_shadow_valid = 0;
        } else {
            glue_gx_view_model(nr_billboard_queue[ord[i]].v, nr_billboard_queue[ord[i]].pm);
            GXLoadPosMtxImm(nr_billboard_queue[ord[i]].mv, 0);
            GXSetCurrentMtx(0);
            dl_matrices(m->frac);
        }
        nr_billboard_best_view = nr_billboard_queue[ord[i]].best;
        ge_mark_kind(1);
        nr_billboard_draw_view(m, nr_billboard_queue[ord[i]].b, nr_billboard_queue[ord[i]].mv,
                               nr_billboard_queue[ord[i]].col, nr_billboard_queue[ord[i]].x2,
                               nr_billboard_run_state ? &state : NULL);
        if (!nr_billboard_run_state || i + 1 == n) {
            sceGuDisable(GU_ALPHA_TEST);
            nr_forget();
        }
        matrix_epoch++;
        kick();
    }
    /* mid-model (a blended draw follows): the model's own state again */
    if (nat) {
        nr_model_state(zc, cc, bc);
    } else {
        nr_model_done();
    }
}

static void nr_billboard_enqueue(NrMesh *m, const u8 *b, const f32 v[3][4], const f32 pm[3][4], const f32 mv[3][4],
                                 u32 col, int x2, int view)
{
    if (nr_billboard_queue_count == NR_BBQ) {
        nr_billboard_flush();
    }
    typeof(nr_billboard_queue[0]) *q = &nr_billboard_queue[nr_billboard_queue_count++];
    q->m = m;
    q->b = b;
    q->v = v;
    memcpy(q->pm, pm, sizeof q->pm);
    memcpy(q->mv, mv, sizeof q->mv);
    q->depth = nr_culled_depth;
    q->col = col;
    q->x2 = (u8)x2;
    q->best = (u8)view;
    q->z = 0;
}
