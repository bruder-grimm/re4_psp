/* refraction.inl: water bends the picture behind it, as on the GameCube. Part of gx.c.
 * The PS2 has no refraction (its frames never read the picture back for water, r208, 2026-12-25). GameCube (trans.cpp
 * RefractShaderSetup): the picture so far, looked up where the ripple picture's texel says, only up or down for grey
 * ripples, by Refract_pow / 512 x 2 x 1.35 x (texel - 128) of 168 lines.
 * The GE cannot look up with a looked-up value. So the waves mark parts of the water in the lowest stencil bits (as
 * specular_bump_mark), two layers of them, and the background is drawn once for each of the four marks, moved up or
 * down. The water's own draw comes over it as before. shortcut: four shifts instead of a smooth one; the waves are made
 * here (their picture is not on the PS2 disc). */
#define WAVE_SIZE 64
#define REFRACTION_ROWS 128 /* of the copy: a texture's height, so that lookups below the screen repeat its last row \
                             */
#define WAVE_TILE 2400.0f   /* world units one picture of waves covers */
static u16 wave_texels[WAVE_SIZE * WAVE_SIZE] __attribute__((aligned(64)));
int refraction_on = 1;     /* refraction.txt: "0" off, "2" test: the bent background without the water */
static int refraction_now; /* Refract_pow of the model being drawn, 0 = none */
static u32 refraction_copied, refraction_copies, refraction_drawn;

static void wave_make(void)
{
    static const struct {
        s8 x, y;
        f32 phase, height;
    } wave[] = {{1, 5, 0.0f, 1.0f}, {-2, 7, 1.3f, 0.8f}, {3, 4, 2.9f, 0.7f}, {-1, 9, 4.2f, 0.6f}, {4, 11, 0.7f, 0.4f}};
    for (int y = 0; y < WAVE_SIZE; y++) {
        for (int x = 0; x < WAVE_SIZE; x++) {
            f32 h = 0.0f;
            for (u32 i = 0; i < sizeof wave / sizeof *wave; i++) {
                h += sinf((wave[i].x * x + wave[i].y * y) * (2.0f * 3.1415927f / WAVE_SIZE) + wave[i].phase) *
                     wave[i].height;
            }
            int g = 128 + (int)(h * 36.0f);
            g = g < 0 ? 0 : g > 255 ? 255 : g;
            wave_texels[y * WAVE_SIZE + x] = (u16)(g >> 3 | g >> 2 << 5 | g >> 3 << 11);
        }
    }
    sceKernelDcacheWritebackRange(wave_texels, sizeof wave_texels);
}

/* the model drawn next is this water's background; 0: normal draws again */
int nr_refraction(int pow)
{
    if (pow && (!refraction_on || !efb_copy_vram_offset || !frame_open || target_corner || projection_type != 0 ||
                nr_draw_id_on)) {
        return 0;
    }
    if (pow && !(refraction_copied == stat_frames && refraction_copies == efb_copies_made)) {
        static const f32 all[4] = {0, 0, SCR_W, SCR_H};
        imm_batch_flush();
        nr_billboard_flush();
        if (clear_pending) {
            frame_clear();
        }
        haze_copy(all, REFRACTION_ROWS, 0, 0, 0);
        nr_forget();
        matrix_epoch++;
        refraction_copied = stat_frames;
        refraction_copies = efb_copies_made;
    }
    if (pow && !wave_texels[0]) {
        wave_make();
    }
    refraction_now = pow;
    target_shown = pow ? TARGET_REFRACTION : -1;
    return 1;
}
/* the water's own draw comes next, 0 .. 255 of it over the bent background (Refract_ratio): its vertex colours have no
 * opacity */
void nr_refraction_mix(int opacity)
{
    sceGuEnable(GU_BLEND);
    sceGuBlendFunc(GU_ADD, GU_FIX, GU_FIX, opacity * 0x010101, (255 - opacity) * 0x010101);
    model_state_blend = -1; /* the next nr_model_blend sends its own again */
}
/* texture coordinates from the vertex position (the GE's texture matrix): rows for u, v, q over the model's space `m`,
 * whose unit is the GE's: 16 bit positions are -1 .. 1 */
static void refraction_matrix(const f32 row[3][4], const f32 m[3][4], int frac)
{
    f32 k = power_of_two(15 - frac), t[3][4];
    for (int i = 0; i < 3; i++) {
        for (int j = 0; j < 4; j++) {
            t[i][j] = row[i][0] * m[0][j] + row[i][1] * m[1][j] + row[i][2] * m[2][j] + (j == 3 ? row[i][3] : 0.0f);
        }
    }
    ScePspFMatrix4 g = {{t[0][0] * k, t[1][0] * k, t[2][0] * k, 0},
                        {t[0][1] * k, t[1][1] * k, t[2][1] * k, 0},
                        {t[0][2] * k, t[1][2] * k, t[2][2] * k, 0},
                        {t[0][3], t[1][3], t[2][3], 1}};
    sceGuSetMatrix(GU_TEXTURE, &g);
}
static void refraction_bind(void)
{
    sceGuEnable(GU_TEXTURE_2D);
    sceGuDisable(GU_ALPHA_TEST);
    ge_tex_mode(refraction_now < 0 ? GU_PSM_5650 : EFB_COPY_PSM, 0, 0);
    if (refraction_now < 0) {
        sceGuTexImage(0, WAVE_SIZE, WAVE_SIZE, WAVE_SIZE, wave_texels);
        sceGuTexWrap(GU_REPEAT, GU_REPEAT);
    } else {
        sceGuTexImage(0, 256, REFRACTION_ROWS, EFB_COPY_STRIDE, (void *)(0x04000000u + efb_copy_vram_offset));
        sceGuTexWrap(GU_CLAMP, GU_CLAMP);
    }
    sceGuTexFilter(GU_LINEAR, GU_LINEAR);
    ge_tex_replace(GU_TCC_RGB);
    sceGuTexScale(1.0f, 1.0f);
    sceGuTexOffset(0.0f, 0.0f);
    sceGuTexFlush();
}
/* after dl_matrices: pm = model to world, mv = to view space */
static void refraction_draw(NrMesh *m, const f32 pm[3][4], const f32 mv[3][4], f32 depth, f32 k)
{
    int pow = refraction_now;
    f32 move = pow * (2.0f / 512.0f * 1.35f * 50.0f / 168.0f) * SCR_H;
    f32 shift = (stat_frames % 3000) / 3000.0f;
    ge_lighting_off();
    sceGuDisable(GU_FOG);
    sceGuDisable(GU_BLEND);
    sceGuDepthMask(GU_TRUE);
    sceGuTexMapMode(GU_TEXTURE_MATRIX, 0, 0);
    sceGuTexProjMapMode(GU_POSITION);
    sceGuEnable(GU_STENCIL_TEST);
    /* the waves, over the world's x and z; y so that upright sheets have them too */
    const f32 s = 1.0f / WAVE_TILE;
    const f32 wave[2][3][4] = {{{s, 0, 0, 7 * shift}, {0, s, s, 11 * shift}, {0, 0, 0, 1}},
                               {{0.7f * s, 0, 0.3f * s, -5 * shift}, {0, 0.8f * s, 0.8f * s, 6 * shift}, {0, 0, 0, 1}}};
    sceGuStencilFunc(GU_ALWAYS, 0xFF, 0xFF);
    sceGuStencilOp(GU_KEEP, GU_KEEP, GU_REPLACE);
    sceGuEnable(GU_COLOR_TEST);
    sceGuColorFunc(GU_EQUAL, 0x80, 0x80);
    refraction_now = -1;
    refraction_bind();
    for (int i = 0; i < 2; i++) {
        sceGuPixelMask(~(SPECULAR_BIT << i));
        refraction_matrix(wave[i], pm, m->frac);
        nr_submit_rigid(m, mv, depth, k);
    }
    sceGuDisable(GU_COLOR_TEST);
    refraction_now = pow;
    sceGuPixelMask(0xFF000000u & ~(3 * SPECULAR_BIT));
    sceGuStencilOp(GU_KEEP, GU_KEEP, GU_KEEP);
    refraction_bind();
    for (int side = 0; side < 4; side++) {
        static const f32 step[4] = {-1.0f, -1.0f / 3, 1.0f / 3, 1.0f};
        const f32 u = 1.0f / 512.0f, v = 1.0f / SCR_H, cx = viewport_center_x * u,
                  cy = (viewport_center_y + step[side] * move) * v, hw = viewport_half_width * u,
                  hh = viewport_half_height * v;
        const f32 row[3][4] = {{hw * proj[0][0], 0, hw * proj[0][2] - cx, hw * proj[0][3]},
                               {0, -hh * proj[1][1], -hh * proj[1][2] - cy, -hh * proj[1][3]},
                               {0, 0, -1, 0}};
        refraction_matrix(row, mv, m->frac);
        sceGuStencilFunc(GU_EQUAL, side, 3);
        if (side) {
            sceGuStencilOp(GU_KEEP, GU_KEEP, GU_ZERO);
        }
        nr_submit_rigid(m, mv, depth, k);
    }
    specular_bump_end();
    sceGuTexMapMode(GU_TEXTURE_COORDS, 0, 0);
    ge_clut = 0;
    ge_ext_gen++; /* nr_model_state sends all of it again */
    model_state_blend = -1;
    ge_light_count = -1;
    ge_lighting_on = -1;
    ge_ambient = 0x12345678u;
    ge_diff_bad = 1;
    nr_forget();
    matrix_epoch++;
    refraction_drawn++;
}
