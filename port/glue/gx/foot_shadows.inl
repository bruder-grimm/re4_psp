/* foot_shadows.inl: foot shadows, collected and drawn together. Part of gx.c. */
static int nr_shadow_queue_count;
static const f32 (*nr_shq_v)[4];
static void nr_draw_shadow_quad(const void *texobj, const f32 v[3][4], f32 x, f32 y, f32 z, f32 size, f32 alpha);
static void sun_shadow_pass(void);       /* sun_shadows.inl */
static void character_shadow_pass(void); /* character_shadows.inl */
void nr_shadow_flush(void)
{
    nr_billboard_flush();
    character_shadow_pass();
    leaves_pass();
    sun_shadow_pass();
    if (!nr_shadow_queue_count) {
        return;
    }
    int n = nr_shadow_queue_count;
    nr_shadow_queue_count = 0;
    static const f32 id[3][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}};
    frame_begin();
    imm_leave();
    nr_model_state(1, 0, 0);
    nr_state_native = 0;
    if (proj_dirty | vp_dirty) {
        apply_view_slow();
    }
    glue_gx_view_model(nr_shq_v, id);
    GXLoadPosMtxImm(nr_shq_v, 0);
    GXSetCurrentMtx(0);
    dl_matrices(15);
    ge_lighting_off();
    sceGuDisable(GU_ALPHA_TEST);
    for (int i0 = 0; i0 < n;) {
        const TexObj *tp = nr_shadow_queue[i0].tp;
        int i1 = i0 + 1;
        while (i1 < n && nr_shadow_queue[i1].tp == tp) {
            i1++;
        }
        ge_clut = 0;
        if (!tex_bind_native(tp)) {
            nr_shadow_miss += i1 - i0;
            i0 = i1;
            continue;
        }
        sceGuEnable(GU_TEXTURE_2D);
        sceGuTexFunc(GU_TFX_MODULATE, GU_TCC_RGBA);
        sceGuTexFilter(GU_LINEAR, GU_LINEAR);
        sceGuTexWrap(GU_CLAMP, GU_CLAMP);
        sceGuTexScale((f32)tp->w / pow2(tp->w), (f32)tp->h / pow2(tp->h));
        sceGuTexOffset(0.0f, 0.0f);
        int nv = (i1 - i0) * 6;
        struct {
            f32 u, v;
            u32 c;
            f32 x, y, z;
        } *q = ge_vmem(nv * 24);
        if (!q) {
            break;
        }
        static const u8 corner[6] = {0, 1, 2, 2, 1, 3}; /* the strip 0 1 2 3 as two triangles */
        for (int k = i0, j = 0; k < i1; k++) {
            for (int c = 0; c < 6; c++, j++) {
                int i = corner[c];
                q[j].u = (f32)(i & 1);
                q[j].v = (f32)(i >> 1);
                q[j].c = nr_shadow_queue[k].a << 24;
                q[j].x = nr_shadow_queue[k].x + ((i & 1) ? nr_shadow_queue[k].size : -nr_shadow_queue[k].size);
                q[j].y = nr_shadow_queue[k].y;
                q[j].z = nr_shadow_queue[k].z + ((i >> 1) ? nr_shadow_queue[k].size : -nr_shadow_queue[k].size);
            }
        }
        ge_vertices_done(q, nv * 24);
        ge_mark_kind(6);
        sceGuDrawArray(GU_TRIANGLES, GU_TEXTURE_32BITF | GU_COLOR_8888 | GU_VERTEX_32BITF | GU_TRANSFORM_3D, nv, 0, q);
        sceGuDisable(GU_TEXTURE_2D);
        stat_draws++;
        nr_shadow_n += i1 - i0;
        i0 = i1;
    }
    matrix_epoch++;
    kick();
}
void nr_shadow_quad(const void *texobj, const f32 v[3][4], f32 x, f32 y, f32 z, f32 size, f32 alpha)
{
    const TexObj *tp = (const TexObj *)texobj;
    if (!tp || !tp->img || alpha <= 0.0f || nr_skip_shadow || nr_draw_id_on) {
        return;
    }
    if (re4_r2off & 0x4000) {
        nr_draw_shadow_quad(texobj, v, x, y, z, size, alpha);
        return;
    }
    if (nr_shadow_queue_count && (nr_shq_v != v || nr_shadow_queue_count == NR_SHQ)) {
        nr_shadow_flush();
    }
    nr_shq_v = v;
    nr_shadow_queue[nr_shadow_queue_count].tp = tp;
    nr_shadow_queue[nr_shadow_queue_count].x = x;
    nr_shadow_queue[nr_shadow_queue_count].y = y;
    nr_shadow_queue[nr_shadow_queue_count].z = z;
    nr_shadow_queue[nr_shadow_queue_count].size = size;
    nr_shadow_queue[nr_shadow_queue_count].a = alpha > 255.0f ? 255u : (u32)alpha;
    nr_shadow_queue_count++;
}
static void nr_draw_shadow_quad(const void *texobj, const f32 v[3][4], f32 x, f32 y, f32 z, f32 size, f32 alpha)
{
    const TexObj *tp = (const TexObj *)texobj;
    static const f32 id[3][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}};
    frame_begin();
    imm_leave();
    /* depth test without write, no cull, src alpha / inv src alpha */
    nr_model_state(1, 0, 0);
    nr_state_native = 0;
    if (proj_dirty | vp_dirty) {
        apply_view_slow();
    }
    glue_gx_view_model(v, id);
    GXLoadPosMtxImm(v, 0);
    GXSetCurrentMtx(0);
    dl_matrices(15);
    ge_lighting_off();
    sceGuDisable(GU_ALPHA_TEST);
    ge_clut = 0;
    if (!tex_bind_native(tp)) {
        nr_shadow_miss++;
        return;
    }
    sceGuEnable(GU_TEXTURE_2D);
    sceGuTexFunc(GU_TFX_MODULATE, GU_TCC_RGBA);
    sceGuTexFilter(GU_LINEAR, GU_LINEAR);
    sceGuTexWrap(GU_CLAMP, GU_CLAMP);
    sceGuTexScale((f32)tp->w / pow2(tp->w), (f32)tp->h / pow2(tp->h));
    sceGuTexOffset(0.0f, 0.0f);
    u32 a = alpha > 255.0f ? 255u : (u32)alpha;
    /* the colour goes in the vertices: sceGuColor would set the GE's material (ambient too) for the next lit model */
    struct {
        f32 u, v;
        u32 c;
        f32 x, y, z;
    } *q = ge_vmem(4 * 24);
    if (!q) {
        return;
    }
    for (int i = 0; i < 4; i++) {
        q[i].u = (f32)(i & 1);
        q[i].v = (f32)(i >> 1);
        q[i].c = a << 24;
        q[i].x = x + ((i & 1) ? size : -size);
        q[i].y = y;
        q[i].z = z + ((i >> 1) ? size : -size);
    }
    ge_vertices_done(q, 4 * 24);
    ge_mark_kind(6);
    sceGuDrawArray(GU_TRIANGLE_STRIP, GU_TEXTURE_32BITF | GU_COLOR_8888 | GU_VERTEX_32BITF | GU_TRANSFORM_3D, 4, 0, q);
    sceGuDisable(GU_TEXTURE_2D);
    matrix_epoch++;
    kick();
    stat_draws++;
    nr_shadow_n++;
}
