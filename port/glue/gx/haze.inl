/* haze.inl: heat haze as on the PS2. Part of gx.c.
 * The PS2 (EspTexSetShimmer 0x1b7db8, EspTransMesh 0x1f39d8) copies the frame at half size, paints the effect's mask
 * into the copy's alpha and draws the copy back on a grid of 4 x 4 points whose texture coordinates move. A GE draw
 * cannot write a texture's alpha, so here the copy is multiplied by the mask, the frame is darkened by the same mask and
 * the copy is added: the same sum. */
#define HAZE_KEY_BYTES 32
static u8 haze_key[HAZE_KEY_BYTES] __attribute__((aligned(32))); /* stands for the copy in imm_bind */
/* the part x0..x1, y0..y1 of the picture so far (PSP pixels) into the copy at half size (the whole height in
 * `rows` rows); its other pixels are undefined */
static void haze_copy(const f32 box[4], int rows, const GeVtx *mask_grid, const u16 *index, int n)
{
    int x0 = (int)box[0] & ~1, y0 = (int)box[1] & ~1, x1 = ((int)box[2] + 1) & ~1, y1 = ((int)box[3] + 1) & ~1;
    int t0 = y0 * rows / SCR_H, t1 = y1 * rows / SCR_H;
    sceGuDrawBufferList(EFB_COPY_PSM, (void *)efb_copy_vram_offset, EFB_COPY_STRIDE);
    sceGuOffset(2048 - EFB_COPY_WIDTH / 2, 2048 - EFB_COPY_HEIGHT / 2);
    sceGuViewport(2048, 2048, EFB_COPY_WIDTH, EFB_COPY_HEIGHT);
    sceGuEnable(GU_SCISSOR_TEST);
    sceGuScissor(x0 / 2, t0, x1 / 2, t1);
    copy_state();
    if (mask_grid) {
        struct S {
            s16 x, y, z;
        } *q = sceGuGetMemory(2 * sizeof *q);
        q[0] = (struct S){(s16)(x0 / 2), (s16)t0, 0};
        q[1] = (struct S){(s16)(x1 / 2), (s16)t1, 0};
        sceGuDisable(GU_TEXTURE_2D);
        sceGuColor(0);
        sceGuDrawArray(GU_SPRITES, GU_VERTEX_16BIT | GU_TRANSFORM_2D, 2, 0, q);
        /* white x the mask's alpha: texture function BLEND between two whites */
        sceGuEnable(GU_TEXTURE_2D);
        sceGuTexEnvColor(0xFFFFFF);
        sceGuTexFunc(GU_TFX_BLEND, GU_TCC_RGBA);
        sceGuEnable(GU_BLEND);
        sceGuBlendFunc(GU_ADD, GU_SRC_ALPHA, GU_FIX, 0, 0);
        sceGuDrawArray(GU_TRIANGLES,
                       GU_TEXTURE_32BITF | GU_COLOR_8888 | GU_VERTEX_32BITF | GU_INDEX_16BIT | GU_TRANSFORM_2D, n, index,
                       mask_grid);
        sceGuBlendFunc(GU_ADD, GU_SRC_COLOR /* as source factor: the target's colour */, GU_FIX, 0, 0);
    } else {
        sceGuEnable(GU_TEXTURE_2D);
    }
    ge_tex_mode(RE4_FB_PSM, 0, 0);
    sceGuTexImage(0, 512, 512, RE4_FB_STRIDE, (void *)(0x04000000u + (u32)gx_draw_fb));
    ge_tex_replace(GU_TCC_RGB);
    sceGuTexFilter(GU_LINEAR, GU_LINEAR);
    sceGuTexWrap(GU_CLAMP, GU_CLAMP);
    sceGuTexFlush();
    textured_strips(x0, y0, x1, y1, x0 / 2, t0, x1 / 2, t1);
    sceGuTexFlush();
    copy_done();
    ge_clut = 0;
    imm_tex_ok = 0;
    efb_copy_owner = haze_key;
    efb_copy_frame = stat_frames;
    efb_copies_made++;
}
/* grid[row][column]: 4 x 4 points in view space (uv: on the mask, colour: the sprite's), move: their shift on the
 * screen, 1 = its whole width or height. m: the sprite's blend and depth test. */
void ge_imm_haze(const GeMode *m, const GeVtx grid[16], const f32 move[16][2], const void *mask)
{
    if (haze_off || !efb_copy_vram_offset || target_corner || nr_draw_id_on) {
        return;
    }
    u32 t0 = imm_timing ? sceKernelGetSystemTimeLow() : 0;
    imm_batch_flush();
    imm_frame_begin();
    if (clear_pending) {
        frame_clear();
    }
    if (!ge_room(4096) || vpool_used + 4 * 16 * sizeof(GeVtx) + 64 > VP_CAP) {
        return;
    }
    imm_enter();
    if (proj_dirty | vp_dirty) {
        apply_view_slow();
    }
    /* the points on the screen: drawn there, as on the PS2, the copy lies exactly on the picture where nothing moves */
    GeVtx *at = ge_vmem(16 * sizeof *at), *dark = ge_vmem(16 * sizeof *dark), *add = ge_vmem(16 * sizeof *add);
    f32 box[4] = {SCR_W, SCR_H, 0, 0};
    u32 seen = 0;
    for (int i = 0; i < 16; i++) {
        const GeVtx *g = grid + i;
        f32 w = projection_type == 0 ? -g->z : 1.0f;
        at[i] = *g;
        if (w < 1.0f) {
            continue;
        }
        seen |= 1u << i;
        f32 x = viewport_center_x + viewport_half_width * (proj[0][0] * g->x + proj[0][2] * g->z + proj[0][3]) / w,
            y = viewport_center_y - viewport_half_height * (proj[1][1] * g->y + proj[1][2] * g->z + proj[1][3]) / w,
            z = ge_depth_center + ge_depth_scale * (ge_depth_row[0] * g->z + ge_depth_row[1]) / w;
        /* far outside the screen: at its margin, the GE does not clip screen coordinates */
        x = x < -SCR_W ? -SCR_W : x > 2 * SCR_W ? 2 * SCR_W : x;
        y = y < -SCR_H ? -SCR_H : y > 2 * SCR_H ? 2 * SCR_H : y;
        at[i].x = x;
        at[i].y = y;
        at[i].z = z < 0.0f ? 0.0f : z > 65535.0f ? 65535.0f : z;
        f32 mx = x + move[i][0] * SCR_W, my = y + move[i][1] * SCR_H;
        add[i].u = mx * 0.5f;
        add[i].v = my * 0.5f;
        box[0] = fminf(box[0], fminf(x, mx));
        box[1] = fminf(box[1], fminf(y, my));
        box[2] = fmaxf(box[2], fmaxf(x, mx));
        box[3] = fmaxf(box[3], fmaxf(y, my));
    }
    box[0] = fmaxf(box[0] - 2, 0);
    box[1] = fmaxf(box[1] - 2, 0);
    box[2] = fminf(box[2] + 2, SCR_W);
    box[3] = fminf(box[3] + 2, SCR_H);
    if (box[0] >= box[2] || box[1] >= box[3]) {
        return;
    }
    u16 *index = ge_vmem(9 * 6 * sizeof *index);
    int n = 0;
    for (int c = 0; c < 9; c++) {
        int a = c / 3 * 4 + c % 3, b = a + 1, d = a + 4, e = a + 5;
        if ((seen >> a & 1) && (seen >> b & 1) && (seen >> d & 1) && (seen >> e & 1)) {
            const u16 q[6] = {(u16)a, (u16)b, (u16)d, (u16)b, (u16)e, (u16)d};
            memcpy(index + n, q, sizeof q);
            n += 6;
        }
    }
    if (!n) {
        return;
    }
    const TexObj *mk = mask;
    if (mk && imm_bind(mk, 0, 1) < 0) {
        mk = 0;
    }
    int additive = m->dst == GE_ONE;
    GeVtx *half = mk ? ge_vmem(16 * sizeof *half) : 0;
    /* where the picture moves by (dx, dy) the mask moves with it: dx, dy in the mask's coordinates, from the sprite's
     * sides on the screen */
    f32 ax = at[3].x - at[0].x, ay = at[3].y - at[0].y, bx = at[12].x - at[0].x, by = at[12].y - at[0].y;
    f32 det = ax * by - ay * bx, inv = seen == 0xFFFF && fabsf(det) > 1.0f ? 1.0f / det : 0.0f;
    f32 au = grid[3].u - grid[0].u, av = grid[3].v - grid[0].v, bu = grid[12].u - grid[0].u,
        bv = grid[12].v - grid[0].v;
    for (int i = 0; i < 16; i++) {
        u32 c = grid[i].c, a = c >> 24;
        if (mk) {
            f32 dx = move[i][0] * SCR_W, dy = move[i][1] * SCR_H;
            f32 s = (dx * by - dy * bx) * inv, t = (ax * dy - ay * dx) * inv;
            half[i] = at[i];
            half[i].x *= 0.5f;
            half[i].y *= 0.5f;
            half[i].z = 0;
            half[i].u = grid[i].u * mk->w;
            half[i].v = grid[i].v * mk->h;
            half[i].c = 0xFFFFFFFFu;
            dark[i] = at[i];
            dark[i].u = (grid[i].u + s * au + t * bu) * mk->w;
            dark[i].v = (grid[i].v + s * av + t * bv) * mk->h;
            /* the copy holds the mask already: x alpha here */
            c = ge_rgba((c & 255) * a / 255, (c >> 8 & 255) * a / 255, (c >> 16 & 255) * a / 255, 255);
        }
        add[i].x = at[i].x;
        add[i].y = at[i].y;
        add[i].z = at[i].z;
        add[i].c = c;
    }
    haze_copy(box, EFB_COPY_HEIGHT, half, index, n);
    const int vt = GU_TEXTURE_32BITF | GU_COLOR_8888 | GU_VERTEX_32BITF | GU_INDEX_16BIT | GU_TRANSFORM_2D;
    imm_enter();
    if (proj_dirty | vp_dirty) {
        apply_view_slow();
    }
    GeMode g = *m;
    g.at = 0;
    g.fl = 0;
    if (mk && !additive) {
        g.op = 1;
        g.src = GE_ZERO;
        g.dst = GE_F_ISA;
        ge_mode_set(&g);
        imm_bind(mk, 0, 1);
        sceGuTexFunc(GU_TFX_MODULATE, GU_TCC_RGBA);
        sceGuDrawArray(GU_TRIANGLES, vt, n, index, dark);
    }
    if (mk) {
        g.op = 1;
        g.src = g.dst = GE_ONE;
    }
    ge_mode_set(&g);
    TexObj copy;
    memset(&copy, 0, sizeof copy);
    copy.img = haze_key;
    if (imm_bind(&copy, 0, 0) > 0) {
        sceGuDrawArray(GU_TRIANGLES, vt, n, index, add);
    }
    imm_draws += 4;
    haze_drawn++;
    if (t0) {
        haze_us += sceKernelGetSystemTimeLow() - t0;
    }
}
