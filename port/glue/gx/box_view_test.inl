/* box_view_test.inl: the boxes of one model against the view volume, on the VFPU. Part of gx.c. */
/* One test answers what the model, its parts and the cells of its large parts need: is the box on the screen, how near
 * and how far is it, does it reach out of the area the GE can draw (guard_band_clipper.inl). r101's village tests 850
 * part boxes a frame, 780 of them out of view. A box is six s16 (min x y z, max x y z) in the model's own units. */

/* the GE drops a triangle with a vertex outside +-2048 pixels around the screen centre: 8 x 240 = 1920, 10.5 x 181 =
 * 1900. Not 136: in gameplay the letterbox's band fills the screen, so half of the game's 4:3 picture is 181 pixels
 * high (ge_state.inl) */
#define GUARD_BAND_X 8.0f
#define GUARD_BAND_Y 10.5f

typedef struct {
    f32 edge;         /* below 0: outside the screen (distance of the box's innermost corner to the worst side plane) */
    f32 nearest;      /* view z of the nearest corner (negative in front of the camera) */
    f32 farthest;     /* and of the farthest */
    f32 guard;        /* below 0: a corner lies outside the area the GE can draw */
    u32 part, pad[3]; /* box_view_visible: whose box */
} __attribute__((aligned(16))) BoxView;

typedef struct {
    /* planes (x, y, z, constant) for the sum and the difference of a box's corners: x y z hold half the model's scale
     */
    f32 side[4][4], side_abs[4][4], guard[4][4], guard_abs[4][4], depth[4], depth_abs[4];
    /* for the clipper, in the model's scaled units: the guard band's side planes, and the screen's with a 2 % margin */
    f32 clip_guard[4][4], clip_side[4][4];
    f32 near_clip; /* the distance of the near plane the GE clips at */
} __attribute__((aligned(16))) ViewPlanes;

/* the planes of the model being culled or drawn */
static ViewPlanes view_planes;

static f32 near_clip_distance(void)
{
    f32 n = proj[2][3] / (proj[2][2] - 1.0f), f = proj[2][3] / proj[2][2];
    if ((letterbox_now || letterbox_prev) && n > 0.0f && n < near_plane_min && f > near_plane_min * 2) {
        n = near_pass_drawing ? NEAR_PASS_ZNEAR : near_plane_min;
    }
    return n;
}

/* view_planes from the current position matrix and projection (perspective); k: the model's scale */
static void view_planes_set(f32 k)
{
    ViewPlanes *out = &view_planes;
    const f32(*m)[4] = position_matrices[current_position_matrix];
    f32 c[8] __attribute__((aligned(16))) = {proj[0][0], proj[0][2],          proj[1][1],          proj[1][2],
                                             0.5f * k,   GUARD_BAND_X - 1.0f, GUARD_BAND_Y - 1.0f, 0.02f};
    __asm__ volatile(
        "lv.q C700, 0(%1)\n lv.q C710, 16(%1)\n lv.q C720, 32(%1)\n"
        "lv.q C600, 0(%2)\n lv.q C610, 16(%2)\n"
        "vscl.q C700, C700, S600\n vscl.q C710, C710, S602\n"
        "vscl.q C620, C720, S601\n vscl.q C630, C720, S603\n"
        "vadd.q C700, C700, C620\n vadd.q C710, C710, C630\n"              /* clip x and y; -clip w is the depth row */
        "vsub.q C000, C700, C720\n vsub.q C010, C700[-x,-y,-z,-w], C720\n" /* w + x, w - x, w + y, w - y */
        "vsub.q C020, C710, C720\n vsub.q C030, C710[-x,-y,-z,-w], C720\n"
        "vscl.q C620, C720, S611\n vscl.q C630, C720, S612\n"
        "vsub.q C200, C000, C620\n vsub.q C210, C010, C620\n"
        "vsub.q C220, C020, C630\n vsub.q C230, C030, C630\n"
        "sv.q C200, 0(%4)\n sv.q C210, 16(%4)\n sv.q C220, 32(%4)\n sv.q C230, 48(%4)\n"
        "vscl.q C730, C720, S613\n"
        "vsub.q C100, C000, C730\n vsub.q C110, C010, C730\n"
        "vsub.q C120, C020, C730\n vsub.q C130, C030, C730\n"
        "sv.q C100, 64(%4)\n sv.q C110, 80(%4)\n sv.q C120, 96(%4)\n sv.q C130, 112(%4)\n"
        "vmov.s S620, S610\n vmov.s S621, S610\n vmov.s S622, S610\n vone.s S623\n"
        "vmul.q C000, C000, C620\n vmul.q C010, C010, C620\n vmul.q C020, C020, C620\n vmul.q C030, C030, C620\n"
        "vmul.q C200, C200, C620\n vmul.q C210, C210, C620\n vmul.q C220, C220, C620\n vmul.q C230, C230, C620\n"
        "vmul.q C500, C720, C620\n"
        "sv.q C000, 0(%3)\n sv.q C010, 16(%3)\n sv.q C020, 32(%3)\n sv.q C030, 48(%3)\n"
        "sv.q C200, 128(%3)\n sv.q C210, 144(%3)\n sv.q C220, 160(%3)\n sv.q C230, 176(%3)\n"
        "sv.q C500, 256(%3)\n"
        "vabs.q C000, C000\n vabs.q C010, C010\n vabs.q C020, C020\n vabs.q C030, C030\n"
        "vabs.q C200, C200\n vabs.q C210, C210\n vabs.q C220, C220\n vabs.q C230, C230\n"
        "vabs.q C500, C500\n"
        "sv.q C000, 64(%3)\n sv.q C010, 80(%3)\n sv.q C020, 96(%3)\n sv.q C030, 112(%3)\n"
        "sv.q C200, 192(%3)\n sv.q C210, 208(%3)\n sv.q C220, 224(%3)\n sv.q C230, 240(%3)\n"
        "sv.q C500, 272(%3)\n"
        : "=m"(*out)
        : "r"(m), "r"(c), "r"(out), "r"(out->clip_guard), "m"(*(const f32(*)[3][4])m), "m"(c));
    out->near_clip = near_clip_distance();
}

/* tests load the planes in runs: what is drawn between two runs may use the VFPU */
#define BOX_RUN 16
#define VIEW_PLANES_LOAD                                                                                   \
    __asm__ volatile("lv.q C000, 0(%0)\n lv.q C010, 16(%0)\n lv.q C020, 32(%0)\n lv.q C030, 48(%0)\n"      \
                     "lv.q C100, 64(%0)\n lv.q C110, 80(%0)\n lv.q C120, 96(%0)\n lv.q C130, 112(%0)\n"    \
                     "lv.q C200, 128(%0)\n lv.q C210, 144(%0)\n lv.q C220, 160(%0)\n lv.q C230, 176(%0)\n" \
                     "lv.q C400, 192(%0)\n lv.q C410, 208(%0)\n lv.q C420, 224(%0)\n lv.q C430, 240(%0)\n" \
                     "lv.q C500, 256(%0)\n lv.q C510, 272(%0)\n"                                           \
                     :                                                                                     \
                     : "r"(&view_planes), "m"(view_planes))
/* the box in S300..S302 (six s16) against them: its middle and its half size, plane by plane */
#define BOX_VIEW_TEST(out)                                                             \
    "vs2i.p C310, C300\n vs2i.p C320, C302\n"                                          \
    "vi2f.q C310, C310, 16\n vi2f.q C320, C320, 16\n" /* min x y z, max x | max y z */ \
    "vmov.s S330, S313\n vmov.s S331, S320\n vmov.s S332, S321\n"                      \
    "vadd.t C300, C330, C310\n vsub.t C320, C330, C310\n vone.s S303\n vzero.s S323\n" \
    "vtfm4.q C600, M000, C300\n vtfm4.q C610, M100, C320\n"                            \
    "vtfm4.q C620, M200, C300\n vtfm4.q C630, M400, C320\n"                            \
    "vdot.q S700, C500, C300\n vdot.q S701, C510, C320\n"                              \
    "vadd.q C600, C600, C610\n vsub.q C620, C620, C630\n"                              \
    "vmin.p C600, C600, C602\n vmin.p C620, C620, C622\n"                              \
    "vmin.s S710, S600, S601\n vmin.s S713, S620, S621\n"                              \
    "vadd.s S711, S700, S701\n vsub.s S712, S700, S701\n"                              \
    "sv.q C710, 0(" out ")\n"

/* The next parts in view, at most BOX_RUN: from place *q in draw order to `end`. A part out of view costs this loop and
 * nothing else. The slack covers the VFPU's rounding. */
static u32 box_view_visible(const NrMesh *m, u32 *q, u32 end, BoxView *out)
{
    f32 limits[4] __attribute__((aligned(16))) = {0.5f, dl_far + 0.01f, -0.99f, 0.0f};
    const struct NrPBox *box = m->pbox + *q, *last = m->pbox + end;
    u32 n = 0;
    VIEW_PLANES_LOAD;
    __asm__ volatile("lv.q C520, 0(%0)\n" : : "r"(limits), "m"(limits));
    for (; box < last && n < BOX_RUN; box++) {
        s32 inside; /* negative: the worst of edge, nearest and farthest is past its limit */
        __asm__ volatile("lv.q C300, 0(%2)\n" BOX_VIEW_TEST(
                             "%3") "vadd.t C720, C520, C710[x,y,-z]\n"
                                   "vmin.s S720, S720, S721\n vmin.s S720, S720, S722\n mfv %0, S720\n"
                         : "=r"(inside), "=m"(out[n])
                         : "r"(box), "r"(&out[n]), "m"(*box));
        out[n].part = box->part;
        n += inside >= 0;
    }
    *q = (u32)(box - m->pbox);
    return n;
}
/* n boxes, `stride` bytes apart, on 4-byte addresses */
static void box_view_boxes(const void *boxes, u32 stride, u32 n, BoxView *out)
{
    const u8 *box = boxes;
    VIEW_PLANES_LOAD;
    for (u32 j = 0; j < n; j++, box += stride) {
        __asm__ volatile("lv.s S300, 0(%1)\n lv.s S301, 4(%1)\n lv.s S302, 8(%1)\n" BOX_VIEW_TEST("%2")
                         : "=m"(out[j])
                         : "r"(box), "r"(&out[j]), "m"(*(const s16(*)[6])box));
    }
}

/* small: the shorter draw distance of small objects. The slack covers the VFPU's rounding */
static inline int box_out_of_view(const BoxView *box, int small)
{
    return box->edge < -0.5f || box->farthest > -0.99f || -box->nearest > (small ? dl_far_prop : dl_far) + 0.01f;
}
/* the GE cannot draw all of it: clipped, or its triangles are lost */
static inline int box_needs_clip(const BoxView *box)
{
    return box->guard < 0.0f || -box->nearest < view_planes.near_clip;
}
