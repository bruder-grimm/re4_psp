/* mesh_cache.inl: finds or builds the mesh of a model, also for models the CPU animates. Part of gx.c. */
/* sets dl_model_key, the sidecar key of this model's parts (glue_gx_model_arrays) */
static void nr_set_model_key(const u8 *md)
{
    /* first part: its list's stamp carries the model key (gemodel.py STAMP) */
    const u8 *p0 = *(const u8 *const *)(md + 0x1C);
    if (p0 && *(const u16 *)(md + 0x1A) && *(const u32 *)(p0 + 0x18) >= 12 && *(const u32 *)(p0 + 0x20) == DL_STAMP) {
        dl_model_key = *(const u32 *)(p0 + 0x28);
    } else {
        const u8 *vtx = *(const u8 *const *)(md + 0x30), *tex = *(const u8 *const *)(md + 0x10);
        u32 nv = *(const u16 *)(md + 0x38);
        dl_model_key = fnv1a_hash(tex, 4, fnv1a_hash(vtx, (nv < 4 ? nv : 4) * 8, 0x811C9DC5u));
        stat_dl_hashes++;
    }
}
/* what the mesh was made from: the model and the textures of its palettes. Sets dl_model_key */
static u32 nr_content_key(const void *d, const void *tpl, const void *atpl)
{
    nr_set_model_key(d);
    u32 key = dl_model_key;
    const u8 *sets[2] = {tpl, atpl};
    for (int s = 0; s < 2; s++) {
        const u8 *const *desc = sets[s] ? *(const u8 *const *const *)(sets[s] + 8) : 0;
        for (u32 i = 0, n = desc ? *(const u32 *)(sets[s] + 4) : 0; i < n; i++) {
            const u32 *th = (const u32 *)desc[i * 2];
            if (!th) {
                continue;
            }
            key = (key ^ th[0]) * 0x01000193u; /* height, width */
            if (th[5] == TEX_STAMP) {
                key = (key ^ th[6]) * 0x01000193u;
            } else if (th[2]) {
                key = fnv1a_hash((const u8 *)th[2], 32, key);
            }
        }
    }
    return key;
}
/* The cache finds a mesh by the addresses of the model and its textures. A load can put another model at the same
 * place: most converted item models have one of a few sizes, so the examined item kept the shape of the one before. */
static void nr_meshes_rewritten(const u8 *a, u32 len)
{
    for (int i = 0; i < NR_HASH; i++) {
        for (NrMesh *m = nr_mesh_table[i]; m; m = m->next) {
            m->rewritten |= (u32)((const u8 *)m->d - a) < len || (u32)((const u8 *)m->tpl - a) < len ||
                            (m->atpl && (u32)((const u8 *)m->atpl - a) < len);
        }
    }
}
static NrMesh *nr_find_mesh(const void *d, const void *tpl, const void *atpl, int skin)
{
    u32 hh = ((u32)d >> 5 ^ (u32)tpl >> 4) % NR_HASH;
    NrMesh *m = nr_mesh_table[hh];
    for (; m; m = m->next) {
        if (m->d == d && m->tpl == tpl && m->atpl == atpl && m->skin == skin && m->tchg == nr_texchange_hash) {
            if (__builtin_expect(m->rewritten, 0)) {
                if (nr_content_key(d, tpl, atpl) != m->content) {
                    continue; /* kept: the lists of this frame may use it, and the model may come back */
                }
                m->rewritten = 0;
            }
            return m->bad ? 0 : m;
        }
    }
    m = calloc(1, sizeof *m);
    if (!m) {
        glue_gx_out_of_memory();
        return 0;
    }
    m->d = d;
    m->tpl = tpl;
    m->atpl = atpl;
    m->skin = skin;
    m->tchg = nr_texchange_hash;
    m->next = nr_mesh_table[hh];
    nr_mesh_table[hh] = m;
    m->content = nr_content_key(d, tpl, atpl); /* and dl_model_key for the parts */
    const u8 *md = d;
    u32 why0[32];
    memcpy(why0, nr_reject_counts, sizeof why0);
    if (!nr_build_fragments(m)) {
        m->bad = 1;
        nr_bad_count++;
        {
            static int nb;
            if (nb++ < 40) {
                int w = -1;
                for (int i = 0; i < 32; i++) {
                    if (nr_reject_counts[i] != why0[i]) {
                        w = i;
                    }
                }
                glue_log("nrbad d %p k2 %08x np %u skin %d why %d\n", d, dl_model_key, *(const u16 *)(md + 0x1A), skin,
                         w);
            }
        }
        return 0;
    }
    if (m->np >= 3 && glue_dbg_flags() == 0) {
        static int nm;
        if (nm++ < 40) {
            u32 tt = 0;
            for (u32 i = 0; i < m->np; i++) {
                if (m->ent[i]) {
                    tt += m->ent[i]->h->ni / 3;
                }
            }
            glue_log("nrmesh d %p np %u skin %d tris %u\n", m->d, m->np, m->skin, tt);
            const u8 *pt = *(const u8 *const *)((const u8 *)m->d + 0x1C);
            for (u32 i = 0; i < m->np; i++, pt += 0x20 + *(const u32 *)(pt + 0x18)) {
                const GeometryEntry *e = m->ent[i];
                if (!e) {
                    continue;
                }
                glue_log("nrpart d %p i %u tris %u nv %u flag %02x mt %u at %u aref %u hflags %x col %d\n", m->d, i,
                         e->h->ni / 3, e->h->nv, pt[0x0B], pt[0x0C], pt[0x0E], pt[0x14], e->h->flags, e->h->col);
            }
        }
    }
    nr_built++;
    m->k2 = dl_model_key;
    if (skin) {
        m->shadow = dl_load_shadow();
    } else {
        m->bb = nr_billboard_load(m, BB_K1);
        m->crown = nr_billboard_load(m, CROWN_K1);
        if (m->bb) {
            for (u32 i = 0; i < m->np; ++i) {
                m->billboard_tris += m->ptri[NR_LEVELS * i + 2];
            }
        }
    }
    return m;
}

void *nr_prepare(const void *d, const void *tpl, const void *atpl, int skin)
{
    frame_begin();
    imm_leave();
    return nr_find_mesh(d, tpl, atpl, skin);
}

int nr_ready(const void *d, const void *tpl, const void *atpl, int skin) { return nr_prepare(d, tpl, atpl, skin) != 0; }

/* CPU-skinned / face-morph models (be_flag 2 shapes: Leon's head): the game's per-frame skinned position and normal
 * buffers (commonScreenMatSub, s16 positions in the model's fixed point, s16 or s8 normals) are copied into the rigid
 * mesh's own vertex arrays, which the fragments draw from. 1 = updated; 0 = not possible (coloured / nonindexed
 * entries). The mesh is then drawn rigid with the skinned matrix and without box culling (the bind-pose boxes do not
 * hold the pose). */
int nr_dyn(const void *d, const void *tpl, const void *atpl, const void *pos, const void *nrm, int nrm8)
{
    frame_begin();
    imm_leave();
    NrMesh *m = nr_find_mesh(d, tpl, atpl, 0);
    if (!m) {
        return 0;
    }
    for (u32 i = 0; i < m->np; i++) {
        const GeometryEntry *e = m->ent[i];
        if (e && (e->scn || e->unv[0] || !e->pidx || (e->h->col && !e->vb_plain))) {
            return 0;
        }
    }
    for (u32 i = 0; i < m->np; i++) {
        const GeometryEntry *e = m->ent[i];
        if (!e) {
            continue;
        }
        const GeometryHeader *h = e->h;
        /* a coloured entry: its vertices with the colour, then without (vb_plain, nr_plain) */
        for (int pass = 0; pass <= (h->col ? 1 : 0); pass++) {
            int c = h->col && pass == 0, vs = vertex_stride(c, h->flags & 1), po = vpos(c, vs);
            u8 *vb = (u8 *)(pass == 0 ? e->vb : e->vb_plain);
            for (u32 v = 0; v < h->nv0; v++) {
                s16 *o = (s16 *)(vb + v * vs + po);
                const s16 *sp = (const s16 *)((const u8 *)pos + e->pidx[v] * 6);
                o[0] = sp[0];
                o[1] = sp[1];
                o[2] = sp[2];
                if (h->flags & 1) {
                    s8 *n = (s8 *)(vb + v * vs + po - 4);
                    if (nrm8) {
                        const s8 *sn = (const s8 *)nrm + e->nidx[v] * 3;
                        n[0] = sn[0];
                        n[1] = sn[1];
                        n[2] = sn[2];
                    } else {
                        const s16 *sn = (const s16 *)((const u8 *)nrm + e->nidx[v] * 6);
                        n[0] = sn[0] >> 7;
                        n[1] = sn[1] >> 7;
                        n[2] = sn[2] >> 7;
                    }
                }
            }
            for (u32 v = h->nv0; v < h->nv; v++) { /* split triangles: the middle of the two parents */
                u32 a = e->par[(v - h->nv0) * 2], b = e->par[(v - h->nv0) * 2 + 1];
                s16 *o = (s16 *)(vb + v * vs + po), *pa = (s16 *)(vb + a * vs + po), *pb = (s16 *)(vb + b * vs + po);
                for (int k = 0; k < 3; k++) {
                    o[k] = (pa[k] + pb[k]) >> 1;
                }
                if (h->flags & 1) {
                    s8 *n = (s8 *)(vb + v * vs + po - 4), *na = (s8 *)(vb + a * vs + po - 4),
                       *nb = (s8 *)(vb + b * vs + po - 4);
                    for (int k = 0; k < 3; k++) {
                        n[k] = (na[k] + nb[k]) >> 1;
                    }
                }
            }
            sceKernelDcacheWritebackRange(vb, h->nv * vs);
        }
    }
    m->dyn = 1;
    return 1;
}
