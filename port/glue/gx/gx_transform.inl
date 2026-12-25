/* gx_transform.inl: GX vertex formats, matrices, projection, viewport, scissor. Part of gx.c. */
static u8 fifo_obj[0x80];
void *GXInit(void *base, u32 size)
{
    GX_ENTER();
    (void)base;
    (void)size;
    gu_init();
    return fifo_obj;
}

/* ------------------------------------------------------------------ vertex format state */
/* tracked again for the immediate path (GXBegin: 2D, HUD, manual, codec, text, effects) */
static u8 vertex_desc[26]; /* GX_VA_* -> GX_NONE / DIRECT / INDEX8 / INDEX16 */
typedef struct {
    u8 cnt, type, frac;
} VertexAttrFormat;
static VertexAttrFormat vertex_attr_formats[8][26];
static const u8 *vertex_array_base[26];
static u8 vertex_array_stride[26];
static f32 texture_matrices[10][3][4];
typedef struct {
    u8 func, src;
    u8 mtx;
} TexGen;
static TexGen tex_gens[8];
static int tex_gen_count = 1, channel_count = 1, tev_stage_count = 1;
typedef struct {
    u8 coord, map, chan;
    u8 ca, cb, cc, cd, aa, ab, ac, ad;
    u8 kcsel, kasel;
    u8 cscale, cbias;
} Tev;
static Tev tev_stages[16];
static GXColor tev_registers[4], tev_konst_colors[4];
static TexObj bound_textures[8];
static int bound_texture_valid[8];
/* bumped by the vertex descriptor / format setters (decode_verts' attribute table) */
static u32 vertex_generation = 1;
void GXClearVtxDesc(void)
{
    GX_ENTER();
    for (int a = 0; a < 26; a++) {
        if (vertex_desc[a]) {
            vertex_desc[a] = 0;
            vertex_generation++;
        }
    }
}
void GXSetVtxDesc(int attr, int type)
{
    GX_ENTER();
    if (attr == 25) {
        attr = 10;
    }
    if (attr >= 0 && attr < 26 && vertex_desc[attr] != (u8)type) {
        vertex_desc[attr] = (u8)type;
        vertex_generation++;
    }
}
void GXSetVtxAttrFmt(int fmt, int attr, int cnt, int type, u8 frac)
{
    GX_ENTER();
    if (attr == 25) {
        attr = 10;
        cnt = 1;
    }
    if (fmt >= 0 && fmt < 8 && attr >= 0 && attr < 26) {
        VertexAttrFormat *v = &vertex_attr_formats[fmt][attr];
        if (v->cnt != (u8)cnt || v->type != (u8)type || v->frac != frac) {
            v->cnt = (u8)cnt;
            v->type = (u8)type;
            v->frac = frac;
            vertex_generation++;
        }
    }
}
void GXSetArray(int attr, void *base, u8 stride)
{
    GX_ENTER();
    if (attr == 25) {
        attr = 10;
    }
    if (attr >= 0 && attr < 26) {
        vertex_array_base[attr] = base;
        vertex_array_stride[attr] = stride;
    }
}

/* ------------------------------------------------------------------ matrices, viewport */
/* World-space lighting: commonModelTrans (prep.py) hands over the camera (view) and model matrices of the model it is
 * about to load as position matrix 0 (the product). dl_draw then sets GU_VIEW = view and GU_MODEL = model, and the
 * lights go in as world-space positions (the game's are in view space: camera_matrix_inverse), so the GE light
 * registers stay the same while the camera moves. Any other GXLoadPosMtxImm(0) (rooms, effects) drops the split: view
 * stays the identity, lights in view space. */
static f32 camera_matrix[3][4], model_matrix[3][4], camera_matrix_inverse[3][4];
static u32 camera_epoch;
static int split_pending, split_valid;
/* matrix_epoch: bumped by every position matrix 0 load (dl_draw skips its GU_VIEW / GU_MODEL work while it stays);
 * light_select_epoch: bumped when the selected lights are recomputed */
static u32 matrix_epoch = 1, light_select_epoch = 1;
void glue_gx_view_model(const f32 v[3][4], const f32 m[3][4])
{
    /* the camera is the same for every model of a frame: the inverse is kept */
    static int inv_ok;
    memcpy(model_matrix, m, sizeof model_matrix);
    if (inv_ok && words_equal(camera_matrix, v, sizeof camera_matrix)) {
        split_pending = 1;
        return;
    }
    memcpy(camera_matrix, v, sizeof camera_matrix);
    ++camera_epoch;
    inv_ok = 0;
    f32 a = v[0][0], b = v[0][1], c = v[0][2], d = v[1][0], e = v[1][1], f = v[1][2], g = v[2][0], h = v[2][1],
        i = v[2][2];
    f32 det = a * (e * i - f * h) - b * (d * i - f * g) + c * (d * h - e * g);
    if (det > -1e-12f && det < 1e-12f) {
        split_pending = 0;
        return;
    }
    f32 r = 1.0f / det;
    f32 iv[3][3] = {{(e * i - f * h) * r, (c * h - b * i) * r, (b * f - c * e) * r},
                    {(f * g - d * i) * r, (a * i - c * g) * r, (c * d - a * f) * r},
                    {(d * h - e * g) * r, (b * g - a * h) * r, (a * e - b * d) * r}};
    for (int k = 0; k < 3; k++) {
        for (int j = 0; j < 3; j++) {
            camera_matrix_inverse[k][j] = iv[k][j];
        }
        camera_matrix_inverse[k][3] = -(iv[k][0] * v[0][3] + iv[k][1] * v[1][3] + iv[k][2] * v[2][3]);
    }
    split_pending = 1;
    inv_ok = 1;
}
static inline int split_now(void) { return world_light && split_valid && current_position_matrix == 0; }
void GXLoadPosMtxImm(const f32 m[3][4], u32 id)
{
    GX_ENTER();
    if (id == 0) {
        split_valid = split_pending;
        split_pending = 0;
        matrix_epoch++;
    }
    if (id / 3 < 10) {
        memcpy(position_matrices[id / 3], m, sizeof position_matrices[0]);
    }
}
void GXLoadNrmMtxImm(const f32 m[3][4], u32 id)
{
    GX_ENTER();
    (void)m;
    (void)id;
}
void GXLoadTexMtxImm(const f32 m[][4], u32 id, int type)
{
    GX_ENTER();
    if (id >= 30 && id < 60) {
        int k = (id - 30) / 3;
        memset(texture_matrices[k], 0, sizeof texture_matrices[k]);
        memcpy(texture_matrices[k], m, (type == 1 ? 2 : 3) * 4 * sizeof(f32));
        if (type == 1) {
            texture_matrices[k][2][2] = 1;
        }
    }
}
void GXSetCurrentMtx(u32 id)
{
    GX_ENTER();
    current_position_matrix = id / 3 < 10 ? (int)(id / 3) : 0;
}

void GXSetProjection(const f32 m[4][4], int type)
{
    /* the same projection (per model, per glyph): no batch break */
    if (projection_type == type && words_equal(proj, m, sizeof proj)) {
        gx_call_count++;
        return;
    }
    GX_ENTER();
    /* the letterbox mapping depends on the projection type */
    memcpy(proj, m, sizeof proj);
    if (projection_type != type) {
        state_generation++;
    }
    projection_type = type;
    proj_dirty = 1;
    vp_dirty = 1;
}
void GXGetProjectionv(f32 *p)
{
    GX_ENTER();
    p[0] = (f32)projection_type;
    p[1] = proj[0][0];
    p[3] = proj[1][1];
    p[5] = proj[2][2];
    p[6] = proj[2][3];
    if (projection_type == 0) {
        p[2] = proj[0][2];
        p[4] = proj[1][2];
    } else {
        p[2] = proj[0][3];
        p[4] = proj[1][3];
    }
}
/* mov.c: this frame is gameplay letterbox without a 3D draw */
void glue_band_force(void)
{
    letterbox_now = 1;
    vp_dirty = 1;
}
void GXSetViewport(f32 l, f32 t, f32 w, f32 h, f32 n, f32 f)
{
    GX_ENTER();
    if (vp[0] == l && vp[1] == t && vp[2] == w && vp[3] == h && vp[4] == n && vp[5] == f) {
        return;
    }
    vp[0] = l;
    vp[1] = t;
    vp[2] = w;
    vp[3] = h;
    vp[4] = n;
    vp[5] = f;
    vp_dirty = 1;
}
void GXSetViewportJitter(f32 l, f32 t, f32 w, f32 h, f32 n, f32 f, u32 field)
{
    GX_ENTER();
    (void)field;
    GXSetViewport(l, t, w, h, n, f);
}
void GXGetViewportv(f32 *v)
{
    GX_ENTER();
    memcpy(v, vp, sizeof vp);
}
void GXSetScissor(u32 l, u32 t, u32 w, u32 h)
{
    GX_ENTER();
    if (sc[0] == l && sc[1] == t && sc[2] == w && sc[3] == h) {
        return;
    }
    sc[0] = l;
    sc[1] = t;
    sc[2] = w;
    sc[3] = h;
    vp_dirty = 1;
}
void GXProject(f32 x, f32 y, f32 z, const f32 m[3][4], const f32 *pm, const f32 *v, f32 *sx, f32 *sy, f32 *sz)
{
    GX_ENTER();
    f32 ex = m[0][0] * x + m[0][1] * y + m[0][2] * z + m[0][3];
    f32 ey = m[1][0] * x + m[1][1] * y + m[1][2] * z + m[1][3];
    f32 ez = m[2][0] * x + m[2][1] * y + m[2][2] * z + m[2][3];
    f32 xc, yc, zc, wc;
    if (pm[0] == 0.0f) {
        xc = ex * pm[1] + ez * pm[2];
        yc = ey * pm[3] + ez * pm[4];
        zc = pm[6] + ez * pm[5];
        wc = 1.0f / -ez;
    } else {
        xc = ex * pm[1] + pm[2];
        yc = ey * pm[3] + pm[4];
        zc = ez * pm[5] + pm[6];
        wc = 1.0f;
    }
    *sx = v[2] / 2 + v[0] + wc * xc * v[2] / 2;
    *sy = v[3] / 2 + v[1] - wc * yc * v[3] / 2;
    *sz = v[5] + wc * zc * (v[5] - v[4]);
}
void GXPeekZ(u16 x, u16 y, u32 *z)
{
    GX_ENTER();
    (void)x;
    (void)y;
    *z = 0xFFFFFF;
}
