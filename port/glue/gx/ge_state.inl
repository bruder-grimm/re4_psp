/* ge_state.inl: turns the collected GX state into GE state, skips what is already set. Part of gx.c. */
/* ------------------------------------------------------------------ vertex decode */
typedef struct {
    f32 u, v;
    u32 c;
    f32 x, y, z;
} GeVtx;
static inline u32 read_be32(const u8 *p) { return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3]; }
static inline f32 read_be_f32(const u8 *p)
{
    union {
        u32 u;
        f32 f;
    } x;
    x.u = read_be32(p);
    return x.f;
}

/* ------------------------------------------------------------------ GE state for a draw */
static const int gx_to_ge_depth_func[8] = {GU_NEVER, GU_GREATER,  GU_EQUAL,  GU_GEQUAL,
                                           GU_LESS,  GU_NOTEQUAL, GU_LEQUAL, GU_ALWAYS};
static const int gx_to_ge_alpha_func[8] = {GU_NEVER,   GU_LESS,     GU_EQUAL,  GU_LEQUAL,
                                           GU_GREATER, GU_NOTEQUAL, GU_GEQUAL, GU_ALWAYS};
static void blend_factor(int f, int is_src, int *gf, u32 *fix)
{
    *fix = 0;
    switch (f) {
    case 0:
        *gf = GU_FIX;
        *fix = 0;
        break;
    case 1:
        *gf = GU_FIX;
        *fix = 0xFFFFFF;
        break;
    case 2: *gf = GU_SRC_COLOR; break; /* src: dst colour / dst: src colour (same GE code) */
    case 3: *gf = GU_ONE_MINUS_SRC_COLOR; break;
    case 4: *gf = GU_SRC_ALPHA; break;
    case 5: *gf = GU_ONE_MINUS_SRC_ALPHA; break;
    case 6: *gf = GU_DST_ALPHA; break;
    default: *gf = GU_ONE_MINUS_DST_ALPHA; break;
    }
    (void)is_src;
}

static NR_COLD void apply_view_slow(void) /* projection / viewport changed: rare per draw */
{
    if (proj_dirty) {
        proj_dirty = 0;
        ScePspFMatrix4 m;
        f32 r2[4], p2[4] = {proj[2][0], proj[2][1], proj[2][2], proj[2][3]};
        int zmode = 0;
        if (projection_type == 0 && proj[2][2] != 0.0f) {
            /* RE4 Lite: the near plane at least near_plane_min. The GE (and PPSSPP) drop a whole triangle when a vertex
             * in front of the near plane lands outside the 4096-pixel window: big ground triangles under and beside a
             * near camera vanished (flat background showing through, the lower right on r101's path). A vertex
             * behind the near plane is clipped instead. GX: p22 = -n / (f - n), p23 = -f n / (f - n). */
            f32 n = p2[3] / (p2[2] - 1.0f), f = p2[3] / p2[2];
            if ((gx_dbg & 0x400000) && stat_frames == gx_dbg_frame) {
                glue_log("gx: projection near %.1f far %.0f\n", n, f);
            }
            /* gameplay frames only (codec heads, examine, inventory keep theirs) */
            if ((letterbox_now || letterbox_prev) && n > 0.0f && n < near_plane_min && f > near_plane_min * 2) {
                f32 nc = near_pass_drawing ? NEAR_PASS_ZNEAR : near_plane_min;
                p2[2] = -nc / (f - nc);
                p2[3] = -f * nc / (f - nc);
                zmode = near_pass_drawing ? 2 : near_pass_on;
            }
        }
        for (int k = 0; k < 4; k++) {
            r2[k] = 2 * p2[k] + proj[3][k]; /* GX z [-w, 0] -> GE [-w, w] */
        }
        m.x.x = proj[0][0];
        m.x.y = proj[1][0];
        m.x.z = r2[0];
        m.x.w = proj[3][0];
        m.y.x = proj[0][1];
        m.y.y = proj[1][1];
        m.y.z = r2[1];
        m.y.w = proj[3][1];
        m.z.x = proj[0][2];
        m.z.y = proj[1][2];
        m.z.z = r2[2];
        m.z.w = proj[3][2];
        m.w.x = proj[0][3];
        m.w.y = proj[1][3];
        m.w.z = r2[3];
        m.w.w = proj[3][3];
        sceGuSetMatrix(GU_PROJECTION, &m);
        if (zmode != ge_depth_range_mode) {
            ge_depth_range_mode = zmode;
            if (!zmode) {
                sceGuDepthRange(65535, 0);
            } else if (zmode == 1) {
                sceGuDepthRange(65535, 0);
                sceGuSendCommandf(0x44, -0.5f * NEAR_PASS_DEPTH);
                sceGuSendCommandf(0x47, 0.5f * NEAR_PASS_DEPTH);
            }
            /* 65535 at NEAR_PASS_ZNEAR, NEAR_PASS_DEPTH at near_plane_min: centre - scale, centre + scale x
               ndc(near_plane_min) */
            else {
                f32 t = 1.0f - 2.0f * NEAR_PASS_ZNEAR / near_plane_min, sc = (NEAR_PASS_DEPTH - 65535.0f) / (1.0f + t);
                sceGuSendCommandf(0x44, sc);
                sceGuSendCommandf(0x47, 65535.0f + sc);
                sceGuSendCommandi(0xD6, NEAR_PASS_DEPTH);
            }
        }
    }
    if (vp_dirty) {
        vp_dirty = 0;
        f32 sx = (f32)SCR_W / efb_width, sy = (f32)SCR_H / efb_height;
        /* The game letterboxes gameplay: full-frame 4:3 viewport, scissor rows 56..efb_height-55 (a 16:9 picture;
         * GameCube pixels are not square, so the band is 1.77:1 on a TV, like the PSP screen). In a frame with that
         * letterbox (this frame or the last one) every draw, the HUD included, maps the band to the whole 480 x 272: x
         * 0.75, y 272/337, nothing outside the band shows (the game's black bars fall outside). Frames without it
         * (menus, codec, manual, inventory) keep the full-frame mapping. gxdbg 0x100000 = the old letterbox. */
        int lbp = projection_type == 0 && sc[0] == 0 && sc[1] == 56 && (int)sc[2] == efb_width &&
                  (int)sc[3] == efb_height - 111 && vp[0] == 0 && vp[1] == 0 && (int)vp[2] == efb_width &&
                  (int)vp[3] == efb_height;
        if (lbp && !letterbox_now) {
            letterbox_now = 1;
        }
        int lb = (lbp || letterbox_now || letterbox_prev) && !target_corner && !(gx_dbg & 0x100000);
        /* test log */
        if (projection_type == 0 && (gx_dbg & 0x8000000) && stat_frames % 120 == 5) {
            glue_log("gx: persp vp %.0f %.0f %.0f %.0f sc %u %u %u %u efb %d %d lb %d\n", vp[0], vp[1], vp[2], vp[3],
                     sc[0], sc[1], sc[2], sc[3], efb_width, efb_height, lb);
        }
        f32 sy2 = (f32)SCR_H / (efb_height - 111); /* the band's rows 56..efb_height-55 onto the 272 */
        viewport_half_width = vp[2] * sx * 0.5f;
        viewport_half_height = vp[3] * (lb ? sy2 : sy) * 0.5f;
        if (lb) {
            sceGuViewport(2048 - SCR_W / 2 + (int)((vp[0] + vp[2] / 2) * sx),
                          2048 - SCR_H / 2 + (int)((vp[1] + vp[3] / 2 - 56) * sy2), (int)(vp[2] * sx),
                          (int)(vp[3] * sy2));
            int x0 = (int)(sc[0] * sx), y0 = (int)((sc[1] - 56.0f) * sy2), x1 = (int)((sc[0] + sc[2]) * sx),
                y1 = (int)((sc[1] + sc[3] - 56.0f) * sy2 + 0.5f);
            sceGuScissor(x0 < 0 ? 0 : x0, y0 < 0 ? 0 : y0, x1 > SCR_W ? SCR_W : x1, y1 > SCR_H ? SCR_H : y1);
        } else {
            sceGuViewport(2048 - SCR_W / 2 + (int)((vp[0] + vp[2] / 2) * sx),
                          2048 - SCR_H / 2 + (int)((vp[1] + vp[3] / 2) * sy), (int)(vp[2] * sx), (int)(vp[3] * sy));
            int x0 = (int)(sc[0] * sx), y0 = (int)(sc[1] * sy), x1 = (int)((sc[0] + sc[2]) * sx),
                y1 = (int)((sc[1] + sc[3]) * sy);
            sceGuScissor(x0 < 0 ? 0 : x0, y0 < 0 ? 0 : y0, x1 > SCR_W ? SCR_W : x1, y1 > SCR_H ? SCR_H : y1);
        }
    }
}
static __attribute__((noinline)) void apply_state_slow(void);
static u32 applied_state_generation;
static int applied_state_debug;
/* the per-draw check inline, the key compare and GE setters out of line (docs/profile.md P1) */
static inline void apply_state(void)
{
    if (__builtin_expect(proj_dirty | vp_dirty, 0)) {
        apply_view_slow();
    }
    /* no setter of the key's fields changed a value */
    if (state_shadow_valid && !cull_state_dirty && !alpha_state_dirty && applied_state_generation == state_generation &&
        applied_state_debug == gx_dbg) {
        state_cache_hits++;
        return;
    }
    apply_state_slow();
}
static __attribute__((noinline)) void apply_state_slow(void)
{
    ge_ext_gen++; /* nr_model_state: depth / fog / blend no longer known */
    struct {
        int depth_test_on, depth_func, depth_write_on, color_write_on, bt, bs, bd, cull, flip, fog, ac0, ar0, aop, ac1,
            ar1;
        f32 fs, fe;
        u32 fc;
    } k;
    static __typeof__(k) last;
    memset(&k, 0, sizeof k);
    k.depth_test_on = depth_test_on;
    k.depth_func = depth_func;
    k.depth_write_on = depth_write_on;
    k.color_write_on = color_write_on;
    k.bt = blend_type;
    k.bs = blend_src;
    k.bd = blend_dst;
    k.cull = cull_mode;
    k.flip = cull_flip;
    k.fog = fog_on && projection_type == 0;
    k.ac0 = alpha_compare_fn0;
    k.ar0 = alpha_compare_ref0;
    k.aop = alpha_compare_op;
    k.ac1 = alpha_compare_fn1;
    k.ar1 = alpha_compare_ref1;
    if (k.fog) {
        int ramp = depth_test_on && depth_write_on;
        k.fs = ramp ? fog_ge_start : fog_start;
        k.fe = ramp ? fog_ge_end : fog_end;
        k.fc = fog_color;
    }
    int all = !gx_state_groups || !state_shadow_valid || applied_state_debug != gx_dbg;
    if (state_shadow_valid && !cull_state_dirty && !alpha_state_dirty && applied_state_debug == gx_dbg &&
        words_equal(&k, &last, sizeof k)) {
        applied_state_generation = state_generation;
        return;
    }
    if (all || k.depth_test_on != last.depth_test_on || k.depth_func != last.depth_func ||
        k.depth_write_on != last.depth_write_on) {
        if (depth_test_on && !(gx_dbg & 4)) {
            sceGuEnable(GU_DEPTH_TEST);
            sceGuDepthFunc(gx_to_ge_depth_func[depth_func & 7]);
        } else {
            sceGuDisable(GU_DEPTH_TEST);
        }
        sceGuDepthMask(depth_test_on && depth_write_on ? GU_FALSE : GU_TRUE);
    }
    if (all || k.color_write_on != last.color_write_on) {
        u32 mask = (color_write_on ? 0 : 0x00FFFFFF) | 0xFF000000;
        sceGuPixelMask(mask);
    }
    if (all || k.bt != last.bt || k.bs != last.bs || k.bd != last.bd) {
        if ((blend_type == 1 || blend_type == 3) && !(gx_dbg & 2)) {
            int s, d;
            u32 fs, fd;
            blend_factor(blend_src, 1, &s, &fs);
            blend_factor(blend_dst, 0, &d, &fd);
            sceGuEnable(GU_BLEND);
            sceGuBlendFunc(blend_type == 3 ? GU_REVERSE_SUBTRACT : GU_ADD, s, d, fs, fd);
        } else {
            sceGuDisable(GU_BLEND);
        }
    }
    if (all || cull_state_dirty || k.cull != last.cull || k.flip != last.flip) {
        if ((cull_mode == 1 || cull_mode == 2) && !(gx_dbg & 8)) {
            sceGuEnable(GU_CULL_FACE);
            sceGuFrontFace((cull_mode == 1) ^ cull_flip ? GU_CCW : GU_CW);
        } else {
            sceGuDisable(GU_CULL_FACE);
        }
    }
    if (all || k.fog != last.fog || k.fs != last.fs || k.fe != last.fe || k.fc != last.fc) {
        if (fog_on && projection_type == 0) {
            /* the ramp to the cull distance for all depth-tested draws, effects too: with the game's weak fog they
             * floated in front of fogged houses. (PS2: the fog is a filter over the picture, effects included) */
            int ramp = depth_test_on;
            sceGuEnable(GU_FOG);
            sceGuFog(ramp ? fog_ge_start : fog_start, ramp ? fog_ge_end : fog_end, fog_color);
        } else {
            sceGuDisable(GU_FOG);
        }
    }
    if (all || alpha_state_dirty || k.ac0 != last.ac0 || k.ar0 != last.ar0 || k.aop != last.aop || k.ac1 != last.ac1 ||
        k.ar1 != last.ar1) {
        int c0 = alpha_compare_fn0 & 7, c1 = alpha_compare_fn1 & 7;
        int fn = c0, ref = alpha_compare_ref0;
        if (c0 == 7 && alpha_compare_op == 0) {
            fn = c1;
            ref = alpha_compare_ref1;
        }
        alpha_test_on = !(fn == 7 || (alpha_compare_op == 1 && (c0 == 7 || c1 == 7)) || (gx_dbg & 1));
        if (!alpha_test_on) {
            sceGuDisable(GU_ALPHA_TEST);
        } else {
            sceGuEnable(GU_ALPHA_TEST);
            sceGuAlphaFunc(gx_to_ge_alpha_func[fn], ref, 0xFF);
        }
    }
    last = k;
    applied_state_debug = gx_dbg;
    applied_state_generation = state_generation;
    state_shadow_valid = 1;
    cull_state_dirty = alpha_state_dirty = 0;
}

/* The model path's GE state: trans.cpp ModelBatchDraw / NatModelRender and the foot shadows set depth, cull and
 * blend straight on the GE; no GX setters and no GX -> GE translation (apply_state_slow) per model. The GX shadow state
 * is marked stale, so the next draw that goes through apply_state sends its whole state again. */
/* model_state_depth / model_state_cull: the last nr_model_state (gx/billboards.inl nr_billboard_flush) */
static int nr_state_native, model_state_blend = -1, model_state_depth, model_state_cull;
static int model_state_additive; /* the fog colour on the GE: 1 black (additive model part), 2 white (multiply) */
int glue_order_off;      /* orderoff.txt: models in the game's order, cut-out ones not last (trans.cpp nb_order, A/B) */
static int nr_sbake_off; /* sbakeoff.txt: blend 5 (shadowbake.py decals) leaves the picture as it is (A/B) */
static void model_state_set_blend(int b)
{
    /* trans.cpp blend_mode -> GX type, src, dst. 3 is opaque: the PS2's table (SLUS 0x3C1108) has Cs there, the
     * GameCube's dst x (1 + src) left the rivers of r10c and r100 invisible. 5 (port only): multiply, dst x src
     * (shadowbake.py decals) */
    static const signed char bl[6][3] = {{1, 4, 5}, {1, 4, 1}, {1, 1, 1}, {0, 1, 0}, {0, 1, 0}, {1, 2, 0}};
    if (b < 0 || b > 5) {
        b = 0;
    }
    if (b == model_state_blend) {
        return;
    }
    model_state_blend = b;
    if (bl[b][0] == 1 && !(gx_dbg & 2)) {
        int s, d;
        u32 fs, fd;
        blend_factor(bl[b][1], 1, &s, &fs);
        blend_factor(bl[b][2], 0, &d, &fd);
        sceGuEnable(GU_BLEND);
        if (b == 5 && nr_sbake_off) {
            s = d = GU_FIX, fs = 0, fd = 0xFFFFFF;
        }
        sceGuBlendFunc(GU_ADD, s, d, fs, fd);
    } else {
        sceGuDisable(GU_BLEND);
    }
}
/* the 18 m limit hides its cut in solid fog, sky included; the look view and every other room show the sky's own fog */
static int sky_in_solid_fog(void) { return re4_w1_on && !re4_look_view; }
/* zmode: cModel z_mode (0 test + write, 1 test, 2 always, else the current GX depth state); cull: GX cull mode; blend:
 * trans.cpp blend_mode (-1: none yet) */
void nr_model_state(int zmode, int cull, int blend)
{
    GX_ENTER(); /* ends an immediate batch (and counts) */
    /* the next immediate draw sends its whole state again, also when this model is culled and never leaves the
     * immediate state: the mist then wrote depth and hid Leon's hair (2026-12-25) */
    ge_mode_valid = 0;
    model_state_depth = zmode;
    model_state_cull = cull;
    int en = depth_test_on, fn = depth_func, upd = depth_write_on;
    /* 3: the sky (scroll.cpp SmxSetFlag): as 1, with its own fog */
    if (zmode >= 0 && zmode <= 3) {
        en = 1;
        fn = zmode == 2 ? 7 : 3;
        upd = zmode == 0;
    }
    /* depth, mask, fog and blend only when they differ from the last call and no other writer ran (ge_ext_gen);
     * nr draws in between change texture, alpha test and cull only. r2off bit 0x40000: always sent (old) */
    static u32 nms_gen = ~0u, nms_fc;
    static int nms_key = -1;
    static f32 nms_fs, nms_fe;
    /* W1: the sky stays in the fog that hides the cut */
    int fogon = fog_on && projection_type == 0 && (zmode != 3 || sky_in_solid_fog() || sky_fog_strength > 0.0f);
    /* W1: backdrops without depth write need the short fog too, else they stand dark behind fully fogged houses (r103)
     */
    int ramp = en && (upd || (re4_w1_on && (zmode == 1 || zmode == 3)));
    f32 fs = ramp ? fog_ge_start : fog_start, fe = ramp ? fog_ge_end : fog_end;
    u32 fc = fog_color;
    if (zmode == 3 &&
        !sky_in_solid_fog()) { /* one value at every distance: a line too long to change within the view */
        fs = -1e9f * sky_fog_strength;
        fe = 1e9f + fs;
        fc = sky_fog_color;
    }
    model_state_additive = 0;
    int key = (en && !(gx_dbg & 4)) | (fn & 7) << 1 | (en && upd) << 4 | (color_write_on != 0) << 5 | fogon << 6;
    int same = nms_gen == ge_ext_gen && key == nms_key && (!fogon || (fs == nms_fs && fe == nms_fe && fc == nms_fc)) &&
               !(re4_r2off & 0x40000);
    if (!same) {
        if (en && !(gx_dbg & 4)) {
            sceGuEnable(GU_DEPTH_TEST);
            sceGuDepthFunc(gx_to_ge_depth_func[fn & 7]);
        } else {
            sceGuDisable(GU_DEPTH_TEST);
        }
        sceGuDepthMask(en && upd ? GU_FALSE : GU_TRUE);
        sceGuPixelMask((color_write_on ? 0 : 0x00FFFFFF) | 0xFF000000);
        if (fogon) {
            sceGuEnable(GU_FOG);
            sceGuFog(fs, fe, fc);
        } else {
            sceGuDisable(GU_FOG);
        }
        model_state_blend = -1;
        nms_gen = ge_ext_gen;
        nms_key = key;
        nms_fs = fs;
        nms_fe = fe;
        nms_fc = fc;
    }
    cull &= 3;
    if ((cull == 1 || cull == 2) && !(gx_dbg & 8)) {
        sceGuEnable(GU_CULL_FACE);
        sceGuFrontFace((cull == 1) ^ cull_flip ? GU_CCW : GU_CW);
    } else {
        sceGuDisable(GU_CULL_FACE);
    }
    sceGuDisable(GU_ALPHA_TEST);
    alpha_test_on = 0;
    model_state_set_blend(blend < 0 ? 0 : blend);
    /* the GE no longer matches the GX shadow (apply_state sends everything next time) */
    state_shadow_valid = 0;
    nr_state_native = 1;
}
void nr_model_blend(int blend)
{
    /* additive: fades to black in the fog, as under the PS2's picture filter; multiply (2): to white, no change */
    int add = fog_on && projection_type == 0 ? (blend == 1 || blend == 2 ? 1 : blend == 5 ? 2 : 0) : 0;
    model_state_set_blend(blend);
    if (add != model_state_additive) {
        sceGuSendCommandi(207, add == 1                                        ? 0
                               : add == 2                                      ? 0xFFFFFF
                               : model_state_depth == 3 && !sky_in_solid_fog() ? sky_fog_color
                                                                               : fog_color);
        model_state_additive = add;
        ge_ext_gen += add;
    }
}
void nr_model_done(void)
{
    nr_state_native = 0;
    state_shadow_valid = 0;
}

static int warned_mem, warned_list;
/* decode one batch from `p` and draw it; returns the stream bytes it used (-1: bad) */
/* the TEV reduction as one colour: tint (constant x material colour) and whether the vertex colour takes part.
 * Lit draws (a channel with lights, ambient from the register): `tint` carries the old colour-only estimate
 * (ambient + LIGHT_K x the lights, no directions) and mat_lit says the GE can light the draw: mat_tint is then the
 * material colour alone (dl_draw sets the GE lights and the ambient, mat_amb). */
#define LIGHT_K 0.7f

/* GE list memory for `need` bytes of vertices: near the end of the list, run it and start it again (the GE keeps
 * its state across lists; the list holds the commands as well as the vertices). 0 when it can never fit. */
static void csh_forget(void); /* character_shadows.inl */
static int ge_room(u32 need)
{
    if ((u32)sceGuCheckList() + need + 64 * 1024 <= GE_LIST_BYTES) {
        return 1;
    }
    if (need + 128 * 1024 > GE_LIST_BYTES) {
        if (!warned_mem++) {
            glue_log("gx: draw of %u bytes larger than the GE list, dropped\n", need);
        }
        return 0;
    }
    sceKernelDcacheWritebackAll();
    ge_mark_emit(0xFF000003u); /* frame end */
    kick_end();
    sceGuFinish();
    ge_wait(-1, __func__);
    csh_forget();
    sceGuStart(GU_DIRECT, ge_command_lists[current_list]);
    kick_begin();
    proj_dirty = vp_dirty = model_dirty = 1;
    shadows_reset();
    ge_mark_emit(ge_mark_current); /* the entry in progress continues */
    if (!warned_list++) {
        glue_log("gx: GE list full, restarted mid-frame\n");
    }
    return 1;
}

typedef struct {
    u32 mg, sg;
    int map, amap, hast, hasm, proj;
    TexObj t, m;
    TlutObj tl;
} BKey;
