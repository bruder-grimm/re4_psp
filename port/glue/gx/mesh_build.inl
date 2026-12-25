/* mesh_build.inl: builds the GE call lists of a model once: texture state and draw per part. Part of gx.c. */
/* one part into the open call list; 0 = cannot be drawn natively */
/* nr_record_fragments: texture state + one PRIM word per strip (strips.py: at most 4000) */
#define FRAG_WORDS 4200
static int nr_record_part(NrMesh *m, const u8 *part, int far, u32 *bytes, u32 *tris, int s16uv,
                          const GeometryEntry **skin_e, int skin)
{
    const u8 *dl = part + 0x20;
    u32 n = *(const u32 *)(part + 0x18);
    if (n < 8) {
        return 1;
    }
    u32 hh = ((u32)dl >> 5) % DL_HASH;
    GeometryEntry *e = geometry_table[hh];
    for (; e; e = e->next) {
        if (e->dl == dl && e->nbytes == n && e->k2 == dl_model_key && e->chk == dl_checksum(dl, n)) {
            break;
        }
    }
    if (!e) {
        if (!(e = dl_load(dl, n))) {
            nr_reject_counts[24]++;
            return 0;
        }
        e->next = geometry_table[hh];
        geometry_table[hh] = e;
    }
    const GeometryHeader *h = e->h;
    if (!h->ni) {
        return 1;
    }
    /* a GE-skinned sidecar entry of a rigid (be_flag 0x4000) model: the full arrays again */
    if (!skin && e->compact) {
        if (!(e = geometry_rigid_twin(e))) {
            nr_reject_counts[25]++;
            return 0;
        }
        h = e->h;
    }
    if (skin ? !e->sk || e->btex : e->compact || e->btex) {
        nr_reject_counts[25]++;
        return 0;
    }
    /* the game's prelit colours, once (as dl_draw) */
    if (!skin && h->col && !e->lit && !e->trimmed && !e->scn) {
        const u8 *ac = *(const u8 *const *)(m->d + 0x0C);
        int vcs = vertex_stride(1, h->flags & 1);
        u8 *o = (u8 *)e->vb + 4;
        for (u32 i = 0; i < h->nv0; i++) {
            *(u32 *)(o + i * vcs) = *(const u32 *)(ac + e->cidx[i] * 4);
        }
        for (u32 i = h->nv0; i < h->nv; i++) {
            *(u32 *)(o + i * vcs) = avg_rgba(*(u32 *)(o + e->par[(i - h->nv0) * 2] * vcs),
                                             *(u32 *)(o + e->par[(i - h->nv0) * 2 + 1] * vcs));
        }
        sceKernelDcacheWritebackRange((void *)e->vb, h->nv * vcs);
        e->lit = 1;
    }
    /* texture: the part's material texture; alpha-texture parts the colour + mask pair, alpha tested */
    u8 flag = part[0x0B], mt = part[0x0C], at = part[0x0E];
    /* GXInitTexObj clears a whole GXTexObj (0x20 bytes, TexObj is 20) */
    union {
        TexObj o;
        u32 gx[8];
    } tu, au;
    TexObj *tp = &tu.o, *ap = &au.o;
    if (!nr_init_texture(tp, m->tpl, m->atpl, mt, s16uv)) {
        nr_reject_counts[26]++;
        return 0;
    }
    ge_clut = 0;
    /* gecycle 7: no texture state, untextured (GE split probe) */
    if ((ge_probe_mode == 7 || ge_probe_mode == 3) && ge_probe_fixed) {
        sceGuDisable(GU_TEXTURE_2D);
        sceGuDisable(GU_ALPHA_TEST);
        goto notex;
    }
    bound_mip_filter = 0;
    if (flag & 4) {
        /* PS2 rooms keep the alpha in the colour texture and `at` names an unrelated texture: no pair, so
           the colour texture alone, alpha tested on its own alpha */
        if (!(nr_init_texture(ap, m->tpl, m->atpl, at, s16uv) && tex_bind_pair(tp, ap)) && !tex_bind_native(tp)) {
            nr_reject_counts[27]++;
            return 0;
        }
        sceGuEnable(GU_ALPHA_TEST);
        sceGuAlphaFunc(GU_GREATER, part[0x14], 0xFF);
        m->cut = 1;
    } else {
        if (!tex_bind_native(tp)) {
            nr_reject_counts[28]++;
            return 0;
        }
        sceGuDisable(GU_ALPHA_TEST);
        m->solid = 1;
    }
    /* no sceGuTexFunc here: its register (201, TFUNC) also holds the colour doubling, which nr_draw sets per draw */
    sceGuEnable(GU_TEXTURE_2D);
    if (__builtin_expect(nr_nearest_filter, 0)) {
        sceGuTexFilter(GU_NEAREST, GU_NEAREST);
    } else {
        /* GU_LINEAR never sampled the levels the bind sends */
        int mip = mip_blend_on ? GU_LINEAR_MIPMAP_LINEAR : GU_LINEAR_MIPMAP_NEAREST;
        sceGuTexFilter(bound_mip_levels > 1 && (mip_filter_on || bound_mip_filter) ? mip : GU_LINEAR, GU_LINEAR);
    }
    sceGuTexWrap(nr_tex_wrap(tp->ws), nr_tex_wrap(tp->wt));
    f32 sx = (f32)tp->w / pow2(tp->w), sy = (f32)tp->h / pow2(tp->h);
    if (h->flags & 2) {
        sceGuTexScale(sx * 128.0f, sy * 128.0f);
        sceGuTexOffset(-128.0f * sx, -128.0f * sy);
    } else {
        sceGuTexScale(sx, sy);
        sceGuTexOffset(0.0f, 0.0f);
    }
notex:
    /* skinned: state only; the draw is per instance (bones), nr_draw */
    if (skin) {
        if (m->frac != h->frac && m->box.nv) {
            nr_reject_counts[29]++;
            return 0;
        }
        m->frac = h->frac;
        m->nrm |= h->flags & 1;
        for (int k = 0; k < 3; k++) {
            if (!m->box.nv || h->bmin[k] < m->box.bmin[k]) {
                m->box.bmin[k] = h->bmin[k];
            }
            if (!m->box.nv || h->bmax[k] > m->box.bmax[k]) {
                m->box.bmax[k] = h->bmax[k];
            }
        }
        m->box.nv = 1;
        *skin_e = e;
        return 1;
    }
    /* vertices: the entry's buffer (coloured models: with the colours), strip when shorter than the list */
    int col = h->col, nrm = h->flags & 1;
    int vt = GU_TEXTURE_16BIT | (nrm ? GU_NORMAL_8BIT : 0) | GU_VERTEX_16BIT | GU_INDEX_16BIT | GU_TRANSFORM_3D |
             (col ? GU_COLOR_8888 : 0);
    int sl = far && e->idx_lod;
    const u16 *ix = e->idx, *st = e->strip;
    u32 ni = h->ni, ns = e->ns;
    if (sl) {
        ix = e->idx_lod;
        ni = h->ni_lod;
        st = e->strip_lod;
        ns = e->ns_lod;
    }
    /* geometry_trim: only the unindexed streams are left (drawn plain) */
    if (e->trimmed) {
        int k = far; /* unv[1] / unv[2] fall back to the level before */
        vt = GU_TEXTURE_16BIT | (e->unvs == 14 ? GU_NORMAL_8BIT : 0) | GU_VERTEX_16BIT | GU_TRANSFORM_3D;
        if (!nr_nodraw && !(ge_probe_mode == 2 && ge_probe_fixed)) {
            sceGuDrawArray(wireframe_on ? GU_LINE_STRIP : e->unprim[k], vt, e->unc[k], 0, e->unv[k]),
                *bytes += e->unc[k] * ge_fetch_bytes(vt);
        }
        col = 0;
        nrm = e->unvs == 14;
    } else if (nr_nodraw)
        ;
    else if (ge_probe_mode == 2 && ge_probe_fixed)
        ; /* gecycle 2: no rigid draws */
    /* strips.py scenery: separate strips, then the single triangles, all sequential; the GE reads on after a PRIM */
    else if (e->scn) {
        const u16 *c = e->scn_cnt[sl];
        u32 k = e->scn_prims[sl] & 0xFFFF, sg = e->scn_prims[sl] >> 16, n = sg;
        sceGuDrawArray(wireframe_on ? GU_LINE_STRIP
                       : k          ? GU_TRIANGLE_STRIP
                                    : GU_TRIANGLES,
                       vt & ~GU_INDEX_16BIT, k ? c[0] : sg, 0, sl ? e->vb_lod : e->vb);
        for (u32 q = 0; q < k; q++) {
            n += c[q];
            if (q) {
                sceGuSendCommandi(4, (wireframe_on ? GU_LINE_STRIP : GU_TRIANGLE_STRIP) << 16 | c[q]);
            }
        }
        if (k && sg) {
            sceGuSendCommandi(4, (wireframe_on ? GU_LINE_STRIP : GU_TRIANGLES) << 16 | sg);
        }
        *bytes += n * ge_fetch_bytes(vt & ~GU_INDEX_16BIT);
    } else if (st && ns < ni) {
        sceGuDrawArray(wireframe_on ? GU_LINE_STRIP : GU_TRIANGLE_STRIP, vt, ns, st, e->vb),
            *bytes += ns * ge_fetch_bytes(vt);
    } else {
        sceGuDrawArray(wireframe_on ? GU_LINE_STRIP : GU_TRIANGLES, vt, ni, ix, e->vb),
            *bytes += ni * ge_fetch_bytes(vt);
    }
    *tris += ni / 3;
    if (m->frac != h->frac && m->box.nv) {
        nr_reject_counts[29]++;
        return 0;
    } /* one model matrix for all parts */
    m->frac = h->frac;
    m->col |= col;
    m->nrm |= nrm;
    if (skin_e) {
        *skin_e = e; /* rigid: the entry (per-part cull) */
    }
    for (int k = 0; k < 3; k++) {
        if (!m->box.nv || h->bmin[k] < m->box.bmin[k]) {
            m->box.bmin[k] = h->bmin[k];
        }
        if (!m->box.nv || h->bmax[k] > m->box.bmax[k]) {
            m->box.bmax[k] = h->bmax[k];
        }
    }
    m->box.nv = 1;
    return 1;
}

/* one GE fragment (CALL list ending in RET) for a part; 0 = cannot. empty: 1 with *out 0 */
static int nr_record_fragments(NrMesh *m, const u8 *part, int far, int skin, int s16uv, u32 **out, u32 *tris,
                               const GeometryEntry **e)
{
    static u32 scratch[FRAG_WORDS] __attribute__((aligned(64)));
    u32 cap = FRAG_WORDS, *buf = scratch, bytes = 0;
    *out = 0;
    *e = 0;
    *tris = 0;
    /* libgu writes the list through the uncached address */
    sceKernelDcacheWritebackInvalidateRange(buf, cap * 4);
    sceGuStart(GU_CALL, buf);
    int outer_dxt = ge_tex_dxt;
    ge_tex_dxt = 0;
    int ok = nr_record_part(m, part, far, &bytes, tris, s16uv, e, skin);
    m->dxt |= ge_tex_dxt;
    ge_tex_dxt = outer_dxt;                /* recorded, not executed */
    u32 used = (u32)sceGuCheckList() + 16; /* bytes written (an offset), the RET to come */
    sceGuFinish();
    for (u32 *p = buf; (*p >> 24) != 0x0B; p++) {
        if ((*p >> 24) == 0xEA) {
            nr_upload_cmds++;
        }
    }
    ge_clut = 0;
    if (!ok || used > cap * 4) {
        if (ok) {
            nr_reject_counts[30]++;
        }
        return 0;
    }
    if (!*e) {
        return 1; /* an empty part */
    }
    if (!(buf = memalign(64, (used + 63) & ~63u))) {
        glue_gx_out_of_memory(); /* or the model stays marked bad: ground missing until the next room */
        return 0;
    }
    memcpy(buf, (void *)((u32)scratch | 0x40000000u), used);
    /* later read and patched through the uncached address */
    sceKernelDcacheWritebackInvalidateRange(buf, (used + 63) & ~63u);
    *out = buf;
    return 1;
}

/* NrMesh.order / grp (see there). Without memory for it the parts are drawn one by one in their own order */
static void nr_group_parts(NrMesh *m)
{
    u32 np = m->np, n = 0;
    if (np < NR_GROUP_MIN) {
        return;
    }
    u32 *key = malloc(np * sizeof *key);
    u16 *order = malloc(np * sizeof *order);
    if (!key || !order) {
        free(key);
        free(order);
        return;
    }
    f32 cell = power_of_two(-m->frac) / NR_GROUP_CELL;
    for (u32 i = 0; i < np; i++) {
        const struct NrPBox *b = &m->pbox[i];
        int x = (int)floorf((b->bmin[0] + b->bmax[0]) * 0.5f * cell), z = (int)floorf((b->bmin[2] + b->bmax[2]) * 0.5f * cell);
        u32 k = b->skip ? ~0u : (u32)b->cutout << 30 | (u32)(x & 0x7F) << 23 | (u32)(z & 0x7F) << 16 | m->state_id[i];
        u32 j = i;
        for (; j > 0 && key[j - 1] > k; j--) { /* insertion: equal keys keep their order */
            key[j] = key[j - 1];
            order[j] = order[j - 1];
        }
        key[j] = k;
        order[j] = (u16)i;
    }
    for (u32 i = 0; i < np && key[i] != ~0u; i++) {
        n += !i || key[i] >> 16 != key[i - 1] >> 16;
    }
    struct NrGroup *g = n ? calloc(n, sizeof *g) : 0;
    if (!g) {
        free(key);
        free(order);
        return;
    }
    m->grp = g--;
    m->ngrp = (u16)n;
    for (u32 i = 0; i < np && key[i] != ~0u; i++) {
        const struct NrPBox *b = &m->pbox[order[i]];
        if (!i || key[i] >> 16 != key[i - 1] >> 16) {
            g++;
            g->first = (u16)i;
            memcpy(g->bmin, b->bmin, sizeof g->bmin);
            memcpy(g->bmax, b->bmax, sizeof g->bmax);
        }
        g->n++;
        for (int a = 0; a < 3; a++) {
            g->bmin[a] = b->bmin[a] < g->bmin[a] ? b->bmin[a] : g->bmin[a];
            g->bmax[a] = b->bmax[a] > g->bmax[a] ? b->bmax[a] : g->bmax[a];
        }
    }
    struct NrPBox *sorted = memalign(64, np * sizeof *sorted);
    if (sorted) {
        m->nsolid = 0;
        for (u32 i = 0; i < np; i++) {
            sorted[i] = m->pbox[order[i]];
            m->nsolid += !sorted[i].skip && !sorted[i].cutout;
        }
        for (u32 i = 0; i < np; i++) {
            order[sorted[i].part] = (u16)i;
        }
        free(m->pbox);
        m->pbox = sorted;
        m->place = order;
    } else {
        free(m->grp);
        m->grp = 0;
        m->ngrp = 0;
        free(order);
    }
    free(key);
}

static void specular_collect(NrMesh *m, const u8 *first); /* specular.inl */
/* per part: rigid a near and a far fragment (texture state + draw), skinned the texture state */
static int nr_build_fragments(NrMesh *m)
{
    const u8 *d = m->d;
    u32 np = *(const u16 *)(d + 0x1A);
    const u8 *part = *(const u8 *const *)(d + 0x1C);
    int s16uv = (*(const u32 *)(d + 0x20) & 0x80000000u) != 0;
    m->np = np;
    m->frag = calloc(NR_LEVELS * np, sizeof *m->frag);
    m->ent = calloc(np, sizeof *m->ent);
    m->ptri = calloc(NR_LEVELS * np, sizeof *m->ptri);
    m->draw = calloc(NR_LEVELS * np, sizeof *m->draw);
    m->state_id = calloc(np, sizeof *m->state_id);
    m->sfrag = calloc(np, sizeof *m->sfrag);
    if (!m->frag || !m->ent || !m->ptri || !m->draw || !m->state_id || !m->sfrag) {
        glue_gx_out_of_memory();
        return 0;
    }
    static u8 cut[65536 / 8]; /* bit per part: alpha-tested */
    memset(cut, 0, (np + 7) >> 3);
    for (u32 i = 0; i < np; i++, part += 0x20 + *(const u32 *)(part + 0x18)) {
        cut[i >> 3] |= (u8)((part[0x0B] & 4 ? 1 : 0) << (i & 7));
        if (*(const u32 *)(part + 0x18) < 8) {
            continue;
        }
        if (!nr_record_fragments(m, part, 0, m->skin, s16uv, &m->frag[NR_LEVELS * i], &m->ptri[NR_LEVELS * i],
                                 &m->ent[i])) {
            return 0;
        }
        const GeometryEntry *e = m->ent[i], *e2;
        if (!e) {
            continue;
        }
        if (!m->skin && e->idx_lod) {
            if (!nr_record_fragments(m, part, 1, 0, s16uv, &m->frag[NR_LEVELS * i + 1], &m->ptri[NR_LEVELS * i + 1],
                                     &e2)) {
                return 0;
            }
        } else {
            m->frag[NR_LEVELS * i + 1] = m->frag[NR_LEVELS * i];
            m->ptri[NR_LEVELS * i + 1] = m->ptri[NR_LEVELS * i];
        }
        /* far2: built like the far list, nr_plain points it at its own stream */
        if (!m->skin && e->unv[2] != e->unv[1]) {
            if (!nr_record_fragments(m, part, 2, 0, s16uv, &m->frag[NR_LEVELS * i + 2], &m->ptri[NR_LEVELS * i + 2],
                                     &e2)) {
                return 0;
            }
            m->ptri[NR_LEVELS * i + 2] = e->unc[2] / 3;
        } else {
            m->frag[NR_LEVELS * i + 2] = m->frag[NR_LEVELS * i + 1];
            m->ptri[NR_LEVELS * i + 2] = m->ptri[NR_LEVELS * i + 1];
        }
        /* (all rigid parts; first: flags 0x20) too big for the offline split: the GE drops a triangle with a vertex
         * outside its 4096-pixel window */
        if (!m->skin) {
            const GeometryEntry *e3;
            u32 t3;
            nr_nodraw = 1;
            int ok = nr_record_fragments(m, part, 0, 0, s16uv, &m->sfrag[i], &t3, &e3);
            nr_nodraw = 0;
            if (!ok) {
                return 0;
            }
        }
        nr_built_verts += e->h->nv;
        nr_built_list_indices += e->h->ni;
        nr_built_strip_indices += e->strip && e->ns < e->h->ni ? e->ns : e->h->ni;
        /* State ends at VTYPE (rigid) or RET (skin). Compare actual commands,
         * including palette/image pointers and UV scale; material ids alone are
         * insufficient. Only skip within this instance, where no external draw
         * can invalidate texture or alpha state. */
        u32 *start = m->frag[NR_LEVELS * i], *end = start;
        while ((*end >> 24) != 0x12 && (*end >> 24) != 0x0B) {
            end++;
        }
        u32 words = end - start;
        for (int l = 0; l < NR_LEVELS; l++) {
            m->draw[NR_LEVELS * i + l] = m->frag[NR_LEVELS * i + l] + words;
        }
        m->state_id[i] = i;
        for (u32 j = 0; j < i; j++) {
            if (m->frag[NR_LEVELS * j] && m->sfrag[i] && m->sfrag[j] &&
                m->draw[NR_LEVELS * j] - m->frag[NR_LEVELS * j] == words &&
                !memcmp(start, m->frag[NR_LEVELS * j], words * 4)) {
                // A shared id also suppresses texture-state calls for clipped parts. Prove
                // their texture-only lists match as well as the rigid fragment prefixes.
                u32 *ca = m->sfrag[i], *cb = m->sfrag[j], *ea = ca, *eb = cb;
                while ((*ea >> 24) != 0x0B) {
                    ea++;
                }
                while ((*eb >> 24) != 0x0B) {
                    eb++;
                }
                if (ea - ca == eb - cb && !memcmp(ca, cb, (ea - ca) * 4)) {
                    m->state_id[i] = m->state_id[j];
                    break;
                }
            }
        }
    }
    specular_collect(m, *(const u8 *const *)(d + 0x1C));
    if (!m->skin && (m->pbox = memalign(64, np * sizeof *m->pbox))) {
        for (u32 i = 0; i < np; i++) {
            struct NrPBox *b = &m->pbox[i];
            const GeometryEntry *e = m->ent[i];
            memset(b, 0, sizeof *b);
            b->part = (u16)i;
            b->skip = !e;
            if (!e) {
                continue;
            }
            memcpy(b->bmin, e->h->bmin, sizeof b->bmin);
            memcpy(b->bmax, e->h->bmax, sizeof b->bmax);
            b->small = e->h->small & 1; /* bit 1: cliptab.py cell table */
            b->cutout = (cut[i >> 3] >> (i & 7)) & 1;
        }
        nr_group_parts(m);
        m->resident = calloc(NR_LEVELS * np, 1);
    }
    return 1;
}
/* 0 = solid, 1 = some parts alpha-tested, 2 = all */
int nr_mesh_cut(const void *mesh)
{
    const NrMesh *m = mesh;
    return !m->cut ? 0 : m->solid ? 1 : 2;
}
