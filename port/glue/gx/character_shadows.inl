/* character_shadows.inl: the shadow of the characters' shapes on the scenery (big boss, 2026-12-22). Part of gx.c.
 * The game (game/shadow.cpp CharacterShadowTrans) picks the characters and the light: the room's own foot shadow light.
 * 1. While the scenery is drawn, csh_model / csh_part note the GE commands of the parts inside the shadows' volume.
 * 2. After each run of models (nr_shadow_flush: before the effects sorted among them, and at the end of a draw list),
 * the first time in a frame, the characters are drawn in one colour (white = no shadow) into one map in VRAM, all seen
 * from the light.
 * 3. The noted commands run again: z test without write, multiplied by the map projected through the texture matrix.
 * The same commands give the same depth, and nothing is chosen, culled or clipped a second time. Light from above
 * shades floors only, as on the PS2 (csh_floor): the volume has no depth compare, so a wall beside the character got
 * its shadow too, cut off where the next part of the wall lay above the volume. There is no depth compare on the GE:
 * the volume starts at the characters, so what stands before them stays lit. shortcut: rigid parts of a character
 * (weapons, helmets) do not cast; add them when their absence shows. */
#define CSH_MAP 256     /* 5650: 128 KB of EFFECT_MAP_BYTES, then the soft map: half of it in each direction, 32 KB */
#define CSH_TEXEL 14.0f /* mm: a small map uses fewer texels, or its edges get hard */
int char_shadow_on = 1; /* charshadow.txt: "0" off, "1 N" on for the N nearest, "2" map only (cost split) */
#define CSH_CHARS 6     /* game/shadow.cpp CHAR_SHADOW_MAX */
int char_shadow_max = 5;
static u32 csh_frames, csh_casters, csh_receivers, csh_parts, csh_words_sent;

typedef struct {                /* game/shadow.cpp has the same */
    f32 row[3][4];              /* world -> map: s = row0.p / row2.p, t = row1.p / row2.p, both 0..1 */
    f32 axis[4];                /* world -> distance behind the first character along the light */
    f32 reach;                  /* length of the volume */
    f32 size;                   /* mm across */
    int n;                      /* characters */
    int point;                  /* a point light: one character, q is not 1 */
    f32 bound[CSH_CHARS][3][2]; /* each one's part of the volume: from, to in s, t and distance */
} CharShadowMap;
extern const CharShadowMap *re4_char_shadow_map(void); /* this frame's, 0: none */
extern void re4_char_shadow_draw(int i);               /* nr_shadow_shade, then nr_shadow_mesh for each skinned mesh */

/* what the scenery pass drew inside the volume: the models' matrices, and runs of GE commands (words 0: a prebuilt
 * list) */
#define CSH_MODELS 96
#define CSH_PARTS 512
static struct {
    f32 w[3][4], mv[3][4];
    u8 frac;
} csh_models[CSH_MODELS];
static struct {
    const u32 *cmd;
    u16 words;
    u8 model, mask;     /* mask: the characters (bits) whose volume it reaches */
    const NrMesh *mesh; /* 0, or: only the floor triangles of this part */
    u16 part;
    u8 far, clip;
} csh_runs[CSH_PARTS];
static int csh_model_n, csh_run_n;
static int csh_recording;    /* nr_draw is drawing a model that the shadow may reach */
static f32 csh_volume[6][4]; /* for that model: csh_planes or csh_light_space */
static const CharShadowMap *csh_map;
static u32 csh_map_frame = ~0u;
static f32 csh_corner[CSH_CHARS][8][3]; /* the characters' volumes in the world */
static f32 csh_low[3], csh_high[3];     /* the box around them */
static u32 csh_tested, csh_area;
static int csh_map_drawn; /* this frame: the texels used, 0 before */

/* 1: the box may be inside (its corner farthest along each plane is) */
static int csh_hit(const f32 p[6][4], const s16 lo[3], const s16 hi[3])
{
    for (int i = 0; i < 6; i++) {
        const f32 *q = p[i];
        if (q[0] * (f32)(q[0] > 0.0f ? hi[0] : lo[0]) + q[1] * (f32)(q[1] > 0.0f ? hi[1] : lo[1]) +
                q[2] * (f32)(q[2] > 0.0f ? hi[2] : lo[2]) + q[3] <
            0.0f) {
            return 0;
        }
    }
    return 1;
}

/* the volume as six planes (inside >= 0) in the raw units of a model's boxes: world matrix w, fixed-point scale k. The
 * four sides are s >= 0, s <= q, t >= 0, t <= q, so a point light works too */
static void csh_planes(const CharShadowMap *c, const f32 w[3][4], f32 k, f32 out[6][4])
{
    f32 a[6][4];
    for (int j = 0; j < 4; j++) {
        a[0][j] = c->row[0][j];
        a[1][j] = c->row[2][j] - c->row[0][j];
        a[2][j] = c->row[1][j];
        a[3][j] = c->row[2][j] - c->row[1][j];
        a[4][j] = c->axis[j];
        a[5][j] = -c->axis[j];
    }
    a[5][3] += c->reach;
    for (int i = 0; i < 6; i++) {
        for (int x = 0; x < 4; x++) {
            f32 v = a[i][0] * w[0][x] + a[i][1] * w[1][x] + a[i][2] * w[2][x];
            out[i][x] = x < 3 ? v * k : v + a[i][3];
        }
    }
}

/* parallel light: a box's s, t and distance from its raw units */
static void csh_light_space(const CharShadowMap *c, const f32 w[3][4], f32 k, f32 out[3][4])
{
    for (int i = 0; i < 3; i++) {
        const f32 *a = i < 2 ? c->row[i] : c->axis;
        for (int x = 0; x < 4; x++) {
            f32 v = a[0] * w[0][x] + a[1] * w[1][x] + a[2] * w[2][x];
            out[i][x] = x < 3 ? v * k * 0.5f : v + a[3];
        }
    }
}
/* the characters (bits) whose volume a box of the model may be inside */
static u32 csh_reaches(const s16 lo[3], const s16 hi[3])
{
    if (csh_map->point) {
        return csh_hit(csh_volume, lo, hi) != 0;
    }
    f32 from[3], to[3];
    for (int i = 0; i < 3; i++) {
        const f32 *q = csh_volume[i];
        f32 c = q[3], h = 0.0f;
        for (int x = 0; x < 3; x++) {
            c += q[x] * (f32)(lo[x] + hi[x]);
            h += fabsf(q[x]) * (f32)(hi[x] - lo[x]);
        }
        from[i] = c - h;
        to[i] = c + h;
    }
    u32 mask = 0;
    for (int i = 0; i < csh_map->n; i++) {
        const f32(*b)[2] = csh_map->bound[i];
        if (to[0] >= b[0][0] && from[0] <= b[0][1] && to[1] >= b[1][0] && from[1] <= b[1][1] && to[2] >= b[2][0] &&
            from[2] <= b[2][1]) {
            mask |= 1u << i;
        }
    }
    return mask;
}

/* the corners of the characters' volumes: bit 0 s, bit 1 t, bit 2 distance; each is where three planes meet */
static void csh_corners(const CharShadowMap *c)
{
    for (int i = 0; i < 8 * c->n; i++) {
        const f32(*b)[2] = c->bound[i / 8];
        f32 a[3][4], n[3][3];
        for (int j = 0; j < 4; j++) {
            a[0][j] = c->row[0][j] - b[0][i & 1] * c->row[2][j];
            a[1][j] = c->row[1][j] - b[1][i >> 1 & 1] * c->row[2][j];
            a[2][j] = c->axis[j];
        }
        a[2][3] -= b[2][i >> 2 & 1];
        for (int r = 0; r < 3; r++) {
            const f32 *u = a[(r + 1) % 3], *v = a[(r + 2) % 3];
            for (int j = 0; j < 3; j++) {
                n[r][j] = u[(j + 1) % 3] * v[(j + 2) % 3] - u[(j + 2) % 3] * v[(j + 1) % 3];
            }
        }
        f32 det = a[0][0] * n[0][0] + a[0][1] * n[0][1] + a[0][2] * n[0][2];
        for (int j = 0; j < 3; j++) {
            f32 x = -(a[0][3] * n[0][j] + a[1][3] * n[1][j] + a[2][3] * n[2][j]) / det;
            csh_corner[i / 8][i % 8][j] = x;
            csh_low[j] = i && csh_low[j] < x ? csh_low[j] : x;
            csh_high[j] = i && csh_high[j] > x ? csh_high[j] : x;
        }
    }
}

/* the characters (bits) whose volume is on the screen; r = x0, y0, x1, y1 around these volumes */
static u32 csh_screen(int r[4])
{
    u32 seen = 0;
    f32 v[8][3], all_lo[2] = {1e9f, 1e9f}, all_hi[2] = {-1e9f, -1e9f};
    r[0] = r[1] = 0;
    r[2] = SCR_W;
    r[3] = SCR_H;
    /* only the usual whole-screen view (apply_view_slow): its centre is the screen's */
    int band =
        sc[1] == 56 && (int)sc[3] == efb_height - 111 && !(gx_dbg & 0x100000) && (letterbox_now || letterbox_prev);
    if (vp[0] != 0 || vp[1] != 0 || (int)vp[2] != efb_width || (int)vp[3] != efb_height || sc[0] != 0 ||
        (int)sc[2] != efb_width || !(band || (sc[1] == 0 && (int)sc[3] == efb_height))) {
        return ~0u;
    }
    const f32 near = NEAR_PASS_ZNEAR;
    for (int m = 0; m < csh_map->n; m++) {
        f32 lo[2] = {1e9f, 1e9f}, hi[2] = {-1e9f, -1e9f};
        for (int i = 0; i < 8; i++) {
            for (int j = 0; j < 3; j++) {
                v[i][j] = camera_matrix[j][0] * csh_corner[m][i][0] + camera_matrix[j][1] * csh_corner[m][i][1] +
                          camera_matrix[j][2] * csh_corner[m][i][2] + camera_matrix[j][3];
            }
        }
        for (int i = 0; i < 8; i++) {
            for (int e = 0; e < 4; e++) { /* the corner, then where its edges cross the near plane */
                int o = e ? i ^ (1 << (e - 1)) : i;
                f32 x = v[i][0], y = v[i][1], z = v[i][2];
                if (e) {
                    if ((z <= -near) == (v[o][2] <= -near)) {
                        continue;
                    }
                    f32 t = (-near - z) / (v[o][2] - z);
                    x += (v[o][0] - x) * t;
                    y += (v[o][1] - y) * t;
                    z = -near;
                } else if (z > -near) {
                    continue;
                }
                f32 q[2] = {(proj[0][0] * x + proj[0][2] * z) / -z * viewport_half_width + SCR_W / 2,
                            SCR_H / 2 - (proj[1][1] * y + proj[1][2] * z) / -z * viewport_half_height};
                for (int j = 0; j < 2; j++) {
                    lo[j] = lo[j] < q[j] ? lo[j] : q[j];
                    hi[j] = hi[j] > q[j] ? hi[j] : q[j];
                }
            }
        }
        if (hi[0] <= 0.0f || lo[0] >= SCR_W || hi[1] <= 0.0f || lo[1] >= SCR_H) {
            continue;
        }
        seen |= 1u << m;
        for (int j = 0; j < 2; j++) {
            all_lo[j] = all_lo[j] < lo[j] ? all_lo[j] : lo[j];
            all_hi[j] = all_hi[j] > hi[j] ? all_hi[j] : hi[j];
        }
    }
    for (int j = 0; seen && j < 2; j++) {
        f32 size = (f32)r[j + 2];
        /* at least 16 pixels: a 1-pixel scissor hangs the PSP's GE */
        int a = all_lo[j] < 4.0f ? 0 : ((int)all_lo[j] - 3) & ~1;
        int b = all_hi[j] > size - 4.0f ? r[j + 2] : ((int)all_hi[j] + 4) & ~1;
        if (b - a < 16) {
            a = a + 16 > r[j + 2] ? r[j + 2] - 16 : a;
            b = a + 16;
        }
        r[j] = a;
        r[j + 2] = b;
    }
    return seen;
}

/* Is the model near a shadow (box against box)? trans.cpp asks for a whole batch in one loop before the first draw:
 * between the draws the test cost 12 us a model, nearly all of it cache misses (r101, PSP, 2026-12-25). */
int nr_near_shadow = 1; /* the answer for the model that is drawn next */
int nr_shadow_reaches(const void *mesh, const f32 w[3][4])
{
    const NrMesh *m = mesh;
    if (csh_map_frame != stat_frames) {
        csh_map_frame = stat_frames;
        csh_model_n = csh_run_n = csh_map_drawn = 0;
        csh_map = char_shadow_on ? re4_char_shadow_map() : 0;
        if (csh_map) {
            csh_corners(csh_map);
        }
    }
    if (!csh_map || projection_type != 0 || !m->pbox || m->skin || m->dyn) {
        return 0;
    }
    if (m->box.nv) { /* most models are nowhere near */
        f32 k = power_of_two(-m->frac);
        for (int j = 0; j < 3; j++) {
            f32 c = w[j][3], h = 0.0f;
            for (int x = 0; x < 3; x++) {
                f32 a = w[j][x] * k * 0.5f;
                c += a * (f32)(m->box.bmin[x] + m->box.bmax[x]);
                h += fabsf(a) * (f32)(m->box.bmax[x] - m->box.bmin[x]);
            }
            if (c + h < csh_low[j] || c - h > csh_high[j]) {
                return 0;
            }
        }
    }
    return 1;
}
/* before a model's parts are drawn: 1 = note its parts (csh_recording) */
static int csh_model(const NrMesh *m, const f32 w[3][4], const f32 mv[3][4])
{
    if (!nr_near_shadow || !nr_shadow_reaches(m, w) || csh_model_n == CSH_MODELS) {
        return 0;
    }
    f32 k = power_of_two(-m->frac);
    csh_tested++;
    if (csh_map->point) {
        csh_planes(csh_map, w, k, csh_volume);
    } else {
        csh_light_space(csh_map, w, k, csh_volume);
    }
    if (m->box.nv && !csh_reaches(m->box.bmin, m->box.bmax)) {
        return 0;
    }
    memcpy(csh_models[csh_model_n].w, w, sizeof csh_models[0].w);
    memcpy(csh_models[csh_model_n].mv, mv, sizeof csh_models[0].mv);
    csh_models[csh_model_n].frac = m->frac;
    csh_recording = 1;
    return 1;
}
static void csh_model_end(void)
{
    if (csh_recording && csh_run_n && csh_runs[csh_run_n - 1].model == csh_model_n) {
        csh_model_n++;
    }
    csh_recording = 0;
}
/* the triangles of part i that face up (steeper than 60 degrees: a wall; down: a ceiling, r100's house had Leon's
 * shadow on its roof, 2026-12-23); w: the model's world matrix */
static const struct NrFloor *csh_floor(NrMesh *m, u32 i, int far, const f32 w[3][4])
{
    if (!m->floor && !(m->floor = calloc(2 * m->np, sizeof *m->floor))) {
        return 0;
    }
    const GeometryEntry *e = m->ent[i];
    far = far && e->idx_lod;
    struct NrFloor *f = &m->floor[2 * i + far];
    if (f->kind) {
        return f;
    }
    const GeometryHeader *h = e->h;
    int col = h->col && m->vc != 2, vs = vertex_stride(col, h->flags & 1), po = vpos(col, vs);
    const u8 *vb = far && e->scn ? e->vb_lod : col || !h->col ? e->vb : e->vb_plain;
    const u16 *ix = far ? e->idx_lod : e->idx;
    u32 ni = far ? h->ni_lod : h->ni, n = 0;
    f->kind = 1; /* unknown: as a floor */
    u16 *up = vb && ix && ni && ni < 65536 ? memalign(16, (ni * 2 + 15) & ~15u) : 0;
    if (!up) {
        return f;
    }
    f32 y2 = w[1][0] * w[1][0] + w[1][1] * w[1][1] + w[1][2] * w[1][2];
    for (u32 t = 0; t + 2 < ni; t += 3) {
        const s16 *a = (const s16 *)(vb + ix[t] * vs + po), *b = (const s16 *)(vb + ix[t + 1] * vs + po),
                  *c = (const s16 *)(vb + ix[t + 2] * vs + po);
        f32 u[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]}, v[3] = {c[0] - a[0], c[1] - a[1], c[2] - a[2]};
        f32 q[3] = {u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0]};
        f32 y = w[1][0] * q[0] + w[1][1] * q[1] + w[1][2] * q[2];
        if (y > 0.0f && y * y > 0.25f * y2 * (q[0] * q[0] + q[1] * q[1] + q[2] * q[2])) {
            up[n++] = ix[t];
            up[n++] = ix[t + 1];
            up[n++] = ix[t + 2];
        }
    }
    f->kind = n == ni ? 1 : n ? 3 : 2;
    if (f->kind == 3) {
        u16 *fit = memalign(16, (n * 2 + 15) & ~15u);
        if (fit) {
            memcpy(fit, up, n * 2);
            free(up);
            up = fit;
        }
        sceKernelDcacheWritebackRange(up, n * 2);
        f->ix = up;
        f->ni = (u16)n;
    } else {
        free(up);
    }
    return f;
}
/* part i was just drawn: by the list `cmd` (words 0), or by the commands from `cmd` on (cells, clipped triangles) */
static void csh_part(NrMesh *m, u32 i, int level, const u32 *cmd, u32 words)
{
    const struct NrPBox *b = part_box(m, i);
    if (b->skip || b->cutout || csh_run_n == CSH_PARTS) {
        return;
    }
    u32 mask = csh_reaches(b->bmin, b->bmax);
    if (!mask) {
        return;
    }
    csh_runs[csh_run_n].mesh = 0;
    if (csh_map->axis[1] < -0.5f) {
        const struct NrFloor *f = csh_floor(m, i, level, csh_models[csh_model_n].w);
        if (f && f->kind == 2) {
            return;
        }
        if (f && f->kind == 3) {
            csh_runs[csh_run_n].mesh = m;
            csh_runs[csh_run_n].part = (u16)i;
            csh_runs[csh_run_n].far = level != 0;
            csh_runs[csh_run_n].clip = words != 0;
        }
    }
    csh_runs[csh_run_n].mask = (u8)mask;
    csh_runs[csh_run_n].cmd = cmd;
    csh_runs[csh_run_n].words = (u16)words;
    csh_runs[csh_run_n].model = (u8)csh_model_n;
    csh_run_n++;
}
/* the same for the commands since the part's start or its state list (nr_state_call: textures, not wanted here) */
static inline void csh_part_since(NrMesh *m, u32 i, int level)
{
    u32 words = (u32)(gu_list->current - gu_state_end);
    if (words && words < 4096) {
        csh_part(m, i, level, gu_state_end, words);
    }
}
/* the GE list started again in mid-frame: the noted commands are gone */
static void csh_forget(void) { csh_model_n = csh_run_n = csh_recording = 0; }

/* one skinned mesh into the map */
void nr_shadow_mesh(const void *d, const void *tpl, const void *atpl, const f32 pm[3][4], const void *pal)
{
    NrMesh *m = nr_find_mesh(d, tpl, atpl, 1);
    if (!m) {
        return;
    }
    ScePspFMatrix4 g;
    dl_model_matrix(&g, pm, power_of_two(15 - m->frac));
    ge_matrix43(0x3A, GU_MODEL, &g);
    const int vt = GU_TEXTURE_16BIT | GU_VERTEX_16BIT | GU_INDEX_16BIT | GU_TRANSFORM_3D;
    if (m->shadow) {
        skin_draw(m->shadow, pal, 0, vt, m->frac);
        return;
    }
    if (dl_shadows_found) { /* a tiny model (eyes, fingers): nothing to see in the shadow */
        return;
    }
    /* data converted before 2026-12-22: the model itself */
    for (u32 i = 0; i < m->np; i++) {
        const GeometryEntry *e = m->ent[i];
        if (e) {
            skin_draw(e, pal, e->sk->nb_lod != 0, vt | (e->h->flags & 1 ? GU_NORMAL_8BIT : 0), m->frac);
        }
    }
}

/* 1: a sphere (world) may be on the screen; the camera and projection of the last draw, so the caller leaves a margin
 */
int nr_shadow_visible(const f32 c[3], f32 r)
{
    f32 v[3];
    for (int i = 0; i < 3; i++) {
        v[i] =
            camera_matrix[i][0] * c[0] + camera_matrix[i][1] * c[1] + camera_matrix[i][2] * c[2] + camera_matrix[i][3];
    }
    if (projection_type != 0) {
        return 1;
    }
    f32 a = proj[0][0], b = proj[1][1];
    return v[2] < r && fabsf(v[0]) * a + v[2] < r * sqrtf(1.0f + a * a) &&
           fabsf(v[1]) * b + v[2] < r * sqrtf(1.0f + b * b);
}

/* a white rectangle from the corner of the target */
static void csh_white(int size)
{
    struct S {
        u32 c;
        s16 x, y, z, pad;
    } *q = sceGuGetMemory(2 * sizeof(struct S));
    q[0] = (struct S){0xFFFFFFFFu, 0, 0, 0, 0};
    q[1] = (struct S){0xFFFFFFFFu, (s16)size, (s16)size, 0, 0};
    sceGuDrawArray(GU_SPRITES, GU_COLOR_8888 | GU_VERTEX_16BIT | GU_TRANSFORM_2D, 2, 0, q);
}
/* the average of 4 x 4 texels of the map into each texel of the soft map: four bilinear copies, blended; only the n
 * texels used */
static void csh_soften(u32 map, u32 soft, int n)
{
    static const f32 at[4][2] = {{-1, -1}, {1, -1}, {-1, 1}, {1, 1}};
    int end = n / 2 + 2 < CSH_MAP / 2 ? n / 2 + 2 : CSH_MAP / 2;
    sceGuDrawBufferList(GU_PSM_5650, (void *)soft, CSH_MAP / 2);
    sceGuScissor(0, 0, CSH_MAP / 2, CSH_MAP / 2);
    csh_white(CSH_MAP / 2); /* scenery beside a small map reads it */
    sceGuEnable(GU_TEXTURE_2D);
    ge_tex_mode(GU_PSM_5650, 0, 0);
    ge_tex_replace(GU_TCC_RGB);
    sceGuTexFilter(GU_LINEAR, GU_LINEAR);
    sceGuTexWrap(GU_CLAMP, GU_CLAMP);
    sceGuTexImage(0, CSH_MAP, CSH_MAP, CSH_MAP, (void *)(0x04000000u + map));
    sceGuTexFlush();
    for (int i = 0; i < 4; i++) {
        if (i) {
            u32 part = (u32)(255.0f / (f32)(i + 1)) * 0x010101u;
            sceGuEnable(GU_BLEND);
            sceGuBlendFunc(GU_ADD, GU_FIX, GU_FIX, part, 0xFFFFFFu - part);
        }
        textured_strips(at[i][0], at[i][1], 2 * end + at[i][0], 2 * end + at[i][1], 0, 0, end, end);
    }
    sceGuDisable(GU_BLEND);
    sceGuDisable(GU_TEXTURE_2D);
}

/* the characters into the map */
static void csh_draw_map(const CharShadowMap *c, u32 tgt, int n, u32 seen)
{
    sceGuOffset(2048 - n / 2, 2048 - n / 2);
    sceGuViewport(2048, 2048, n, n);
    sceGuDisable(GU_DEPTH_TEST);
    sceGuDepthMask(GU_TRUE);
    sceGuDisable(GU_FOG);
    sceGuDisable(GU_CULL_FACE);
    ge_lighting_off();
    sceGuDisable(GU_COLOR_LOGIC_OP);
    sceGuDisable(GU_DITHER);
    sceGuDisable(GU_BLEND);
    sceGuDisable(GU_ALPHA_TEST);
    sceGuDisable(GU_TEXTURE_2D);
    sceGuPixelMask(0);
    sceGuDrawBufferList(GU_PSM_5650, (void *)tgt, CSH_MAP);
    sceGuScissor(0, 0, CSH_MAP, CSH_MAP);
    csh_white(n + 8 < CSH_MAP ? n + 8 : CSH_MAP);
    sceGuScissor(3, 3, n - 3,
                 n - 3); /* a white border, as wide as csh_soften reaches: outside, the edge texel repeats */
    ScePspFMatrix4 I = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}, {0, 0, 0, 1}};
    sceGuSetMatrix(GU_VIEW, &I);
    const f32(*r)[4] = c->row;
    ScePspFMatrix4 P = {{2 * r[0][0] - r[2][0], r[2][0] - 2 * r[1][0], 0, r[2][0]},
                        {2 * r[0][1] - r[2][1], r[2][1] - 2 * r[1][1], 0, r[2][1]},
                        {2 * r[0][2] - r[2][2], r[2][2] - 2 * r[1][2], 0, r[2][2]},
                        {2 * r[0][3] - r[2][3], r[2][3] - 2 * r[1][3], 0, r[2][3]}};
    sceGuSetMatrix(GU_PROJECTION, &P);
    for (int i = 0; i < c->n; i++) {
        if (seen >> i & 1) {
            re4_char_shadow_draw(i);
            csh_casters++;
        }
    }
    csh_soften(tgt, tgt + CSH_MAP * CSH_MAP * 2, n);
    /* back to the frame */
    sceGuEnable(GU_DITHER);
    sceGuDrawBufferList(RE4_FB_PSM, gx_draw_fb, RE4_FB_STRIDE);
    sceGuDepthBuffer((void *)RE4_FB_DEPTH, RE4_FB_STRIDE);
    sceGuOffset(2048 - RE4_FB_WIDTH / 2, 2048 - RE4_FB_HEIGHT / 2);
    vp_dirty = proj_dirty = 1;
    shadows_reset();
    mesh_forget();
    ge_mode_valid = 0;
    apply_view_slow();
}
void nr_shadow_shade(f32 dark) { sceGuColor(0xFF000000u | (u32)(255.0f * (1.0f - dark)) * 0x010101u); }

/* the floor triangles of a noted part (csh_floor), with the matrices of its model */
static void csh_draw_floor(int run)
{
    const NrMesh *m = csh_runs[run].mesh;
    const GeometryEntry *e = m->ent[csh_runs[run].part];
    int far = csh_runs[run].far, ss = 0;
    const struct NrFloor *f = &m->floor[2 * csh_runs[run].part + (far && e->idx_lod)];
    f32 k = power_of_two(-m->frac);
    if (csh_runs[run].clip) {
        view_planes_set(k);
    }
    MeClip c;
    u32 vt = nr_clip_job(m, e, far, k, &c);
    if (!vt) {
        return;
    }
    c.ix = f->ix;
    c.ni = f->ni;
    c.nv = 0; /* each triangle for itself */
    if (!csh_runs[run].clip || !nr_clip_emit(&c, vt, c.ge_vb, c.vs, 0, &ss)) {
        nr_cell_draw(vt, c.ge_vb, f->ix, f->ni, 0, &ss);
    }
}

/* the noted scenery again, multiplied by the map */
static void csh_project(const CharShadowMap *c, u32 soft, int n, const int area[4], u32 seen)
{
    f32 used = (f32)n / CSH_MAP; /* share of the soft map */
    nr_model_state(1, 0, 0);     /* z test, no write */
    nr_model_blend(5);           /* multiply, white fog */
    ge_lighting_off();
    sceGuColor(0xFFFFFFFFu);
    sceGuEnable(GU_TEXTURE_2D);
    ge_tex_mode(GU_PSM_5650, 0, 0);
    ge_tex_replace(GU_TCC_RGB);
    sceGuTexFilter(GU_LINEAR, GU_LINEAR);
    sceGuTexWrap(GU_CLAMP, GU_CLAMP);
    sceGuTexScale(1.0f, 1.0f);
    sceGuTexOffset(0.0f, 0.0f);
    sceGuTexMapMode(GU_TEXTURE_MATRIX, 0, 0);
    sceGuTexProjMapMode(GU_POSITION);
    sceGuTexImage(0, CSH_MAP / 2, CSH_MAP / 2, CSH_MAP / 2, (void *)(0x04000000u + soft));
    sceGuTexFlush();
    sceGuScissor(area[0], area[1], area[2], area[3]);
    int model = -1;
    for (int i = 0; i < csh_run_n; i++) {
        if (!(csh_runs[i].mask & seen)) {
            continue;
        }
        if (csh_runs[i].model != model) {
            model = csh_runs[i].model;
            const f32(*w)[4] = csh_models[model].w;
            f32 k = power_of_two(15 - csh_models[model].frac), o[3][4];
            glue_gx_view_model(camera_matrix, w);
            GXLoadPosMtxImm(csh_models[model].mv, 0);
            GXSetCurrentMtx(0);
            dl_matrices(csh_models[model].frac);
            for (int j = 0; j < 3; j++) {
                for (int x = 0; x < 4; x++) {
                    f32 v = c->row[j][0] * w[0][x] + c->row[j][1] * w[1][x] + c->row[j][2] * w[2][x];
                    o[j][x] = (x < 3 ? v * k : v + c->row[j][3]) * (j < 2 ? used : 1.0f);
                }
            }
            ScePspFMatrix4 t = {{o[0][0], o[1][0], o[2][0], 0},
                                {o[0][1], o[1][1], o[2][1], 0},
                                {o[0][2], o[1][2], o[2][2], 0},
                                {o[0][3], o[1][3], o[2][3], 1}};
            sceGuSetMatrix(GU_TEXTURE, &t);
            csh_receivers++;
        }
        if (csh_runs[i].mesh) {
            csh_draw_floor(i);
        } else if (!csh_runs[i].words) {
            sceGuCallList(csh_runs[i].cmd);
        } else {
            u32 *p = gu_list->current;
            for (u32 j = 0; j < csh_runs[i].words; j++) {
                p[j] = csh_runs[i].cmd[j];
            }
            gu_list->current = p + csh_runs[i].words;
            csh_words_sent += csh_runs[i].words;
        }
        csh_parts++;
    }
    ScePspFMatrix4 I = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}, {0, 0, 0, 1}};
    sceGuTexMapMode(GU_TEXTURE_COORDS, 0, 0);
    sceGuSetMatrix(GU_TEXTURE, &I);
    sceGuTexFlush();
    sceGuDisable(GU_TEXTURE_2D);
    nr_model_blend(0);
}

static void character_shadow_pass(void)
{
    if (csh_map_frame != stat_frames || !csh_run_n || !frame_open || projection_type != 0) {
        return;
    }
    int area[4];
    u32 seen = csh_screen(area), used = 0;
    for (int i = 0; i < csh_run_n; i++) {
        used |= csh_runs[i].mask;
    }
    if (!(seen & used)) { /* no scenery of this run in a visible volume */
        csh_model_n = csh_run_n = 0;
        return;
    }
    csh_area += (u32)((area[2] - area[0]) * (area[3] - area[1]));
    frame_begin();
    imm_batch_flush();
    imm_leave();
    u32 tgt = RE4_FB_END; /* EFFECT_MAP_BYTES */
    int first = !csh_map_drawn;
    if (first) {
        int n = (int)(csh_map->size / CSH_TEXEL);
        csh_map_drawn = (n < 64 ? 64 : n > CSH_MAP ? CSH_MAP : n) & ~1;
        csh_draw_map(csh_map, tgt, csh_map_drawn, seen);
    }
    if (char_shadow_on != 2) {
        csh_project(csh_map, tgt + CSH_MAP * CSH_MAP * 2, csh_map_drawn, area, seen);
    }
    shadows_reset();
    mesh_forget();
    nr_forget();
    matrix_epoch++;
    vp_dirty = proj_dirty = 1;
    ge_mode_valid = 0;
    nr_model_done();
    kick();
    csh_model_n = csh_run_n = 0;
    if (first && ++csh_frames % 120 == 0) {
        glue_stat("charshadow: per frame %.1f characters, %.1f models, %.1f parts, %.0f words; %.1f models tested, "
                  "%.0f %% of the screen\n",
                  csh_casters / 120.0f, csh_receivers / 120.0f, csh_parts / 120.0f, csh_words_sent / 120.0f,
                  csh_tested / 120.0f, csh_area / (1.2f * SCR_W * SCR_H));
        csh_tested = csh_area = 0;
        csh_casters = csh_receivers = csh_parts = csh_words_sent = 0;
    }
}
