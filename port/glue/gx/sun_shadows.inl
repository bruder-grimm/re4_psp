/* sun_shadows.inl: dynamic sun shadows on the GE (prototype, 2026-12-20, user: "dynamic shadows, ME and GE only").
 * Part of gx.c. sunshadow.txt turns it on (r100 only for now: the sun of shadowbake.wall_sun).
 * 1. nr_draw records the rigid models of the frame (mesh, world matrix).
 * 2. At the first foot-shadow flush after them (trans_ot.cpp: after the scenery models, before effects and HUD) the
 *    casters (not the flat parts) mark the stencil byte of a 256 x 256 8888 target in VRAM (after the EFB copy target,
 * low 2 MB), seen along the sun (orthographic, 40 m around the player), from their far lists with their own textures
 * (alpha test: leaves).
 * 3. The flat parts (ground: box height <= 1/4 of its width, >= 2 m wide) are drawn again at the level the main pass
 *    used, z test equal-or-nearer without write, multiply, the target as a CI16 texture through the texture matrix
 *    (position as source): CLUT index = the stencil byte, 0 -> white, 0xFF -> SUN_SHADE.
 * No depth compare on the PSP: only flat parts receive, so trunks and roofs get no silhouette of their own.
 * shortcut: casters are only the models drawn this frame (off-screen ones cast nothing), map redrawn every frame;
 * upgrade: cached map per area, casters from the room's model list, command building on the ME. */
#define SUN_MAP 256
#define SUN_EXT 40000.0f /* map width in world units (mm): 15.6 cm a texel */
#define SUN_REC 512
#define SUN_SHADE 0x8C                      /* shadow brightness (x0.55) */
int sun_shadow_on, sun_shadow_dbg;          /* sundbg.txt: 1 receivers red, 2 the map on screen */
f32 sun_dir[3] = {-0.304f, 0.819f, 0.486f}; /* to the sun, r100 (shadowbake.wall_sun); sundir.txt "x y z": any room */
int sun_any_room;
static struct {
    NrMesh *m;
    f32 w[3][4]; /* world matrix */
    f32 mv[3][4];
} sun_rec[SUN_REC];
static int sun_rec_n, sun_done_frame = -1;
static u32 sun_frames, sun_casters, sun_receivers;

static inline int sun_now(void)
{
    if (EFFECT_MAP_BYTES < SUN_MAP * SUN_MAP * 4u) {
        return 0; /* no video memory for its map (renderer_state.inl) */
    }
    return sun_shadow_on == 3 ? !((stat_frames / 30) & 1) : sun_shadow_on;
}
static void sun_shadow_record(NrMesh *m, const f32 pm[3][4], const f32 mv[3][4])
{
    if (!sun_now() || !m || m->skin || sun_rec_n >= SUN_REC || projection_type != 0) {
        return;
    }
    if (sun_done_frame == (int)stat_frames) {
        return; /* drawn after the pass: not in it */
    }
    sun_rec[sun_rec_n].m = m;
    memcpy(sun_rec[sun_rec_n].w, pm, sizeof sun_rec[0].w);
    memcpy(sun_rec[sun_rec_n].mv, mv, sizeof sun_rec[0].mv);
    sun_rec_n++;
}

/* a flat part (ground): >= 2 m wide, height <= 1/4 of its width. Receives, does not cast */
static int sun_flat(const struct NrPBox *b, f32 k)
{
    f32 wx = (b->bmax[0] - b->bmin[0]) * k, wy = (b->bmax[1] - b->bmin[1]) * k, wz = (b->bmax[2] - b->bmin[2]) * k;
    f32 w = wx > wz ? wx : wz;
    return w >= 2000.0f && wy <= w * 0.25f;
}

/* the mesh's receiver and caster parts, once (the per-frame test over every part cost ~0.7 ms, device cpusamp) */
static int sun_parts(NrMesh *m)
{
    if (m->sunp) {
        return 1;
    }
    if (!m->pbox) {
        return 0;
    }
    u16 *p = malloc((m->np ? m->np : 1) * sizeof *p);
    if (!p) {
        return 0;
    }
    f32 k = power_of_two(-m->frac);
    u32 nr = 0, nc = 0;
    for (u32 i = 0; i < m->np; i++) {
        if (m->ent[i] && !part_box(m, i)->skip && sun_flat(part_box(m, i), k)) {
            p[nr++] = i;
        }
    }
    for (u32 i = 0; i < m->np; i++) {
        if (m->ent[i] && m->frag[NR_LEVELS * i + 1] && !sun_flat(part_box(m, i), k)) {
            p[nr + nc++] = i;
        }
    }
    m->sun_nr = nr, m->sun_nc = nc;
    m->sunp = p;
    return 1;
}

/* rows: s = (U.p - u0) / ext, t = 1 - (V.p - v0) / ext (the target's rows go down) */
static void sun_basis(f32 U[3], f32 V[3], f32 *u0, f32 *v0)
{
    const f32 *L = sun_dir;
    U[0] = L[2], U[1] = 0.0f, U[2] = -L[0]; /* L x up */
    f32 n = sqrtf(U[0] * U[0] + U[2] * U[2]);
    U[0] /= n, U[2] /= n;
    V[0] = U[1] * L[2] - U[2] * L[1], V[1] = U[2] * L[0] - U[0] * L[2], V[2] = U[0] * L[1] - U[1] * L[0];
    extern int re4_test_player_pos(float *);
    f32 p[3] = {0, 0, 0};
    re4_test_player_pos(p);
    *u0 = U[0] * p[0] + U[1] * p[1] + U[2] * p[2] - SUN_EXT * 0.5f;
    *v0 = V[0] * p[0] + V[1] * p[1] + V[2] * p[2] - SUN_EXT * 0.5f;
}

static void sun_shadow_pass(void)
{
    if (!sun_now() || !sun_rec_n || !frame_open || sun_done_frame == (int)stat_frames || projection_type != 0) {
        return;
    }
    extern unsigned char *pG;
    if (!pG || (*(u16 *)(pG + 0x4F9C) != 0x100 && !sun_any_room)) {
        sun_rec_n = 0;
        return;
    }
    sun_done_frame = (int)stat_frames;
    imm_batch_flush();
    f32 U[3], V[3], u0, v0;
    sun_basis(U, V, &u0, &v0);
    u32 tgt = RE4_FB_END; /* needs EFFECT_MAP_BYTES of 256 KB (sun_now) */

    /* 1. casters into the target */
    sceGuDrawBufferList(GU_PSM_8888, (void *)tgt, SUN_MAP);
    sceGuOffset(2048 - SUN_MAP / 2, 2048 - SUN_MAP / 2);
    sceGuViewport(2048, 2048, SUN_MAP, SUN_MAP);
    sceGuScissor(0, 0, SUN_MAP, SUN_MAP);
    sceGuDisable(GU_DEPTH_TEST);
    sceGuDepthMask(GU_TRUE);
    sceGuDisable(GU_FOG);
    sceGuDisable(GU_CULL_FACE);
    sceGuDisable(GU_LIGHTING);
    sceGuDisable(GU_COLOR_LOGIC_OP);
    sceGuDisable(GU_DITHER);
    sceGuPixelMask(0);
    sceGuDisable(GU_BLEND);
    struct S {
        u32 c;
        s16 x, y, z, pad;
    } *q = sceGuGetMemory(2 * sizeof(struct S));
    q[0] = (struct S){0x00FFFFFFu, 0, 0, 0, 0};
    q[1] = (struct S){0x00FFFFFFu, SUN_MAP, SUN_MAP, 0, 0};
    sceGuDisable(GU_TEXTURE_2D);
    /* clear mode: colour and stencil (= the alpha byte) from the vertex: stencil 0 = lit */
    sceGuSendCommandi(211, ((GU_COLOR_BUFFER_BIT | GU_STENCIL_BUFFER_BIT) << 8) | 1);
    sceGuDrawArray(GU_SPRITES, GU_COLOR_8888 | GU_VERTEX_16BIT | GU_TRANSFORM_2D, 2, 0, q);
    sceGuSendCommandi(211, 0);
    ScePspFMatrix4 P = {{2 * U[0] / SUN_EXT, 2 * V[0] / SUN_EXT, 0, 0},
                        {2 * U[1] / SUN_EXT, 2 * V[1] / SUN_EXT, 0, 0},
                        {2 * U[2] / SUN_EXT, 2 * V[2] / SUN_EXT, 0, 0},
                        {-2 * u0 / SUN_EXT - 1, -2 * v0 / SUN_EXT - 1, 0, 1}};
    ScePspFMatrix4 I = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}, {0, 0, 0, 1}};
    sceGuSetMatrix(GU_PROJECTION, &P);
    sceGuSetMatrix(GU_VIEW, &I);
    /* a caster pixel: stencil (alpha byte) 0xFF. The parts' lists set their own texture function and blending, so their
     * colour is not black (dev_sun1); they leave the stencil alone */
    sceGuEnable(GU_STENCIL_TEST);
    sceGuStencilFunc(GU_ALWAYS, 0xFF, 0xFF);
    sceGuStencilOp(GU_KEEP, GU_KEEP, GU_REPLACE);
    for (int r = 0; r < sun_rec_n; r++) {
        NrMesh *m = sun_rec[r].m;
        if (!sun_parts(m) || !m->sun_nc) {
            continue;
        }
        ScePspFMatrix4 g;
        dl_model_matrix(&g, sun_rec[r].w, power_of_two(15 - m->frac));
        sceGuSetMatrix(GU_MODEL, &g);
        sceGuEnable(GU_ALPHA_TEST);
        sceGuAlphaFunc(GU_GREATER, 0x40, 0xFF);
        if (!sun_parts(m)) {
            continue;
        }
        for (u32 j = 0; j < m->sun_nc; j++) {
            sceGuCallList(m->frag[NR_LEVELS * m->sunp[m->sun_nr + j] + 1]);
        }
        sun_casters++;
    }
    sceGuTexFlush();
    sceGuDisable(GU_STENCIL_TEST);

    /* back to the frame */
    sceGuEnable(GU_DITHER);
    sceGuDrawBufferList(RE4_FB_PSM, gx_draw_fb, RE4_FB_STRIDE);
    sceGuDepthBuffer((void *)RE4_FB_DEPTH, RE4_FB_STRIDE);
    sceGuOffset(2048 - RE4_FB_WIDTH / 2, 2048 - RE4_FB_HEIGHT / 2);
    vp_dirty = proj_dirty = 1;
    shadows_reset();
    mesh_forget();
    ge_mode_valid = 0;
    apply_view_slow(); /* the frame's viewport, scissor and projection */

    if (sun_shadow_on == 2) { /* cost split: casters only */
        sun_rec_n = 0;
        return;
    }
    /* 2. receivers: the flat parts again, the target projected on them */
    static u32 __attribute__((aligned(64))) pal[256];
    if (!pal[0]) {
        for (int i = 0; i < 256; i++) {
            pal[i] = 0xFF000000u | (i < 128 ? 0xFFFFFFu : SUN_SHADE * 0x010101u); /* index = the stencil byte */
        }
        sceKernelDcacheWritebackRange(pal, sizeof pal);
    }
    nr_model_state(1, 0, 0); /* z test (the frame's function), no write */
    nr_model_blend(5);       /* multiply, white fog */
    sceGuDisable(GU_CULL_FACE);
    sceGuDisable(GU_ALPHA_TEST);
    ge_lighting_off();
    sceGuColor(0xFFFFFFFFu);
    ge_clut_pre();
    sceGuClutMode(GU_PSM_8888, 24, 0xFF, 0);
    sceGuClutLoad(32, pal);
    sceGuEnable(GU_TEXTURE_2D);
    ge_tex_mode(GU_PSM_T32, 0, 0);
    sceGuTexImage(0, SUN_MAP, SUN_MAP, SUN_MAP, (void *)(0x04000000u + tgt));
    ge_tex_replace(GU_TCC_RGB);
    sceGuTexFilter(GU_NEAREST, GU_NEAREST);
    sceGuTexWrap(GU_CLAMP, GU_CLAMP);
    sceGuTexScale(1.0f, 1.0f);
    sceGuTexOffset(0.0f, 0.0f);
    sceGuTexMapMode(GU_TEXTURE_MATRIX, 0, 0);
    sceGuTexProjMapMode(GU_POSITION);
    sceGuTexFlush();
    if (sun_shadow_dbg & 2) {
        nr_model_blend(0);
        sceGuDisable(GU_DEPTH_TEST);
        struct F {
            f32 u, v, x, y, z;
        } *f = sceGuGetMemory(2 * sizeof(struct F));
        f[0] = (struct F){0, 0, 0, 0, 0};
        f[0] = (struct F){0, 0, 0, 40, 0};
        f[1] = (struct F){256, 256, 160, 200, 0};
        sceGuTexMapMode(GU_TEXTURE_COORDS, 0, 0);
        sceGuDrawArray(GU_SPRITES, GU_TEXTURE_32BITF | GU_VERTEX_32BITF | GU_TRANSFORM_2D, 2, 0, f);
        sceGuTexMapMode(GU_TEXTURE_MATRIX, 0, 0);
        sceGuEnable(GU_DEPTH_TEST);
        nr_model_blend(5);
    }
    if (sun_shadow_dbg & 1) {
        nr_model_blend(0);
        sceGuDisable(GU_TEXTURE_2D);
        sceGuColor(0xFF0000FFu);
    }
    ScePspFMatrix4 cam;
    dl_model_matrix(&cam, camera_matrix, 1.0f);
    sceGuSetMatrix(GU_VIEW, &cam);
    for (int r = 0; r < sun_rec_n; r++) {
        NrMesh *m = sun_rec[r].m;
        f32 k = power_of_two(-m->frac), kk = power_of_two(15 - m->frac);
        const f32(*w)[4] = sun_rec[r].w, (*mv)[4] = sun_rec[r].mv;
        int any = 0;
        if (!sun_parts(m)) {
            continue;
        }
        for (u32 j = 0; j < m->sun_nr; j++) {
            u32 i = m->sunp[j];
            const struct NrPBox *b = part_box(m, i);
            f32 lo[3], hi[3];
            for (int a = 0; a < 3; a++) {
                lo[a] = b->bmin[a] * k;
                hi[a] = b->bmax[a] * k;
            }
            /* the main pass's level: nearest corner's view depth (model_culling.inl box_test) */
            f32 zmax = mv[2][3];
            for (int a = 0; a < 3; a++) {
                zmax += mv[2][a] * (mv[2][a] >= 0 ? hi[a] : lo[a]);
            }
            f32 depth = -zmax;
            int level = depth <= dl_lod_dist ? 0 : depth <= dl_lod2_dist ? 1 : 2;
            u32 *d = m->draw[NR_LEVELS * i + level];
            if (!d) {
                continue;
            }
            if (!any) {
                any = 1;
                ScePspFMatrix4 g, t;
                dl_model_matrix(&g, w, kk);
                sceGuSetMatrix(GU_MODEL, &g);
                /* texture matrix = projection rows x (world x kk); the source is the raw position / 32768 */
                f32 row[2][4] = {{U[0] / SUN_EXT, U[1] / SUN_EXT, U[2] / SUN_EXT, -u0 / SUN_EXT},
                                 {-V[0] / SUN_EXT, -V[1] / SUN_EXT, -V[2] / SUN_EXT, 1.0f + v0 / SUN_EXT}};
                f32 o[2][4];
                for (int j = 0; j < 2; j++) {
                    for (int c = 0; c < 4; c++) {
                        o[j][c] = row[j][0] * w[0][c] * (c < 3 ? kk : 1.0f) +
                                  row[j][1] * w[1][c] * (c < 3 ? kk : 1.0f) +
                                  row[j][2] * w[2][c] * (c < 3 ? kk : 1.0f) + (c == 3 ? row[j][3] : 0.0f);
                    }
                }
                t.x = (ScePspFVector4){o[0][0], o[1][0], 0, 0};
                t.y = (ScePspFVector4){o[0][1], o[1][1], 0, 0};
                t.z = (ScePspFVector4){o[0][2], o[1][2], 0, 0};
                t.w = (ScePspFVector4){o[0][3], o[1][3], 1, 1};
                sceGuSetMatrix(GU_TEXTURE, &t);
                sun_receivers++;
            }
            sceGuCallList(d);
        }
    }
    sceGuTexMapMode(GU_TEXTURE_COORDS, 0, 0);
    sceGuSetMatrix(GU_TEXTURE, &I);
    sceGuTexFlush();
    sceGuDisable(GU_TEXTURE_2D);
    nr_model_blend(0);
    shadows_reset();
    mesh_forget();
    vp_dirty = proj_dirty = 1;
    ge_mode_valid = 0;
    sun_rec_n = 0;
    if (++sun_frames % 120 == 0) {
        glue_stat("sun: frame %u: %u casters, %u receiver models a frame\n", stat_frames, sun_casters / 120,
                  sun_receivers / 120);
        sun_casters = sun_receivers = 0;
    }
}
