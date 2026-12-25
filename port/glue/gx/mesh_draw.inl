/* mesh_draw.inl: draws a mesh: lights, distance version, skinned or rigid submission. Part of gx.c. */
/* texture x colour, with the colour doubling set_double_color chose: both share one register. Every model sends it: libgu
 * writes the last sceGuTexFunc along with the doubling, after a full-screen pass that is the texture alone (r204's far
 * scenery came out white after the render targets, 2026-12-23) */
static inline void ge_tex_modulate(void)
{
    sceGuSendCommandi(201, GU_TCC_RGBA << 8 | GU_TFX_MODULATE | (ge_double_color == 1 ? 0x10000 : 0));
}
/* PS2 baked room colours (128 = 1.0): the PS2 draws them unlit */
static void nr_baked_lighting(u32 color, u32 lights)
{
    /* x the model colour (SMX MaterialColor, scroll.cpp SmdInit). r208's light overlays (white 2.0, alpha
     * band 0 / 128 over the arches) carry 0x11..0x3c there; without it they drew as hard white arcs. The GE:
     * lighting with no lights, the ambient light = the colour, the vertex colour as ambient material */
    /* data x the LIT's largest PS2 factor (ps2body PS2_FACTOR); here x 2 (the GS's 128 = 1.0) x this cut's
     * factor / that one (re4_bake_l, 0: old data, as before) */
    f32 bl = re4_bake_l;
    u32 bc = bl > 0.0f && bl < 0.999f ? color_scale(color, bl) : color;
    if (lights || (bc & 0xFFFFFFu) != 0xFFFFFFu) {
        sceGuColorMaterial(GU_AMBIENT);
        nr_color_material_on = 1;
        ge_set_lights(0, 0xFF000000u | bc, 1.0f);
        if (lights) { /* scenery_lights.inl */
            scenery_lights_set(lights);
        }
    } else {
        ge_lighting_off();
    }
    /* not doubled. With x2 r101's ground drew 151 (PCSX2 64, Dolphin 79); without 78. Textures and stored
     * colours match the PS2 (GS dump: vertex colours median 63, stored 54): the doubling the GS modulate implies is
     * already in the converted data (cause not found: found, the PS2 colour factor, see bl above) */
    set_double_color(bl > 0.0f);
}

static inline __attribute__((always_inline)) int nr_setup_lighting(NrMesh *m, const f32 pm[3][4], u32 color, f32 s,
                                                                   int dbl, const void *pal, f32 depth)
{
    /* lit: always with the GE's doubling (the PS2's sum reaches 255 = 2.0) */
    /* characters too: texture x factor x (ambient / 2 + lights) / 128, exact in a GS dump of the r100 house (2026-12-22: floor
     * 21 = 56 x 0.75 / 2, peak 195 = 21 + 155 x 1.5 x 0.75) */
    f32 f = s * 0.5f;
    /* a weapon in the GameCube's light (trans_lit.cpp): the sum stops at 1, so without the doubling where its scale is 1 */
    int twice = nr_weapon_light != 1;
    f = twice ? f : s;
    /* vertex colours only when the game's channel takes them (as material()): most scenery carries colours but is lit
     * with the material colour; with lighting on the GE ignores the stored colours (sceGuColorMaterial(0)) */
    if (__builtin_expect(!m->vc, 0)) {
        nr_first_draw(m);
    }
    int vcol = NR_VCOL(m);
    if (__builtin_expect(!nr_switches_loaded, 0)) {
        nr_load_switches();
    }
    /* the cached GE light / material state can be out of step with the GE after rigid draws with lights (a skinned Leon
     * came out black in r218): every draw sends its lighting state again */
    /* (L1): the registers stay; ge_set_lights compares lights and bound_textures */
    if (re4_staticoff & 1) {
        ge_light_count = -1;
    }
    ge_lighting_on = -1;
    ge_ambient = 0x12345678u;
    ge_diff_bad = 1;
    /* PS2 baked room colours (128 = 1.0): the PS2 draws them unlit */
    if (m->col & 2) {
        nr_baked_lighting(color, scenery_light_count && !pal && projection_type == 0 && model_state_blend == 0
                                     ? scenery_lights_reaching(m, pm)
                                     : 0);
    } else if (vcol && channel_lighting_on[0] && m->nrm && !nr_old_vcol) {
        /* the game's channel lights with the vertex colour as material (and / or ambient): GX = colour x (ambient + sum
         * of lights); the GE does the same with a colour material (without the lights r225's cave walls came out pale)
         */
        int nsel = lights_select(&m->box), mt = channel_material_source[0] == 1, am = channel_ambient_source[0] == 1;
        /* GX: material x (ambient + lights); the GE: ambient light x the material AMBIENT register + lights x DIFFUSE.
         * Both registers carry the material (vertex colour or the register colour): the ambient one otherwise kept a
         * stale sceGuColor (dark scenery) */
        sceGuColorMaterial(am ? GU_AMBIENT | (mt ? GU_DIFFUSE : 0) : mt ? GU_AMBIENT | GU_DIFFUSE : 0);
        nr_color_material_on = 1;
        if (!mt) {
            sceGuMaterial(am ? GU_DIFFUSE : GU_AMBIENT | GU_DIFFUSE, color);
            ge_diffuse = color;
            ge_diff_bad = 0;
        }
        set_double_color(1);
        set_light_bound(&m->box, pal ? 1.5f : 1.0f);
        ge_set_lights(
            nsel,
            color_scale(am ? 0xFFFFFFFFu
                           : (0xFF000000u | ambient_colors[0].b << 16 | ambient_colors[0].g << 8 | ambient_colors[0].r),
                        f),
            f * 2.0f);
        if (nr_light_probe == 3) {
            dump_lights("vc", nsel, f, dbl, color, ge_ambient);
        }
    } else if (vcol) { /* prelit vertex colours */
        ge_lighting_off();
        set_double_color(dbl);
        if (nr_light_probe == 3) {
            dump_lights(pal ? "pvs" : "pv", 0, f, dbl, color, 0);
        }
    } else {
        int nsel = m->nrm && channel_lighting_on[0] ? lights_select(&m->box) : 0;
        if (nsel && !pal && nr_old_rigid) { /* gxdbg 80000000: the old rigid shortcut (no GE per-vertex lights; device
                                             * dev_51: ~20 ms of GE time): one colour, ambient + 0.7 x the selected
                                             * lights. off by default, it lit caves like noon (r225) */
            nr_old_rigid_set(nsel, color, s, m->col);
        } else if (nsel) {
            /* GX: colour x (ambient + lights), see above */
            sceGuMaterial(GU_AMBIENT | GU_DIFFUSE, color);
            ge_diffuse = color;
            ge_diff_bad = 0;
            set_double_color(twice);
            set_light_bound(&m->box, pal ? 1.5f : 1.0f); /* skinned: the bind-pose box, grown for the pose */
            {
                int ar = ambient_colors[0].r + (int)selected_extra_ambient[0],
                    ag = ambient_colors[0].g + (int)selected_extra_ambient[1],
                    ab = ambient_colors[0].b + (int)selected_extra_ambient[2];
                ge_set_lights(nsel,
                              color_scale(0xFF000000u | (ab > 255 ? 255 : ab) << 16 | (ag > 255 ? 255 : ag) << 8 |
                                              (ar > 255 ? 255 : ar),
                                          f),
                              f * 2.0f);
            }
            if (nr_light_probe == 3) {
                dump_lights(pal ? "sk" : "rg", nsel, f, dbl, color, ge_ambient);
            }
            /* constant colour on a coloured buffer: lighting on, no lights, the colour as ambient */
        } else if (m->col) {
            if (nr_light_probe == 3) {
                dump_lights(pal ? "sk0" : "rg0", 0, f, dbl, color, ge_ambient);
            }
            set_double_color(0);
            /* the colour is all in the ambient light (material ambient: no stale sceGuColor) */
            sceGuMaterial(GU_AMBIENT, 0xFFFFFFFFu);
            ge_set_lights(0, color_scale(color_scale_ambient(color, ambient_colors[0]), s), 1.0f);
        } else {
            ge_lighting_off();
            sceGuColor(color_scale(color_scale_ambient(color, ambient_colors[0]), s));
            if (nr_light_probe == 3) {
                dump_lights(pal ? "c0s" : "c0", 0, f, dbl, color, 0);
            }
        }
    }
    if (nr_light_probe == 1) {
        ge_lighting_off();
        sceGuColor(0xFFFFFFFFu);
    } else if (nr_light_probe == 2) {
        set_double_color(1);
    }
    if (model_state_blend == 5) {
        /* shadowbake.py decal (multiply): the texture alone. Vertex colour x room colour factor drew it at x0.46
         * over the whole decal (r101, 2026-12-20) */
        set_double_color(0);
        ge_lighting_off();
        sceGuColor(0xFFFFFFFFu);
        sceGuSendCommandi(201, GU_TCC_RGB << 8 | GU_TFX_REPLACE);
        return vcol;
    }
    ge_tex_modulate();
    if (__builtin_expect(nr_light_probe != 0, 0) && !pal) {
        nr_matrix_probe(m, depth);
    }
    return vcol;
}

static inline __attribute__((always_inline)) void nr_submit_skin(const NrMesh *m, const void *pal, int far)
{
    u32 last_state = ~0u;
    for (u32 i = 0; i < m->np; i++) {
        const GeometryEntry *e = m->ent[i];
        if (!e) {
            continue;
        }
        if (last_state != m->state_id[i]) {
            nr_state_call(m->frag[NR_LEVELS * i]); /* the state alone */
        }
        last_state = m->state_id[i];
        int vt = GU_TEXTURE_16BIT | (e->h->flags & 1 ? GU_NORMAL_8BIT : 0) | GU_VERTEX_16BIT | GU_INDEX_16BIT |
                 GU_TRANSFORM_3D;
        skin_draw(e, pal, far && e->sk->nb_lod, vt, m->frac);
        nr_draw_level_parts[far && e->sk->nb_lod ? 1 : 0]++;
    }
    nr_skinned++;
}

/* parts first .. first + n (in NrMesh.order) of a mesh at one level as one GE list of calls; 0 = no memory */
static u32 *nr_packet_list(NrMesh *m, int level, u32 first, u32 n, u32 *parts, u32 *tris, u32 *own)
{
    /* meshes with a DXT part: ge_clut_pre before every state list (nr_state_call), here as a call of its own */
    static u32 reset[32] __attribute__((aligned(64)));
    if (m->dxt && !reset[0]) {
        sceKernelDcacheWritebackInvalidateRange(reset, sizeof reset);
        sceGuStart(GU_CALL, reset);
        ge_clut_reset();
        sceGuFinish();
    }
    u32 bytes = (((m->dxt ? 4 : 2) * n + 1) * 4 + 63) & ~63u;
    if (nr_packet_bytes + bytes > NR_PACKET_BUDGET) {
        return 0;
    }
    u32 *packet = memalign(64, bytes);
    if (!packet) {
        return 0;
    }
    u32 *out = packet;
    u32 last_state = ~0u;
    *parts = *tris = *own = 0;
    for (u32 q = first; q < first + n; ++q) {
        u32 i = part_at(m, q);
        if (!m->ent[i]) {
            continue;
        }
        u32 j = NR_LEVELS * i + level;
        u32 address = (u32)(last_state == m->state_id[i] ? m->draw[j] : m->frag[j]);
        if (m->dxt && last_state != ~0u && last_state != m->state_id[i]) {
            *out++ = 0x10000000u | (((u32)reset >> 8) & 0xf0000u);
            *out++ = 0x0a000000u | ((u32)reset & 0xffffffu);
        }
        *out++ = 0x10000000u | ((address >> 8) & 0xf0000u);
        *out++ = 0x0a000000u | (address & 0xffffffu);
        last_state = m->state_id[i];
        ++*parts;
        *tris += m->ptri[j];
        if (level && m->frag[j] != m->frag[j - 1]) {
            ++*own;
        }
    }
    *out++ = 0x0b000000u;
    sceKernelDcacheWritebackRange(packet, (out - packet) * sizeof(u32));
    nr_packet_bytes += bytes;
    return packet;
}
/* all parts, built once */
static int nr_packet_build(NrMesh *m, int level)
{
    if (!m->packet[level].list) {
        m->packet[level].list = nr_packet_list(m, level, 0, m->np, &m->packet[level].parts, &m->packet[level].tris,
                                               &m->packet[level].own);
    }
    return m->packet[level].list != 0;
}

/* a model-space box as far scenery: 0 = no (too near, past the draw distance, or outside the guard band, where the GE would
 * drop triangles), -1 = off screen or a few pixels (nr_cull_prepared), else the level: 1 far, 2 far2 */
static f32 nr_far_depth; /* nearest corner of the last box nr_far_box took */
static int nr_far_box(const f32 mv[3][4], const f32 lo[3], const f32 hi[3])
{
    f32 c[3], h[3], e = 0.0f;
    for (int r = 0; r < 3; r++) {
        c[r] = mv[r][3];
        h[r] = 0.0f;
        for (int a = 0; a < 3; a++) {
            c[r] += mv[r][a] * (lo[a] + hi[a]) * 0.5f;
            h[r] += fabsf(mv[r][a]) * (hi[a] - lo[a]) * 0.5f;
        }
        e += 4.0f * h[r] * h[r];
    }
    f32 near_z = -c[2] - h[2], far_z = -c[2] + h[2];
    if (near_z <= dl_lod_dist || proj[0][2] != 0.0f || proj[1][2] != 0.0f) {
        return 0;
    }
    f32 x = fabsf(c[0]) * proj[0][0], y = fabsf(c[1]) * proj[1][1], hx = h[0] * proj[0][0], hy = h[1] * proj[1][1];
    f32 farthest = dl_far < dl_far_prop ? dl_far : dl_far_prop;
    if (x - hx > far_z || y - hy > far_z || near_z > farthest || near_z * near_z > e * nr_scenery_ratio_sq) {
        return -1;
    }
    if (far_z > farthest || (x + hx) * 240.0f > 1800.0f * near_z || (y + hy) * 240.0f > 1800.0f * near_z) {
        return 0;
    }
    nr_far_depth = near_z;
    return near_z > dl_lod2_dist ? 2 : 1;
}
/* one cell of a big model past the first distance level: 1 = done (drawn with one call, or not visible), 0 = part by part */
static int nr_draw_group(NrMesh *m, struct NrGroup *g, const f32 mv[3][4], f32 k)
{
    f32 lo[3], hi[3];
    for (int a = 0; a < 3; a++) {
        lo[a] = g->bmin[a] * k;
        hi[a] = g->bmax[a] * k;
    }
    int level = nr_far_box(mv, lo, hi);
    if (level <= 0) {
        return level;
    }
    if (nr_occ_v && re4_occl_scenery_hidden(nr_occ_v, nr_occ_pm, lo, hi)) {
        nr_occl_parts += g->n;
        return 1;
    }
    u32 parts, own;
    if (!g->list[level] && !(g->list[level] = nr_packet_list(m, level, g->first, g->n, &parts, &g->tris[level], &own))) {
        return 0;
    }
    g->seen = geometry_stamp(level);
    ge_clut_pre();
    sceGuCallList(g->list[level]);
    ge_tex_dxt = m->dxt;
    stat_tris += g->tris[level];
    nr_level_draws[level] += g->n;
    nr_level_tris[level] += g->tris[level];
    if (csh_recording) {
        for (u32 q = g->first; q < g->first + g->n; q++) {
            u32 i = part_at(m, q);
            csh_part(m, i, level, m->draw[NR_LEVELS * i + level], 0);
        }
    }
    nr_far_groups++;
    return 1;
}

/* occlusion per cliptab cell (big parts): 1 = drawn here (runs of the visible cells), 0 = nothing worth
 * leaving out */
static int nr_occl_cells(const NrMesh *m, u32 i, const GeometryEntry *e, f32 k)
{
    u32 n = e->nck;
    if (n < 2 || n > 256 || !m->sfrag[i] || (re4_r2off & 0x400000)) {
        return 0;
    }
    u8 hid[256];
    int any = 0;
    const u8 *cp = e->ck;
    for (u32 c = 0; c < n; c++, cp += 20) {
        const s16 *b = (const s16 *)(cp + 8);
        f32 lo[3] = {b[0] * k, b[1] * k, b[2] * k}, hi[3] = {b[3] * k, b[4] * k, b[5] * k};
        hid[c] = re4_occl_scenery_hidden(nr_occ_v, nr_occ_pm, lo, hi);
        any |= hid[c];
        if (NR_DUMPING) {
            nr_dump_cell(m, i, c, ((const u32 *)cp)[1], hid[c] ? 'H' : 'I', b, k);
        }
    }
    nr_occl_cells_tested += n;
    if (!any) { /* the cells are triangle lists, the whole part is mostly strips */
        return 0;
    }
    const GeometryHeader *h = e->h;
    int col = h->col && m->vc != 2, nrm = h->flags & 1;
    const u8 *vb = (const u8 *)(col || !h->col ? e->vb : e->vb_plain);
    const u16 *ix = e->idx;
    if (!vb || !ix) {
        return 0;
    }
    vb = vram_vertices((VramVertices *)&e->clip_vertices[0], vb, h->nv * vertex_stride(col, nrm));
    u32 vt =
        GU_TEXTURE_16BIT | (nrm ? GU_NORMAL_8BIT : 0) | GU_VERTEX_16BIT | GU_TRANSFORM_3D | (col ? GU_COLOR_8888 : 0);
    int ss = 1;
    u32 r0 = 0, rn = 0;
    cp = e->ck;
    for (u32 c = 0; c < n; c++, cp += 20) {
        u32 first = ((const u32 *)cp)[0], cnt = ((const u32 *)cp)[1];
        if (hid[c]) {
            nr_occl_cells_hidden++;
            continue;
        }
        if (rn && r0 + rn == first) {
            rn += cnt;
            continue;
        }
        if (rn) {
            nr_cell_draw(vt, vb, ix + r0, rn, m->sfrag[i], &ss);
        }
        r0 = first;
        rn = cnt;
    }
    if (rn) {
        nr_cell_draw(vt, vb, ix + r0, rn, m->sfrag[i], &ss);
    }
    return 1;
}
static NR_COLD void nr_dump_hidden(const f32 lo[3], const f32 hi[3]) /* trisdump.txt: a hidden part's or model's box */
{
    f32 c[3], h[3];
    for (int r = 0; r < 3; r++) {
        c[r] = nr_occ_pm[r][3];
        h[r] = 0.0f;
        for (int x = 0; x < 3; x++) {
            c[r] += nr_occ_pm[r][x] * (lo[x] + hi[x]) * 0.5f;
            h[r] += fabsf(nr_occ_pm[r][x]) * (hi[x] - lo[x]) * 0.5f;
        }
    }
    glue_log("thide c %.0f %.0f %.0f h %.0f %.0f %.0f\n", c[0], c[1], c[2], h[0], h[1], h[2]);
}
/* what the parts of one rigid draw share */
typedef struct {
    f32 scale;     /* model units to game units */
    int level;     /* one distance version for all parts, or -1: each by its own distance */
    int clip;      /* large parts go through the guard-band clipper */
    u32 last_state; /* state_id the GE has; ~0: unknown */
} RigidDraw;

/* trisdump.txt: a part that is drawn */
static NR_COLD void nr_dump_part(const NrMesh *m, u32 i, int level, f32 k)
{
    f32 c[3], h[3];
    const s16 *lo = m->np > 1 && m->pbox && !m->dyn ? part_box(m, i)->bmin : m->box.bmin, *hi = lo + 3;
    for (int r = 0; r < 3; r++) {
        c[r] = nr_occ_pm[r][3];
        h[r] = 0.0f;
        for (int x = 0; x < 3; x++) {
            c[r] += nr_occ_pm[r][x] * (lo[x] + hi[x]) * 0.5f * k;
            h[r] += fabsf(nr_occ_pm[r][x]) * (hi[x] - lo[x]) * 0.5f * k;
        }
    }
    glue_log("tpart %08x %u lv %d tris %u cells %u occ %d blend %d c %.0f %.0f %.0f h %.0f %.0f %.0f\n", m->k2, i, level,
             m->ptri[NR_LEVELS * i + level], m->ent[i]->nck, nr_occ_v != 0, model_state_blend, c[0], c[1], c[2], h[0], h[1], h[2]);
}

/* a part's state and triangles. A render target's picture goes between the two: after them it came too late, and water
 * kept its own plain texture (r333, 2026-12-25) */
static inline void nr_part_call(const NrMesh *m, u32 part, u32 list)
{
    if (__builtin_expect(target_shown >= 0, 0) && m->sfrag[part] && m->draw[list]) {
        nr_state_call(m->sfrag[part]);
        sceGuCallList(m->draw[list]);
    } else {
        nr_state_call(m->frag[list]);
    }
}

/* Part i, nearest corner at view depth `depth`. view: its box test, 0 = not tested yet */
static inline __attribute__((always_inline)) void nr_draw_part(NrMesh *m, u32 i, f32 depth, const BoxView *view, RigidDraw *draw)
{
    const GeometryEntry *e = m->ent[i];
    if (!e) {
        return;
    }
    int level = draw->level >= 0 ? draw->level
                : projection_type != 0 || depth <= dl_lod_dist ? 0
                : depth > dl_lod2_dist ? 2 : 1;
    if (NR_DUMPING && nr_occ_pm) {
        nr_dump_part(m, i, level, draw->scale);
    }
    nr_draw_level_parts[level]++;
    gu_state_end = gu_list->current;
    if (__builtin_expect(nr_nostatic == 1, 0)) {
        return;
    }
    const void *clip_state = draw->clip ? m->sfrag[i] : NULL;
    if (clip_state) {
        BoxView own;
        if (!view) {
            box_view_boxes(e->h->bmin, 0, 1, &own);
            view = &own;
        }
        int done = (near_pass_drawing || box_needs_clip(view)) && nr_clip_part(m, i, clip_state, e, level, draw->scale, view);
        if (!done && level == 0 && e->nck && nr_occ_v) {
            done = nr_occl_cells(m, i, e, draw->scale);
        }
        if (done) {
            draw->last_state = ~0u; /* its lists have their own state */
            if (csh_recording) {
                csh_part_since(m, i, level);
            }
            ge_mark_kind(1);
            return;
        }
    }
    if (__builtin_expect(nr_nostatic == 2, 0)) {
        return;
    }
    if (m->pbox) {
        part_box(m, i)->seen = geometry_stamp(level);
    }
    u32 list = NR_LEVELS * i + level;
    if (draw->last_state == m->state_id[i] || __builtin_expect(target_shown == TARGET_REFRACTION, 0)) {
        sceGuCallList(m->draw[list]);
    } else {
        nr_part_call(m, i, list);
    }
    draw->last_state = m->state_id[i];
    if (csh_recording) {
        csh_part(m, i, level, m->draw[list], 0);
    }
    stat_tris += m->ptri[list];
    nr_level_draws[level]++;
    nr_level_tris[level] += m->ptri[list];
    if (level && m->frag[list] != m->frag[list - 1]) {
        nr_level_own_parts[level]++;
    }
}

/* the parts first .. end (draw order) of a perspective model, those out of view left out */
static void nr_draw_visible_parts(NrMesh *m, u32 first, u32 end, RigidDraw *draw)
{
    BoxView views[BOX_RUN];
    while (first < end) {
        u32 from = first, n = box_view_visible(m, &first, end, views), hidden = first - from - n;
        for (u32 j = 0; j < n; j++) {
            const BoxView *view = &views[j];
            const struct NrPBox *b = part_box(m, view->part);
            f32 depth = -view->nearest;
            if (b->skip || nr_phase_skips(m, view->part)) {
                continue;
            }
            if (b->small && depth > dl_far_prop + 0.01f) {
                hidden++;
                continue;
            }
            if (nr_occ_v) {
                f32 lo[3], hi[3];
                for (int a = 0; a < 3; a++) {
                    lo[a] = b->bmin[a] * draw->scale;
                    hi[a] = b->bmax[a] * draw->scale;
                }
                if (re4_occl_scenery_hidden(nr_occ_v, nr_occ_pm, lo, hi)) {
                    hidden++;
                    nr_occl_parts++;
                    if (__builtin_expect(nr_dumping(), 0)) {
                        nr_dump_hidden(lo, hi);
                    }
                    continue;
                }
            }
            nr_draw_part(m, view->part, depth, view, draw);
        }
        stat_culled += hidden;
        nr_draw_level_parts[3] += hidden;
    }
}

/* the same for a model with cells (NrGroup): a cell out of view is one test, a far one also one call */
static void nr_draw_cells(NrMesh *m, const f32 mv[3][4], RigidDraw *draw)
{
    BoxView views[BOX_RUN];
    for (u32 c = 0; c < m->ngrp; c++) {
        struct NrGroup *g = &m->grp[c];
        if (c % BOX_RUN == 0) {
            box_view_boxes(g->bmin, sizeof *g, m->ngrp - c < BOX_RUN ? m->ngrp - c : BOX_RUN, views);
        }
        const BoxView *view = &views[c % BOX_RUN];
        if (nr_part_phase && m->pbox[g->first].cutout != (nr_part_phase == 2)) {
            continue;
        }
        if (box_out_of_view(view, 0)) {
            stat_culled += g->n;
            nr_draw_level_parts[3] += g->n;
        } else if (-view->nearest > dl_lod_dist && nr_draw_group(m, g, mv, draw->scale)) {
            draw->last_state = ~0u;
        } else {
            nr_draw_visible_parts(m, g->first, g->first + g->n, draw);
        }
    }
}

/* Draws the parts of a rigid mesh. Returns the crown's distance version, -1 = no crown. */
static int nr_submit_rigid(NrMesh *m, const f32 mv[3][4], f32 depth, f32 k)
{
    /* hybrid far level (hybrid.py): the far lists hold only the thick triangles, the twigs are the crown billboard. One
     * level for the whole model (by its nearest corner) so crown and parts agree; no baked view near the camera: the
     * near lists (twigs) */
    int crown = -1;
    if (m->crown && projection_type == 0 && !m->dyn && depth > dl_lod_dist) {
        if (nr_billboard_pick_view(m->crown, mv)) {
            crown = depth > dl_lod2_dist ? 2 : 1;
        } else {
            crown = 0;
            nr_crown_near_draws++;
        }
    } else if (m->crown) {
        crown = 0;
    }
    if (nr_occ_v && m->box.nv) { /* the whole model behind the occluders (models of one part have no other test) */
        f32 lo[3], hi[3];
        for (int x = 0; x < 3; x++) {
            lo[x] = m->box.bmin[x] * k;
            hi[x] = m->box.bmax[x] * k;
        }
        if (re4_occl_scenery_hidden(nr_occ_v, nr_occ_pm, lo, hi)) {
            nr_occl_parts += m->np;
            if (__builtin_expect(nr_dumping(), 0)) {
                nr_dump_hidden(lo, hi);
            }
            return 0;
        }
    }
    int perspective = projection_type == 0 && !(gx_dbg & 0x400);
    RigidDraw draw = {k, crown, perspective && !(gx_dbg & 0x40000), ~0u};
    if (perspective) { /* the parts share this draw's model matrix and projection */
        view_planes_set(k);
    }
    if (!perspective || m->np < 2 || m->dyn || !m->pbox) { /* one part: nr_cull has tested the model */
        for (u32 q = 0; q < m->np; q++) {
            f32 part_depth = depth;
            u32 i = part_at(m, q);
            if (nr_phase_skips(m, i)) {
                continue;
            }
            if (!perspective && m->np > 1 && !m->dyn && m->pbox) {
                const struct NrPBox *b = part_box(m, i);
                f32 lo[3], hi[3];
                for (int a = 0; a < 3; a++) {
                    lo[a] = b->bmin[a] * k;
                    hi[a] = b->bmax[a] * k;
                }
                box_test(lo, hi, b->small, &part_depth);
            }
            nr_draw_part(m, i, part_depth, 0, &draw);
        }
    } else if (m->grp && !nr_far_off && crown < 0 && !nr_nostatic && !near_pass_drawing && !nr_dumping() && draw.clip &&
               target_shown < 0 /* a cell's list has its own textures */) {
        nr_draw_cells(m, mv, &draw);
    } else {
        nr_draw_visible_parts(m, m->place && nr_part_phase == 2 ? m->nsolid : 0, m->place && nr_part_phase == 1 ? m->nsolid : m->np, &draw);
    }
    return crown;
}

static void specular_draw(const NrMesh *m, const void *pal, const f32 pm[3][4], f32 depth); /* specular.inl */
static void refraction_draw(NrMesh *m, const f32 pm[3][4], const f32 mv[3][4], f32 depth, f32 k); /* refraction.inl */
extern int refraction_on;
static int nr_draw_run(const f32 v[3][4], const f32 pm[3][4], const f32 mv[3][4], const void *d, const void *tpl,
                       const void *atpl, u32 color, int scale, const void *pal)
{
    (void)d;
    (void)tpl;
    (void)atpl;
    frame_begin();
    imm_leave();
    if (nr_billboard_run_state_pending && stat_frames >= nr_billboard_run_state_frame) {
        nr_billboard_run_state = nr_billboard_run_state_pending;
        nr_billboard_run_state_pending = 0;
        glue_log("nr: billboard run-state mode %d active at frame %u\n", nr_billboard_run_state, stat_frames);
    }
    nr_budget_frame();
    NrMesh *m = nr_culled_mesh;
    if (!m) {
        return 0;
    }
    if (__builtin_expect(!nr_switches_loaded, 0)) {
        nr_load_switches();
    }
    int scope = glue_scope_profile && glue_scope_begin(SCOPE_NATIVE_DRAW);
    nr_culled_mesh = 0;
    /* nr_model_state set z, cull, blend on the GE */
    if (nr_state_native) {
        if (proj_dirty | vp_dirty) {
            apply_view_slow();
        }
    } else {
        apply_state(); /* blend, z, cull the caller set (GX calls) */
    }
    if (nr_dump_tris_step && stat_frames > nr_dump_tris_frame) {
        nr_dump_tris_frame += nr_dump_tris_step;
    }
    u32 idp = nr_dump_tris_frame && stat_frames == nr_dump_tris_frame ? nr_draw_id_begin() : 0;
    glue_gx_view_model(v, pm);
    static u32 osd_cam_epoch;
    if (osd_cam_epoch != camera_epoch) {
        memcpy(osd_camera, v, sizeof osd_camera);
        osd_cam_epoch = camera_epoch;
    }
    GXLoadPosMtxImm(mv, 0);
    GXSetCurrentMtx(0);
    int bb_ok = !pal && m->bb && projection_type == 0 && !m->dyn;
    int bb_far = bb_ok && nr_billboard_is_far(m, mv, nr_culled_depth);
    if (bb_far && nr_part_phase == 1) { /* the picture is a cut-out */
        if (scope) {
            glue_scope_end(SCOPE_NATIVE_DRAW);
        }
        return 1;
    }
    if (bb_far && nr_billboard_density_drop_instance(m, pm)) {
        nr_billboard_density_drop++;
        nr_instances++;
        if (scope) {
            glue_scope_end(SCOPE_NATIVE_DRAW);
        }
        return 1;
    }
    int bb_view = nr_billboard_best_view; /* flushing earlier draws overwrites the selected view */
    if (!(re4_r2off & 0x20000) && nr_state_native && model_state_blend == 0 && model_state_depth == 0 && bb_far &&
        stat_frames >= nr_billboard_fast_frame && !nr_light_probe && !ge_probe_no_lights && !idp) {
        if (__builtin_expect(!m->vc, 0)) {
            nr_first_draw(m);
        }
        f32 s = scale * 0.25f;
        int vcol = NR_VCOL(m);
        u32 billboard_color = nr_billboard_color(m, vcol, color, s);
        nr_billboard_enqueue(m, m->bb, v, pm, mv, billboard_color,
                             vcol && ((m->col & 2) && re4_bake_l > 0.0f ? 1 : s >= 1.0f), bb_view);
        nr_billboard_tris_saved += m->billboard_tris;
        /* the triangle budget sees them in draw order */
        nr_instances++;
        stat_draws++;
        nr_frame_tris += 2;
        nr_frame_tri_total += 2;
        if (scope) {
            glue_scope_end(SCOPE_NATIVE_DRAW);
        }
        return 1;
    }
    /* not solid: the queued billboards first, then this draw's matrices again */
    if (nr_billboard_queue_count && !(nr_state_native && model_state_blend == 0 && model_state_depth == 0)) {
        nr_billboard_flush();
        glue_gx_view_model(v, pm);
        GXLoadPosMtxImm(mv, 0);
        GXSetCurrentMtx(0);
    }
    dl_matrices(m->frac);
    f32 k = power_of_two(-m->frac), depth = nr_culled_depth;
    if (__builtin_expect(target_shown == TARGET_REFRACTION, 0)) {
        refraction_draw(m, pm, mv, depth, k);
        nr_culled_mesh = refraction_on == 2 ? 0 : m; /* the water itself comes next (2, test: it does not) */
        if (scope) {
            glue_scope_end(SCOPE_NATIVE_DRAW);
        }
        return 1;
    }
    int far = depth > dl_lod_dist && projection_type == 0;
    /* scale = the PS2's colour factor x 4 (calc_src_col: 128 = 1.0); it was the GameCube's, twice that */
    f32 s = scale * 0.25f;
    int dbl = s >= 1.0f;
    if (bb_far) {
        nr_billboard_best_view = bb_view;
    }
    int vcol;
    if (__builtin_expect(bb_far && stat_frames >= nr_billboard_fast_frame && !nr_light_probe && !ge_probe_no_lights,
                         0)) {
        if (__builtin_expect(!m->vc, 0)) {
            nr_first_draw(m);
        }
        vcol = NR_VCOL(m);
        /* The billboard uses its own colour and texture state. Invalidate
         * the mesh lighting shadow for the next geometry draw. */
        ge_light_count = -1;
        ge_diff_bad = 1;
        ge_ambient = 0x12345678u;
    } else {
        vcol = nr_setup_lighting(m, pm, color, s, dbl, pal, depth);
    }
    u32 t0 = stat_tris;
    memset(nr_draw_level_parts, 0, sizeof nr_draw_level_parts);
    ge_mark_kind(pal ? 3 : 1);
    nr_billboard_near_draws += bb_ok && !bb_far;
    ge_clut_pre();
    nr_dxt_bound = m->dxt;
    if (bb_far) {
        nr_billboard_draw(m, m->bb, mv, vcol, color, s, dbl);
        nr_billboard_tris_saved += m->billboard_tris;
    } else if (pal) {
        nr_submit_skin(m, pal, far);
    } else {
        /* occlusion (occl.c): placed models, not effects */
        nr_occ_v = !m->dyn && projection_type == 0 && re4_occl_scenery_on() ? v : 0;
        nr_occ_pm = pm;
        int cr = nr_submit_rigid(m, mv, depth, k);
        nr_occ_v = 0;
        if (cr > 0 && nr_part_phase != 1) { /* nr_billboard_best_view: the view nr_billboard_pick_view picked above */
            if (nr_color_material_on) {
                sceGuColorMaterial(0);
                nr_color_material_on = 0;
            }
            if (nr_state_native && model_state_blend == 0 && model_state_depth == 0 && !near_pass_drawing && !idp) {
                nr_billboard_enqueue(m, m->crown, v, pm, mv, nr_billboard_color(m, vcol, color, s), vcol && dbl,
                                     (int)nr_billboard_best_view);
            } else {
                nr_billboard_draw(m, m->crown, mv, vcol, color, s, dbl);
            }
            nr_billboard_draws--;
            nr_crown_draws++;
        }
    }
    if (nr_weapon_light == 4 && !bb_far && model_state_blend == 0 && model_state_depth == 0) {
        /* the GameCube's colour scale 4: the GE doubles once, so the same again on top */
        sceGuDepthFunc(GU_EQUAL);
        sceGuDepthMask(GU_TRUE);
        sceGuEnable(GU_BLEND);
        sceGuBlendFunc(GU_ADD, GU_FIX, GU_FIX, 0xFFFFFF, 0xFFFFFF);
        if (fog_on) {
            sceGuSendCommandi(207, 0); /* fades to black: nothing added */
        }
        if (pal) {
            nr_submit_skin(m, pal, far);
        } else {
            nr_submit_rigid(m, mv, depth, k);
        }
        sceGuDepthFunc(gx_to_ge_depth_func[3]);
        sceGuDepthMask(GU_FALSE);
        model_state_blend = -1;
        model_state_set_blend(0);
        if (fog_on) {
            sceGuSendCommandi(207, fog_color);
        }
    }
    if (m->nspecular && !bb_far && nr_part_phase != 1) {
        specular_draw(m, pal, pm, depth);
    }
    if (nr_color_material_on) {
        sceGuColorMaterial(0);
        nr_color_material_on = 0;
    }
    if (scenery_lights_used) {
        scenery_lights_clear();
    }
    sceGuDisable(GU_ALPHA_TEST);
    nr_forget();
    /* the GE's model matrix: dl_matrices must load its own again */
    matrix_epoch++;
    kick();
    nr_instances++;
    stat_draws++;
    nr_frame_tris += stat_tris - t0;
    nr_frame_tri_total += stat_tris - t0;
    osd_model_tri_count += stat_tris - t0;
    if (nr_dump_tris_frame && stat_frames == nr_dump_tris_frame) {
        nr_dump_tris_log(v, pm, m, idp, stat_tris - t0, pal != 0, bb_far, depth, k);
    }
    if (__builtin_expect(nr_popl, 0)) {
        nr_pop_note(v, pm, m->k2, depth);
    }
    if (scope) {
        glue_scope_end(SCOPE_NATIVE_DRAW);
    }
    return 1;
}
/* a character inside near_plane_min (renderer_state.inl near_pass_on)? By the root's depth: the head and arms reach ~450 towards
 * the camera. Rigid parts: near_triangles (guard_band_clipper.inl) */
static int nr_near_character(const f32 mv[3][4], f32 depth)
{
    return depth >= -450.0f && depth < near_plane_min + 450.0f && fabsf(mv[0][3]) <= 1000.0f;
}
static void sun_shadow_record(NrMesh *m, const f32 pm[3][4], const f32 mv[3][4]); /* sun_shadows.inl */
int nr_draw(const f32 v[3][4], const f32 pm[3][4], const f32 mv[3][4], const void *d, const void *tpl, const void *atpl,
            u32 color, int scale, const void *pal)
{
    NrMesh *m = nr_culled_mesh;
    f32 depth = nr_culled_depth;
    near_scenery_hit = 0;
    if (!pal && m && model_state_blend == 0 && nr_part_phase != 2) {
        csh_model(m, pm, mv);
    }
    int r = nr_draw_run(v, pm, mv, d, tpl, atpl, color, scale, pal);
    csh_model_end();
    int near = near_scenery_hit || (m && (pal || m->dyn) && projection_type == 0 && nr_near_character(mv, depth));
    near_pass_wanted |= near;
    if (!pal && model_state_blend == 0 && nr_part_phase != 2) {
        sun_shadow_record(m, pm, mv);
    }
    if (__builtin_expect(near && near_pass_on, 0)) {
        nr_cull_put(m, depth);
        near_pass_drawing = proj_dirty = 1;
        stat_near_draws++;
        nr_draw_run(v, pm, mv, d, tpl, atpl, color, scale, pal);
        near_pass_drawing = 0;
        proj_dirty = 1;
    }
    return r;
}

/* Far scenery (2026-12-22). Most of the CPU cost of a distant model is per instance (lights, state, part boxes), not
 * triangles: the r101 look view had 65 of 99 scenery models wholly past 20 m. A static model with baked colours, opaque,
 * wholly between the far switch and the draw distance and inside the guard band needs none of that: its matrix and one call
 * of its far list (nr_packet_build). Same lists as nr_submit_rigid would draw, in the game's order (coplanar ground and the
 * edges of alpha-tested parts depend on it). nofar.txt: off.
 * nr_far_level, pass A (trans.cpp ModelBatchAdd): 0 = not such a model (normal path), -1 = not visible, else the level for
 * nr_draw_run_model in pass D. */
int nr_far_level(const f32 v[3][4], const f32 pm[3][4], const f32 mv[3][4], void *mesh, f32 *depth)
{
    NrMesh *m = mesh;
    if (nr_far_off || !(m->col & 2) || m->skin || m->dyn || m->crown || m->bb || !m->box.nv || m->np > 128 ||
        projection_type != 0 || nr_nostatic || nr_light_probe || ge_probe_mode || (gx_dbg & (0x400 | 0x40000)) ||
        nr_dumping() || !nr_switches_loaded) {
        return 0;
    }
    f32 k = power_of_two(-m->frac), lo[3], hi[3];
    for (int a = 0; a < 3; a++) {
        lo[a] = m->box.bmin[a] * k;
        hi[a] = m->box.bmax[a] * k;
    }
    int level = nr_far_box(mv, lo, hi);
    if (level <= 0) {
        nr_far_culled += level < 0;
        return level;
    }
    if (re4_occl_scenery_on() && re4_occl_scenery_hidden(v, pm, lo, hi)) {
        nr_far_culled++;
        return -1;
    }
    if (!m->vc) {
        nr_first_draw(m);
    }
    *depth = nr_far_depth;
    return nr_packet_build(m, level) ? level : 0;
}
/* The same short way for the other opaque rigid models (2026-12-25): their parts are chosen one by one, but their state is that
 * of the model before them. Of 133 us a model 80 were state, matrices and lights (r101, PSP). 1: baked colours, needs no
 * lights; 2: the game's lights; 0: nr_draw. */
int nr_run_ready(const void *mesh)
{
    const NrMesh *m = mesh;
    if (nr_far_off || m->skin || m->dyn || m->crown || m->bb || m->nspecular || projection_type != 0 || nr_nostatic ||
        nr_light_probe || ge_probe_mode || (gx_dbg & (0x400 | 0x40000)) || nr_dumping() || !nr_switches_loaded) {
        return 0;
    }
    return m->col & 2 ? 1 : 2;
}
/* the scenery lights that reach a baked model (scenery_lights.inl), asked for a whole batch in one loop like nr_shadow_reaches */
u32 nr_scenery_lights(const void *mesh, const f32 pm[3][4])
{
    const NrMesh *m = mesh;
    return scenery_light_count && projection_type == 0 && (m->col & 2) ? scenery_lights_reaching(m, pm) : 0;
}
/* level 0: part by part, else the far list. depth: the nearest corner. lit: 0, or the colour factor (nr_draw's scale) of a
 * model with the game's lights, which the caller has sent. lights: nr_scenery_lights */
void nr_draw_run_model(const f32 v[3][4], const f32 pm[3][4], const f32 mv[3][4], void *mesh, u32 color, int cull, int level,
                       f32 depth, int lit, u32 lights)
{
    static const u32 *run_end; /* the GE list right after the last model here: its state still stands */
    static int run_cull, run_baked;
    static u32 run_color; /* 0: that of a model with lights */
    const u32 tint = lit || lights ? 0 : color | 0xFF000000u;
    NrMesh *m = mesh;
    frame_begin();
    imm_leave();
    int same = gu_list->current == run_end && run_cull == cull;
    if (!same) {
        if (nr_billboard_queue_count) {
            nr_billboard_flush();
        }
        glue_gx_view_model(v, pm);
        GXLoadPosMtxImm(mv, 0);
        GXSetCurrentMtx(0);
        nr_model_state(0, cull, -1);
        nr_model_blend(0);
        if (proj_dirty | vp_dirty) {
            apply_view_slow();
        }
        dl_matrices(m->frac); /* the view matrix */
    }
    if (lit) {
        glue_gx_view_model(v, pm); /* the lights are chosen in the world */
        GXLoadPosMtxImm(mv, 0);
        GXSetCurrentMtx(0);
        nr_setup_lighting(m, pm, color, lit * 0.25f, lit >= 4, 0, depth);
        run_baked = 0;
    } else if (!same || run_color != tint || lights) { /* half of r101's scenery is tinted: only the colour changes within a run */
        ge_light_count = -1;
        ge_lighting_on = -1;
        ge_ambient = 0x12345678u;
        ge_diff_bad = 1;
        nr_baked_lighting(color, lights);
        ge_tex_modulate();
        run_baked = nr_color_material_on;
    } else if (run_baked) { /* switched off after the model before: without it the baked colours are ignored */
        sceGuColorMaterial(GU_AMBIENT);
        nr_color_material_on = 1;
    }
    ge_clut_pre();
    nr_dxt_bound = 0;
    ScePspFMatrix4 g;
    dl_model_matrix(&g, ge_view_id ? mv : pm, power_of_two(15 - m->frac));
    ge_matrix43(0x3A, GU_MODEL, &g);
    u32 tris = stat_tris;
    if (level) {
        m->packet_seen = geometry_stamp(level);
        sceGuCallList(m->packet[level].list);
        ge_tex_dxt = m->dxt;
        if (csh_model(m, pm, mv)) {
            for (u32 i = 0; i < m->np; i++) {
                if (m->ent[i]) {
                    csh_part(m, i, level, m->draw[NR_LEVELS * i + level], 0);
                }
            }
            csh_model_end();
        }
        stat_tris += m->packet[level].tris;
        nr_level_draws[level] += m->packet[level].parts;
        nr_level_tris[level] += m->packet[level].tris;
        nr_level_own_parts[level] += m->packet[level].own;
        nr_far_models++;
    } else {
        GXLoadPosMtxImm(mv, 0); /* the box tests and the clipper read it */
        GXSetCurrentMtx(0);
        near_scenery_hit = 0;
        if (nr_part_phase != 2) {
            csh_model(m, pm, mv);
        }
        nr_dxt_bound = m->dxt;
        nr_occ_v = re4_occl_scenery_on() ? v : 0;
        nr_occ_pm = pm;
        nr_submit_rigid(m, mv, depth, power_of_two(-m->frac));
        nr_occ_v = 0;
        csh_model_end();
        near_pass_wanted |= near_scenery_hit;
    }
    if (scenery_lights_used) {
        scenery_lights_clear();
    }
    if (nr_color_material_on) {
        sceGuColorMaterial(0);
        nr_color_material_on = 0;
    }
    sceGuDisable(GU_ALPHA_TEST);
    nr_forget();
    model_shadow_valid = 0;
    matrix_epoch++;
    nr_model_done();
    kick();
    run_end = gu_list->current;
    run_cull = cull;
    run_color = tint;
    if (__builtin_expect(!level && near_scenery_hit && near_pass_on, 0)) { /* as in nr_draw */
        nr_model_state(0, cull, -1);
        nr_model_blend(0);
        nr_cull_put(m, depth);
        near_pass_drawing = proj_dirty = 1;
        stat_near_draws++;
        nr_draw_run(v, pm, mv, 0, 0, 0, color, lit, 0);
        near_pass_drawing = 0;
        proj_dirty = 1;
        nr_model_done();
        run_end = 0;
    }
    tris = stat_tris - tris;
    nr_frame_tris += tris;
    nr_frame_tri_total += tris;
    osd_model_tri_count += tris;
    nr_instances++;
    stat_draws++;
    if (nr_part_phase != 2) {
        sun_shadow_record(m, pm, mv);
    }
}

/* Foot shadow blob (game/foot_shadow.cpp drawShadowParts): one flat textured quad on the floor, black, alpha = the
 * sprite's alpha x `alpha` (GX: TEV colour 0, alpha in = texture x channel; blend src alpha / inv src alpha; z test, no
 * z write, no cull). */
/* batched. The quads of a run of models (ExecOt's two-pass run, or one table) are queued and drawn at nr_shadow_flush
 * with one state setup and one draw per texture. Black blended by its alpha only scales the destination (dst x (1 -
 * a)), so the order among the quads does not matter; the flush comes before the next non-model entry, so later effects
 * still draw over them. r2off bit 0x4000: one setup and draw per quad (the old path). */
#define NR_SHQ 128
static struct {
    const TexObj *tp;
    f32 x, y, z, size;
    u32 a;
} nr_shadow_queue[NR_SHQ];
