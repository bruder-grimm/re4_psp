/* mesh_culling.inl: which meshes are in view, and their distance. Part of gx.c. */
/* nr_cull: the model box against the frustum before the caller sets up lights (trans.cpp: LightSetModel only for
 * visible models). 0 culled, 1 visible, -1 no mesh. Keeps the mesh and its nearest-corner depth for nr_draw. */
static NrMesh *nr_culled_mesh;
static f32 nr_culled_depth;
int nr_cull_prepared(const f32 mv[3][4], void *mesh, int skin)
{
    nr_budget_frame();
    NrMesh *m = mesh;
    nr_culled_mesh = m;
    if (!m) {
        nr_reject_counts[23]++;
        return -1;
    }
    GXLoadPosMtxImm(mv, 0);
    GXSetCurrentMtx(0);
    f32 k = power_of_two(-m->frac);
    f32 lo[3] = {m->box.bmin[0] * k, m->box.bmin[1] * k, m->box.bmin[2] * k},
        hi[3] = {m->box.bmax[0] * k, m->box.bmax[1] * k, m->box.bmax[2] * k};
    int out;
    nr_small_hit = 0;
    if (skin) {
        // The bind-pose box may miss posed parts such as Leon's hair. Only
        // test the expanded root box, and use the root depth for skin LOD.
        f32 extent = hi[0] - lo[0], unusedDepth;
        for (int axis = 1; axis < 3; ++axis) {
            if (hi[axis] - lo[axis] > extent) {
                extent = hi[axis] - lo[axis];
            }
        }
        f32 radius = 3.0f * extent > 2200.0f ? 3.0f * extent : 2200.0f;
        for (int axis = 0; axis < 3; ++axis) {
            lo[axis] = -radius;
            hi[axis] = radius;
        }
        out = box_test(lo, hi, 0, &unusedDepth);
        nr_culled_depth = -mv[2][3];
    } else {
        if (projection_type == 0) {
            BoxView box;
            view_planes_set(k);
            box_view_boxes(m->box.bmin, 0, 1, &box);
            nr_culled_depth = -box.nearest;
            out = box_out_of_view(&box, 0);
        } else {
            out = box_test(lo, hi, 0, &nr_culled_depth);
        }
        if (m->dyn) {
            out = 0;  // CPU-posed: retain depth, but the bind box cannot cull it.
        }
        if (!out && !m->dyn && nr_culled_depth > dl_lod_dist) {
            // Far scenery under roughly three pixels on the PSP screen.
            f32 e = 0.0f, sc = mv[0][0] * mv[0][0] + mv[1][0] * mv[1][0] + mv[2][0] * mv[2][0];
            for (int axis = 0; axis < 3; ++axis) {
                e += (hi[axis] - lo[axis]) * (hi[axis] - lo[axis]);
            }
            f32 ratio_sq = projection_type == 0 ? nr_scenery_ratio_sq : 80.0f * 80.0f;
            if (nr_culled_depth * nr_culled_depth > e * sc * ratio_sq) {
                nr_small++;
                out = 1;
                nr_small_hit = 1;
            }
        }
    }
    /* world position: the view's R^T (mv t - view t) */
    if (out && nr_dump_tris_frame && stat_frames == nr_dump_tris_frame) {
        const f32(*v)[4] = (const f32(*)[4])osd_camera;
        f32 t[3] = {mv[0][3] - v[0][3], mv[1][3] - v[1][3], mv[2][3] - v[2][3]};
        glue_log("tcull %08x %.0f %.0f %.0f %s depth %.0f skin %d\n", m->k2,
                 v[0][0] * t[0] + v[1][0] * t[1] + v[2][0] * t[2], v[0][1] * t[0] + v[1][1] * t[1] + v[2][1] * t[2],
                 v[0][2] * t[0] + v[1][2] * t[1] + v[2][2] * t[2], nr_small_hit ? "small" : "frustum", nr_culled_depth,
                 skin);
    }
    if (out) {
        stat_culled++;
        nr_culled++;
        nr_culled_mesh = 0;
        return 0;
    }
    return 1;
}
int nr_cull(const f32 mv[3][4], const void *d, const void *tpl, const void *atpl, int skin)
{
    nr_budget_frame();
    return nr_cull_prepared(mv, nr_find_mesh(d, tpl, atpl, skin), skin);
}

/* two-pass render (trans.cpp NatModelCull / NatModelDraw, docs/profile.md P1.3): the cull pass keeps each visible
 * info's mesh and depth, the draw pass puts them back before nr_draw */
void *nr_cull_take(f32 *depth)
{
    void *m = nr_culled_mesh;
    *depth = nr_culled_depth;
    nr_culled_mesh = 0;
    return m;
}
void nr_cull_put(void *mesh, f32 depth)
{
    nr_culled_mesh = (NrMesh *)mesh;
    nr_culled_depth = depth;
}
