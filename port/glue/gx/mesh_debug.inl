/* mesh_debug.inl: rarely used: first draw of a mesh, probes and dumps. Part of gx.c. */
/* after nr_cull returned 1 for the same model data */
/* A coloured rigid mesh the game draws with one colour: its fragments switch to the entry's plain vertices (no colour,
 * 4 bytes less per vertex) and the GE lighting stays off (device: rigid parts cost 32 ms of GE time).
 * shortcut: decided at the first draw; a later draw that wants the vertex colours gets the constant colour, rebuild the
 * fragments per channel mode if that shows. */
/* A sidecar entry drawn plain from its unindexed streams needs nothing else: keep the head and the streams, free the
 * rest (vb, vb_plain, pidx, idx, strip, cidx, nidx: about 60 % of a village's entries, the full meshes did not fit the
 * heap). The bytes are copied as they are (no format change). Not for big parts (flag 0x20: the clipper reads vb /
 * idx), entries without both streams, or ones with skin data. A later mesh that builds from a trimmed entry draws from
 * the streams too (nr_record_part). */
static NR_COLD void geometry_trim(GeometryEntry *e)
{
    const GeometryHeader *h = e->h;
    if (e->trimmed || (h->flags & 0x30) || e->sk || e->twin || e->packets || e->gpu_skin || !e->unv[0] || !e->unv[1]) {
        return;
    }
    const u8 *s0 = (const u8 *)e->unv[0] - 16; /* the stream section: 16-byte header, near, far */
    u32 nb = (e->unc[0] * e->unvs + 15) & ~15u, fb = e->unv[1] == e->unv[0] ? 0 : (e->unc[1] * e->unvs + 15) & ~15u;
    u32 f2 = e->unv[2] == e->unv[1] ? 0 : (e->unc[2] * e->unvs + 15) & ~15u;
    u32 sec = 16 + nb + fb + f2, size = 32 + sec;
    if (size + 1024 > e->bytes) {
        return;
    }
    u8 *b = memalign(16, size);
    if (!b) {
        return;
    }
    memcpy(b, h, 32);
    memcpy(b + 32, s0, sec);
    sceKernelDcacheWritebackRange(b, size);
    int same = e->unv[1] == e->unv[0], same2 = e->unv[2] == e->unv[1];
    e->unv[0] = b + 48;
    e->unv[1] = same ? e->unv[0] : b + 48 + nb;
    e->unv[2] = same2 ? e->unv[1] : b + 48 + nb + fb;
    /* first draw of the mesh: its fragments are repointed before the GE ever calls them */
    free((void *)h);
    e->h = (const GeometryHeader *)b;
    e->vb = e->vb_plain = 0;
    e->pidx = e->idx = e->idx_lod = e->cidx = e->nidx = e->par = e->strip = e->strip_lod = 0;
    e->ns = e->ns_lod = 0;
    nr_trimmed_count++;
    nr_trimmed_bytes += e->bytes - (size + sizeof *e);
    dl_cache_bytes -= e->bytes - (size + sizeof *e);
    e->bytes = size + sizeof *e;
    e->trimmed = 1;
}

static NR_COLD void nr_plain(NrMesh *m)
{
    for (u32 i = 0; i < NR_LEVELS * m->np; i++) {
        const GeometryEntry *e = m->ent[i / NR_LEVELS];
        u32 l = i % NR_LEVELS;
        /* a level sharing the fragment before it: already patched */
        if (l && m->frag[i] == m->frag[i - 1]) {
            continue;
        }
        /* an unindexed stream without normals (stride 10) only for a mesh without normals, or the GE lights it without
         * normals (r101 ground at half brightness, a light straight above darkened it); stride 14 streams keep them */
        int un = e && e->unv[l] && (!(e->h->flags & 1) || e->unvs == 14);
        if (!m->frag[i] || !e || e->scn || (!un && (!e->vb_plain || !e->h->col))) {
            continue;
        }
        /* gxdbg 200000: keep whole entries (A/B) */
        if (un && !l && !(gx_dbg & 0x200000)) {
            geometry_trim((GeometryEntry *)e);
        }
        u32 *u = (u32 *)((u32)m->frag[i] | 0x40000000u), a = (u32)(un ? e->unv[l] : e->vb_plain);
        /* to the RET: VTYPE without the colour, VADDR (and its BASE) = vb_plain */
        for (; *u >> 24 != 0x0B; u++) {
            if (*u >> 24 == 0x12) {
                *u &= ~((7u << 2) | (un ? ((e->unvs == 14 ? 0 : 3u << 5) | (3u << 11)) : 0));
            } else if (*u >> 24 == 0x01) {
                *u = 0x01000000u | (a & 0xFFFFFF);
                if (u[-1] >> 24 == 0x10) {
                    u[-1] = 0x10000000u | ((a >> 8) & 0xF0000);
                }
            } else if (un && *u >> 24 == 0x04) {
                *u = 0x04000000u | (wireframe_on ? GU_LINE_STRIP : e->unprim[l]) << 16 | e->unc[l];
            }
        }
    }
    m->col = 0;
}
/* litprobe 3 (dark scenes): one-shot light values */
static NR_COLD void dump_lights(const char *w, int nsel, f32 f, int dbl, u32 color, u32 amb)
{
    static int nd;
    if (nr_light_probe != 3 || nd >= 80 || stat_frames < (u32)nr_light_probe_frame) {
        return; /* 3895: the first shot of tour.py */
    }
    nd++;
    glue_log("litd %s nat %d nsel %d f %.2f dbl %d col %08x amb %08x ambc %d %d %d ext %.0f %.0f %.0f mask %02x\n", w,
             native_lights_on, nsel, f, dbl, color, amb, ambient_colors[0].r, ambient_colors[0].g, ambient_colors[0].b,
             selected_extra_ambient[0], selected_extra_ambient[1], selected_extra_ambient[2], channel_light_mask[0]);
    glue_log("litd  split %d lit_c %.0f %.0f %.0f r %.0f\n", split_now(), light_bound_center[0], light_bound_center[1],
             light_bound_center[2], light_bound_radius);
    for (int j = 0; j < nsel; j++) {
        const GeLight *g = &selected_lights[j];
        glue_log("litd  sel %d col %08x att %.3f c %.3g l %.3g q %.3g spot %d cut %.2f pos %.0f %.0f %.0f dir %.2f "
                 "%.2f %.2f\n",
                 j, g->col, g->att, g->c, g->l, g->q, g->spot, g->cut, g->pos[0], g->pos[1], g->pos[2], g->dir[0],
                 g->dir[1], g->dir[2]);
    }
    if (native_lights_on) {
        for (int i = 0; i < 8; i++) {
            if (channel_light_mask[0] & (1u << i)) {
                glue_log("litd  nat %d rgb %d %d %d a %.3g %.3g %.3g k %.3g %.3g %.3g\n", i, native_lights[i].r,
                         native_lights[i].g, native_lights[i].b, native_lights[i].a[0], native_lights[i].a[1],
                         native_lights[i].a[2], native_lights[i].k[0], native_lights[i].k[1], native_lights[i].k[2]);
            }
        }
    }
}
/* (docs/profile.md P1): nr_draw's rare paths live out of line (cold section), so the per-draw body stays small
 * in the 16 KB I-cache (dev_170: 54 I-misses per call) */
static NR_COLD u32 nr_draw_id_begin(void)
{
    ge_ext_gen++; /* nr_model_state: depth / fog / blend no longer known */
    if (!nr_draw_id_on) {
        nr_draw_id_on = 1;
        nr_draw_id_count = 0;
    }
    u32 idp = ++nr_draw_id_count;
    sceGuDisable(GU_BLEND);
    sceGuDisable(GU_DITHER);
    sceGuEnable(GU_FOG);
    sceGuFog(0.0f, 0.001f, (idp & 31) << 3 | ((idp >> 5) & 63) << 10 | 0xF80000u);
    return idp;
}
/* the mesh draws its vertex colours: the game's channel takes them, or PS2 baked colours (col 2: always, unlit) */
#define NR_VCOL(m)     \
    (((m)->col & 2) || \
     ((m)->col && (channel_material_source[0] == 1 || (channel_lighting_on[0] && channel_ambient_source[0] == 1))))
/* first draw: does the game take this mesh's vertex colours? */
static NR_COLD void nr_first_draw(NrMesh *m)
{
    int want = NR_VCOL(m);
    m->vc = want ? 1 : 2;
    for (u32 i = 0; i < m->np; i++) {
        if (m->ent[i]) {
            if (want) {
                nr_vertex_color_bytes += m->ent[i]->bytes;
            } else {
                nr_plain_color_bytes += m->ent[i]->bytes;
            }
        }
    }
    if (!want) {
        nr_plain(m);
    }
}
/* nrvar.txt: the old rigid one-colour shortcut (A/B) */
static NR_COLD void nr_old_rigid_set(int nsel, u32 color, f32 s, int col)
{
    int a[3] = {ambient_colors[0].r, ambient_colors[0].g, ambient_colors[0].b};
    for (int j = 0; j < nsel; j++) {
        u32 c = selected_lights[j].col;
        /* with the distance falloff at the part (far lights lit caves like noon) */
        f32 at = selected_lights[j].att * selected_lights[j].over * 0.7f;
        a[0] += (int)((c & 0xFF) * at);
        a[1] += (int)((c >> 8 & 0xFF) * at);
        a[2] += (int)((c >> 16 & 0xFF) * at);
    }
    GXColor est = {(u8)(a[0] > 255 ? 255 : a[0]), (u8)(a[1] > 255 ? 255 : a[1]), (u8)(a[2] > 255 ? 255 : a[2]), 255};
    u32 c = color_scale(color_scale_ambient(color, est), s);
    /* lighting on with no lights: the stored colours are ignored */
    if (col) {
        set_double_color(0);
        sceGuMaterial(GU_AMBIENT, 0xFFFFFFFFu);
        ge_set_lights(0, c, 1.0f);
    } else {
        ge_lighting_off();
        sceGuColor(c);
    }
}
/* probe: material setup of coloured scenery (litprobe.txt only) */
static NR_COLD void nr_matrix_probe(const NrMesh *m, f32 depth)
{
    static const void *seen[40];
    static int ns;
    int q = 0;
    for (; q < ns && seen[q] != m->d; q++)
        ;
    if (q == ns && ns < 40) {
        seen[ns++] = m->d;
        glue_log("mat %p col %d np %u depth %.0f nch %d ch0 m%d a%d l%d ch1 m%d a%d l%d ch2 m%d a%d l%d ntev %d:", m->d,
                 m->col, m->np, depth, channel_count, channel_material_source[0], channel_ambient_source[0],
                 channel_lighting_on[0], channel_material_source[1], channel_ambient_source[1], channel_lighting_on[1],
                 channel_material_source[2], channel_ambient_source[2], channel_lighting_on[2], tev_stage_count);
        for (int t = 0; t < tev_stage_count && t < 4; t++) {
            glue_log(" [map %d ch %d c %d %d %d %d a %d %d %d %d]", tev_stages[t].map, tev_stages[t].chan,
                     tev_stages[t].ca, tev_stages[t].cb, tev_stages[t].cc, tev_stages[t].cd, tev_stages[t].aa,
                     tev_stages[t].ab, tev_stages[t].ac, tev_stages[t].ad);
        }
        glue_log("\n");
    }
}
/* popl.txt: per frame the drawn instances (model key + position); an instance near the screen centre that is drawn
 * now and not in the frame before (or the reverse) is logged with its depth: pop-in shows as numbers, also on the PSP
 */
typedef struct {
    u32 key, k2;
    f32 depth;
} NrPop;
static NR_COLD void nr_pop_note(const f32 v[3][4], const f32 pm[3][4], u32 k2, f32 depth)
{
    static NrPop buf[2][1024];
    static int n[2], cur;
    static u32 frame;
    if (frame != stat_frames) {
        int p = cur ^ 1;
        if (n[p] && frame == stat_frames - 1) { /* both frames complete and adjacent */
            for (int s = 0; s < 2; s++) {
                NrPop *a = buf[s ? p : cur], *b = buf[s ? cur : p];
                int na = n[s ? p : cur], nb = n[s ? cur : p];
                for (int i = 0; i < na; i++) {
                    int j = 0;
                    for (; j < nb && b[j].key != a[i].key; j++)
                        ;
                    if (j == nb && a[i].k2) {
                        glue_log("popl f %u %s %08x depth %.0f\n", frame, s ? "out" : "in", a[i].k2, a[i].depth);
                    }
                }
            }
        }
        cur ^= 1;
        n[cur] = 0;
        frame = stat_frames;
    }
    /* view-space centre of the model: near the middle of the picture only (edges = turning, not pop-in) */
    f32 x = v[0][0] * pm[0][3] + v[0][1] * pm[1][3] + v[0][2] * pm[2][3] + v[0][3],
        y = v[1][0] * pm[0][3] + v[1][1] * pm[1][3] + v[1][2] * pm[2][3] + v[1][3],
        z = v[2][0] * pm[0][3] + v[2][1] * pm[1][3] + v[2][2] * pm[2][3] + v[2][3];
    if (n[cur] < 1024) {
        int mid = z < -1000.0f && x < -z * 0.4f && -x < -z * 0.4f && y < -z * 0.3f && -y < -z * 0.3f;
        u32 key = k2 ^ (u32)(s32)pm[0][3] * 73856093u ^ (u32)(s32)pm[1][3] * 19349663u ^ (u32)(s32)pm[2][3] * 83492791u;
        buf[cur][n[cur]++] = (NrPop){key, mid ? k2 : 0, depth};
    }
}
static NR_COLD void nr_dump_tris_log(const f32 v[3][4], const f32 pm[3][4], const NrMesh *m, u32 idp, u32 tris,
                                     int skin, int bb_far, f32 depth, f32 k)
{
    /* world position = the model matrix's translation; the camera = -R^T t of the view */
    static u32 cam_logged;
    if (cam_logged != stat_frames) {
        cam_logged = stat_frames;
        glue_log("tcam %.0f %.0f %.0f fwd %.3f %.3f %.3f\n",
                 -(v[0][0] * v[0][3] + v[1][0] * v[1][3] + v[2][0] * v[2][3]),
                 -(v[0][1] * v[0][3] + v[1][1] * v[1][3] + v[2][1] * v[2][3]),
                 -(v[0][2] * v[0][3] + v[1][2] * v[1][3] + v[2][2] * v[2][3]), -v[2][0], -v[2][1], -v[2][2]);
    }
    glue_log("tdump id %u %08x %.0f %.0f %.0f tris %u skin %d bb %d depth %.0f lv %u %u %u %u size %.0f pvs %d\n", idp,
             m->k2, pm[0][3], pm[1][3], pm[2][3], tris, skin, bb_far, depth, nr_draw_level_parts[0],
             nr_draw_level_parts[1], nr_draw_level_parts[2], nr_draw_level_parts[3],
             (f32)(m->box.bmax[0] - m->box.bmin[0] > m->box.bmax[2] - m->box.bmin[2]
                       ? m->box.bmax[0] - m->box.bmin[0]
                       : m->box.bmax[2] - m->box.bmin[2]) *
                 k,
             nr_pvs_cur);
    { /* world box (model box through pm) */
        f32 c[3], h[3];
        for (int i = 0; i < 3; i++) {
            f32 lc[3], lh[3];
            for (int a = 0; a < 3; a++) {
                lc[a] = (m->box.bmin[a] + m->box.bmax[a]) * 0.5f * k;
                lh[a] = (m->box.bmax[a] - m->box.bmin[a]) * 0.5f * k;
            }
            c[i] = pm[i][0] * lc[0] + pm[i][1] * lc[1] + pm[i][2] * lc[2] + pm[i][3];
            h[i] = fabsf(pm[i][0]) * lh[0] + fabsf(pm[i][1]) * lh[1] + fabsf(pm[i][2]) * lh[2];
        }
        glue_log("tbox %08x np %u c %.0f %.0f %.0f h %.0f %.0f %.0f\n", m->k2, m->np, c[0], c[1], c[2], h[0], h[1],
                 h[2]);
    }
}
