/* gx_pixel_state.inl: GX blend, alpha test, depth, culling, fog. Part of gx.c. */
/* ------------------------------------------------------------------ pixel state */
void GXSetBlendMode(int type, int s, int d, int op)
{
    GX_ENTER();
    SETS(blend_type, type);
    SETS(blend_src, s);
    SETS(blend_dst, d);
    blend_op = op;
}
void GXSetAlphaCompare(int c0, u8 r0, int op, int c1, u8 r1)
{
    GX_ENTER();
    SETS(alpha_compare_fn0, c0);
    SETS(alpha_compare_ref0, r0);
    SETS(alpha_compare_op, op);
    SETS(alpha_compare_fn1, c1);
    SETS(alpha_compare_ref1, r1);
}
void GXSetZMode(u8 en, int func, u8 upd)
{
    GX_ENTER();
    SETS(depth_test_on, en);
    SETS(depth_func, func);
    SETS(depth_write_on, upd);
}
void GXSetZCompLoc(u8 b)
{
    GX_ENTER();
    (void)b;
}
void GXSetColorUpdate(u8 e)
{
    GX_ENTER();
    SETS(color_write_on, e);
}
void GXSetAlphaUpdate(u8 e)
{
    GX_ENTER();
    alpha_write_on = e;
}
/* face culling: GX_CULL_FRONT 1 / BACK 2 with clockwise (on screen) as the GX front; the GE keeps the faces of the
 * sceGuFrontFace order. cull_flip swaps it if the winding through the projection turns out reversed. */
static int cull_mode, cull_flip;
static void chan_set(int k, u8 en, int amb, int mat, u32 mask, int diff, int attn);
/* game/trans.cpp ModelRender: its fixed state as one call before the model (alpha compare off, z mode
 * 0 / 1 / 2, alpha update) and one after (shaderReset's channels and alpha compare, alpha update off), ~9 GX calls a
 * model less */
void glue_model_begin(int zmode, int aupd)
{
    SETS(alpha_compare_fn0, 7);
    SETS(alpha_compare_ref0, 0);
    SETS(alpha_compare_op, 1);
    SETS(alpha_compare_fn1, 7);
    SETS(alpha_compare_ref1, 0);
    if (zmode >= 0 && zmode <= 2) {
        SETS(depth_test_on, 1);
        SETS(depth_func, zmode == 2 ? 7 : 3);
        SETS(depth_write_on, zmode == 0);
    }
    if (aupd) {
        alpha_write_on = 1;
    }
}
void glue_model_end(int aupd)
{
    if (aupd) {
        alpha_write_on = 0;
    }
    chan_set(0, 0, 0, 0, 0, 0, 2);
    chan_set(1, 0, 0, 0, 0, 0, 2);

    SETS(alpha_compare_fn0, 7);
    SETS(alpha_compare_ref0, 0);
    SETS(alpha_compare_op, 1);
    SETS(alpha_compare_fn1, 7);
    SETS(alpha_compare_ref1, 0);
}
void GXSetCullMode(int m)
{
    GX_ENTER();
    SETS(cull_mode, m & 3);
}
void GXSetLineWidth(u8 w, int t)
{
    GX_ENTER();
    (void)w;
    (void)t;
}
void GXEnableTexOffsets(int c, u8 l, u8 p)
{
    GX_ENTER();
    (void)c;
    (void)l;
    (void)p;
}
/* fog: the GE fogs by view depth, like the GX's perspective fog types (start / end in eye units) */
static int fog_on;
/* fog_ge_start/ge: the game's fog fitted to the cull distance (fog_fit) */
static f32 fog_start, fog_end, fog_ge_start, fog_ge_end;
static f32 fog_original_start; /* the start that decides the W1 ramp (fog_fit) */
extern f32 glue_dl_far;
/* Fog hides the draw-distance cut (re4dc idea): the game's linear fog keeps its value 5000 units before the
 * cull distance and reaches 100 % at it. The GE fog is one linear ramp, so the faint fog nearer than that is lost. */
int glue_fog_probe;
int glue_fog_var; /* fogvar.txt test: 2 no ramp in every room; 9 type 4 ramped like the linear fogs */
static int fog_curve;
#define FOG_FIT_FAR \
    250000.0f /* the far end of that line at most: with no draw limit (bosses) this matched the PS2 lake best */
#define FOG_SHIFTED 40000.0f /* up to this draw distance the fog starts at 30 % of it */
#define FOG_NEAR 400.0f      /* the view depth where a type-4 line keeps the game's fog value */
static f32 fog_near_value;
static f32 fog_curve_haze; /* type 4: the share glue_near_haze draws */
extern int glue_near_haze_on;
/* the view depth whose fog value that is; nearhaze.txt above 100: another one (tests) */
#define HAZE_DEPTH (glue_near_haze_on > 100 ? (f32)glue_near_haze_on : 1500.0f)
static void fog_fit(void)
{
    f32 s = fog_start, e = fog_end, far = glue_dl_far;
    /* Rule (user, 2026-12-22): the fog is solid at the draw distance in every room, so nothing is seen falling apart or
     * popping in there (r100's farmhouse lost its walls at 30 m in 60 % fog). Type 4: the haze near the camera as the
     * game has it, 100 % at the cut. */
    int ramp = e > far && fog_ramp && !re4_look_view && glue_fog_var != 2;
    f32 at = fog_curve_haze > 0.0f ? HAZE_DEPTH : FOG_NEAR;
    if (ramp && fog_curve && fog_near_value < 0.99f && far > at) {
        f32 k = (far - at) / (1.0f - fog_near_value);
        fog_ge_start = at - fog_near_value * k;
        fog_ge_end = far;
        return;
    }
    if (ramp && far <= fog_original_start) { /* the game's fog starts past the cut: only the last 30 % before it */
        fog_ge_start = far * 0.7f;
        fog_ge_end = far;
        return;
    }
    if (far > fog_original_start) {
        if (e > far && fog_ramp) {
            s = fog_original_start;
        }
    } /* else the haze below, no ramp */
    else {
        fog_ge_start = s;
        fog_ge_end = e;
        return;
    }
    /* the game's fog start kept, full fog at the cull distance (moving the start out to meet the cull
     * distance took the haze off everything nearer: r101 3161 -> 16870, distant trees black, scenes far too dark) */
    if (ramp && far > s) {
        /* W1: a short cut distance makes the game's ramp (village start -7 m) nearly solid near the camera:
         * the start moves out to 30 % of the distance (closer fog wall, a deliberate concession). Past 40 m it goes
         * back, to the game's own start where the distance reaches the game's own end (2026-12-24) */
        if (!(re4_worldoff & 2) && s < far * 0.3f) {
            f32 own = far > FOG_SHIFTED && e > FOG_SHIFTED ? (far - FOG_SHIFTED) / (e - FOG_SHIFTED) : 0.0f;
            s = far * 0.3f + (s - far * 0.3f) * own;
        }
        e = far;
    }
    fog_ge_start = s;
    fog_ge_end = e;
}
static u32 fog_color;
/* The sky's fog (light.cpp setFog): the PS2's fog pass gives what writes no depth the value of the farthest step. Rooms
 * may set a colour and strength of its own there (r30a, r202: 0, a clear sky); without one it is the fog at full
 * distance */
static u32 sky_fog_color;
static f32 sky_fog_strength = 1.0f;
static int sky_fog_own;
void glue_sky_fog(int own, const u8 *rgba)
{
    sky_fog_own = own;
    if (own) {
        sky_fog_color = (u32)rgba[2] << 16 | (u32)rgba[1] << 8 | rgba[0];
        sky_fog_strength = fminf(rgba[3] / 128.0f, 1.0f);
    }
}
/* The PS2's fog lies over the ground at Leon's feet too when its start is behind the camera (r103: -7.7 m, 10 % at 4
 * m). fog_fit moves that start out to 30 % of the draw distance, so all of it was gone nearer than that: blacks 23
 * instead of 38 (2026-12-24). This is that share, as one fill of the fog's colour over the finished scene (gx_sub.cpp
 * bio4_AddBgColor); 0: none needed. nearhaze.txt 0 = off */
int glue_near_haze_on = 1;
f32 glue_near_haze(void)
{
    if (fog_on && fog_curve) {
        return re4_look_view ? 0.0f : fog_curve_haze;
    }
    if (!glue_near_haze_on || !fog_on || re4_look_view || fog_end <= glue_dl_far || fog_ge_start <= fog_start + 1.0f) {
        return 0.0f;
    }
    f32 a = (fog_ge_start * 0.5f - fog_start) /
            (fog_end - fog_start); /* the game's value half way to where the ramp starts */
    return a < 0.02f ? 0.0f : fminf(a, 0.5f);
}
static int fog_ramp_on(void) { return fog_on && fog_ramp && fog_ge_end < fog_end; }
static u32 fog_color_now(void) { return fog_color; }
/* trans.cpp: the view depth where the fog is solid and covers the sky too (the W1 ramp); 1e9: nowhere */
/* The draws are chosen while the fog is off (GXSetFog 0 after the scene): the last scene's value. */
static f32 fog_scene_solid = 1e9f;
static u32 fog_scene_frame;
f32 glue_fog_solid(void) { return !re4_look_view && stat_frames - fog_scene_frame <= 1 ? fog_scene_solid : 1e9f; }
/* the cull distance comes before the game's fog end */
void glue_fog_report(void)
{
    if (glue_fog_probe) {
        glue_log("fog: on %d start %.0f end %.0f ge %.0f..%.0f orig %.0f col %06x far %.0f\n", fog_on, fog_start,
                 fog_end, fog_ge_start, fog_ge_end, fog_original_start, fog_color, glue_dl_far);
    }
}
static int fog_cut_on(void) { return fog_on && fog_end > glue_dl_far; }
void GXSetFog(int type, f32 s, f32 e, f32 n, f32 f, GXColor c)
{
    GX_ENTER();
    (void)n;
    (void)f;
    state_generation++;
    fog_on = type != 0 && e > s;
    fog_start = s;
    fog_end = e;
    fog_color = (u32)c.b << 16 | (u32)c.g << 8 | c.r;
    fog_original_start = (type & 7) >= 4 ? s + (e - s) * 0.1f : s;
    /* the PS2 multiplies the fog by the colour's alpha (0x216808): 0x80 is full, r106 0x5F, r51e 0. The far plane is at
     * the fog's end or before it, so the steeper part of the line that would pass the maximum is never seen */
    f32 strength = fminf(c.a / 128.0f, 1.0f);
    if (strength <= 0.0f) {
        fog_on = 0;
    }
    if (!sky_fog_own) {
        sky_fog_color = fog_color;
        sky_fog_strength = strength;
    }
    /* from the PS2 code (set_parameter__8FILTER0C 0x216510: a depth-indexed fog filter over the picture):
     * type 4: fog = 1.1 - 0.11 / (x + 0.1), x = (z - s) / (e - s); every other type linear s..e. Here the GE's line
     * through the curve at 400 and at the W1 draw distance. It was linear over 10..80 % of s..e: r40b's haze
     * (-8010..572615) started at 50 m, blacks stayed black (PS2 p5 19 15 13). Rooms whose old start is inside the draw
     * distance keep the W1 ramp */
    fog_curve = 0;
    if ((type & 7) == 4 && fog_on) {
        f32 z0 = FOG_NEAR, z1 = fminf(fog_fit_far, FOG_FIT_FAR), x0 = (z0 - s) / (e - s), x1 = (z1 - s) / (e - s);
        f32 f0 = x0 > 0.0f ? 1.1f - 0.11f / (x0 + 0.1f) : 0.0f, f1 = x1 > 0.0f ? 1.1f - 0.11f / (x1 + 0.1f) : 0.0f;
        if (f1 > 1.0f) {
            f1 = 1.0f;
        }
        f0 *= strength;
        f1 *= strength;
        fog_curve_haze = 0.0f;
        if (glue_near_haze_on && !re4_look_view) {
            /* the curve is steep near the camera: a line to a far draw distance lies well under it (r100 at 110 m:
             * blacks 4, PS2 17) */
            f32 x = (HAZE_DEPTH - s) / (e - s), fh = (x > 0.0f ? 1.1f - 0.11f / (x + 0.1f) : 0.0f) * strength;
            if (fh > f0 && fh < 0.5f && fh < f1) {
                fog_curve_haze = fh;
                z0 = HAZE_DEPTH;
                f0 = 0.0f;
                f1 = (f1 - fh) / (1.0f - fh);
            }
        }
        if (f1 - f0 > 0.001f) {
            f32 k = (z1 - z0) / (f1 - f0);
            fog_start = z0 - f0 * k;
            fog_end = fog_start + k;
            fog_original_start = fog_start;
            fog_curve = glue_fog_var != 9;
            fog_near_value = f0;
        }
    } else if (fog_on) {
        fog_end = s + (e - s) / strength;
    }
    fog_fit();
    if (fog_on) {
        fog_scene_solid = fog_ramp_on() ? fog_ge_end : 1e9f;
        fog_scene_frame = stat_frames;
    }
    if (glue_fog_probe && type &&
        (glue_fog_probe++ % 30) == 1) { /* fogprobe.txt: the game's fog (type 0 = off, the filters' own passes) */
        glue_log("fogset: type %d game %.0f..%.0f col %06x -> %.0f..%.0f ge %.0f..%.0f far %.0f haze %.3f\n", type, s,
                 e, fog_color, fog_start, fog_end, fog_ge_start, fog_ge_end, glue_dl_far, glue_near_haze());
    }
}
