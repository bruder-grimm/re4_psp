/* specular.inl: the shine on metal, leather and wet skin (2026-12-23). Part of gx.c.
 * Models name it per part (cPolyHeader: flag 0x13, texture, colour, size); the PS2 files have the same bytes as the
 * GameCube's. A small picture of highlights (core.das, trans.cpp Specular[]) is looked up by the normal as the camera
 * sees it and added to the part, which is drawn a second time with an equal depth test. GameCube (trans.cpp
 * specularSetup): uv = 0.5 +- normal x decay, x the part's lit colour x its specular colour. The pictures are the
 * GameCube's (ps2body.highlights): the PS2's belong to its own lookup (half the range, u mirrored). The GE makes the uv
 * itself (shade mapping): the normal after skinning, against the directions of lights 2 and 3. shortcut: lights 3 and 4
 * count at the highlight's middle, not per vertex (specular_light). Parts without normals (baked rooms) have none. The
 * patches on leather: specular_bump_mark. */
int specular_on = 1;               /* specular.txt: "0" off, "1" on, "3" test: the bare highlights in white */
u32 nr_specular_color;             /* trans.cpp: the model's own specular colour (cModelInfo color2), 0 = the parts' */
extern u32 Specular[9][8];         /* trans.cpp: GXTexObj */
#define SPECULAR_TEXTURES 5        /* in core.das */
int specular_bump = 1;             /* specular.txt, second number: 0 smooth */
#define SPECULAR_BUMP_DIST 2500.0f /* a model further away shines without the bump: it takes two draws more */
#define SPECULAR_LEAN 9.0f         /* grey of a typical bump of the GameCube's pictures (6 to 13 on Leon) */
const f32 (*nr_specular_mat)[4];   /* trans.cpp: cModel mat, 0 = the matrix drawn with */
static u32 specular_models, specular_parts, specular_frame;

/* the model's shiny parts; called once when it is built */
static void specular_collect(NrMesh *m, const u8 *first)
{
    const u8 *part = first;
    int n = 0;
    for (u32 i = 0; i < m->np; i++, part += 0x20 + *(const u32 *)(part + 0x18)) {
        n += (part[0x0B] & 0x13) && m->ent[i] && (m->ent[i]->h->flags & 1);
    }
    if (!n || !(m->specular = calloc(n, sizeof *m->specular))) {
        return;
    }
    part = first;
    for (u32 i = 0; i < m->np; i++, part += 0x20 + *(const u32 *)(part + 0x18)) {
        if (!(part[0x0B] & 0x13) || !m->ent[i] || !(m->ent[i]->h->flags & 1)) {
            continue;
        }
        struct NrSpecular *s = &m->specular[m->nspecular++];
        s->part = (u16)i;
        s->own = part[0x0B] & 0x10 ? 1 : 0;
        s->tex = s->own ? part[0x17] : part[0x0F] < SPECULAR_TEXTURES ? part[0x0F] : 0;
        s->decay = part[0x15] ? part[0x15] : 50;
        s->color = part[0x10] | part[0x11] << 8 | part[0x12] << 16;
        s->bump = part[0x0B] & 1 ? part[0x0D] : 0xFF;
    }
}

/* The GameCube turns the normal by the model's matrix, not by the root joint's it draws with (commonModelTrans:
 * updateMatrices gets m->mat, the position matrix is pList->mat): the highlights stay with the body when the hips turn.
 * Row `row` of the camera as a direction for the normals this draw makes. */
static ScePspFVector3 specular_direction(int row, f32 sign, const f32 pm[3][4], int split)
{
    f32 d[3], t[3];
    for (int i = 0; i < 3; i++) {
        d[i] = camera_matrix[row][i] * sign;
    }
    if (nr_specular_mat) {
        for (int i = 0; i < 3; i++) {
            t[i] = nr_specular_mat[0][i] * d[0] + nr_specular_mat[1][i] * d[1] + nr_specular_mat[2][i] * d[2];
        }
        for (int i = 0; i < 3; i++) {
            d[i] = pm[i][0] * t[0] + pm[i][1] * t[1] + pm[i][2] * t[2];
        }
    }
    if (!split) {
        for (int i = 0; i < 3; i++) {
            t[i] = camera_matrix[i][0] * d[0] + camera_matrix[i][1] * d[1] + camera_matrix[i][2] * d[2];
        }
        memcpy(d, t, sizeof d);
    }
    f32 l = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    l = l > 0.0f ? 1.0f / l : 0.0f;
    return (ScePspFVector3){d[0] * l, d[1] * l, d[2] * l};
}

/* The GE's shade mapping is uv = scale x (1 + normal . light) / 2: it leaves out the texture offset (PSP and PPSSPP,
 * 2026-12-25). Wanted: uv = middle + half x (normal . axis). So the light leans from the axis towards the viewer by the
 * angle whose tangent is t: with scale = 2 half x sqrt(1 + t^2) this is right where the normal's part towards the
 * viewer is `facing` (the highlight), and nearly right around it. Returns the scale. */
static f32 specular_axis(int light, const ScePspFVector3 *axis, const ScePspFVector3 *viewer, f32 half, f32 middle,
                         f32 facing)
{
    f32 a = middle / half, q = 1.0f - facing * facing, root = a * a - q; /* the root of the quadratic equation for t */
    f32 t = (sqrtf(root > 0.0f ? root : 0.0f) - a * facing) / q;
    f32 n = 1.0f / sqrtf(1.0f + t * t);
    ScePspFVector3 d = {(axis->x + viewer->x * t) * n, (axis->y + viewer->y * t) * n, (axis->z + viewer->z * t) * n};
    sceGuLight(light, GU_DIRECTIONAL, GU_DIFFUSE, &d);
    return 2.0f * half / n;
}

static void specular_part(const NrMesh *m, const struct NrSpecular *s, const void *pal)
{
    if (pal) {
        skin_draw(m->ent[s->part], pal, 0,
                  GU_TEXTURE_16BIT | GU_NORMAL_8BIT | GU_VERTEX_16BIT | GU_INDEX_16BIT | GU_TRANSFORM_3D, m->frac);
    } else {
        sceGuCallList(m->draw[NR_LEVELS * s->part]);
        stat_tris += m->ptri[NR_LEVELS * s->part];
    }
}

/* The bump (GameCube bumpSetup: an indirect stage moves the highlight's lookup by the bump picture's texel) breaks the
 * shine on leather into patches. The GE cannot look up with a looked-up value, so the converter reduced the picture to
 * two levels (ps2swap.bump_patches): this draw puts them into the lowest stencil bit (the frame's alpha), then the
 * highlight is drawn once for each, moved one way or the other. The bit is 0 before and after (ge_clear, the second
 * highlight). */
#define SPECULAR_BIT 0x01000000u
static int specular_bump_mark(const NrMesh *m, const struct NrSpecular *s, const void *pal)
{
    union {
        TexObj o;
        u32 gx[8];
    } t;
    if (!nr_init_texture(&t.o, m->tpl, m->atpl, s->bump, 1) || !t.o.img || !tex_bind_native(&t.o)) {
        return 0;
    }
    f32 k = m->ent[s->part]->h->flags & 2 ? 128.0f : 1.0f; /* as the part's own texture (mesh_build.inl) */
    f32 sx = k * t.o.w / pow2(t.o.w), sy = k * t.o.h / pow2(t.o.h);
    sceGuTexScale(sx, sy);
    sceGuTexOffset(k > 1.0f ? -sx : 0.0f, k > 1.0f ? -sy : 0.0f);
    sceGuTexMapMode(GU_TEXTURE_COORDS, 0, 0);
    sceGuTexFilter(GU_LINEAR, GU_LINEAR);
    sceGuTexWrap(GU_REPEAT, GU_REPEAT);
    sceGuSendCommandi(201, GU_TCC_RGB << 8 | GU_TFX_REPLACE);
    sceGuDisable(GU_BLEND);
    if (fog_on) {
        sceGuDisable(GU_FOG);
    }
    sceGuEnable(GU_STENCIL_TEST);
    sceGuStencilFunc(GU_ALWAYS, 0xFF, 0xFF);
    sceGuStencilOp(GU_KEEP, GU_KEEP, GU_REPLACE);
    sceGuPixelMask(~SPECULAR_BIT);
    sceGuEnable(GU_COLOR_TEST);
    sceGuColorFunc(GU_EQUAL, 0x80, 0x80); /* grey 128 and up */
    specular_part(m, s, pal);
    sceGuDisable(GU_COLOR_TEST);
    sceGuEnable(GU_BLEND);
    if (fog_on) {
        sceGuEnable(GU_FOG);
    }
    sceGuPixelMask(0xFF000000u & ~SPECULAR_BIT);
    sceGuStencilOp(GU_KEEP, GU_KEEP, GU_ZERO);
    sceGuTexMapMode(GU_ENVIRONMENT_MAP, 3, 2);
    return 1;
}

static void specular_bump_end(void)
{
    sceGuDisable(GU_STENCIL_TEST);
    sceGuPixelMask((color_write_on ? 0 : 0x00FFFFFF) |
                   0xFF000000); /* as nr_model_state: a model must not write alpha, it holds the bit */
}

/* the lookup's shift for one level of the picture, in texels of the 64x64 highlight picture (updateMatrices: 0.4 x the
 * normal matrix, v down). The grey is the second and third channel of the GameCube's picture. The first is not on the
 * PS2 disc and cannot be computed from the grey (correlation 0.3), so the grey stands in for it, x 1.4 (their contrast
 * on Leon's jacket and gloves): the patches are as strong as the GameCube's, their outlines differ. */
static void specular_bump_shift(const f32 pm[3][4], f32 *u, f32 *v)
{
    static const f32 channel[3] = {1.4f, 1.0f, 1.0f};
    static const f32 sign[2][3] = {{1.0f, 1.0f, 1.0f}, {1.0f, -1.0f, 1.0f}};
    const f32(*w)[4] = nr_specular_mat ? nr_specular_mat : pm;
    f32 shift[2] = {0.0f, 0.0f};
    for (int j = 0; j < 3; j++) {
        f32 x = w[0][j], y = w[1][j], z = w[2][j], l = sqrtf(x * x + y * y + z * z);
        for (int i = 0; i < 2 && l > 0.0f; i++) {
            shift[i] += 0.4f / l * channel[j] * sign[i][j] *
                        (camera_matrix[i][0] * x + camera_matrix[i][1] * y + camera_matrix[i][2] * z);
        }
    }
    *u = shift[0] * SPECULAR_LEAN;
    *v = shift[1] * SPECULAR_LEAN;
}

/* the lights the GE has no slot for during the shine (2 and 3 make the picture's coordinates), at the highlight's
 * normal: facing the viewer, `up` of it upwards; added to `sum` */
static void specular_light(const ScePspFVector3 *down, const ScePspFVector3 *viewer, f32 up, f32 facing, f32 sum[3])
{
    f32 n[3] = {viewer->x * facing - down->x * up, viewer->y * facing - down->y * up,
                viewer->z * facing - down->z * up};
    for (int j = 2; j < ge_light_count; j++) {
        const GeLight *g = &ge_active_lights[j];
        f32 d[3], l2 = 0.0f, cosine = 0.0f, spot = 0.0f;
        for (int k = 0; k < 3; k++) {
            d[k] = g->pos[k] - ge_light_bound_center[k];
            l2 += d[k] * d[k];
        }
        f32 l = sqrtf(l2);
        if (l <= 0.0f) {
            continue;
        }
        for (int k = 0; k < 3; k++) {
            cosine += n[k] * d[k] / l;
            spot += g->dir[k] * d[k] / l;
        }
        if (cosine <= 0.0f || (g->spot && fabsf(spot) < g->cut)) {
            continue;
        }
        f32 a = g->c + g->l * l + g->q * l2;
        a = (a > 1.0f ? 1.0f / a : 1.0f) * cosine * (g->spot ? fabsf(spot) : 1.0f) * g->over * ge_light_factor;
        for (int k = 0; k < 3; k++) {
            sum[k] += (g->col >> (8 * k) & 0xFF) * a;
        }
    }
}

/* after the model's own draw: its matrices, bones and lights are still on the GE */
static void specular_draw(const NrMesh *m, const void *pal, const f32 pm[3][4], f32 depth)
{
    if (!specular_on || !m->nspecular || model_state_blend != 0 || model_state_depth != 0 || !nr_state_native ||
        projection_type == 1 || depth > dl_lod_dist || nr_light_probe) {
        return;
    }
    /* fades out before the distance where it ends */
    f32 fade = (dl_lod_dist - depth) * 4.0f / dl_lod_dist;
    fade = fade > 1.0f ? 1.0f : fade;
    int split = split_now(); /* GU_VIEW is the camera: directions in the world, else in view space */
    ScePspFVector3 right = specular_direction(0, 1.0f, pm, split), down = specular_direction(1, -1.0f, pm, split);
    ScePspFVector3 viewer = specular_direction(2, 1.0f, pm, split);
    int lit = ge_lighting_on == 1 && ge_light_count >= 0;
    f32 strength = nr_weapon_light == 4 ? 4.0f : ge_double_color == 1 ? 2.0f : 1.0f;
    set_double_color(0);
    /* GameCube: picture x the lit colour, which stops at 1, x the shine's colour, added to the part; the whole x the
     * colour scale. The part's own lights are still on the GE, limit included: the same light for the shine. Only slots
     * 2 and 3 make the picture's coordinates. shortcut: what the model's draw had there for two lights over 255 is
     * lost: a little less shine in half light */
    if (lit) {
        sceGuDisable(GU_LIGHT2);
        sceGuDisable(GU_LIGHT3);
    }
    sceGuTexMapMode(GU_ENVIRONMENT_MAP, 3, 2); /* libgu takes v's light first: u from light 2, v from light 3 */
    sceGuEnable(GU_TEXTURE_2D);
    sceGuDisable(GU_ALPHA_TEST);
    sceGuDepthFunc(GU_EQUAL);
    sceGuDepthMask(GU_TRUE);
    sceGuEnable(GU_BLEND);
    if (fog_on) {
        sceGuSendCommandi(207, 0); /* fades to black: nothing added */
    }
    int bound = -1, bump = specular_bump && depth < SPECULAR_BUMP_DIST;
    f32 bump_u = 0.0f, bump_v = 0.0f;
    if (bump) {
        specular_bump_shift(pm, &bump_u, &bump_v);
    }
    ge_clut = 0;
    for (u32 q = 0; q < m->nspecular; q++) {
        const struct NrSpecular *s = &m->specular[q];
        int id = s->tex | s->own << 8, marked = bump && s->bump != 0xFF && specular_bump_mark(m, s, pal);
        if (bump && s->bump != 0xFF) {
            bound = -1; /* the mark bound the bump picture */
        }
        if (id != bound) {
            union {
                TexObj o;
                u32 gx[8];
            } t;
            int found = 1;
            if (!s->own) {
                memcpy(&t, Specular[s->tex], sizeof t.o);
            } else {
                found = nr_init_texture(&t.o, m->tpl, m->atpl, s->tex, 1);
            }
            if (!found || !t.o.img || !tex_bind_native(&t.o)) {
                if (marked) {
                    specular_bump_end();
                }
                continue;
            }
            bound = id;
            sceGuTexFilter(GU_LINEAR, GU_LINEAR);
            sceGuTexWrap(GU_REPEAT, GU_REPEAT);
            ge_tex_modulate();
        }
        f32 half = s->decay * 0.01f;
        /* the normal at the highlight of the pictures 0 to 2, 0.21 above the middle */
        f32 up = 0.21f / half, facing = up < 0.95f ? sqrtf(1.0f - up * up) : 0.3f;
        facing = facing < 0.95f ? facing : 0.95f;
        u32 color = specular_on == 3 ? 0xFFFFFFu : nr_specular_color ? nr_specular_color : s->color, c = 0;
        if (lit && ge_light_count > 2) {
            f32 sum[3] = {ge_ambient & 0xFF, ge_ambient >> 8 & 0xFF, ge_ambient >> 16 & 0xFF};
            specular_light(&down, &viewer, up, facing, sum);
            u32 a = 0xFF000000u;
            for (int k = 0; k < 3; k++) {
                a |= (u32)(sum[k] > 255.0f ? 255.0f : sum[k]) << (8 * k);
            }
            sceGuAmbient(a);
        }
        for (int k = 0; k < 3; k++) {
            f32 v = (color >> (8 * k) & 0xFF) * strength;
            c |= (u32)((v > 255.0f ? 255.0f : v) * fade) << (8 * k);
        }
        sceGuBlendFunc(GU_ADD, GU_FIX, GU_FIX, c, 0xFFFFFFu);
        for (int side = 0; side <= marked; side++) {
            f32 lean = !marked ? 0.0f : side ? 1.0f / 64.0f : -1.0f / 64.0f;
            if (marked) {
                sceGuStencilFunc(GU_EQUAL, side, 1);
            }
            f32 su = specular_axis(2, &right, &viewer, half, 0.5f + bump_u * lean, facing);
            f32 sv = specular_axis(3, &down, &viewer, half, 0.5f + bump_v * lean, facing);
            sceGuTexScale(su, sv);
            specular_part(m, s, pal);
        }
        if (marked) {
            specular_bump_end();
        }
        specular_parts++;
    }
    specular_models++;
    /* back to the model's state (nr_model_state) */
    sceGuTexMapMode(GU_TEXTURE_COORDS, 0, 0);
    sceGuDepthFunc(gx_to_ge_depth_func[3]);
    sceGuDepthMask(GU_FALSE);
    model_state_blend = -1; /* mode 0 is alpha blending, not off: send it again */
    model_state_set_blend(0);
    if (fog_on) {
        sceGuSendCommandi(207, fog_color);
    }
    ge_light_count = -1; /* the next draw sends its lights, ambient and material again */
    ge_lighting_on = -1;
    ge_ambient = 0x12345678u;
    ge_diff_bad = 1;
    if (stat_frames >= specular_frame + 120) {
        glue_stat("specular: per frame %.1f models, %.1f parts\n", specular_models / 120.0f, specular_parts / 120.0f);
        specular_models = specular_parts = 0;
        specular_frame = stat_frames;
    }
}
