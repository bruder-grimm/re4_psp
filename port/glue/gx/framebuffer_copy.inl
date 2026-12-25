/* framebuffer_copy.inl: GX frame buffer copies and the filters that need one. Part of gx.c. */
void GXSetDispCopySrc(u16 l, u16 t, u16 w, u16 h)
{
    GX_ENTER();
    (void)l;
    (void)t;
    if (w) {
        efb_width = w;
    }
    if (h) {
        efb_height = h;
    }
}
void GXSetDispCopyDst(u16 w, u16 h)
{
    GX_ENTER();
    (void)w;
    (void)h;
}
u32 GXSetDispCopyYScale(f32 y)
{
    GX_ENTER();
    return (u32)(efb_height * y);
}
void GXSetDispCopyGamma(int g)
{
    GX_ENTER();
    (void)g;
}
void GXSetCopyFilter(u8 aa, const u8 sp[12][2], u8 vf, const u8 vfil[7])
{
    GX_ENTER();
    (void)aa;
    (void)sp;
    (void)vf;
    (void)vfil;
}
void GXSetPixelFmt(int p, int z)
{
    GX_ENTER();
    (void)p;
    (void)z;
}
void GXSetDither(u8 d)
{
    GX_ENTER();
    (void)d;
}
void GXSetDstAlpha(u8 e, u8 a)
{
    GX_ENTER();
    (void)e;
    (void)a;
}
static u16 efb_copy_src[4], efb_copy_dst[3];
static u8 efb_copy_mip;
void GXSetTexCopySrc(u16 l, u16 t, u16 w, u16 h)
{
    GX_ENTER();
    efb_copy_src[0] = l;
    efb_copy_src[1] = t;
    efb_copy_src[2] = w;
    efb_copy_src[3] = h;
}
void GXSetTexCopyDst(u16 w, u16 h, int f, u8 m)
{
    GX_ENTER();
    efb_copy_dst[0] = w;
    efb_copy_dst[1] = h;
    efb_copy_dst[2] = (u16)f;
    efb_copy_mip = m;
}
/* EFB -> texture copies are not done: remember the destinations, so draws that sample one are skipped (they would
 * sample stale memory: the codec's video windows) */
static const void *copy_dst[8];
/* frame of the last copy to each destination: the buffer may be freed and reused by a texture later */
static u32 copy_frame[8];
static const void *efb_copy_owner; /* the destination whose copy the target holds */
static u32 efb_copy_frame = ~0u, efb_copies_made;
static void imm_batch_flush(void);
static int ge_mode_valid;
/* colour copies (formats 4/5/6: RGB565 / RGB5A3 / RGBA8) are drawn into the VRAM target: the draw buffer as a texture,
 * one sprite mapping the EFB source rectangle (through the frame's EFB -> screen mapping: the letterbox band or the
 * full frame) onto the target, outside the screen black. imm_bind then binds the target for the destination. Alpha
 * copies (A8: filter03's depth-of-field mask) need destination alpha, which the 5650 framebuffer does not have:
 * skipped. */
/* off (user). The menus' shimmer units only drew the unwarped copy back over itself, and the PSP crashed in the
 * map at the 79th copy (3 of 3 runs; none without copies). efbcopy.txt turns them on.
 * later: on for the codec only (glue_codec_copy): there the copy brightens and tints the portraits. The crash fits
 * the sceGuGetMemory stall bug (list_mem), called twice below. */
/* the codec's glow (id_sys.cpp IdShimmerTrans) shows only in the stripes of the unit's own texture: the video lines.
 * The PS2 paints that texture's alpha into the copy. A GE draw cannot write its texture alpha to the framebuffer (only
 * clears and stencil operations reach that channel), so the copy itself is multiplied by it: blend 0 + copy x texture
 * alpha. */
static struct {
    const TexObj *tex;
    f32 u0, v0, u1, v1; /* the unit's rectangle on the copy, 0..1 */
    f32 rows;           /* share of the texture's height over it */
} copy_mask;
static int tex_bind_native(const TexObj *t);
void glue_copy_mask(const void *tex, f32 u0, f32 v0, f32 u1, f32 v1, f32 rows)
{
    copy_mask.tex = tex;
    copy_mask.u0 = u0;
    copy_mask.v0 = v0;
    copy_mask.u1 = u1;
    copy_mask.v1 = v1;
    copy_mask.rows = rows;
}
static void copy_mask_draw(void)
{
    const TexObj *t = copy_mask.tex;
    if (!t || !tex_bind_native(t)) {
        return;
    }
    struct F {
        f32 u, v;
        f32 x, y, z;
    } *f = sceGuGetMemory(2 * sizeof(struct F));
    f[0] = (struct F){0, 0, copy_mask.u0 * EFB_COPY_WIDTH, copy_mask.v0 * EFB_COPY_HEIGHT, 0};
    f[1] = (struct F){t->w, t->h * copy_mask.rows, copy_mask.u1 * EFB_COPY_WIDTH, copy_mask.v1 * EFB_COPY_HEIGHT, 0};
    sceGuEnable(GU_BLEND);
    sceGuBlendFunc(GU_ADD, GU_FIX, GU_SRC_ALPHA, 0, 0);
    ge_tex_replace(GU_TCC_RGBA);
    sceGuTexFilter(GU_LINEAR, GU_LINEAR);
    sceGuDrawArray(GU_SPRITES, GU_TEXTURE_32BITF | GU_VERTEX_32BITF | GU_TRANSFORM_2D, 2, 0, f);
    sceGuDisable(GU_BLEND);
    sceGuTexFlush();
}
static void textured_strips(f32 u0, f32 v0, f32 u1, f32 v1, f32 x0, f32 y0, f32 x1, f32 y1); /* ge_state.inl */
/* GE state for a copy: plain textured pixels, no tests */
static void copy_state(void)
{
    sceGuDisable(GU_DEPTH_TEST);
    sceGuDisable(GU_BLEND);
    sceGuDisable(GU_ALPHA_TEST);
    sceGuDisable(GU_FOG);
    sceGuDisable(GU_CULL_FACE);
    sceGuDisable(GU_LIGHTING);
    sceGuDisable(GU_COLOR_LOGIC_OP);
    sceGuDisable(GU_DITHER);
    sceGuDepthMask(GU_TRUE);
    sceGuPixelMask(0);
}
/* the frame is the draw buffer again */
static void copy_done(void)
{
    sceGuEnable(GU_DITHER);
    sceGuDrawBufferList(RE4_FB_PSM, gx_draw_fb, RE4_FB_STRIDE);
    sceGuDepthBuffer((void *)RE4_FB_DEPTH, RE4_FB_STRIDE);
    sceGuOffset(2048 - RE4_FB_WIDTH / 2, 2048 - RE4_FB_HEIGHT / 2);
    vp_dirty = proj_dirty = 1; /* viewport, scissor and every shadowed GE state again */
    shadows_reset();
    mesh_forget();
    ge_mode_valid = 0;
}
#include "render_targets.inl"
static int copy_make(const void *dst)
{
    if (target_corner) {
        return 0;
    }
    ge_ext_gen++; /* nr_model_state: depth / fog / blend no longer known */
    if (!(efb_copies | glue_codec_copy) || !efb_copy_vram_offset || !frame_open ||
        (efb_copy_dst[2] != 4 && efb_copy_dst[2] != 5 && efb_copy_dst[2] != 6) || !efb_copy_src[2] ||
        !efb_copy_src[3]) {
        return 0;
    }
    imm_batch_flush(); /* the immediate draws before the copy are in it */
    int lb = (letterbox_now || letterbox_prev) && !(gx_dbg & 0x100000);
    f32 sx = (f32)SCR_W / efb_width, sy = lb ? (f32)SCR_H / (efb_height - 111) : (f32)SCR_H / efb_height,
        yo = lb ? 56.0f : 0.0f;
    f32 u0 = efb_copy_src[0] * sx, u1 = (efb_copy_src[0] + efb_copy_src[2]) * sx, v0 = (efb_copy_src[1] - yo) * sy,
        v1 = (efb_copy_src[1] + efb_copy_src[3] - yo) * sy;
    f32 x0 = 0, x1 = EFB_COPY_WIDTH, y0 = 0,
        y1 = EFB_COPY_HEIGHT; /* clip to the screen: the target outside it stays black */
    if (u0 < 0) {
        x0 = -u0 / (u1 - u0) * EFB_COPY_WIDTH;
        u0 = 0;
    }
    if (u1 > SCR_W) {
        x1 = EFB_COPY_WIDTH - (u1 - SCR_W) / (u1 - u0) * EFB_COPY_WIDTH;
        u1 = SCR_W;
    }
    if (v0 < 0) {
        y0 = -v0 / (v1 - v0) * EFB_COPY_HEIGHT;
        v0 = 0;
    }
    if (v1 > SCR_H) {
        y1 = EFB_COPY_HEIGHT - (v1 - SCR_H) / (v1 - v0) * EFB_COPY_HEIGHT;
        v1 = SCR_H;
    }
    SYNC_MARK("screen copy");
    void *tgt = (void *)efb_copy_vram_offset;
    sceGuDrawBufferList(EFB_COPY_PSM, tgt, EFB_COPY_STRIDE);
    sceGuOffset(2048 - EFB_COPY_WIDTH / 2, 2048 - EFB_COPY_HEIGHT / 2);
    sceGuViewport(2048, 2048, EFB_COPY_WIDTH, EFB_COPY_HEIGHT);
    sceGuScissor(0, 0, EFB_COPY_WIDTH, EFB_COPY_HEIGHT);
    copy_state();
    /* 10-byte vertices as the GE reads TEXTURE_16BIT | VERTEX_16BIT (a pad field made them 12: the second
     * vertex came out as (0, EFB_COPY_WIDTH), a zero-width sprite, so the target was never cleared) */
    struct S {
        s16 u, v;
        s16 x, y, z;
    } *q = sceGuGetMemory(2 * sizeof(struct S));
    q[0] = (struct S){0, 0, 0, 0, 0};
    q[1] = (struct S){0, 0, EFB_COPY_WIDTH, EFB_COPY_HEIGHT, 0};
    sceGuDisable(GU_TEXTURE_2D);
    sceGuSendCommandi(211, (GU_COLOR_BUFFER_BIT << 8) | 1); /* clear mode: the target black */
    sceGuColor(0);
    sceGuDrawArray(GU_SPRITES, GU_TEXTURE_16BIT | GU_VERTEX_16BIT | GU_TRANSFORM_2D, 2, 0, q);
    sceGuSendCommandi(211, 0);
    sceGuEnable(GU_TEXTURE_2D);
    ge_tex_mode(RE4_FB_PSM, 0, 0);
    sceGuTexImage(0, 512, 512, RE4_FB_STRIDE, (void *)(0x04000000u + (u32)gx_draw_fb));
    ge_tex_replace(GU_TCC_RGB);
    sceGuTexFilter(GU_LINEAR, GU_LINEAR);
    sceGuTexWrap(GU_CLAMP, GU_CLAMP);
    sceGuTexFlush();
    textured_strips(u0, v0, u1, v1, x0, y0, x1, y1);
    sceGuTexFlush();
    copy_mask_draw();
    copy_done();
    efb_copy_owner = dst;
    efb_copy_frame = stat_frames;
    efb_copies_made++;
    return 1;
}
/* filter00's contrast, clamped: frame + k max(0, frame - bias). a colour curve on the frame itself, no copy (the
 * half-size copy blended over the frame made the picture soft on the PSP; user). The frame is bound_textures as a
 * 32-bit CLUT texture whose index is one colour channel, drawn 1:1 onto itself once per channel, the other channels
 * masked. 32-pixel strips: the texture cache. The curve stays in memory while the GE may read it: four tables, a new
 * one only when the values change. 0: not done */
/* filter00's contrast and glow, soft like the GC (user 2026-12-20: "textures too contrasty, make it softer"). GX takes
 * both terms from a half-size copy of the frame: they add low-frequency light and leave the texture detail alone. Here:
 * the frame filtered down into a 240 x 136 8888 copy (in the depth buffer's memory), the curve applied per channel at
 * that size into a second copy (CLUT), which is added back stretched with bilinear filtering in one pass. curve(c) = k
 * (c - bias)+ + g (c - power)+. The old pass applied the curve to the full-resolution frame. */
static int draw_contrast_filter(f32 k, int bias, f32 g, int power)
{
    if (!RE4_FB32 || !frame_open) {
        return 0;
    }
    static u32 __attribute__((aligned(64))) curve[4][256];
    static int cur, last_k = -1, last_bias, last_g = -1, last_power, last_s[3];
    int ki = (int)(k * 256.0f + 0.5f), gi = (int)(g * 256.0f + 0.5f);
    int s[3];
    for (int c = 0; c < 3; c++) { /* the spread's gain, 256 = 1 */
        s[c] = spread.on && spread.gain[c] > 1.0f ? (int)(spread.gain[c] * 256.0f + 0.5f) : 256;
    }
    if (ki != last_k || bias != last_bias || gi != last_g || power != last_power || memcmp(s, last_s, sizeof s)) {
        cur = (cur + 1) & 3;
        last_k = ki;
        last_bias = bias;
        last_g = gi;
        last_power = power;
        memcpy(last_s, s, sizeof s);
        for (int n = 0; n < 256; n++) {
            u32 e = 0;
            for (int c = 0; c < 3; c++) { /* contrast and glow act on the frame with the spread */
                int i = (n * s[c]) >> 8;
                i = i > 255 ? 255 : i;
                int o = i - n + (i > bias ? (ki * (i - bias)) >> 8 : 0) + (i > power ? (gi * (i - power)) >> 8 : 0);
                e |= (u32)(o > 255 ? 255 : o) << (8 * c);
            }
            curve[cur][n] = e;
        }
        sceKernelDcacheWritebackRange(curve[cur], sizeof curve[cur]);
    }
    imm_batch_flush();
    /* the depth buffer's memory: the scene is drawn, nothing after it tests depth (gedump counts what does). Two
     * 256 x 136 x 4 copies fit exactly */
    u32 tgt = RE4_FB_DEPTH;
    enum { CW = SCR_W / 2, CH = SCR_H / 2 };
    copy_state();
    /* 1. the frame, filtered down to half size */
    sceGuDrawBufferList(GU_PSM_8888, (void *)tgt, 256);
    sceGuOffset(2048 - CW / 2, 2048 - CH / 2);
    sceGuScissor(0, 0, CW, CH);
    sceGuEnable(GU_TEXTURE_2D);
    ge_tex_mode(RE4_FB_PSM, 0, 0);
    sceGuTexImage(0, 512, 512, RE4_FB_STRIDE, (void *)(0x04000000u + (u32)gx_draw_fb));
    ge_tex_replace(GU_TCC_RGB);
    sceGuTexFilter(GU_LINEAR, GU_LINEAR);
    sceGuTexWrap(GU_CLAMP, GU_CLAMP);
    sceGuTexFlush();
    struct Q {
        s16 u, v, x, y, z;
    };
    /* every pass in 16-pixel strips: one wide sprite thrashed the 8 KB texture cache (dev_soft2: +6 ms GE) */
    enum { NS = CW / 16 };
    struct Q *d = sceGuGetMemory(2 * NS * sizeof(struct Q)), *c1 = sceGuGetMemory(2 * NS * sizeof(struct Q));
    for (int i = 0; i < NS; i++) {
        s16 x = (s16)(i * 16);
        d[2 * i] = (struct Q){(s16)(2 * x), 0, x, 0, 0};
        d[2 * i + 1] = (struct Q){(s16)(2 * x + 32), SCR_H, (s16)(x + 16), CH, 0};
        c1[2 * i] = (struct Q){x, 0, x, 0, 0};
        c1[2 * i + 1] = (struct Q){(s16)(x + 16), CH, (s16)(x + 16), CH, 0};
    }
    sceGuDrawArray(GU_SPRITES, GU_TEXTURE_16BIT | GU_VERTEX_16BIT | GU_TRANSFORM_2D, 2 * NS, 0, d);
    sceGuTexSync();
    /* 2. curve(copy A) into copy B, one channel a pass, at half size (3 full-size blended passes: +3.4 ms GE,
     * dev_soft1) */
    u32 tgt_b = tgt + 256u * CH * 4u;
    sceGuDrawBufferList(GU_PSM_8888, (void *)tgt_b, 256);
    ge_clut_pre();
    sceGuClutLoad(32, curve[cur]);
    ge_tex_mode(GU_PSM_T32, 0, 0);
    sceGuTexImage(0, 256, 256, 256, (void *)(0x04000000u + tgt));
    sceGuTexFilter(GU_NEAREST, GU_NEAREST);
    for (int c = 0; c < 3; c++) {
        sceGuClutMode(GU_PSM_8888, 8 * c, 0xff, 0);
        sceGuPixelMask(~(0xffu << (8 * c)));
        sceGuTexFlush();
        sceGuDrawArray(GU_SPRITES, GU_TEXTURE_16BIT | GU_VERTEX_16BIT | GU_TRANSFORM_2D, 2 * NS, 0, c1);
    }
    sceGuPixelMask(0);
    sceGuTexSync();
    /* 3. the frame + copy B, stretched with bilinear filtering, one pass */
    sceGuDrawBufferList(RE4_FB_PSM, gx_draw_fb, RE4_FB_STRIDE);
    sceGuOffset(2048 - RE4_FB_WIDTH / 2, 2048 - RE4_FB_HEIGHT / 2);
    sceGuScissor(0, 0, SCR_W, SCR_H);
    ge_tex_mode(GU_PSM_8888, 0, 0);
    sceGuTexImage(0, 256, 256, 256, (void *)(0x04000000u + tgt_b));
    sceGuTexFilter(GU_LINEAR, GU_LINEAR);
    sceGuTexFlush();
    sceGuEnable(GU_BLEND);
    sceGuBlendFunc(GU_ADD, GU_FIX, GU_FIX, 0xFFFFFFu, 0xFFFFFFu);
    f32 z = spread.pow, u0 = z * spread.cx * CW, v0 = z * spread.cy * CH;
    textured_strips(u0, v0, u0 + (1.0f - z) * CW, v0 + (1.0f - z) * CH, 0, 0, SCR_W, SCR_H);
    sceGuPixelMask(0);
    sceGuTexFlush();
    sceGuDisable(GU_BLEND);
    sceGuDisable(GU_TEXTURE_2D);
    sceGuEnable(GU_DITHER);
    vp_dirty = proj_dirty = 1;
    shadows_reset();
    mesh_forget();
    ge_mode_valid = 0;
    return 1;
}
/* The infrared scope (filter07.cpp, 2026-12-24): the frame's green channel through the heat palette, softened. PS2
 * 0x211e18: a half-size copy, two quarter-size copies laid over it 2 % to the left and right at 3/8, then the palette.
 * Models keep their textures in this view, as on the PS2 (only the GameCube drew them plain).
 * lut: 256 colours, converted offline (ps2body.raw_tpl). Works in the depth buffer's memory, as the contrast pass. */
static void thermal_pass(u32 to, int stride, int w, int h, u32 from, int from_stride, f32 u0, f32 u1, f32 v1)
{
    sceGuTexSync();
    sceGuDrawBufferList(GU_PSM_8888, (void *)to, stride);
    sceGuOffset(2048 - w / 2, 2048 - h / 2);
    sceGuScissor(0, 0, w, h);
    sceGuTexImage(0, from_stride, from_stride, from_stride, (void *)(0x04000000u + from));
    sceGuTexFlush();
    textured_strips(u0, 0, u1, v1, 0, 0, w, h);
}
void glue_thermal(const void *tlut)
{
    const TlutObj *t = tlut;
    if (!RE4_FB32 || !t->lut || t->fmt < 0x10 || t->n < 256) {
        return;
    }
    frame_begin();
    imm_leave();
    imm_batch_flush();
    ge_ext_gen++;
    enum { W = SCR_W, H = SCR_H, HW = W / 2, HH = H / 2, QW = W / 4, QH = H / 4 };
    const u32 half = RE4_FB_DEPTH, quarter = half + 256u * HH * 4u;
    copy_state();
    sceGuEnable(GU_TEXTURE_2D);
    ge_tex_mode(GU_PSM_8888, 0, 0);
    ge_tex_replace(GU_TCC_RGB);
    sceGuTexFilter(GU_LINEAR, GU_LINEAR);
    sceGuTexWrap(GU_CLAMP, GU_CLAMP);
    sceGuBlendFunc(GU_ADD, GU_FIX, GU_FIX, 0x606060u, 0x9F9F9Fu);
    thermal_pass(half, 256, HW, HH, (u32)gx_draw_fb, RE4_FB_STRIDE, 0, W, H);
    for (int i = 0; i < 2; i++) {
        f32 d = (i ? 0.02f : -0.02f) * QW;
        thermal_pass(quarter, 128, QW, QH, half, 256, 0, HW, HH);
        sceGuEnable(GU_BLEND);
        thermal_pass(half, 256, HW, HH, quarter, 128, d, QW + d, QH);
        sceGuDisable(GU_BLEND);
    }
    ge_clut_pre();
    sceGuClutMode(t->fmt - 0x10, 8, 0xFF, 0);
    sceGuClutLoad(32, t->lut);
    ge_clut = 0;
    ge_tex_mode(GU_PSM_T32, 0, 0);
    thermal_pass((u32)gx_draw_fb, RE4_FB_STRIDE, W, H, half, 256, 0, HW, HH);
    sceGuTexFlush();
    copy_done();
}
/* Output blur (big boss, 2026-12-21): the PS2 blends its two fields and the GC runs a vertical filter on the way to the
 * TV; the PSP's LCD shows every pixel. One pass: the frame drawn over itself half a pixel up and left with bilinear
 * filtering (a 2 x 2 box). It reads only texels at or after the pixel it writes, in 16-pixel strips (texture cache).
 * The last row and column are drawn apart: half a pixel further lies the stride padding and the next buffer.
 * Called from filter00 (before the HUD, which stays sharp). Strength: the pause menu's sharpness 0..SHARP_MAX (0 = the
 * full half pixel). r2off 0x01000000: off. */
static void soften_pass(f32 d);
void glue_soften(void)
{
    if (!sharp_loaded) {
        sharp_file(0);
    }
    if (sharp_level >= SHARP_MAX || (re4_r2off & 0x01000000u) || nr_light_probe == 4 || nr_draw_id_on) {
        return;
    }
    soften_pass((f32)(SHARP_MAX - sharp_level) * (0.5f / SHARP_MAX)); /* the neighbour's weight per axis */
}
static void soften_pass(f32 d)
{
    ge_ext_gen++;
    frame_begin();
    imm_leave();
    imm_batch_flush();
    sceGuDisable(GU_DEPTH_TEST);
    sceGuDisable(GU_BLEND);
    sceGuDisable(GU_ALPHA_TEST);
    sceGuDisable(GU_FOG);
    sceGuDisable(GU_CULL_FACE);
    sceGuDisable(GU_LIGHTING);
    sceGuDisable(GU_COLOR_LOGIC_OP);
    sceGuDisable(GU_DITHER);
    sceGuDepthMask(GU_TRUE);
    sceGuPixelMask(0xFF000000u);
    sceGuScissor(0, 0, SCR_W, SCR_H);
    sceGuEnable(GU_TEXTURE_2D);
    ge_tex_mode(RE4_FB_PSM, 0, 0);
    sceGuTexImage(0, 512, 512, RE4_FB_STRIDE, (void *)(0x04000000u + (u32)gx_draw_fb));
    ge_tex_replace(GU_TCC_RGB);
    sceGuTexFilter(GU_LINEAR, GU_LINEAR);
    sceGuTexWrap(GU_CLAMP, GU_CLAMP);
    sceGuTexSync();
    sceGuTexFlush();
    struct F {
        f32 u, v, x, y, z;
    };
    enum { NS = SCR_W / 16, NV = 4 * NS + 2 };
    struct F *q = sceGuGetMemory(NV * sizeof(struct F)), *o = q;
    const f32 yb = (f32)(SCR_H - 1);
    for (int i = 0; i < NS; i++) {
        f32 x0 = (f32)(i * 16), x1 = i == NS - 1 ? (f32)(SCR_W - 1) : x0 + 16.0f;
        *o++ = (struct F){x0 + d, d, x0, 0.0f, 0.0f};
        *o++ = (struct F){x1 + d, yb + d, x1, yb, 0.0f};
        *o++ = (struct F){x0 + d, yb, x0, yb, 0.0f}; /* last row: across only */
        *o++ = (struct F){x1 + d, yb + 1.0f, x1, yb + 1.0f, 0.0f};
    }
    *o++ = (struct F){(f32)(SCR_W - 1), d, (f32)(SCR_W - 1), 0.0f, 0.0f}; /* last column: down only */
    *o++ = (struct F){(f32)SCR_W, yb + d, (f32)SCR_W, yb, 0.0f};
    sceGuDrawArray(GU_SPRITES, GU_TEXTURE_32BITF | GU_VERTEX_32BITF | GU_TRANSFORM_2D, NV, 0, q);
    sceGuPixelMask(0);
    sceGuTexFlush();
    sceGuDisable(GU_TEXTURE_2D);
    sceGuEnable(GU_DITHER);
    vp_dirty = proj_dirty = 1;
    shadows_reset();
    mesh_forget();
    ge_mode_valid = 0;
}
void GXCopyTex(void *dst, u8 clear)
{
    GX_ENTER();
    int made = copy_make(dst);
    /* GX clears the copied EFB rectangle. Without the copy, what the game drew there only for it stayed on screen:
     * TexRender's 128 x 128 particle corner (the white wedge in r100's sky, 2026-12-20) */
    if (clear && !made && frame_open && efb_copy_src[2] && efb_copy_src[3]) {
        imm_batch_flush();
        if (clear_pending) {
            frame_clear();
        }
        int lb = (letterbox_now || letterbox_prev) && !target_corner && !(gx_dbg & 0x100000);
        f32 sx = (f32)SCR_W / efb_width, sy = lb ? (f32)SCR_H / (efb_height - 111) : (f32)SCR_H / efb_height,
            yo = lb ? 56.0f : 0.0f;
        int x0 = (int)(efb_copy_src[0] * sx), x1 = (int)((efb_copy_src[0] + efb_copy_src[2]) * sx + 0.5f),
            y0 = (int)((efb_copy_src[1] - yo) * sy), y1 = (int)((efb_copy_src[1] + efb_copy_src[3] - yo) * sy + 0.5f);
        x0 = x0 < 0 ? 0 : x0;
        y0 = y0 < 0 ? 0 : y0;
        x1 = x1 > SCR_W ? SCR_W : x1;
        y1 = y1 > SCR_H ? SCR_H : y1;
        if (x1 > x0 && y1 > y0) {
            ge_ext_gen++;
            sceGuEnable(GU_SCISSOR_TEST);
            sceGuScissor(x0, y0, x1, y1);
            sceGuPixelMask(0);
            ge_clear(clear_color, clear_depth, GU_COLOR_BUFFER_BIT | GU_DEPTH_BUFFER_BIT);
            vp_dirty = 1; /* the game's scissor back at the next draw */
        }
    }
    /* a copy not made (depth / intensity formats) overwrites the GameCube buffer: the colour copy is gone. The game's
     * effects share one temp buffer (TmpBuf.cpp): filter03's depth copy came after IdShimmerTrans' colour copy, and its
     * five blur passes drew the frame back over itself, shifted (the r102 ghost) */
    if (!made && dst == efb_copy_owner) {
        efb_copy_owner = 0;
    }
    for (int i = 0; i < 8; i++) {
        if (copy_dst[i] == dst) {
            copy_frame[i] = stat_frames;
            return;
        }
        if (!copy_dst[i]) {
            copy_dst[i] = dst;
            copy_frame[i] = stat_frames;
            glue_log("gx: GXCopyTex destination %p (%s) src %u %u %u %u dst %u x %u fmt %u mip %u clear %u from %08x\n",
                     dst, made ? "copied" : "not copied", efb_copy_src[0], efb_copy_src[1], efb_copy_src[2],
                     efb_copy_src[3], efb_copy_dst[0], efb_copy_dst[1], efb_copy_dst[2], efb_copy_mip, clear,
                     (u32)__builtin_return_address(0));
            return;
        }
    }
}
void GXClearBoundingBox(void) { GX_ENTER(); }
void GXInvalidateVtxCache(void) { GX_ENTER(); }
void GXInvalidateTexAll(void) { GX_ENTER(); }
