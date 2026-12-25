/* occl_box.h: is a box hidden by the depth map, line of sight by line of sight? No PSP code: checked on the Mac by
 * port/tools/debug/occl_box_test.py.
 *
 * The nearest corner of a box is no measure for all of it: a big scenery cell with one corner beside the camera and the
 * rest behind a wall counted as in front of the wall (r101 house, 2026-12-22: a third of the drawn scenery). Along a
 * line of sight the box starts where the last of its front planes is crossed and ends at the first back plane, and 1 /
 * depth of a plane is linear over the picture. So one map texel needs a few additions, and its worst case is centre +
 * slack. Texels are looked at in blocks of 2 x 2, from coarse to fine: the VFPU does a block at once. `simd` 0 = the
 * same in plain C (Mac check, and occl_box_selfcheck compares the two on the PSP). */
typedef struct {
    float a[4], b[4], c[4],
        s[4]; /* per axis: 1 / depth of the plane at distance 1 = a * px + b * py + c; s = |a| + |b| */
    const unsigned char *level[5]; /* 0: full map w x h, then max of 2 x 2 each */
    const float *inv;              /* [256]: 1 / (the depth past which a box is behind a texel of this value); 255: 0 */
    int w, h;
} __attribute__((aligned(16))) OcclView;
typedef struct {
    /* m: 1 / the plane's distance (0: no plane); k: added (+-1e30 for "no plane"). [0] front, [1] [2] back planes */
    float m[3][4], k[3][4];
    const OcclView *v;
    int i0, i1, j0, j1;
} __attribute__((aligned(16))) OcclBox;

/* r: view rotation; tx, ty: tangents of the half angles */
static void occl_view_set(OcclView *v, const float r[3][3], float tx, float ty)
{
    float sx = tx * 2.0f / v->w, sy = ty * 2.0f / v->h;
    for (int i = 0; i < 3; i++) {
        v->a[i] = r[0][i] * sx;
        v->b[i] = -r[1][i] * sy;
        v->c[i] = r[1][i] * ty - r[0][i] * tx - r[2][i];
        v->s[i] = (v->a[i] < 0.0f ? -v->a[i] : v->a[i]) + (v->b[i] < 0.0f ? -v->b[i] : v->b[i]);
    }
    v->a[3] = v->b[3] = v->c[3] = v->s[3] = 0.0f;
}

/* the 2 x 2 texels at (i, j) of level l: bit n = texel (i + (n & 1), j + (n >> 1)) is open */
static inline __attribute__((always_inline)) int occl_block(const OcclBox *q, int l, int i, int j, int simd)
{
    const OcclView *v = q->v;
    int xe = q->i1 >> l, ye = q->j1 >> l, in = 15;
    if (i < q->i0 >> l) {
        in &= 10;
    }
    if (i + 1 > xe) {
        in &= 5;
    }
    if (j < q->j0 >> l) {
        in &= 12;
    }
    if (j + 1 > ye) {
        in &= 3;
    }
    if (!in) {
        return 0;
    }
    const unsigned char *t = v->level[l] + j * (v->w >> l) + i;
    int dx = in & 10 ? 1 : 0, dy = in & 12 ? v->w >> l : 0; /* never read past the level */
    const float *w0 = &v->inv[t[0]], *w1 = &v->inv[t[dx]], *w2 = &v->inv[t[dy]], *w3 = &v->inv[t[dx + dy]];
    float size = (float)(1 << l), half = size * 0.5f, x = (float)(i << l) + half, y = (float)(j << l) + half;
#ifdef __psp__
    if (simd) {
        int hid, miss;
        __asm__ volatile("mtv %1, S400\n mtv %2, S401\n vone.s S402\n mtv %3, S403\n mtv %4, S410\n"
                         "vtfm4.q C000, E500, C400\n" /* the front planes at the first texel, nearest within it */
                         "vscl.q C100, C500, S410\n"
                         "vscl.q C110, C510, S410\n"
                         "vadd.q C010, C000, C100\n" /* ... at its three neighbours */
                         "vadd.q C020, C000, C110\n"
                         "vadd.q C030, C010, C110\n"
                         "vmin.q C200, R000, R001\n"
                         "lv.s S210, 0(%5)\n lv.s S211, 0(%6)\n lv.s S212, 0(%7)\n lv.s S213, 0(%8)\n"
                         "vmin.q C200, C200, R002\n"
                         "vcmp.q LE, C200, C210\n"
                         "vnop\n vnop\n mfvc %0, $131\n"
                         : "=r"(hid)
                         : "r"(x), "r"(y), "r"(half), "r"(size), "r"(w0), "r"(w1), "r"(w2), "r"(w3)
                         : "memory");
        in &= ~hid;
        if (!in) {
            return 0;
        }
        __asm__ volatile("vneg.s S403, S403\n"
                         "vtfm4.q C000, E600, C400\n vscl.q C100, C600, S410\n vscl.q C110, C610, S410\n"
                         "vadd.q C010, C000, C100\n vadd.q C020, C000, C110\n vadd.q C030, C010, C110\n"
                         "vmax.q C220, R000, R001\n vmax.q C220, C220, R002\n"
                         "vtfm4.q C000, E700, C400\n vscl.q C100, C700, S410\n vscl.q C110, C710, S410\n"
                         "vadd.q C010, C000, C100\n vadd.q C020, C000, C110\n vadd.q C030, C010, C110\n"
                         "vmax.q C220, C220, R000\n vmax.q C220, C220, R001\n vmax.q C220, C220, R002\n"
                         "vcmp.q GT, C220, C200\n"
                         "vnop\n vnop\n mfvc %0, $131\n"
                         : "=r"(miss)
                         :
                         : "memory");
        return in & ~miss;
    }
#endif
    (void)simd;
    const float *wall[4] = {w0, w1, w2, w3};
    for (int n = 0; n < 4; n++) {
        float px = x + (n & 1 ? size : 0.0f), py = y + (n >> 1 ? size : 0.0f), near = 2e30f, far = -2e30f;
        for (int p = 0; p < 3; p++) {
            for (int a = 0; a < 3; a++) {
                float m = q->m[p][a], z = (v->a[a] * px + v->b[a] * py + v->c[a]) * m + q->k[p][a],
                      sl = v->s[a] * (m < 0.0f ? -m : m) * half;
                if (!p) {
                    near = z + sl < near ? z + sl : near;
                } else {
                    far = z - sl > far ? z - sl : far;
                }
            }
        }
        if (near <= *wall[n] || far > near) { /* the wall comes first, or no line of sight here meets the box */
            in &= ~(1 << n);
        }
    }
    return in;
}
#define OCCL_WALK(name, simd)                                                               \
    static int name(const OcclBox *q, int l, int i, int j)                                  \
    {                                                                                       \
        int open = occl_block(q, l, i, j, simd);                                            \
        if (!open || !l) {                                                                  \
            return open;                                                                    \
        }                                                                                   \
        for (int n = 0; n < 4; n++) {                                                       \
            if ((open >> n & 1) && name(q, l - 1, 2 * (i + (n & 1)), 2 * (j + (n >> 1)))) { \
                return 1;                                                                   \
            }                                                                               \
        }                                                                                   \
        return 0;                                                                           \
    }
OCCL_WALK(occl_walk_c, 0)
#ifdef __psp__
OCCL_WALK(occl_walk_vfpu, 1)
#endif

/* lo, hi: the box relative to the eye. i0..j1: the pixels it can touch. 1 = every line of sight is blocked */
static int occl_box_hidden(const OcclView *v, const float lo[3], const float hi[3], int i0, int i1, int j0, int j1,
                           int simd)
{
    OcclBox q;
    int fronts = 0;
    q.v = v;
    q.i0 = i0;
    q.i1 = i1;
    q.j0 = j0;
    q.j1 = j1;
    for (int a = 0; a < 3; a++) {
        float l = lo[a], h = hi[a];
        q.k[0][a] = q.k[1][a] = q.k[2][a] = 0.0f;
        if (l > 1.0f || h < -1.0f) { /* one side faces the eye, the other is the back */
            int f = l > 1.0f;
            fronts++;
            q.m[0][a] = 1.0f / (f ? l : h);
            q.m[1][a] = q.m[2][a] = 1.0f / (f ? h : l);
        } else { /* the eye is between the two: both are back planes; one the eye lies on is left out (the box counts as
                    longer) */
            q.m[0][a] = 0.0f;
            q.k[0][a] = 1e30f;
            q.m[1][a] = l < -1.0f ? 1.0f / l : 0.0f;
            q.k[1][a] = l < -1.0f ? 0.0f : -1e30f;
            q.m[2][a] = h > 1.0f ? 1.0f / h : 0.0f;
            q.k[2][a] = h > 1.0f ? 0.0f : -1e30f;
        }
    }
    if (!fronts) {
        return 0; /* the eye is inside */
    }
#ifdef __psp__
    if (simd) {
        for (int p = 0; p < 3; p++) {
            q.m[p][3] = q.k[p][3] = 0.0f;
        }
        __asm__ volatile("lv.q C000, 0(%0)\n lv.q C010, 16(%0)\n lv.q C020, 32(%0)\n lv.q C030, 48(%0)\n"
                         "lv.q C100, 0(%1)\n lv.q C110, 16(%1)\n lv.q C120, 32(%1)\n"
                         "lv.q C200, 48(%1)\n lv.q C210, 64(%1)\n lv.q C220, 80(%1)\n"
#define OCCL_SET(M, m, k)                                                                                     \
    "vmul.q C" M "00, C000, " m "\n vmul.q C" M "10, C010, " m "\n vmul.q C" M "20, C020, " m "\n vadd.q C" M \
    "20, C" M "20, " k "\n"                                                                                   \
    "vabs.q C300, " m "\n vmul.q C" M "30, C030, C300\n"
                         OCCL_SET("5", "C100", "C200") OCCL_SET("6", "C110", "C210") OCCL_SET("7", "C120", "C220")
                         :
                         : "r"(v), "r"(&q)
                         : "memory");
    }
#endif
    /* the finest level where one block covers the rectangle; the coarsest has 8 x 4 texels */
    int l = 0;
    while (l < 4 && ((i1 >> l) - (i0 >> l) > 1 || (j1 >> l) - (j0 >> l) > 1)) {
        l++;
    }
    for (int j = j0 >> l; j <= j1 >> l; j += 2) {
        for (int i = i0 >> l; i <= i1 >> l; i += 2) {
#ifdef __psp__
            if (simd ? occl_walk_vfpu(&q, l, i, j) : occl_walk_c(&q, l, i, j)) {
#else
            if (occl_walk_c(&q, l, i, j)) {
#endif
                return 0;
            }
        }
    }
    return 1;
}
