/* model_lights.inl: picks and sets the GE lights of a model. Part of gx.c. */
static GeLight selected_lights[4], ge_active_lights[4];
static u32 ge_ambient, ge_diffuse = 0xFFFFFFFFu;

/* the lights beyond the GE's four, folded into the ambient (0..255 per channel) */
static f32 selected_extra_ambient[3];
static u32 selected_light_mask;
static int selected_light_split;
static __attribute__((noinline)) int lights_select_new(f32 bx, f32 by, f32 bz, u32 mask, int split);
static inline int lights_select_at(f32 bx, f32 by, f32 bz)
{
    u32 mask = channel_light_mask[0] & 0xFF;
    if (!mask) {
        return 0;
    }
    /* up to 4 lights: all of them, the same for every part until the game loads a slot (it does per model) */
    int split = split_now();
    /* once per model as on PS2 (LightSetModel picks by distance to the model): the selection made for the model's
     * first part stays until the next model loads its lights. lightpart.txt: the old per-part-box selection with more
     * than 4 lights */
    if (selected_light_count >= 0 && mask == selected_light_mask && selected_light_split == split &&
        (!light_per_part || __builtin_popcount(mask) <= 4)) {
        return selected_light_count;
    }
    return lights_select_new(bx, by, bz, mask, split);
}
/* the common case (native world-space lights, split view) in a short loop: fnprof dev_fn4 showed lights_select_new
 * at 3700 cycles a call, 63 % memory stall, 28 I-cache misses a call (66 calls a frame). Scores first, a stable index
 * sort, then only the four kept lights are written. Same selection as the general path below (litslow.txt: that path
 * always). */
static __attribute__((noinline)) int lights_select_nat(f32 cx, f32 cy, f32 cz, u32 mask)
{
    f32 sc[8], br_[8], den_[8], cr_[8];
    u8 id[8];
    int m = 0;
    for (int i = 0; i < 8; i++) {
        if (!(mask & (1u << i))) {
            continue;
        }
        const NatLight *L = &native_lights[i];
        const f32 *a = L->a, *kk = L->k;
        f32 br = a[0], cr = 0.0f;
        if (a[1] != 0.0f || a[2] != 0.0f) {
            if (a[1] > 0.0f && a[2] == 0.0f && -a[0] / a[1] > 0.0f && -a[0] / a[1] < 1.0f) {
                cr = -a[0] / a[1];
                br = 1.0f;
            } else {
                br = a[0] + a[1] + a[2];
            }
        }
        f32 lum = (f32)(light_col[i].r + light_col[i].g + light_col[i].b);
        if (br <= 0.001f || lum <= 0.0f || !(br == br)) {
            continue;
        }
        f32 den = kk[0];
        if (kk[1] != 0.0f || kk[2] != 0.0f) {
            f32 dx = L->pos[0] - cx, dy = L->pos[1] - cy, dz = L->pos[2] - cz,
                dist = sqrtf(dx * dx + dy * dy + dz * dz);
            den += kk[1] * dist + kk[2] * dist * dist;
        }
        if (den <= 1e-6f) {
            den = 1e-6f;
        }
        f32 score = lum * br / den;
        /* stable: after the equal scores, as the general path inserts */
        int at = m;
        while (at > 0 && sc[at - 1] < score) {
            sc[at] = sc[at - 1];
            id[at] = id[at - 1];
            br_[at] = br_[at - 1];
            den_[at] = den_[at - 1];
            cr_[at] = cr_[at - 1];
            at--;
        }
        sc[at] = score;
        id[at] = (u8)i;
        br_[at] = br;
        den_[at] = den;
        cr_[at] = cr;
        m++;
    }
    int n = m < 4 ? m : 4;
    for (int j = 0; j < m; j++) {
        const NatLight *L = &native_lights[id[j]];
        const GXColor *c = &light_col[id[j]];
        f32 k0 = L->k[0] > 1e-6f ? L->k[0] : 1e-6f;
        f32 strength = br_[j] / k0, att = den_[j] > k0 ? k0 / den_[j] : 1.0f, se = strength * att * 0.5f;
        if (j >= 4) {
            selected_extra_ambient[0] += c->r * se;
            selected_extra_ambient[1] += c->g * se;
            selected_extra_ambient[2] += c->b * se;
            continue;
        }
        GeLight *g = &selected_lights[j];
        memcpy(g->pos, L->pos, sizeof g->pos);
        memcpy(g->dir, L->dir, sizeof g->dir);
        g->cut = cr_[j];
        g->c = 1.0f;
        g->l = L->k[1] / k0;
        g->q = L->k[2] / k0;
        f32 in = strength < 1.0f ? strength : 1.0f;
        g->over = strength < 1.0f ? 1.0f : strength;
        g->col = rgba((u32)(c->r * in), (u32)(c->g * in), (u32)(c->b * in), 255);
        g->spot = cr_[j] != 0.0f;
        g->att = att;
        g->ex[0] = c->r * se;
        g->ex[1] = c->g * se;
        g->ex[2] = c->b * se;
    }
    return selected_light_count = n;
}
/* a 32-entry per-model cache of this selection (key: mask, centre, the lights) measured 0.75 ms a frame SLOWER on the
 * device (marker A/B dev_bxc/bxl_1127: key copies and compares miss the D-cache), removed */

static __attribute__((noinline)) int lights_select_new(f32 bx, f32 by, f32 bz, u32 mask, int split)
{
    selected_light_mask = mask;
    selected_light_split = split;
    light_select_epoch++;
    selected_extra_ambient[0] = selected_extra_ambient[1] = selected_extra_ambient[2] = 0.0f;
    if (native_lights_on && split && !light_slow) {
        return lights_select_nat(
            model_matrix[0][0] * bx + model_matrix[0][1] * by + model_matrix[0][2] * bz + model_matrix[0][3],
            model_matrix[1][0] * bx + model_matrix[1][1] * by + model_matrix[1][2] * bz + model_matrix[1][3],
            model_matrix[2][0] * bx + model_matrix[2][1] * by + model_matrix[2][2] * bz + model_matrix[2][3], mask);
    }
    f32(*m)[4] = position_matrices[current_position_matrix];
    if (native_lights_on && split) {
        m = model_matrix; /* native lights are in world space */
    }
    f32 cx = m[0][0] * bx + m[0][1] * by + m[0][2] * bz + m[0][3],
        cy = m[1][0] * bx + m[1][1] * by + m[1][2] * bz + m[1][3],
        cz = m[2][0] * bx + m[2][1] * by + m[2][2] * bz + m[2][3];
    f32 sc[4] = {0, 0, 0, 0};
    const int sort_lights = (mask & (mask - 1)) != 0;
    int n = 0;
    for (int i = 0; i < 8; i++) {
        if (!(mask & (1u << i))) {
            continue;
        }
        const GXColor *c = &light_col[i];
        const f32 *a = (const f32 *)(light_obj[i] + LO_A), *kk = (const f32 *)(light_obj[i] + LO_K),
                  *p = (const f32 *)(light_obj[i] + LO_POS), *d = (const f32 *)(light_obj[i] + LO_DIR);
        f32 pv[3], dv[3];
        /* world space: as is when split (the box centre goes to world too), else into view space */
        if (native_lights_on) {
            a = native_lights[i].a;
            kk = native_lights[i].k;
            p = native_lights[i].pos;
            d = native_lights[i].dir;
            if (!split) {
                for (int j = 0; j < 3; j++) {
                    pv[j] = native_light_view[j][0] * p[0] + native_light_view[j][1] * p[1] +
                            native_light_view[j][2] * p[2] + native_light_view[j][3];
                    dv[j] = native_light_view[j][0] * d[0] + native_light_view[j][1] * d[1] +
                            native_light_view[j][2] * d[2];
                }
                p = pv;
                d = dv;
            }
        }
        f32 br = a[0], cr = 0;
        int spot = 0;
        /* angle attenuation: the COS spot (a1 = 1 / (1 - cos), a0 = -cos a1) is a cone; the rest: its peak */
        if (a[1] != 0.0f || a[2] != 0.0f) {
            if (a[1] > 0.0f && a[2] == 0.0f && -a[0] / a[1] > 0.0f && -a[0] / a[1] < 1.0f) {
                spot = 1;
                cr = -a[0] / a[1];
                br = 1.0f;
            } else {
                br = a[0] + a[1] + a[2];
            }
        }
        f32 lum = (f32)(c->r + c->g + c->b);
        if (br <= 0.001f || lum <= 0.0f || !(br == br)) {
            continue;
        }
        f32 den = kk[0];
        if (!native_lights_on || kk[1] != 0.0f || kk[2] != 0.0f) {
            f32 dx = p[0] - cx, dy = p[1] - cy, dz = p[2] - cz;
            f32 dist = sqrtf(dx * dx + dy * dy + dz * dz);
            den = den + kk[1] * dist + kk[2] * dist * dist;
        }
        if (den <= 1e-6f) {
            den = 1e-6f;
        }
        f32 score = sort_lights ? lum * br / den : 0.0f;
        /* insert, strongest first */
        f32 k0 = kk[0] > 1e-6f ? kk[0] : 1e-6f;
        f32 strength = br / k0, att = den > k0 ? k0 / den : 1.0f;
        f32 se = strength * att * 0.5f, ex[3] = {c->r * se, c->g * se, c->b * se};
        int at = n < 4 ? n : 4;
        while (at > 0 && sc[at - 1] < score) {
            at--;
        }
        if (at >= 4) {
            for (int k = 0; k < 3; k++) {
                selected_extra_ambient[k] += ex[k];
            }
            continue;
        }
        /* the weakest of the four steps down to the ambient */
        if (n >= 4) {
            for (int k = 0; k < 3; k++) {
                selected_extra_ambient[k] += selected_lights[3].ex[k];
            }
        }
        for (int j = (n < 4 ? n : 3); j > at; j--) {
            sc[j] = sc[j - 1];
            selected_lights[j] = selected_lights[j - 1];
        }
        sc[at] = score;
        GeLight *g = &selected_lights[at];
        g->pos[0] = p[0];
        g->pos[1] = p[1];
        g->pos[2] = p[2];
        g->dir[0] = d[0];
        g->dir[1] = d[1];
        g->dir[2] = d[2];
        /* the GE clamps the attenuation to 1 (PPSSPP too): the factor at distance 0 (br / k0) scales the colour instead
         */
        g->cut = cr;
        g->c = 1.0f;
        g->l = kk[1] / k0;
        g->q = kk[2] / k0;
        f32 in = strength < 1.0f ? strength : 1.0f;
        g->over = strength < 1.0f ? 1.0f : strength;
        g->col = rgba((u32)(c->r * in), (u32)(c->g * in), (u32)(c->b * in), 255);
        g->spot = (u8)spot;
        g->att = att;
        g->ex[0] = ex[0];
        g->ex[1] = ex[1];
        g->ex[2] = ex[2];
        if (n < 4) {
            n++;
        }
    }
    /* the game's lights are in view space: back to world space (GU_VIEW holds the camera) */
    if (split && !native_lights_on) {
        for (int j = 0; j < n; j++) {
            GeLight *g = &selected_lights[j];
            f32 p0 = g->pos[0], p1 = g->pos[1], p2 = g->pos[2], d0 = g->dir[0], d1 = g->dir[1], d2 = g->dir[2];
            /* only spot lights use the direction (the point light default (0,0,1) is in view space and would change
             * with the camera): kept exact, a rounding at 1/1024 dimmed a spot-lit object by 20 % */
            f32 dn[3];
            for (int k = 0; k < 3; k++) {
                dn[k] = g->spot ? camera_matrix_inverse[k][0] * d0 + camera_matrix_inverse[k][1] * d1 +
                                      camera_matrix_inverse[k][2] * d2
                                : 0.0f;
            }
            for (int k = 0; k < 3; k++) {
                /* rounded: the product with the inverse view differs in the last bits every frame, which would re-send
                 * the light registers */
                g->pos[k] = light_round ? floorf((camera_matrix_inverse[k][0] * p0 + camera_matrix_inverse[k][1] * p1 +
                                                  camera_matrix_inverse[k][2] * p2 + camera_matrix_inverse[k][3]) *
                                                     8.0f +
                                                 0.5f) *
                                              0.125f
                                        : camera_matrix_inverse[k][0] * p0 + camera_matrix_inverse[k][1] * p1 +
                                              camera_matrix_inverse[k][2] * p2 + camera_matrix_inverse[k][3];
                g->dir[k] = dn[k];
            }
        }
    }
    return selected_light_count = n;
}

static int lights_select(const GeometryHeader *h)
{
    f32 k = 0.5f / (f32)(1 << h->frac);
    return lights_select_at((h->bmin[0] + h->bmax[0]) * k, (h->bmin[1] + h->bmax[1]) * k,
                            (h->bmin[2] + h->bmax[2]) * k);
}
static void set_double_color(int on) /* the GE's colour doubling after the texture function */
{
    if (ge_double_color == on) {
        return;
    }
    if (on) {
        sceGuEnable(GU_FRAGMENT_2X);
    } else {
        sceGuDisable(GU_FRAGMENT_2X);
    }
    ge_double_color = on;
}
static void ge_lighting_off(void)
{
    set_double_color(0);
    if (ge_lighting_on == 0) {
        return;
    }
    sceGuDisable(GU_LIGHTING);
    ge_lighting_on = 0;
}
static inline u32 color_scale(u32 c, f32 f) /* rgb x f, clamped; alpha kept */
{
    u32 r = (u32)((c & 0xFF) * f), g = (u32)((c >> 8 & 0xFF) * f), b = (u32)((c >> 16 & 0xFF) * f);
    return (c & 0xFF000000u) | (b > 255 ? 255 : b) << 16 | (g > 255 ? 255 : g) << 8 | (r > 255 ? 255 : r);
}
/* lighting on with the n selected lights and this ambient (the material is set by the caller); f scales the light
 * colours (the TEV scale left after the GE's doubling, clamped at 255) */
static NR_COLD u32 ge_limit_to_two_lights(
    int n, u32 amb, f32 f) /* nrvar 2: GE cost: at most 2 GE lights and no overflow copies; lights 3+ and
                            * what is over 255 go into the ambient at half strength (an average N.L) */
{
    int a[3] = {amb & 0xFF, amb >> 8 & 0xFF, amb >> 16 & 0xFF};
    for (int j = 0; j < n; j++) {
        for (int k = 0; k < 3; k++) {
            int v = (int)((selected_lights[j].col >> (k * 8) & 0xFF) * f * selected_lights[j].over) - (j < 2 ? 255 : 0);
            if (v > 0) {
                a[k] += v / 2;
            }
        }
    }
    return (amb & 0xFF000000u) | (a[2] > 255 ? 255 : a[2]) << 16 | (a[1] > 255 ? 255 : a[1]) << 8 |
           (a[0] > 255 ? 255 : a[0]);
}
static f32 ge_light_factor;
static u32 ge_light_select_epoch;
/* (L1): the bound_textures of the last send (ge_light_bound_radius < 0: none, lights sent as points). staticoff 1: old.
 */
static f32 ge_light_bound_center[3], ge_light_bound_radius = -1.0f;
static __attribute__((noinline)) void ge_send_lights(int n, f32 f);
/* the unchanged-lights check here, the register writes out of line (docs/profile.md P1) */
static void ge_set_lights_impl(int n, u32 amb, f32 f, int limit)
{
    /* nolight.txt probe: GE cost of lighting */
    if (__builtin_expect(ge_probe_no_lights, 0)) {
        if (ge_lighting_on) {
            sceGuDisable(GU_LIGHTING);
            ge_lighting_on = 0;
        }
        sceGuColor(amb);
        return;
    }
    if (__builtin_expect(limit == 2, 0)) {
        amb = ge_limit_to_two_lights(n, amb, f);
        if (n > 2) {
            n = 2;
        }
    }
    if (ge_lighting_on != 1) {
        sceGuEnable(GU_LIGHTING);
        ge_lighting_on = 1;
    }
    if (amb != ge_ambient || ge_light_count < 0) {
        sceGuAmbient(amb);
        ge_ambient = amb;
    }
    ge_light_set_calls++;
    int bound_same = 1;
    if (n && !(re4_staticoff & 1)) {
        bound_same = light_bound_radius == ge_light_bound_radius &&
                     (light_bound_radius < 0.0f || (light_bound_center[0] == ge_light_bound_center[0] &&
                                                    light_bound_center[1] == ge_light_bound_center[1] &&
                                                    light_bound_center[2] == ge_light_bound_center[2]));
    }
    if (ge_light_count >= 0 && ge_light_count == n && f == ge_light_factor && bound_same &&
        (ge_light_select_epoch == light_select_epoch ||
         words_equal(ge_active_lights, selected_lights, n * sizeof(GeLight)))) {
        ge_light_select_epoch = light_select_epoch;
        if (!(re4_staticoff & 1)) {
            light_bound_radius = -1.0f; /* the bound_textures is used up, as after a send */
        }
        return;
    }
    ge_send_lights(n, f);
}
static __attribute__((noinline)) void ge_send_lights(int n, f32 f)
{
    static int ge_ns; /* GE light slots enabled */
    ge_light_sends++;
    ge_light_select_epoch = light_select_epoch;
    ge_light_factor = f;
    /* one slot per light, colour x f clamped at 255; what is over 255 goes into a free slot as a copy of the light */
    const GeLight *sg[4];
    u32 sc4[4];
    /* per light: its falloff when sent as directional (set_light_bound), else 0 */
    f32 la[4];
    ScePspFVector3 ldir[4];
    for (int j = 0; j < n; j++) {
        const GeLight *g = &selected_lights[j];
        la[j] = 0.0f;
        if (light_bound_radius >= 0.0f && !g->spot) {
            f32 dx = g->pos[0] - light_bound_center[0], dy = g->pos[1] - light_bound_center[1],
                dz = g->pos[2] - light_bound_center[2], d = sqrtf(dx * dx + dy * dy + dz * dz);
            if (d > 0.0f && light_bound_radius < light_directional_threshold * d) {
                f32 den = g->c + g->l * d + g->q * d * d;
                la[j] = den > 1.0f ? 1.0f / den : 1.0f;
                if (gx_light_recip) {
                    f32 inv = 1.0f / d;
                    ldir[j] = (ScePspFVector3){dx * inv, dy * inv, dz * inv};
                } else {
                    ldir[j] = (ScePspFVector3){dx / d, dy / d, dz / d};
                }
            }
        }
    }
    int ns = 0;
    for (int j = 0; j < n; j++) {
        sg[ns] = &selected_lights[j];
        sc4[ns++] = color_scale(selected_lights[j].col, selected_lights[j].over * (la[j] > 0.0f ? f * la[j] : f));
    }
    /* GX lets the light colour x the length-2 normals exceed 255; the GE caps a light colour at 255: what is over goes
     * into a free slot as a copy of the light */
    for (int j = 0; j < n && ns < 4 && !ge_probe_no_light_copies; j++) {
        int ex[3], any = 0;
        f32 fj = selected_lights[j].over * (la[j] > 0.0f ? f * la[j] : f);
        for (int k = 0; k < 3; k++) {
            ex[k] = (int)((selected_lights[j].col >> (k * 8) & 0xFF) * fj) - 255;
            if (ex[k] > 255) {
                ex[k] = 255;
            }
            if (ex[k] > 0) {
                any = 1;
            } else {
                ex[k] = 0;
            }
        }
        if (any) {
            sg[ns] = &selected_lights[j];
            la[ns] = la[j];
            if (la[j] > 0.0f) {
                ldir[ns] = ldir[j];
            }
            sc4[ns++] = 0xFF000000u | ex[2] << 16 | ex[1] << 8 | ex[0];
        }
    }
    ge_light_bound_radius = light_bound_radius;
    ge_light_bound_center[0] = light_bound_center[0];
    ge_light_bound_center[1] = light_bound_center[1];
    ge_light_bound_center[2] = light_bound_center[2];
    light_bound_radius = -1.0f;
    for (int j = 0; j < 4; j++) {
        if (j >= ns) {
            if (ge_light_count < 0 || j < ge_ns) {
                *gu_list->current++ = (0x18u + j) << 24;
            }
            continue;
        }
        const GeLight *g = sg[j];
        /* directional: the colour carries the falloff, no attenuation */
        if (la[j] > 0.0f) {
            sceGuLight(j, GU_DIRECTIONAL, GU_DIFFUSE, &ldir[j]);
            sceGuLightColor(j, GU_DIFFUSE, sc4[j]);
            if (ge_light_count < 0 || j >= ge_ns) {
                *gu_list->current++ = (0x18u + j) << 24 | 1; /* GU_LIGHT0 + j */
            }
            ge_directional_light_count++;
            continue;
        }
        ge_point_light_count++;
        ScePspFVector3 p = {g->pos[0], g->pos[1], g->pos[2]};
        sceGuLight(j, g->spot ? GU_SPOTLIGHT : GU_POINTLIGHT, GU_DIFFUSE, &p);
        if (g->spot) {
            ScePspFVector3 d = {g->dir[0], g->dir[1], g->dir[2]};
            sceGuLightSpot(j, &d, 1.0f, g->cut);
        }
        sceGuLightColor(j, GU_DIFFUSE, sc4[j]);
        sceGuLightAtt(j, g->c, g->l, g->q);
        if (ge_light_count < 0 || j >= ge_ns) {
            *gu_list->current++ = (0x18u + j) << 24 | 1; /* GU_LIGHT0 + j */
        }
    }
    memcpy(ge_active_lights, selected_lights, n * sizeof(GeLight));
    ge_light_count = n;
    ge_ns = ns;
}
/* GE lights per draw: 4 (the GE maximum); 2 = the old cheaper mode with the rest folded into the ambient (nrvar.txt
 * third digit 2) */
static int nr_lit_limit = 4;
static void ge_set_lights(int n, u32 amb, f32 f) { ge_set_lights_impl(n, amb, f, nr_lit_limit); }
static inline u32 color_scale_ambient(u32 c, GXColor a)
{
    return (c & 0xFF000000u) | ((c >> 16 & 0xFF) * a.b / 255) << 16 | ((c >> 8 & 0xFF) * a.g / 255) << 8 |
           ((c & 0xFF) * a.r / 255);
}

/* GE skinning: the part's batches (<= 8 palette matrices each), the bone matrices from the model's palette copy:
 * X, Y, Z = the ROMtx columns a0-8, translation = a9-11 x 2^frac / 32768 (the GE reads s16 positions as s16 / 32768,
 * the CPU skinning (CalcSk1_x) worked on raw s16 with the translation x 2^frac); GU_MODEL stays the dyn parts' matrix
 */
/* what each GE bone slot holds (palette copy, matrix, frame, model scale) */
static struct {
    const u8 *pal;
    u32 mi, frame, frac;
} ge_bone[8];
#include "skin_packets.h"
