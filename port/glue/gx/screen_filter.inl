/* screen_filter.inl: full-screen colour filters and the end of the game's frame. Part of gx.c. */
/* filter00's contrast pass (GC: the frame copy x (tex - bias) x 2^(level-1), added with alpha pow): frame + k (frame -
 * bias), k = pow / 255 x 2^(level-1), without a frame copy as two blended sprites: dst - k bias / (1 + k), then dst x
 * (1 + k) (the source slot's factor 0 is DST_COLOR on the GE). Same clamping as GX's. The copy GX blends is half size
 * (a slight blur): not kept. */
static int nr_light_probe; /* gx/model_renderer.inl (tentative definition: gx/model_renderer.inl comes later) */
/* filter00's glow and contrast (scenes ~40 % too dark without them). GC: the glow adds rate x (copy of the last
 * frame - power) (blur type 2; type 3 subtracts), then the contrast adds k x (copy of this frame - bias), k = pow / 255
 * x 2^(level - 1). No frame copies here: at a still image the glow is a steady gain (copy = in / (1 - rate)), so both
 * fold into out = m x (in - sub): one subtract and one or two multiply sprites. shortcut: no blur softness, darks below
 * the bias get a little darker (GC clamps); upgrade with a half-size copy if a scene needs the soft glow. */
/* filter00's spread (effect 0x45, 2026-12-25): the PS2 (0x20d520) lays last frame's half-size copy, taken before the
 * contrast, over the frame: x colour / 128, added (type 1) or blended (type 0) with alpha / 256 (the effect hands over
 * half its alpha, 0x2932e4), enlarged by pow around a point. The copy holds the earlier spreads too, so on a still
 * image it is a gain that grows frame by frame: gain' = keep + step x gain. It goes into the contrast's curve, per
 * channel. shortcut: the picture's movement between two frames and the growing zoom are lost; keep a real copy if one
 * shows. */
static struct {
    int on;
    f32 gain[3], cx, cy, pow;
} spread = {0, {1, 1, 1}, 0, 0, 0};
static f32 clamp01(f32 v) { return v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v; }
void glue_spread(int on, int r, int g, int b, int rate, int lerp, f32 cx, f32 cy, f32 pow)
{
    const int col[3] = {r, g, b};
    f32 a = (f32)(rate >> 1) / 128.0f;
    spread.on = 0;
    for (int i = 0; i < 3; i++) {
        f32 v = on ? (lerp ? 1.0f - a : 1.0f) + a * (f32)col[i] / 128.0f * spread.gain[i] : 1.0f;
        spread.gain[i] = v > 255.0f ? 255.0f : v;
        spread.on |= v > 1.002f;
    }
    spread.cx = clamp01(cx);
    spread.cy = clamp01(cy);
    spread.pow = spread.on ? pow : 0.0f;
}
/* The contrast's gain as the PS2 has it (0x20d8c8, 2026-12-25): level 1 min(p, 128) / 512, level 2 min(p, 128) / 256,
 * level 3 min(p + 128, 255) / 256, with p = 0.64 x the LIT's value: where the PS2 scales it is not found, but the
 * pictures of the rooms with 90, 100, 130, 200 (GS dump) and 255 all say so. The converter stores 0.32 x the LIT's
 * value. */
static f32 contrast_gain(int level, int pow)
{
    int p = 2 * pow, c = p > 128 ? 128 : p;
    return level == 1   ? (f32)c / 512.0f
           : level == 2 ? (f32)c / 256.0f
           : level == 3 ? (f32)(p > 127 ? 255 : p + 128) / 256.0f
                        : 0.0f;
}
static int draw_contrast_filter(f32 k, int bias, f32 g, int power);
void glue_filter(int glow, int rate, int power, int level, int pow, int bias)
{
    ge_ext_gen++; /* nr_model_state: depth / fog / blend no longer known */
    if (nr_light_probe == 4 || nr_draw_id_on) {
        return; /* probe: filter off */
    }
    f32 r = glow ? (f32)glow * (f32)rate / 255.0f : 0.0f, k = contrast_gain(level, pow);
    /* the contrast clamps like GX's TEV and the GS (only what is above the bias gains); the m / off fold below
     * pushed darks under the bias to black (PS2 r200: level 2, bias 49: all under ~25 black). Now a half-size copy */
    if (r > 0.9f) {
        r = 0.9f;
    }
    /* soft (half-size copy) contrast and adding glow; a subtracting glow (type 3) stays in the fold below */
    f32 g = glow > 0 ? r / (1.0f - r) : 0.0f;
    if ((k > 0.002f || g > 0.002f || spread.on) && !(re4_r2off & 0x40000000u) &&
        draw_contrast_filter(k, bias, g, power)) {
        k = 0.0f;
        if (glow > 0) {
            r = 0.0f;
        }
    }
    /* out = m x in - off */
    f32 m = (1.0f + k) / (1.0f - r), off = (1.0f + k) * r * (f32)power / (1.0f - r) + k * (f32)bias;
    if (m < 1.002f && m > 0.998f && off < 0.5f && off > -0.5f) {
        return;
    }
    frame_begin();
    imm_leave();
    struct V {
        s16 x, y, z;
    } *v = sceGuGetMemory(2 * sizeof(struct V));
    v[0] = (struct V){0, 0, 0};
    v[1] = (struct V){480, 272, 0};
    sceGuDisable(GU_DEPTH_TEST);
    sceGuDisable(GU_ALPHA_TEST);
    sceGuDisable(GU_CULL_FACE);
    sceGuDisable(GU_FOG);
    sceGuDisable(GU_LIGHTING);
    sceGuDisable(GU_COLOR_LOGIC_OP);
    sceGuDisable(GU_TEXTURE_2D);
    sceGuDepthMask(1);
    sceGuPixelMask(0);
    /* dither on 5650 blends: each full-screen pass lost ~4 levels to rounding */
    sceGuDisable(GU_DITHER);
    sceGuEnable(GU_BLEND);
    sceGuColor(0xFFFFFFFFu);
    if (m < 1.0f) { /* frame x m */
        u32 c8 = (u32)(m * 255.0f + 0.5f);
        sceGuBlendFunc(GU_ADD, GU_FIX, GU_FIX, 0, c8 * 0x010101u);
        sceGuDrawArray(GU_SPRITES, GU_VERTEX_16BIT | GU_TRANSFORM_2D, 2, 0, v);
    }
    for (f32 f = m; f > 1.002f;) { /* frame x m: one pass multiplies by at most 2 */
        f32 c = f - 1.0f > 1.0f ? 1.0f : f - 1.0f;
        u32 c8 = (u32)(c * 255.0f + 0.5f);
        sceGuColor(0xFF000000u | c8 * 0x010101u);
        sceGuBlendFunc(GU_ADD, 0 /* DST_COLOR in the source slot */, GU_FIX, 0, 0xFFFFFFu);
        sceGuDrawArray(GU_SPRITES, GU_VERTEX_16BIT | GU_TRANSFORM_2D, 2, 0, v);
        f /= 1.0f + c;
    }
    /* last: on 5650 a subtract before the multiply truncated red and blue away */
    f32 as = off < 0.0f ? -off : off;
    u32 sb = (u32)(as + 0.5f);
    if (sb > 255) {
        sb = 255;
    }
    if (sb) { /* frame -= off (or += for a subtracting glow) */
        sceGuBlendFunc(off > 0.0f ? GU_REVERSE_SUBTRACT : GU_ADD, GU_FIX, GU_FIX, sb * 0x010101u, 0xFFFFFFu);
        sceGuDrawArray(GU_SPRITES, GU_VERTEX_16BIT | GU_TRANSFORM_2D, 2, 0, v);
    }
    sceGuEnable(GU_DITHER);
    shadows_reset();
    mesh_forget();
}
void GXCopyDisp(void *dst, u8 clear)
{
    GX_ENTER();
    (void)dst;
    /* the game's GXDrawDone usually closed the frame already: a short list of its own */
    if ((osd_on || menu_label[0]) && !nr_draw_id_on) {
        frame_begin();
        imm_leave();
        osd_draw();
    }
    frame_end_nowait();
    if (clear) {
        clear_pending = 1;
    }
    swap_pending = 1;
}
/* ------------------------------------------------------------------ frame profile (debug.cpp ProcessTickGet marks) */
#define NPROF 24 /* 20 ProcessTickGet names exist: 12 dropped the game-logic marks */
static const char *prof_name[NPROF];
static u32 prof_us[NPROF], prof_last;
/* per-phase hardware counters, only once cpusamp.prx mapped them (glue_prf_flag 'PRF1'): profiler words
 * cpu cycles, memory stall, internal stall, uncached load, I-miss, D-miss, D-writeback, uncached store */
#define NPC 8
extern volatile u32 glue_prf_flag;
static const u8 perf_counter_pair[NPC] = {2, 4, 3, 9, 13, 14, 15, 10};
static u32 perf_counter_last[NPC], perf_counter_sum[NPROF][NPC];
/* Sparse measurements retain the production compiler layout. Counters are core-wide,
 * so interrupts and other threads that run during a sample contribute to the delta. */
enum { SCOPE_BONES, SCOPE_SAT, SCOPE_NATIVE_DRAW, SCOPE_COUNT };
static const char *const scope_names[SCOPE_COUNT] = {"partsWorldCalc", "SAT line block walk", "nr_draw"};
static struct {
    u32 calls, samples, start[NPC];
    u64 sum[NPC];
} scope_counters[SCOPE_COUNT];
