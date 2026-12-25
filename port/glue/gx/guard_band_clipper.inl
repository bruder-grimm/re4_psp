/* guard_band_clipper.inl: cuts large parts at the edge of the area the GE can draw. Part of gx.c. */
/* ---- guard-band clipper ----
 * The GE drops a whole triangle when one of its vertices lands outside the +-2048 pixel window around the screen
 * centre. Big ground / wall parts (flags 0x20: the offline split leaves them whole) lose their near triangles: black
 * holes, stretched slabs. Parts whose box leaves the guard band are drawn from here: every triangle is clipped (model
 * space, linear) against the near plane and the four side planes at GUARD_BAND_X / Y x the view pyramid; whole
 * triangles inside go out as one indexed draw, the clipped ones as new vertices (position, texture coordinate, colour,
 * normal interpolated). */
#define NR_CLIP_VERTS 3000
/* nr_clip_part outcode cache (vertices per entry); larger entries test per triangle */
#define NR_OC_MAX 16384

static void nr_cell_draw(u32 vt, const u8 *vb, const u16 *ix, u32 n, const void *state, int *ss)
{
    if (*ss) {
        nr_state_call(state);
        *ss = 0;
    }
    ge_mark_kind(2);
    sceGuDrawArray(GU_TRIANGLES, vt | GU_INDEX_16BIT, n, ix, vb);
    stat_tris += n / 3;
}
/* one clip job (ME, or here when the ring is full); 0: no vertex pool room (the caller draws unclipped) */
static int nr_clip_emit(const MeClip *job, u32 vt, const u8 *vb, int vs, const void *state, int *ss)
{
    u32 ni = job->ni;
    int slot;
    u32 *sub = me_clip_submit(job, vt, &slot); /* ME (or inline) job: outputs + sublist in the ME arena */
    if (sub) {
        ge_mark_kind(2);
        if (*ss) {
            nr_state_call(state);
            *ss = 0;
        } /* exact command prefix shared with state_id */
        u32 *f = gu_list->current; /* the GE must not pass this CALL before the job is done */
        sceGuCallList(sub);
        me_commit(slot, f);
        nr_clip_parts++;
        nr_clip_verts += job->nv <= NR_OC_MAX ? job->nv : 0;
        nr_clip_idx += ni;
        return 1;
    }
    u32 need = ((ni * 2 + 15) & ~15u) + ((NR_CLIP_VERTS * vs + 15) & ~15u);
    /* never the GE list: sceGuGetMemory inside the model's draw hangs the frame */
    if (vpool_used + need > VP_CAP) {
        return 0;
    }
    MeClip c = *job;
    c.keep = ge_vmem(ni * 2);
    c.out = ge_vmem(NR_CLIP_VERTS * vs);
    c.out_cap = NR_CLIP_VERTS;
    c.oc = me_cpu_oc;
    c.poly = me_cpu_poly;
    me_clip_run(&c);
    /* (frame plan N1): give back the unused tail of the NR_CLIP_VERTS reservation (c.out is the last ge_vmem).
     * Without it ~9 CPU clips a frame filled the 256 KB pool (peak 255 KB): later parts drew unclipped (the GE drops
     * triangles past its window) and vpool_writeback walked the untouched space. r2off 0x800: no trim (old). */
    if (!(re4_r2off & 0x800)) {
        u32 end = (u32)((u8 *)c.out - vpool[current_list]) + ((c.nn * vs + 15) & ~15u);
        if (end < vpool_used && end >= vpool_written_back) {
            vpool_used = end; /* never below a writeback mark */
        }
    }
    u16 *keep = c.keep;
    u8 *nv = c.out;
    u32 nk = c.nk, nn = c.nn;
    int use_oc = c.use_oc;
    ge_mark_kind(2);
    if (*ss) {
        nr_state_call(state);
        *ss = 0;
    } /* exact command prefix shared with state_id */
    if (nk) {
        ge_vertices_done(keep, nk * 2);
        sceGuDrawArray(GU_TRIANGLES, vt | GU_INDEX_16BIT, nk, keep, vb);
    }
    if (nn) {
        ge_vertices_done(nv, nn * vs);
        sceGuDrawArray(GU_TRIANGLES, vt, nn, 0, nv);
    }
    nr_clip_parts++;
    nr_clip_tris += nk / 3;
    nr_clip_new += nn / 3;
    nr_clip_verts += use_oc ? c.nv : 0;
    nr_clip_idx += ni;
    stat_tris += nk / 3 + nn / 3;
    return 1;
}

/* the clip job for the part's whole triangle list; its GE vertex type, 0: no list. The planes are those of view_planes
 */
static u32 nr_clip_job(const NrMesh *m, const GeometryEntry *e, int far, f32 k, MeClip *c)
{
    const GeometryHeader *h = e->h;
    int col = h->col && m->vc != 2, nrm = h->flags & 1, vs = vertex_stride(col, nrm);
    const u8 *vb = (const u8 *)(col || !h->col ? e->vb : e->vb_plain);
    far = far && e->idx_lod;
    c->ix = far ? e->idx_lod : e->idx;
    c->ni = far ? h->ni_lod : h->ni;
    c->nv = h->nv;
    if (e->scn && far) {
        vb = e->vb_lod;
        c->nv = e->nv_lod;
    }
    if (!vb || !c->ix || !c->ni) {
        return 0;
    }
    c->vb = vb;
    c->ge_vb = vram_vertices((VramVertices *)&e->clip_vertices[vb == (const u8 *)e->vb_lod], vb, c->nv * vs);
    c->vs = vs;
    c->po = vpos(col, vs);
    c->col = col;
    c->nrm = nrm;
    c->k = k;
    memcpy(c->pl, view_planes.clip_guard, sizeof view_planes.clip_guard);
    for (int a = 0; a < 4; a++) {
        c->pl[4][a] = -position_matrices[current_position_matrix][2][a];
    }
    c->pl[4][3] -= view_planes.near_clip;
    memcpy(c->sp, view_planes.clip_side, sizeof c->sp);
    return GU_TEXTURE_16BIT | (nrm ? GU_NORMAL_8BIT : 0) | GU_VERTEX_16BIT | GU_TRANSFORM_3D |
           (col ? GU_COLOR_8888 : 0);
}

/* Scenery between the game's near plane and near_plane_min (a wall beside a cramped camera: r102's well tunnel showed
 * the void behind it). A cell that reaches into that small part of the view asks for the near pass (renderer_state.inl
 * near_pass_on); nr_draw then draws the model a second time, and only such cells pass here. */
static int near_scenery_hit;
/* one hit is enough for a model, and one model for a frame without the near pass */
static inline int near_reach_open(void)
{
    return near_pass_drawing || (!near_scenery_hit && (near_pass_on || !near_pass_wanted));
}
static int nr_near_reach(const f32 lo[3], const f32 hi[3])
{
    const f32(*m)[4] = position_matrices[current_position_matrix];
    f32 reach[3] = {near_plane_min / proj[0][0], near_plane_min / proj[1][1],
                    (near_plane_min - NEAR_PASS_ZNEAR) * 0.5f};
    f32 mid[3] = {0.0f, 0.0f, (near_plane_min + NEAR_PASS_ZNEAR) * -0.5f};
    for (int r = 2; r >= 0; r--) {
        f32 c = m[r][3] - mid[r], h = reach[r];
        for (int a = 0; a < 3; a++) {
            c += m[r][a] * (lo[a] + hi[a]) * 0.5f;
            h += fabsf(m[r][a]) * (hi[a] - lo[a]) * 0.5f;
        }
        if (fabsf(c) > h) {
            return 0;
        }
    }
    return 1;
}

/* The box of a ground or wall cell nearly always holds the camera, its triangles nearly never come that close: the
 * triangles against that part of the view (a little larger, for the rounding). p: x, y in half screens at depth 1, and
 * the depth. */
static NR_COLD int near_triangle(const f32 p[3][3])
{
    const f32 side = 1.05f, first = 0.95f * NEAR_PASS_ZNEAR, last = 1.05f * near_plane_min;
    for (int a = 0; a < 2; a++) {
        if ((p[0][a] > side * p[0][2] && p[1][a] > side * p[1][2] && p[2][a] > side * p[2][2]) ||
            (-p[0][a] > side * p[0][2] && -p[1][a] > side * p[1][2] && -p[2][a] > side * p[2][2])) {
            return 0;
        }
    }
    /* the triangle's plane: is that part of the view on one side of it? */
    f32 e[3], g[3];
    for (int a = 0; a < 3; a++) {
        e[a] = p[1][a] - p[0][a];
        g[a] = p[2][a] - p[0][a];
    }
    f32 nx = e[1] * g[2] - e[2] * g[1], ny = e[2] * g[0] - e[0] * g[2], nz = e[0] * g[1] - e[1] * g[0];
    f32 plane = nx * p[0][0] + ny * p[0][1] + nz * p[0][2], spread = side * (fabsf(nx) + fabsf(ny));
    f32 low = nz - spread, high = nz + spread;
    return plane >= low * (low < 0.0f ? last : first) && plane <= high * (high < 0.0f ? first : last);
}
static __attribute__((noinline)) int near_triangles(const u8 *positions, u32 stride, const u16 *index, u32 count, f32 k)
{
    const f32(*m)[4] = position_matrices[current_position_matrix];
    const f32 dx = -m[2][0] * k, dy = -m[2][1] * k, dz = -m[2][2] * k, d = -m[2][3];
    for (u32 t = 0; t + 2 < count; t += 3) {
        const s16 *v[3];
        f32 p[3][3];
        for (int a = 0; a < 3; a++) {
            v[a] = (const s16 *)(positions + index[t + a] * stride);
            p[a][2] = dx * v[a][0] + dy * v[a][1] + dz * v[a][2] + d;
        }
        if ((p[0][2] > near_plane_min && p[1][2] > near_plane_min && p[2][2] > near_plane_min) ||
            (p[0][2] < NEAR_PASS_ZNEAR && p[1][2] < NEAR_PASS_ZNEAR && p[2][2] < NEAR_PASS_ZNEAR)) {
            continue;
        }
        for (int r = 0; r < 2; r++) {
            for (int a = 0; a < 3; a++) {
                p[a][r] = proj[r][r] * ((m[r][0] * v[a][0] + m[r][1] * v[a][1] + m[r][2] * v[a][2]) * k + m[r][3]) -
                          proj[r][2] * p[a][2];
            }
        }
        if (near_triangle(p)) {
            return 1;
        }
    }
    return 0;
}

/* The same with a memory: how far the cell's triangles are from the camera, at least. Until the camera has come that
 * much nearer the triangles need no look, whichever way it turns (all cells every frame: 1 ms, PSP, r101 2026-12-23).
 */
static struct NearCell {
    const u16 *index; /* the cell */
    f32 camera[3];    /* in the model's space, where the distance was measured */
    f32 clear_sq;     /* how far the camera may move (squared) until it is measured again */
    f32 reach; /* the near part's size it was measured for: it grows with the field of view and a smaller model */
    int close; /* something is within reach there: look at the triangles every time */
} near_cells[256];
static void near_cells_forget(void) { memset(near_cells, 0, sizeof near_cells); }
static int near_cell_reaches(const u8 *positions, u32 stride, const u16 *index, u32 count, f32 k)
{
    const f32(*m)[4] = position_matrices[current_position_matrix];
    f32 size[3], camera[3];
    for (int a = 0; a < 3; a++) {
        size[a] = m[0][a] * m[0][a] + m[1][a] * m[1][a] + m[2][a] * m[2][a];
        camera[a] = -(m[0][a] * m[0][3] + m[1][a] * m[1][3] + m[2][a] * m[2][3]) / size[a];
    }
    if (fabsf(size[0] - size[1]) > 0.01f * size[0] || fabsf(size[0] - size[2]) > 0.01f * size[0]) {
        return near_triangles(positions, stride, index, count, k); /* distances in its space mean nothing */
    }
    /* the farthest corner of the near part of the view */
    f32 wide = 1.0f / proj[0][0], high = 1.0f / proj[1][1];
    f32 reach = 1.05f * near_plane_min * sqrtf((1.0f + wide * wide + high * high) / size[0]);
    struct NearCell *cell = &near_cells[((u32)index >> 4 ^ (u32)index >> 12) & 255];
    f32 dx = camera[0] - cell->camera[0], dy = camera[1] - cell->camera[1], dz = camera[2] - cell->camera[2];
    if (cell->index == index && reach <= cell->reach && dx * dx + dy * dy + dz * dz < cell->clear_sq) {
        return cell->close && near_triangles(positions, stride, index, count, k);
    }
    f32 nearest_sq = 1e30f;
    for (u32 t = 0; t + 2 < count; t += 3) {
        const s16 *u = (const s16 *)(positions + index[t] * stride);
        const s16 *v = (const s16 *)(positions + index[t + 1] * stride);
        const s16 *w = (const s16 *)(positions + index[t + 2] * stride);
        f32 p[3], e[3], g[3], box_sq = 0.0f;
        for (int a = 0; a < 3; a++) { /* to its box (fminf is a slow library call) */
            int lo = u[a] < v[a] ? u[a] : v[a], hi = u[a] < v[a] ? v[a] : u[a];
            lo = w[a] < lo ? w[a] : lo;
            hi = w[a] > hi ? w[a] : hi;
            f32 below = lo * k - camera[a], above = hi * k - camera[a];
            f32 out = below > 0.0f ? below : above < 0.0f ? above : 0.0f;
            box_sq += out * out;
        }
        if (box_sq >= nearest_sq) {
            continue;
        }
        for (int a = 0; a < 3; a++) { /* and to its plane */
            p[a] = u[a] * k - camera[a];
            e[a] = (v[a] - u[a]) * k;
            g[a] = (w[a] - u[a]) * k;
        }
        f32 nx = e[1] * g[2] - e[2] * g[1], ny = e[2] * g[0] - e[0] * g[2], nz = e[0] * g[1] - e[1] * g[0];
        f32 plane = nx * p[0] + ny * p[1] + nz * p[2], n_sq = nx * nx + ny * ny + nz * nz;
        f32 plane_sq = n_sq > 0.0f ? plane * plane / n_sq : 0.0f;
        f32 far_sq = box_sq > plane_sq ? box_sq : plane_sq;
        nearest_sq = far_sq < nearest_sq ? far_sq : nearest_sq;
    }
    f32 clear = sqrtf(nearest_sq) * 0.99f - reach;
    cell->index = index;
    memcpy(cell->camera, camera, sizeof camera);
    cell->reach = reach;
    cell->close = clear <= 0.0f;
    clear = cell->close ? 0.5f * reach : clear;
    cell->clear_sq = clear * clear;
    return cell->close && near_triangles(positions, stride, index, count, k);
}

/* trisdump.txt: one scenery cell (cliptab.py): how it was drawn: C clipped, I inside, H hidden by the occluders, O off
 * screen */
static NR_COLD void nr_dump_cell(const NrMesh *m, u32 pi, u32 cell, u32 n, char how, const s16 *b, f32 k)
{
    f32 c[3], h[3];
    if (!nr_occ_pm) {
        return;
    }
    for (int r = 0; r < 3; r++) {
        c[r] = nr_occ_pm[r][3];
        h[r] = 0.0f;
        for (int x = 0; x < 3; x++) {
            c[r] += nr_occ_pm[r][x] * (b[x] + b[3 + x]) * 0.5f * k;
            h[r] += fabsf(nr_occ_pm[r][x]) * (b[3 + x] - b[x]) * 0.5f * k;
        }
    }
    glue_log("tcell %08x %u %u %c tris %u c %.0f %.0f %.0f h %.0f %.0f %.0f\n", m->k2, pi, cell, how, n / 3, c[0], c[1],
             c[2], h[0], h[1], h[2]);
}
#define NR_DUMPING (__builtin_expect(nr_dump_tris_frame && stat_frames == nr_dump_tris_frame, 0))
/* A part of a perspective model that may need the clipper (box_view_test.inl measured its box). 1: drawn here, state
 * and all; 0: the caller draws its list. */
static __attribute__((noinline)) int nr_clip_part(const NrMesh *m, u32 pi, const void *state, const GeometryEntry *e,
                                                  int far, f32 k, const BoxView *view)
{
    const GeometryHeader *h = e->h;
    int col = h->col && m->vc != 2, nrm = h->flags & 1, vs = vertex_stride(col, nrm), po = vpos(col, vs);
    const u8 *vb = (const u8 *)(col || !h->col ? e->vb : e->vb_plain);
    const u16 *ix = far && e->idx_lod ? e->idx_lod : e->idx;
    u32 ni = far && e->idx_lod ? h->ni_lod : h->ni;
    if (e->scn && far && e->idx_lod) {
        vb = e->vb_lod;
    }
    int near_test = 0;
    if (!m->dyn) {
        int reach = 0;
        if (-view->nearest < near_plane_min && near_reach_open()) {
            f32 lo[3], hi[3];
            for (int a = 0; a < 3; a++) {
                lo[a] = h->bmin[a] * k;
                hi[a] = h->bmax[a] * k;
            }
            reach = nr_near_reach(lo, hi);
        }
        if (reach && !e->nck) {
            reach = vb && ix && near_cell_reaches(vb + po, vs, ix, ni, k);
            near_scenery_hit |= reach;
        }
        if (near_pass_drawing && !reach) {
            return 1;
        }
        near_test = reach;
    }
    if (!box_needs_clip(view)) {
        return 0;
    }
    /* the loop lives in me_task.c (me_clip_run): the same code on the ME or here */
    MeClip c;
    u32 vt = nr_clip_job(m, e, far, k, &c);
    if (!vt) {
        return 0;
    }
    vb = c.ge_vb; /* ix, ni, vs: the same lists the near test above read */
    int ss = 1;
    if (e->nck && !(far && e->idx_lod) && !(re4_r2off & 0x400000)) {
        /* cliptab.py cells. Inside cells draw straight from idx (runs of neighbours merged), outside cells are
         * skipped, only straddling cells are clipped (c.nv = 0: per-triangle tests, no pass over the whole part's
         * vertices). Device PS2 data before: ~95 % of the clipper's triangles needed nothing. r2off 0x400000: whole
         * part (old) */
        /* past the solid fog a cell has the colour of everything behind it */
        f32 fog_z = fog_ramp_on() ? -fog_ge_end : -1e30f;
        BoxView cells[BOX_RUN];
        const u8 *cp = e->ck;
        /* the open run of inside cells / of straddling cells (one draw / one clip job each) */
        u32 r0 = 0, rn = 0, c0 = 0, cn = 0;
        c.nv = 0;
        for (u32 i = 0; i <= e->nck; i++, cp += 20) {
            u32 first = i < e->nck ? ((const u32 *)cp)[0] : ni, cnt = i < e->nck ? ((const u32 *)cp)[1] : 0;
            int cls = 3; /* 0 inside, 1 to clip, 2 not seen, 3 the end */
            if (i < e->nck) {
                if (i % BOX_RUN == 0) {
                    box_view_boxes(cp + 8, 20, e->nck - i < BOX_RUN ? e->nck - i : BOX_RUN, cells);
                }
                const BoxView *cell = &cells[i % BOX_RUN];
                cls = cell->edge < -0.5f || cell->nearest < fog_z || -cell->farthest < view_planes.near_clip
                          ? 2
                          : box_needs_clip(cell);
            }
            if (near_test && cls < 2 && near_reach_open()) {
                int reach = 0;
                if (-cells[i % BOX_RUN].nearest < near_plane_min) {
                    const s16 *b = (const s16 *)(cp + 8);
                    f32 lo[3] = {b[0] * k, b[1] * k, b[2] * k}, hi[3] = {b[3] * k, b[4] * k, b[5] * k};
                    reach = nr_near_reach(lo, hi) && near_cell_reaches(c.vb + po, vs, ix + first, cnt, k);
                }
                if (reach) {
                    near_scenery_hit = 1;
                } else if (near_pass_drawing) {
                    cls = 2;
                }
            }
            if (cls < 2 && i < e->nck && nr_occ_v) { /* occlusion (occl.c) per cell */
                const s16 *b = (const s16 *)(cp + 8);
                f32 lo[3] = {b[0] * k, b[1] * k, b[2] * k}, hi[3] = {b[3] * k, b[4] * k, b[5] * k};
                if (re4_occl_scenery_hidden(nr_occ_v, nr_occ_pm, lo, hi)) {
                    if (NR_DUMPING) {
                        nr_dump_cell(m, pi, i, cnt, 'H', b, k);
                    }
                    cls = 2;
                    nr_occl_cells_hidden++;
                }
            }
            if (NR_DUMPING && i < e->nck) {
                nr_dump_cell(m, pi, i, cnt, "ICO"[cls], (const s16 *)(cp + 8), k);
            }
            if (rn && (cls != 0 || r0 + rn != first)) {
                nr_cell_draw(vt, vb, ix + r0, rn, state, &ss);
                rn = 0;
            }
            if (cn && (cls != 1 || c0 + cn != first)) {
                c.ix = ix + c0;
                c.ni = cn;
                /* no room: unclipped */
                if (!nr_clip_emit(&c, vt, vb, vs, state, &ss)) {
                    nr_cell_draw(vt, vb, ix + c0, cn, state, &ss);
                }
                cn = 0;
            }
            if (cls == 0) {
                nr_cells_inside++;
                if (!rn) {
                    r0 = first;
                }
                rn += cnt;
            } else if (cls == 1) {
                nr_cells_clipped++;
                if (!cn) {
                    c0 = first;
                }
                cn += cnt;
            } else if (cls == 2) {
                nr_cells_outside++;
            }
        }
        return 1;
    }
    return nr_clip_emit(&c, vt, vb, vs, state, &ss);
}
