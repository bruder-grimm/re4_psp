/* model_culling.inl: which model parts are in view: boxes against the view volume, clipping decision. Part of gx.c. */
/* frustum + distance test of a static part's box (view space through the GX position matrix, the GX projection):
 * 1 = all eight corners outside one plane. The GE clips only at the near plane and drops a triangle with a vertex
 * outside its 4096-pixel window, so parts out of view are not sent at all. */
f32 glue_dl_far = 60000.0f;
f32 glue_scenery_far;      /* sceneryfar.txt: render-only kindid 2 cap; zero disables */
#define dl_far glue_dl_far /* draw distance (game units, view depth) */
f32 glue_dl_far_prop = 45000.0f;
/* RE4 Lite: shorter for parts under 12000 units (trees, rocks, props) */
#define dl_far_prop glue_dl_far_prop
static f32 dl_lod2_dist = 20000.0f;            /* past this view depth rigid parts draw their far2 stream */
/* was 14000 (60 fps goal: fewer triangles) */ /* RE4 Lite: past this view depth (nearest box corner) big static parts
                                                  use idx_lod */
static f32 dl_lod_dist = 8000.0f;
/* 1 = the box is out of view. depth: view depth of its nearest corner. Rigid models: box_view_test.inl */
static int box_test(const f32 lo[3], const f32 hi[3], int small, f32 *depth)
{
    const f32(*m)[4] = position_matrices[current_position_matrix];
    f32 middle[3], half[3], z = m[2][3], z_half = 0.0f;
    for (int a = 0; a < 3; a++) {
        middle[a] = (lo[a] + hi[a]) * 0.5f;
        half[a] = (hi[a] - lo[a]) * 0.5f;
        z += m[2][a] * middle[a];
        z_half += fabsf(m[2][a]) * half[a];
    }
    *depth = -(z + z_half);
    if (projection_type != 0 || (gx_dbg & 0x400)) {
        return 0;
    }
    if (z - z_half > -1.0f + 0.01f || *depth > (small ? dl_far_prop : dl_far) + 0.01f) {
        return 1;
    }
    for (int p = 0; p < 4; p++) {
        int axis = p / 2;
        f32 sign = (p & 1) ? -1.0f : 1.0f;
        f32 a = sign * proj[axis][axis], b = sign * proj[axis][2] - 1.0f;
        f32 d = a * m[axis][3] + b * m[2][3], r = 0.0f;
        for (int k = 0; k < 3; k++) {
            f32 n = a * m[axis][k] + b * m[2][k];
            d += n * middle[k];
            r += fabsf(n) * half[k];
        }
        if (d + r < -0.01f - (fabsf(d) + r) * 0.000001f) {
            return 1;
        }
    }
    return 0;
}

static inline int clip_on(void);
static inline int clip_on_box(const GeometryEntry *e);
static inline int clip_near_ok(void);

/* Guard-band clip (RE4 Lite, r101 ground holes). The GE clips only at the near plane and drops a whole triangle whose
 * vertex lands outside its 4096-pixel window, so a big ground triangle under or beside the camera vanishes (flat fog
 * grey showing through). Offline splitting (gemodel.py SPLIT) fixes the small triangles; a part that would grow over 3x
 * stays whole, and the triangles of such parts with an edge over CLIP_EDGE (view units: 4.7 x the 400 near plane of
 * gameplay frames; shorter edges cannot be dropped) are listed once per part (part_big). Every frame those few are
 * tested against the pyramid |ndc x| <= 0.9 x window, |ndc y| <= 0.9 x window; one with a vertex outside is clipped
 * against its four side planes (homogeneous, so triangles behind the camera go too) and drawn from a pool vertex list.
 * A triangle inside the pyramid stays inside after the GE's own near clip (convex). Only gameplay frames (near plane
 * 400) clip. gxdbg 0x40000 turns it off. */
#define CLIP_EDGE 1800.0f
#define CLIP_MAXNEW 8192
#define CLIP_GRP4 16 /* coarse group: 4 groups */
/* long triangles per group sphere (spatially sorted, part_big) */
#define CLIP_GRP 4
/* the guard band only matters when an edge of CLIP_EDGE view units can cover more than the GE's 4096-pixel window
 * (+-2048: 1808 px of the edge's length leaves room for its position): CLIP_EDGE x fx / near, fx = proj[0][0] x 240
 * half-screen pixels. A normal view stays below (the offline split at SPLIT = CLIP_EDGE already keeps the edges short);
 * aim zoom / the scope go above. */
static inline int clip_near_ok(void)
{
    f32 zn = proj[2][3] / (proj[2][2] - 1.0f);
    if (zn < near_plane_min) {
        zn = near_plane_min;
    }
    return CLIP_EDGE * proj[0][0] * 240.0f / zn > 1808.0f;
}
static inline int clip_on(void)
{
    return !(gx_dbg & 0x40000) && projection_type == 0 && (letterbox_now || letterbox_prev);
}
/* the clipper for this part: always for a part the offline split left whole (flag 0x20), else only when an edge can
 * reach the window */
static inline int clip_on_box(const GeometryEntry *e) { return clip_on() && ((e->h->flags & 0x20) || clip_near_ok()); }

/* GE lighting (RE4 Lite: the 4 strongest game lights per draw). The GE lights in "world" space, which here is the GX
 * camera space (GU_VIEW is the identity, GU_MODEL the GX position matrix), the space the game's light positions are in.
 * GX light = colour x a0 x spot(a1, a2) / (k0 + k1 d + k2 d^2) x N.L; the GE has no brightness factor, so a0 is folded
 * into the attenuation constants. gxdbg 0x20 goes back to the colour-only estimate. */
/* ex: its share of the ambient when it is not one of the four (colour x falloff at the part x 0.5 for the average N.L)
 */   /* att: the distance attenuation at the part's centre (0..1), for the one-colour estimate of rigid parts */
typedef struct {
    f32 pos[3], dir[3], c, l, q, cut;
    u32 col;
    u8 spot, slot;
    f32 att, ex[3];
    f32 over; /* >= 1: the strength col has no room for (Leon's light in r504: 1.64); clamped after the cut's factor, as
                 the PS2: clamped before, coloured lights went white */
} GeLight;
