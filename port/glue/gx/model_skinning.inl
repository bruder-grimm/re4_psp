/* model_skinning.inl: bone matrices and model matrices on the GE. Part of gx.c. */
static __attribute__((noinline)) void skin_draw(const GeometryEntry *e, const u8 *pal, int lod, int vt, int frac)
{
    ((GeometryEntry *)e)->skin_seen[lod != 0] = geometry_stamp(0);
    if (e->gpu_skin && !(e->skin_resident >> (lod != 0) & 1)) {
        geometry_want_skin((GeometryEntry *)e, lod != 0);
    }
    if (e->gpu_skin && ge_probe_mode != 1 && ge_probe_mode != 4 && sk_packet_emit((GeometryEntry *)e, pal, lod, frac)) {
        return;
    }
    /* per palette entry a 16-word GE sub-list: BOFS (slot m % 8), 12 BONE, RET (game/trans.cpp re4BoneWords) */
    const u32 *bw = (const u32 *)(pal + 16); /* from RAM: these draws have no BONE_GAP */
    const SkinHeader *sk = e->sk;
    const u8 *base = (const u8 *)e->h;
    u32 n0 = lod ? sk->nb_full : 0, n1 = lod ? sk->nb_full + sk->nb_lod : sk->nb_full, np = ((const u32 *)pal)[1];
    SKIN_TIME(u32 t0 = sceKernelGetSystemTimeLow();)
    for (u32 q = n0; q < n1; q++) {
        const SkinBatch *b = &sk->b[q];
        SKIN_TIME(u32 tb = sceKernelGetSystemTimeLow();)
        for (u32 j = 0; j < b->nw; j++) {
            if (b->mats[j] == 0xFFFF) {
                continue; /* slot unused in this batch (gemodel.py stable slots) */
            }
            u32 mi = b->mats[j] < np ? b->mats[j] : 0;
            /* a block holds all its uploads */
            if (ge_bone[j].pal == pal && ge_bone[j].mi == mi && ge_bone[j].frame == stat_frames &&
                ge_bone[j].frac == (u32)frac) {
                skin_bones_skipped++;
                continue;
            }
            ge_bone[j].pal = pal;
            ge_bone[j].mi = mi;
            ge_bone[j].frame = stat_frames;
            ge_bone[j].frac = (u32)frac;
            skin_bones_sent++;
            u32 *p = (u32 *)gu_list->current; /* the list is uncached (libgu): every word is a bus write */
            const u32 *ent = bw + mi * 16;
            /* the entry's own BOFS: BASE + CALL, the GE reads the 12 words in place */
            if (j == mi % 8) {
                u32 a = (u32)ent & 0x0FFFFFFFu;
                p[0] = 0x10000000u | ((a >> 8) & 0xF0000u);
                p[1] = 0x0A000000u | (a & 0xFFFFFFu);
                gu_list->current = (void *)(p + 2);
                /* another slot (two matrices of one residue in the batch): our BOFS, then CALL past the entry's own */
            } else {
                u32 a = (u32)(ent + 1) & 0x0FFFFFFFu;
                p[0] = 0x2A000000u | j * 12;
                p[1] = 0x10000000u | ((a >> 8) & 0xF0000u);
                p[2] = 0x0A000000u | (a & 0xFFFFFFu);
                gu_list->current = (void *)(p + 3);
            }
        }
        SKIN_TIME(skin_bones_us += sceKernelGetSystemTimeLow() - tb;)
        if (ge_probe_mode != 4 && ge_probe_mode != 1) {
            if (e->gpu_skin) {
                sceGuCallList(e->gpu_skin[q].draw);
            } else if (!sk->strips) {
                sceGuDrawArray(wireframe_on ? GU_LINE_STRIP : GU_TRIANGLES,
                               (sk->unindexed ? vt & ~GU_INDEX_16BIT : vt) | GU_WEIGHTS(b->nw) | GU_WEIGHT_8BIT,
                               b->nidx, sk->unindexed ? 0 : base + b->idx_off, base + b->vb_off);
            }
            u32 tris = b->nidx / 3;
            stat_tris += tris;
            stat_tris_by_kind[1] += tris;
            /* This native format is fixed: avoid the generic format decoder in
             * the hot loop just to maintain a diagnostic byte counter. */
            stat_bytes_by_kind[1] += b->nidx * (2 + ((b->nw + 1) & ~1u) + (e->h->flags & 1 ? 14 : 10));
        }
        skin_batch_count++;
    }
    SKIN_TIME(skin_draw_us += sceKernelGetSystemTimeLow() - t0;)
}
/* ---- GE command blocks ---- */
/* GU_MODEL: the position matrix, s16 / 2^frac read by the GE as s16 / 32768; GU_VIEW = the camera for a split model */
static inline void dl_model_matrix(ScePspFMatrix4 *g, const f32 m[3][4], f32 k)
{
    g->x.x = m[0][0] * k;
    g->x.y = m[1][0] * k;
    g->x.z = m[2][0] * k;
    g->x.w = 0;
    g->y.x = m[0][1] * k;
    g->y.y = m[1][1] * k;
    g->y.z = m[2][1] * k;
    g->y.w = 0;
    g->z.x = m[0][2] * k;
    g->z.y = m[1][2] * k;
    g->z.z = m[2][2] * k;
    g->z.w = 0;
    g->w.x = m[0][3];
    g->w.y = m[1][3];
    g->w.z = m[2][3];
    g->w.w = 1;
}

/* (M1): the 13 GE words of a 4x3 matrix (num: 0x3A world, 0x3C view; data command is num + 1, 24 bits of
 * each float, columns x y z w as sceGuSetMatrix sends them). staticoff 2: sceGuSetMatrix (old). */
static inline void ge_matrix43(u32 num, int gu_type, const ScePspFMatrix4 *g)
{
    if (__builtin_expect(re4_staticoff & 2, 0)) {
        sceGuSetMatrix(gu_type, g);
        return;
    }
    /* 16 floats: x.xyzw, y.xyzw, z.xyzw, w.xyzw (memcpy: no aliasing read) */
    u32 w[16];
    memcpy(w, g, sizeof w);
    u32 *p = gu_list->current, data = (num + 1) << 24;
    p[0] = num << 24;
    for (int c = 0; c < 4; c++) {
        p[1 + c * 3] = data | w[c * 4] >> 8;
        p[2 + c * 3] = data | w[c * 4 + 1] >> 8;
        p[3 + c * 3] = data | w[c * 4 + 2] >> 8;
    }
    gu_list->current = p + 13;
}
static void dl_matrices(int frac)
{
    static u32 mtx_ep_set;
    static int mtx_fr_set = -1, mtx_sp_set = -1, mtx_cur_set = -1;
    if (model_shadow_valid && model_dirty && mtx_ep_set == matrix_epoch && mtx_fr_set == frac &&
        mtx_sp_set == split_now() && mtx_cur_set == current_position_matrix && ge_view_id == !mtx_sp_set) {
        /* the GE already holds this part's model / view matrices (the parts of one model): nothing to build or compare
         */
    } else {
        int split = split_now();
        mtx_ep_set = matrix_epoch;
        mtx_fr_set = frac;
        mtx_sp_set = split;
        mtx_cur_set = current_position_matrix;
        f32(*m)[4] = split ? model_matrix : position_matrices[current_position_matrix];
        f32 k = power_of_two(15 - frac);
        ScePspFMatrix4 g;
        dl_model_matrix(&g, m, k);
        static ScePspFMatrix4 lastm;
        static u32 sent_view_epoch;
        ScePspFMatrix4 gv;
        if (split) { /* GU_VIEW = the camera */
            int reload = ge_view_id || !model_shadow_valid;
            if (reload || sent_view_epoch != camera_epoch) {
                gv.x.x = camera_matrix[0][0];
                gv.x.y = camera_matrix[1][0];
                gv.x.z = camera_matrix[2][0];
                gv.x.w = 0;
                gv.y.x = camera_matrix[0][1];
                gv.y.y = camera_matrix[1][1];
                gv.y.z = camera_matrix[2][1];
                gv.y.w = 0;
                gv.z.x = camera_matrix[0][2];
                gv.z.y = camera_matrix[1][2];
                gv.z.z = camera_matrix[2][2];
                gv.z.w = 0;
                gv.w.x = camera_matrix[0][3];
                gv.w.y = camera_matrix[1][3];
                gv.w.z = camera_matrix[2][3];
                gv.w.w = 1;
                ge_matrix43(0x3C, GU_VIEW, &gv);
                sent_view_epoch = camera_epoch;
            }
            ge_view_id = 0;
        } else if (!ge_view_id) {
            ScePspFMatrix4 id;
            gumLoadIdentity(&id);
            sceGuSetMatrix(GU_VIEW, &id);
            ge_view_id = 1;
        }
        if (!(model_shadow_valid && model_dirty && words_equal(&g, &lastm, sizeof g))) {
            ge_matrix43(0x3A, GU_MODEL, &g);
            lastm = g;
            model_shadow_valid = 1;
        }
        model_dirty = 1;
    }
}

/* the draw's bounding sphere in the GE light space (the space GU_MODEL maps to, dl_matrices) for ge_lit_set's
 * directional lights */
static void set_light_bound(const GeometryHeader *b, f32 grow)
{
    /* (L1): all infos of one model (one light load = one light_select_epoch) take the first info's bound_textures, so
     * their light registers are equal and ge_set_lights skips the resend. staticoff 1: a bound_textures per info (old).
     */
    static u32 bound_epoch, bound_frame;
    static f32 bound_r = -1.0f;
    int share = !(re4_staticoff & 1) && light_directional_threshold >= 1.0f;
    if (share && bound_epoch == light_select_epoch && bound_frame == stat_frames && bound_r >= 0.0f) {
        light_bound_radius = bound_r;
        return;
    }
    bound_r = -1.0f;
    if (light_directional_threshold <= 0.0f || !b->nv) {
        light_bound_radius = -1.0f;
        return;
    }
    f32(*m)[4] = split_now() ? model_matrix : position_matrices[current_position_matrix];
    f32 k = power_of_two(-b->frac), c[3], e[3];
    for (int i = 0; i < 3; i++) {
        c[i] = (b->bmin[i] + b->bmax[i]) * 0.5f * k;
        e[i] = (b->bmax[i] - b->bmin[i]) * 0.5f * k;
    }
    f32 sm = 0.0f;
    for (int j = 0; j < 3; j++) {
        f32 l = m[0][j] * m[0][j] + m[1][j] * m[1][j] + m[2][j] * m[2][j];
        if (l > sm) {
            sm = l;
        }
    }
    for (int i = 0; i < 3; i++) {
        light_bound_center[i] = m[i][0] * c[0] + m[i][1] * c[1] + m[i][2] * c[2] + m[i][3];
    }
    light_bound_radius = sqrtf(sm * (e[0] * e[0] + e[1] * e[1] + e[2] * e[2])) * grow;
    bound_epoch = light_select_epoch;
    bound_frame = stat_frames;
    bound_r = light_bound_radius;
}

/* after a block: the GE state it set is unknown to the shadows (lights and matrices excepted) */
static void mesh_forget(void)
{
    state_shadow_valid = texture_shadow_valid = texscale_shadow_valid = 0;
    ge_lighting_on = ge_double_color = -1;
    ge_diff_bad = 1;
    ge_ambient = 1;
    ge_clut = 0;
    memset(ge_bone, 0, sizeof ge_bone);
}
/* after native fragments: they set texture, CLUT, texture scale and the alpha test only (nr_draw turns the alpha test
 * off) */
static void nr_forget(void)
{
    /* nr_draw wrote register 201 (TFUNC) itself (texture function + 2x) */
    texture_shadow_valid = texscale_shadow_valid = 0;
    ge_clut = 0;
    ge_double_color = -1;
    if (alpha_test_on) {
        alpha_state_dirty = 1;
    }
}
void glue_gx_view_model(const f32 v[3][4], const f32 m[3][4]);

/* No runtime GX consumer remains. Runtime lists are only the debug shapes in dbmodule.cpp;
 * their GXCallDisplayList calls are dropped too. Native model keys use disc display lists. */
