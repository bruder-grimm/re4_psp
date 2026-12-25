/* renderer_state.inl: the variables and macros the parts of gx.c share: GX state mirror, GE state, counters, switches.
 * Part of gx.c. */
/* state generations: bumped (only when a value really changes) by the setters of what material() / apply_state() read,
 * so a draw with unchanged state skips the 340-byte key compare (device: ~35 us a call, the PSP is slow on memcmp) */
static u32 material_generation = 1, state_generation = 1;
/* equal? n bytes, both 4-aligned, n a multiple of 4: newlib's memcmp goes byte by byte on the PSP (dev_176: 0.8 % of
 * the game thread) */
static inline int words_equal(const void *a, const void *b, u32 n)
{
    const u32 *x = (const u32 *)a, *y = (const u32 *)b;
    for (n >>= 2; n; n--) {
        if (*x++ != *y++) {
            return 0;
        }
    }
    return 1;
}
#define SETM(lv, val)              \
    do {                           \
        __typeof__(lv) v_ = (val); \
        if ((lv) != v_) {          \
            (lv) = v_;             \
            material_generation++; \
        }                          \
    } while (0)
#define SETS(lv, val)              \
    do {                           \
        __typeof__(lv) v_ = (val); \
        if ((lv) != v_) {          \
            (lv) = v_;             \
            state_generation++;    \
        }                          \
    } while (0)
static inline void set_material_color(GXColor *d, GXColor c)
{
    if (d->r != c.r || d->g != c.g || d->b != c.b || d->a != c.a) {
        *d = c;
        material_generation++;
    }
}

/* conv.py tex_stamp: TPL image header words 0x14..0x1F = stamp, key, GE descriptor */
#define TEX_STAMP 0x58455447u
/* fits GXTexObj (0x20); key / desc: the converter's stamp (conv.py tpl, gx/texture_binding.inl TEX_STAMP), 0 = none */
typedef struct {
    const u8 *img;
    u16 w, h;
    u8 fmt, ws, wt, ci, lv;
    u32 tlut, key, desc;
} TexObj;
typedef struct {
    const u8 *lut;
    u8 fmt;
    u16 n;
} TlutObj; /* fits GXTlutObj (0x0C) */
static TlutObj tluts[32];

static int blend_type, blend_src = 4, blend_dst = 5, blend_op;
static int alpha_compare_fn0 = 7, alpha_compare_ref0, alpha_compare_op, alpha_compare_fn1 = 7, alpha_compare_ref1;
static int depth_test_on = 1, depth_func = 3, depth_write_on = 1;
static int color_write_on = 1, alpha_write_on;

static void (*drawsync_cb)(u16);
static u16 drawsync_token;
static int drawsync_pending;

/* ------------------------------------------------------------------ frame */
static u32 gx_wait_us;
u32 re4_sk_us, re4_sk_n; /* CalcSk1_x time (func_patches.py) */
static u32 tex_tick;
struct GeometryEntry;
extern int glue_tm_on;
static int ge_diff_bad;
static int wireframe_on; /* wire.txt: wireframe (GEDRAWC) */
static int osd_on = 1;   /* on-screen stats (osd_draw); noosd.txt: off */
int glue_mesh_level = 2;
/* T4 palettes found without levels: VRAM full / none offline (cumulative) */
static u32 vram_tex_copies, vram_tex_bytes, vram_tex_hits, vram_tex_head, vram_tex_full_count, t4_nomip_vram,
    t4_nomip_none;
/* The layout with 4 MB: frames and depth 1360 KB, EFFECT_MAP_BYTES 160, textures TEXTURE_BYTES, bones BONE_VRAM_BYTES,
 * geometry the rest (1552).
 * Village: 624 KB of textures were not enough (55 KB more from main RAM), the 2D ring used 236 KB at most */
#define TEXTURE_BYTES (960u * 1024u)
/* of them the 2D ring (texture_binding.inl): effects, HUD, menus. 192 KB thrashed (device: 7 copies + 10 RAM-textured
 * draws a frame, imm 3.5-5.7 ms) */
#define VI_SIZE (256u * 1024u)
/* with 2 MB: all that is left (gu_init) */
static u32 vram_tex_arena_size = 0x200000u - RE4_FB_END; /* texture arena bytes from RE4_FB_END */
/* EFB colour copies (GXCopyTex): one 240 x 136 5650 target (half the PSP screen, as the GameCube's
 * copies are half its 640 x 448 EFB), stride 256, 68 KB taken from the texture arena's end */
#define EFB_COPY_WIDTH 240
#define EFB_COPY_HEIGHT 136
#define EFB_COPY_STRIDE 256
#define EFB_COPY_PSM \
    GU_PSM_8888 /* 136 KB of EFFECT_MAP_BYTES. 5650: the door's fade copies itself over and over and turned green */
/* The render target after the depth buffer, in the low 2 MB: the GXCopyTex target, or a character's shadow map (128 KB)
 * with its softened copy (32 KB). Each is drawn and used at once, so they share it */
#define EFFECT_MAP_BYTES 0x28000u
/* VRAM offset of the target; 0: no copies (VRAM textures off) */
static u32 efb_copy_vram_offset;
static int target_corner; /* the game draws a render target into the corner of the frame (render_targets.inl) */
/* the immediate path's VRAM ring (vram_imm) */ /* VRAM texture cache (vram_tex) */
static u32 vram_imm_copies, vram_imm_misses, vram_imm_flip;
int re4_occl_scenery_on(void);
int re4_occl_scenery_hidden(const f32 v[3][4], const f32 pm[3][4], const f32 lo[3], const f32 hi[3]);
static const f32 (*nr_occ_v)[4], (*nr_occ_pm)[4];
static u32 nr_occl_parts;
static u32 nr_occl_cells_hidden, nr_occl_cells_tested; /* occlusion per cliptab cell (mesh_draw.inl) */
static u32 copy_bytes[4], copy_count[4]; /* per 120 frames: vram_imm, vram_geometry, vram_tex, T4 mips (present.inl) */
static u32 vram_geometry_head, vram_geometry_used, vram_geometry_capacity, vram_geometry_base = 0x200000u;
/* tex_probe (texprobe.txt, TEMP): every texture reads VRAM garbage: bounds the texel traffic */
static int vram_textures_on = 1, tex_probe;
static int fill_cap_on; /* fillcap.txt: big particles fade out (ge_cap) */
int glue_mip_bias = 5;  /* mipbias.txt: tenths of a mip level added to the GE's automatic choice (below 0: sharper). 5:
                           ground calmer while walking */
/* mip_filter_on (default on, nomipf.txt = off): mip filter for textures with levels; bound_mip_filter: T4 levels always
 * take it */
static int mipmaps_on, mip_filter_on, bound_mip_filter;
static int mip_blend_on = 1; /* nomipblend.txt: a hard step between two mip levels, seen as a line on the ground before
                                Leon (PSP, 2026-12-25); blending: +0.4 ms GE */
/* room change: the VRAM textures and native fragments are dropped at the next synced swap */
static int mesh_flush_requested;
static u32 bone_used; /* of one frame's half of the pool */
/* the frame's bone palettes in the eDRAM (model_geometry.inl); 0: the GE reads them from RAM. The village needs 62 KB
 */
#define BONE_VRAM_BYTES (64u * 1024u)
static u32 bone_vram, bone_copied_bytes;
static void bones_to_vram(void);
/* world light positions rounded to 1/8 (noround.txt turns it off, test) */
static int light_round = 1;
extern f32 glue_dl_far, glue_dl_far_prop;
static f32 dl_lod_dist;
/* fog_ramp (fogramp.txt): fog fitted to end at the cull distance (fog_fit); off: it also fogs the sky dome solid */
/* ge_busy (gebusy.txt): no kicks before the frame end, so ge wait = the GE's busy time (combines with any probe) */ /* gecycle.txt: GE cost probe, mode per 120-frame log window: 0 normal 1 no skinned draws 2 no static draws 3 no immediate draws 4 no draws 5 GE kicked after every draw (mesh blocks follow 1/2/4), 7 (fixed only) static blocks drawn with a 1-pixel scissor (vertex fetch + transform, no fill), 6 (fixed) static blocks at half viewport scale (1/4 pixels), 8 (fixed) DXT1 textures sampled as swizzled T4 (format probe), 9 (fixed) no kicks before the frame end (ge wait = GE busy time). gecycle.txt with one digit: that mode for the whole run */
static int ge_cycle, ge_probe_mode, ge_probe_fixed, ge_busy, ge_sync_probe, frame_delay_us, fog_ramp;
/* stat_tris: lists n/3, fans n-2; strip draws add their list's count themselves (the strip's degenerate joins are not
 * triangles). wire.txt: everything but the immediate draws (HUD, text) as line strips through the same indices */
#define GEDRAWC(c_, p_, v_, n_, i_, b_)                                                                              \
    do {                                                                                                             \
        if (ge_probe_mode != 4 && ge_probe_mode != (c_)) {                                                           \
            ge_mark_kind((c_) == 3 ? 4 : (c_) == 1 ? 3 : 5);                                                         \
            sceGuDrawArray(                                                                                          \
                wireframe_on && (c_) != 3 && (p_) <= GU_TRIANGLE_FAN && (p_) >= GU_TRIANGLES ? GU_LINE_STRIP : (p_), \
                v_, n_, i_, b_);                                                                                     \
            u32 tn_ = (p_) == GU_TRIANGLES ? (n_) / 3 : (p_) == GU_TRIANGLE_FAN ? (n_) - 2 : 0;                      \
            stat_tris += tn_;                                                                                        \
            stat_tris_by_kind[c_] += tn_;                                                                            \
            stat_bytes_by_kind[c_] += (u32)(n_) * ge_fetch_bytes(v_);                                                \
        }                                                                                                            \
    } while (0) /* probe: c_ 1 skinned, 2 static, 3 immediate */
#define GEDRAW(...) GEDRAWC(2, __VA_ARGS__)
/* The callers give the corners (left, top, right, bottom); the SDK's call takes a width and height. With the corners
 * passed on, the characters' shadow was drawn below the screen, into the picture on display (r31c flickered,
 * 2026-12-23). gecycle 6: 1 pixel, no fill (GE split probe); 3: 6 + 7 */
#define sceGuScissor(a_, b_, c_, d_)                                                                               \
    sceGuScissor(a_, b_, (ge_probe_mode == 6 || ge_probe_mode == 3) && ge_probe_fixed ? 1 : (int)(c_) - (int)(a_), \
                 (ge_probe_mode == 6 || ge_probe_mode == 3) && ge_probe_fixed ? 1 : (int)(d_) - (int)(b_))
/* enemyoff.txt (hex), docs/devlog.md: bit0 = no Ganado cap (old path), bit1 = test: kill a Ganado every 5 s */
u32 re4_enemyoff;
int glue_shd_probe; /* shdprobe.txt: shadow.cpp logs the Id 4 (shadow) lights */
/* trans.cpp Render: this room and moment may use the W1 cut */
int re4_w1_on;
/* trans.cpp: the binocular view is on. It looks across the whole village (r101; its sky dome reaches 113 m: a nearer
 * cut dropped half of it), so the W1 cut moves out and the game's own thin fog stays: at 18 m the view was a wall of
 * fog (2026-12-22) */
int re4_look_view;
#define LOOK_FAR 130000.0f
extern int re4_boss_alive; /* game.cpp */
extern int re4_room_sky;   /* scroll.cpp: the room has a sky dome */
#define NO_FAR 1000000.0f
/* trans.cpp / trans_lit.cpp: 1 = all scenery (kindid 2) takes the room ambient only. Never defined until 2026-12-20:
 * link.py stubbed the name as a function and the game read its first instruction word (non-zero), so lit scenery
 * (r100's tree trunks) got no lights and drew black. 0: the game's lights (PS2 baked scenery still skips them) */
int glue_scenelight_ambient;
#define DRAW_NEAREST 18000.0f          /* the draw distance under fog never gets shorter (render_options.inl) */
#define ROOM_FAR 100000.0f             /* no room without a sky is longer */
f32 re4_w1_far = DRAW_NEAREST;         /* the draw distance now, game units = mm */
static f32 draw_distance_fixed;        /* worldoff.txt second number (tests): this distance in every frame */
static f32 fog_fit_far = DRAW_NEAREST; /* gx_pixel_state.inl GXSetFog: the game's fog curve is matched up to here */
/* worldoff.txt (hex): world-render lever items off, bit per item (W0 1, W1 2, W2 4, W3 8; docs/devlog.md) */
u32 re4_worldoff;
u32 re4_r2off =
    0x91; /* r2off.txt (hex): round-2 speedups turned off, bit per item (docs/perf-steps.md round 2; A/B control =
           * ffffffff). Default 0x91: lights cap 4 (1), ChannelCol cache (0x10) and cloth one-sqrt (0x80) measured no
           * gain on the device (leave-one-out: -0.01, -0.02, -0.03 ms), so they stay off */
/* kernoff.txt (hex): kernel-time cuts off, bit per item, set = old path (docs/devlog.md) */
u32 re4_kernoff;
/* baked room colours: this cut's PS2 colour factor / the one baked in (light.cpp setEnv, ps2body PS2_FACTOR; 0 = old
 * data) */
f32 re4_bake_l;
u32 re4_staticoff;       /* staticoff.txt (hex): the code-read items off, bit per item, set = old path (README):
                          * 1 light registers kept between draws (L1), 2 matrix words written inline (M1),
                          * 4 IK pre-pass over the IK chains only (motion.cpp / model.cpp, P1),
                          * 8 no T8 reset between a DXT and a CLUT texture (ge_tex_mode). */
u32 re4_smalloff = 0x69; /* smalloff.txt (hex): small speedups turned off, bit per item, set = old path
                          * (docs/devlog.md). Default 0x69: P1 (+0.16 ms) and P4 (+0.07 ms) measured no gain on the
                          * device, K1 not built: 1 P1 cloth 15 Hz, 2 unused, 4 P2 music on the ME, 8 P4 enemy areas 15
                          * Hz, 0x10 P5 no occl box, 0x20 K1 fibers (off by default), 0x40 P4 area link lookup table */
/* ltabv.txt: light.cpp setModel2 checks its per-frame table against the full scan (log: ltab) */
int glue_ltab_verify;
/* nobake.txt: the game's per-model lights instead of ps2body.bake_cut's */
int glue_baked_off;
/* litfast.txt: lights_select_nat for native lights (device: 0.17 ms a frame SLOWER than the general path, so off) */
static int light_slow = 1;
/* world-space lighting (VIEW = camera, WORLD = model); nolight.txt next to the EBOOT turns it off (A/B) */
static int world_light = 1;
/* GU_VIEW holds the identity (1) or a split model's camera (0) */
static int ge_view_id = 1;
/* ge_set_lights calls / the ones that wrote the GE light registers */
static u32 ge_light_set_calls, ge_light_sends;
/* GE light slots sent as point / spot vs as directional (set_light_bound) */
static u32 ge_point_light_count, ge_directional_light_count;
/* a point light far from the draw's bounding sphere (radius / distance under light_directional_threshold) goes to the
 * GE as a directional light (the direction and the distance falloff at the sphere's centre): a GE point light costs ~60
 * ns per vertex, a directional one next to nothing (port/devtest/gebench, PSP-2000). light_bound_radius < 0: no
 * bound_textures (the next ge_set_lights lights by points). */
static f32 nr_far_scale_pinned; /* farscale.txt (gx/render_options.inl nr_budget_frame) */
/* point only with the light inside the bound_textures (r40b / r307 door: a lamp 0.5 m in front lit all of it as its
 * centre, white frame): 1e9 = every non-spot light directional */
static f32 light_directional_threshold = 1.0f, light_bound_center[3], light_bound_radius = -1.0f;
/* GE skinned entries expanded again for a CPU draw / bytes the compact entries save */
static u32 skin_reload_count, skin_compact_saved_bytes;
/* bone matrices sent / skipped (the GE slot already holds that palette matrix this frame) */
static u32 skin_bones_sent, skin_bones_skipped;
#ifndef GX_SK_PROF
/* 1: the GE skinning timers in the 'prof skin' line (~1500 timer syscalls per frame on the device) */
#define GX_SK_PROF 0
#endif
#if GX_SK_PROF
#define SKIN_TIME(x) x
#else
#define SKIN_TIME(x)
#endif
/* us: whole dl_draw of GE skinned parts / up to the draw / skin_draw / the bone matrices in it */
static u32 skin_draw_us, skin_bones_us;
/* GE skinning (dl_draw): parts drawn, batches (sceGuDrawArray calls), dyn parts that could not (vertex colours / no
 * skin data) */
static u32 skin_batch_count;
/* bytes the GE reads per GEDRAWC kind (vertex per index, no vertex cache, + index), blocks (0), per 120 frames */
static u32 stat_bytes_by_kind[4];
/* bytes one vertex fetch reads: GE vertex size + index size */
static inline u32 ge_fetch_bytes(u32 vt)
{
    static const u8 tcs[4] = {0, 1, 2, 4}, co[8] = {0, 0, 0, 0, 2, 2, 2, 4}, nr[4] = {0, 1, 2, 4}, wt[4] = {0, 1, 2, 4};
    /* GE vertex order: weights, texcoord (x2), colour, normal (x3), position (x3); each aligned to its component size
     */
    u32 cs[5] = {wt[vt >> 9 & 3], tcs[vt & 3], co[vt >> 2 & 7], nr[vt >> 5 & 3], nr[vt >> 7 & 3]};
    u32 cn[5] = {(vt >> 14 & 7) + 1, 2, 1, 3, 3}, off = 0, al = 1;
    for (int i = 0; i < 5; i++) {
        if (cs[i]) {
            off = (off + cs[i] - 1) / cs[i] * cs[i] + cs[i] * cn[i];
            if (cs[i] > al) {
                al = cs[i];
            }
        }
    }
    off = (off + al - 1) / al * al;
    return off + ((vt >> 11 & 3) == 1 ? 1 : (vt >> 11 & 3) == 2 ? 2 : 0);
}
/* triangles per GEDRAWC kind (1 skinned, 2 static, 3 immediate) and mesh blocks (0), per 120 frames */
static u32 stat_tris_by_kind[4];
/* osd_*: OSD tri breakdown (12-06 device OSD 178k vs nr 32k) */ /* triangles sent to the GE (strips: n - 2), for the
                                                                    on-screen stats (osd_draw) */
static u32 stat_tris, osd_me_tri_count, osd_model_tri_count;
/* stat_tex_hashes: texture keys hashed (unstamped TexObj, gx/texture_binding.inl tex_hash); stat_dl_hashes: list keys
 * hashed (unstamped data, gx/model_geometry.inl dl_content_key) */
static u32 stat_draws, stat_frames, stat_culled, stat_dl_misses, stat_dl_loads, stat_dl_hashes, stat_tex_hashes;
static int proj_dirty = 1, vp_dirty = 1;
/* apply_state: this / the last frame had the gameplay letterbox */
static int letterbox_now, letterbox_prev;
/* RE4 Lite: the smallest near plane in gameplay frames (apply_state). One value for all draws: the depth mapping must
 * match */
static f32 near_plane_min = 400.0f;
/* characters nearer than near_plane_min (a cramped camera: Leon's head cut open in r30b / r307). In a frame with one
 * (near_pass_on, decided by the frame before) the world's depth takes 0..NEAR_PASS_DEPTH (same curve, its near clip
 * stays near_plane_min) and NEAR_PASS_DEPTH..65535 is for what lies between the game's near plane and near_plane_min:
 * nr_draw draws a close model a second time (near_pass_drawing) with that projection, MINZ = NEAR_PASS_DEPTH drops its
 * pixels beyond near_plane_min. (One finer depth curve for all, near 100: r307's coplanar wall layers speckled on the
 * device.) nearoff.txt: off */
#define NEAR_PASS_DEPTH 57344
#define NEAR_PASS_ZNEAR 100.0f /* the game's ZNEAR */
static int near_pass_on, near_pass_wanted, near_pass_drawing, near_pass_off = -1;
static u32 stat_near_frames, stat_near_draws;
/* depth range on the GE: 0 full, 1 world 0..NEAR_PASS_DEPTH, 2 the close part */
static int ge_depth_range_mode;
static int model_dirty;
static u32 dl_cache_bytes;
/* texture_binding.inl: palettes read from the sidecars, and those thrown out of the cache but still held for draw lists
 */
static u32 t4_misses;
static int t4_old_count;
/* was 5 MB; the sidecars carry normals now (+33%), the village needs ~6.4 MB. The C heap is a fixed 8 MB block, so this
 * costs no partition memory */
#define DL_CACHE_BUDGET (11u << 20)
static void dl_free_all(void);
static int dl_flush_requested;
static void vram_tex_reset(void);
extern u32 glue_quit_frame;            /* io.c */
extern void re4_exit(const char *why); /* psp_main.c */
/* geometry_residency.inl */
static void geometry_residency_update(void);
static void geometry_residency_forget(int entries);
static void near_cells_forget(void); /* guard_band_clipper.inl */
struct GeometryEntry;
static void geometry_want_skin(struct GeometryEntry *e, int lod);
/* when a draw list last ran: detail level << 6 | frame / 8 */
static inline u8 geometry_stamp(int level) { return (u8)(level << 6 | (stat_frames >> 3 & 63)); }
/* gameDoordemo: the old room's entries would fill the 8 MB C heap; blocks and VRAM textures go too (an address can hold
 * new data) */
void glue_gx_room_change(void)
{
    dl_flush_requested = 1;
    mesh_flush_requested = 1;
    ge_store_room_change();
}
/* the C heap is full (ge_store.c): the draw caches are emptied after a frame, as for a room change. The request
 * stays until then: models without memory are marked bad and do not ask again. When it keeps coming back (one view does
 * not fit) the pause doubles, from 1 s to 1 min: parts stay undrawn instead of everything loading again and again */
#define FLUSH_PAUSE_MIN 30
#define FLUSH_PAUSE_MAX 1800
static int out_of_memory;
void glue_gx_out_of_memory(void) { out_of_memory = 1; }
static void out_of_memory_flush(void)
{
    static u32 last, pause = FLUSH_PAUSE_MIN;
    u32 since = stat_frames - last;
    if (!out_of_memory || since < pause) {
        return;
    }
    pause = since > 4 * pause ? FLUSH_PAUSE_MIN : pause * 2 < FLUSH_PAUSE_MAX ? pause * 2 : FLUSH_PAUSE_MAX;
    last = stat_frames;
    out_of_memory = 0;
    glue_log("gx: C heap full, draw caches (%u KB) emptied\n", dl_cache_bytes >> 10);
    dl_flush_requested = 1;
    mesh_flush_requested = 1;
    ge_store_out_of_memory();
}
/* shadows of what the GE was last sent (apply_state, bind_texture, dl_draw's model matrix): a draw sends only what
 * changed. Invalid (0) at a frame's start and after a list restart. */
static int state_shadow_valid, texture_shadow_valid, model_shadow_valid, texscale_shadow_valid;
static int gx_state_groups;
static u32 gx_state_groups_frame = ~0u;
#ifdef RE4_SCRATCH_CONCAT
static u32 gx_scratch_concat_frame = ~0u;
#endif
static int cull_state_dirty, alpha_state_dirty;
/* apply_state left the alpha test on (nr fragments change it)*/
static int alpha_test_on;
/* GE kicks: in GU_DIRECT mode libpspgu calls sceGeListUpdateStallAddr after every draw (~1000 kernel calls a frame,
 * and in PPSSPP the GE runs inside each). While a frame is built the library's object depth is held above zero (it then
 * skips the call) and the stall address moves every KICK_EVERY draws instead, after a cache write-back of the new
 * commands: the GE still works while the CPU builds the frame. */
extern int gu_object_stack_depth;
extern int ge_list_executed[];
extern struct {
    u32 *start, *current;
    int parent;
} *gu_list;
/* libgu's sceGuGetMemory moves the stall address past its block at once, also while the kicks are held. It let the GE
 * run into unfinished ME sublists, commands still in the cache and vertices not written yet; the next kick then moved
 * the stall BACK behind the GE, which ran on past it (r102 console freeze, gestep trace; the filter and the screen
 * copies call it). Same block and JUMP, no stall update: the next kick releases it. */
void *list_mem(int size)
{
    u32 *p = gu_list->current, *q = p + 2 + ((size + 3) >> 2);
    p[0] = 0x10000000u | (((u32)q >> 8) & 0xF0000u);
    p[1] = 0x08000000u | ((u32)q & 0xFFFFFFu);
    gu_list->current = q;
    return p + 2;
}
#define sceGuGetMemory list_mem
/* sceGuClear for the same reason: libgu's takes its vertices from its own sceGuGetMemory, so every frame's clear let
 * the GE run into list words still in the CPU's cache. It read last frame's instead, mostly the same ones; when the
 * scene changed it took vertices for commands and never came back (r100 after a room jump, PSP, 2026-12-22). */
static void ge_clear(u32 color, u32 depth, int planes)
{
    enum { STRIP = RE4_FB32 ? 32 : 64, STRIPS = (RE4_FB_WIDTH + STRIP - 1) / STRIP }; /* fast clear: page wide */
    struct {
        u32 color;
        u16 x, y, z, pad;
    } *v = list_mem(2 * STRIPS * sizeof *v);
    for (int i = 0; i < 2 * STRIPS; i++) {
        v[i].color = color & 0xFFFFFFu;
        v[i].x = (u16)((i + 1) / 2 * STRIP);
        v[i].y = i & 1 ? RE4_FB_HEIGHT : 0;
        v[i].z = (u16)depth;
        v[i].pad = 0;
    }
    sceGuSendCommandi(0xD3, (planes & 7) << 8 | 1);
    sceGuDrawArray(GU_SPRITES, GU_COLOR_8888 | GU_VERTEX_16BIT | GU_TRANSFORM_2D, 2 * STRIPS, 0, v);
    sceGuSendCommandi(0xD3, 0);
}
/* sceGuEnable/Disable with a constant state: the one GE word inline. libgu's are 1 KB jump-table functions called
 * ~100 times a frame from the render pass (I-cache). Its gu_states bitmask is not kept: nothing here reads it
 * (sceGuGetStatus). Scissor (2) and fragment 2x (21) write more than one word: still libgu. Register numbers decoded
 * from libgu's jump table. */
static const u8 ge_onoff_reg[22] = {0x22, 0x23, 0,    0x24, 0x21, 0x1D, 0x20, 0x1F, 0x1C, 0x1E, 0x17,
                                    0x18, 0x19, 0x1A, 0x1B, 0x25, 0x26, 0x27, 0x28, 0x51, 0x38, 0};
#define GE_ONOFF(s, on, fn)                                            \
    do {                                                               \
        if (__builtin_constant_p(s) && (s) < 22 && ge_onoff_reg[(s)])  \
            *gu_list->current++ = (u32)ge_onoff_reg[(s)] << 24 | (on); \
        else                                                           \
            (fn)(s);                                                   \
    } while (0)
#define sceGuEnable(s) GE_ONOFF(s, 1, sceGuEnable)
#define sceGuDisable(s) GE_ONOFF(s, 0, sceGuDisable)
/* The first draw always kicks. Submission A/Bs can vary the following batches. */
static int kick_every = 6;
/* immtime.txt: the imm: line's us (off by default, ~330 timer syscalls a frame) */
static int imm_timing;
static int gx_view_epoch_mode = 1, gx_light_recip;
static int gx_cpu_baseline;
static u32 gx_perf_combo_frame = ~0u;
static unsigned gx_perf_combo_me = 1;
int glue_scope_profile;
int glue_pose_nonuniform = 1;
u32 glue_pose_nonuniform_checks, glue_pose_nonuniform_bad;
int glue_rot_vfpu = 1;
u32 glue_rot_vfpu_checks, glue_rot_vfpu_bad;
static u32 gx_rot_vfpu_frame = ~0u;
static int gx_rot_vfpu_mode;
static u32 gx_pose_nonuniform_frame = ~0u;
static int gx_pose_nonuniform_mode;
int glue_sat_cache;
int glue_hokan_scale_only;
u32 glue_hokan_skipped;
static int light_per_part; /* lightpart.txt: light selection per part box */
int glue_pose_skip = 1;    // PS2 off-screen pose skip (motion.cpp); noposeskip.txt turns it off
int glue_motion_hermite;   // HermiteInterpolation format-5 compact-key A/B; hermite.txt enables it
u32 glue_pose_skipped, glue_pose_full, glue_pose_stale_drawn, glue_pose_late;
int glue_hokan_verify;
int glue_pose_fused;
u32 glue_pose_fused_frame, glue_pose_fused_count;
u32 glue_hokan_hash = 2166136261u, glue_hokan_poses;
static int kick_hold, kick_draw_count;
static u32 *kick_last_position;
/* per-frame vertices (immediate draws, skinned parts): a pool per GE list instead of sceGuGetMemory (which kicks the
 * GE in GU_DIRECT mode); written back from the cache at each kick, before the GE may read them */
#define VPOOL (384 * 1024)
static u8 __attribute__((aligned(64))) vpool[2][VPOOL];
/* vpool_peak: largest CPU use per 120 frames (VP_CAP = VPOOL - ME_ARENA) */
static u32 vpool_used, vpool_written_back, vpool_peak;
#define VP_CAP (VPOOL - ME_ARENA) /* the tail of each pool is the ME's output arena (me.h) */

/* A textured rectangle, u0 v0 u1 v1 onto x0 y0 x1 y1, in upright strips. The GE's texture cache holds 64 x 64 texels of
 * 16 bits (64 x 32 of 32): one sprite across a wider picture that is not swizzled misses it in every row (16 GE cycles
 * a pixel, PSP) */
#define STRIP_TEXELS 32
static void textured_strips(f32 u0, f32 v0, f32 u1, f32 v1, f32 x0, f32 y0, f32 x1, f32 y1)
{
    struct F {
        f32 u, v, x, y, z;
    };
    int n = (int)((u1 - u0) / STRIP_TEXELS) + 1;
    n = n > (int)(x1 - x0) ? (int)(x1 - x0) : n;
    n = n < 1 ? 1 : n;
    struct F *q = sceGuGetMemory(2 * n * (int)sizeof *q);
    f32 a = x0, scale = (u1 - u0) / (x1 - x0);
    for (int i = 0; i < n; i++) {
        f32 b = i + 1 < n ? x0 + (f32)(int)((x1 - x0) * (f32)(i + 1) / (f32)n) : x1; /* on whole pixels */
        q[2 * i] = (struct F){u0 + (a - x0) * scale, v0, a, y0, 0.0f};
        q[2 * i + 1] = (struct F){u0 + (b - x0) * scale, v1, b, y1, 0.0f};
        a = b;
    }
    sceGuDrawArray(GU_SPRITES, GU_TEXTURE_32BITF | GU_VERTEX_32BITF | GU_TRANSFORM_2D, 2 * n, 0, q);
}
