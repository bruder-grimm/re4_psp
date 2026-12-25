/* gx/model_geometry.inl: finds and checks the converted geometry of a model part. Part of gx.c (included there, uses
 * its statics). */
/* ------------------------------------------------------------------ model display lists: GE geometry, offline
 * A model part's display list (trans.cpp commonModelTrans) is drawn from GE-ready geometry the converter made
 * (port/tools/gemodel.py, the <file>.ge sidecars, ge_store.c): one indexed triangle list over a GE vertex
 * buffer with the static positions, a position index per vertex for skinned parts (they gather their per-frame
 * positions), the bounds and a far-view index list. Nothing is built here. The GE transforms: GU_MODEL is the GX
 * position matrix with the s16 position scale folded in. trans.cpp tells which kind of positions and the model
 * (glue_gx_model_arrays): the sidecar keys are the list bytes and the model's first vertices / texcoord. */
/* gemodel.py; flags 1 normals, 2 s16 texcoords, 0x10 GE skin section */
typedef struct {
    u32 nv, ni, ni_lod;
    u8 col, frac, small, flags;
    s16 bmin[3], bmax[3];
    u32 nv0;
} GeometryHeader;
/* gemodel.py skin section; offsets from the entry start */
typedef struct {
    u32 nw, nvert, nidx, vb_off, idx_off, pi_off;
    u16 mats[8];
} SkinBatch;
/* strips (strips.py): nvert vertices as separate strips + a list, idx_off = their PRIM words and a RET; nidx = 3 x
 * triangles */   /* unindexed: the batches' vertices in draw order (nidx = nvert), no indices */
typedef struct {
    u32 nb_full, nb_lod, unindexed, strips;
    SkinBatch b[1];
} SkinHeader;
/* prep.py trans.cpp: the palette copy's first word (in pNrmBuf) */
#define SKIN_MAGIC 0x4E494B53u
/* GE-skinned models' palettes (prep.py trans.cpp commonScreenMatSub): one fixed buffer per model info and frame parity,
 * so the bone CALLs in a recorded mesh block stay valid (the game's per-frame primitive buffer moves). Freed with the
 * list cache (room change). 0 = full: the game uses its primitive buffer. */
#define BONE_POOL                                                                                                     \
    (384 *                                                                                                            \
     1024) /* from the heap at the first use (bss: 256 KB left a load without memory at boot, dev_20); 160 KB if that \
            * fails. 160 KB was full in the village with enemies: 10 skinned models a frame lost their blocks */
#define BONE_TAB 256
static u8 *bone_pool; /* the even frames' palettes, then the odd frames' at the same offsets */
static u32 bone_cap;
static u32 bone_new_start, bone_new_end,
    bone_new_frame; /* offsets made since the last copy, and their frame's parity */
static struct {
    const void *info;
    u32 size, frame;
    u8 *buf[2];
} bone_tab[BONE_TAB];
static void *bone_made(u8 *buf, u32 size, int parity)
{
    u32 start = (u32)(buf - bone_pool) - (parity & 1 ? bone_cap / 2 : 0);
    if (bone_new_end <= bone_new_start || bone_new_frame != (u32)(parity & 1)) {
        bone_new_start = start;
        bone_new_end = 0;
        bone_new_frame = parity & 1;
    }
    bone_new_start = start < bone_new_start ? start : bone_new_start;
    bone_new_end = start + size > bone_new_end ? start + size : bone_new_end;
    return buf;
}
/* entries not used for 8 frames are handed to a new model (dead / despawned enemies kept theirs until the
 * room changed: the pool filled and 28 skinned models a frame lost their mesh blocks, dev_25) */
void *glue_bone_buf(const void *info, int parity, u32 bytes)
{
    if (!bone_pool) {
        bone_cap = BONE_POOL;
        bone_pool = memalign(64, bone_cap);
        if (!bone_pool) {
            bone_cap = 160 * 1024;
            bone_pool = memalign(64, bone_cap);
        }
        if (!bone_pool) {
            bone_cap = 0;
            return 0;
        }
        /* a palette the GE calls too early returns at once (zeroed ones hung the GE) */
        for (u32 i = 0; i < bone_cap / 4; i++) {
            ((u32 *)bone_pool)[i] = 0x0B000000u;
        }
        for (u32 i = 0; bone_vram && i < BONE_VRAM_BYTES / 4; i++) {
            ((u32 *)(bone_vram | 0x40000000u))[i] = 0x0B000000u;
        }
    }
    u32 sz = (bytes + 63) & ~63u, h = ((u32)info >> 4) % BONE_TAB;
    int stale = -1;
    for (int k = 0; k < 16; k++) {
        u32 i = (h + k) % BONE_TAB;
        if (bone_tab[i].info == info && bone_tab[i].size >= bytes) {
            bone_tab[i].frame = stat_frames;
            return bone_made(bone_tab[i].buf[parity & 1], bone_tab[i].size, parity);
        }
        if (!bone_tab[i].info) {
            if (bone_used + sz > bone_cap / 2) {
                continue;
            }
            bone_tab[i].info = info;
            bone_tab[i].size = sz;
            bone_tab[i].frame = stat_frames;
            bone_tab[i].buf[0] = bone_pool + bone_used;
            bone_tab[i].buf[1] = bone_pool + bone_cap / 2 + bone_used;
            bone_used += sz;
            return bone_made(bone_tab[i].buf[parity & 1], sz, parity);
        }
        if (stale < 0 && bone_tab[i].size >= sz && stat_frames - bone_tab[i].frame > 8) {
            stale = (int)i;
        }
    }
    if (stale < 0) {
        return 0;
    }
    bone_tab[stale].info = info;
    bone_tab[stale].frame = stat_frames;
    return bone_made(bone_tab[stale].buf[parity & 1], bone_tab[stale].size, parity);
}
/* frame start, the GE idle: the new palettes into the eDRAM. The GE reads each block about three times a frame */
static void bones_to_vram(void)
{
    if (!bone_vram || bone_new_end <= bone_new_start) {
        return;
    }
    u32 end = bone_new_end < BONE_VRAM_BYTES ? bone_new_end : BONE_VRAM_BYTES;
    if (bone_new_start < end) {
        sceKernelDcacheWritebackAll();
        int r = sceDmacMemcpy((void *)(bone_vram + bone_new_start),
                              bone_pool + (bone_new_frame ? bone_cap / 2 : 0) + bone_new_start, end - bone_new_start);
        if (r < 0) {
            glue_log("gx: bone palettes stay in RAM, sceDmacMemcpy %08x\n", r);
            bone_vram = 0;
        }
        bone_copied_bytes += end - bone_new_start;
    }
    bone_new_end = 0;
}
/* where the GE reads a palette's blocks: the eDRAM copy, or RAM without one (made after the frame's copy, no room) */
static const u32 *bone_words(const u8 *pal)
{
    u32 at = (u32)pal - (u32)bone_pool, half = bone_cap / 2;
    if (!bone_vram || bone_new_end || at >= bone_cap) {
        return (const u32 *)(pal + 16);
    }
    at -= at >= half ? half : 0;
    if (at + 16 + ((const u32 *)pal)[1] * 64 > BONE_VRAM_BYTES) {
        return (const u32 *)(pal + 16);
    }
    return (const u32 *)(bone_vram + at + 16);
}
/* sidecar vertex: u16 u, v; [u32 abgr]; [s8 normal, 0]; s16 x, y, z; [pad with colour] (gemodel.py) */
static inline int vertex_stride(int col, int nrm) { return col ? (nrm ? 20 : 16) : (nrm ? 14 : 10); }
/* the position's offset; the normal is 4 bytes before it */
static inline int vpos(int col, int vs) { return vs - (col ? 8 : 6); }
typedef struct GeometryEntry {
    struct SkPacket *packets;
    int compact; /* GE skinned entry without the CPU-only arrays (dl_parse_entry) */
    struct {
        const void *vb, *idx;
        u32 draw[8] __attribute__((aligned(16)));
    } *gpu_skin;
    const SkinHeader *sk; /* GE skin batches (flags 0x10) */
    /* the box's 8 corners (GE BBOX in mesh blocks), lazily, freed with the entry */
    s16 *bbv;
    struct GeometryEntry *next;
    /* a compact GE-skinned entry drawn rigidly (be_flag 0x4000 models): the same sidecar entry in full
     * (gx/model_renderer.inl geometry_rigid_twin)
     */
    struct GeometryEntry *twin;
    const u8 *dl;
    u32 nbytes, chk, k2, bytes;
    const GeometryHeader *h; /* the sidecar entry (one block, freed with the entry) */
    /* vb_plain: coloured models, the vertices without the colour */
    const void *vb, *vb_plain;
    /* cidx: coloured models, the colour index per vertex; nidx: the normal index per vertex */
    const u16 *pidx, *idx, *idx_lod, *cidx, *nidx;
    const u16 *par; /* vertices nv0..nv (split triangles): their two parents */
    /* flags 0x40: idx / idx_lod as one indexed triangle strip each (gemodel _strips) */
    const u16 *strip, *strip_lod;
    /* flags 0x80 (gemodel bake): u32 w, h, psm, 0, then the part's own texels */
    const u32 *btex;
    u32 ns, ns_lod;
    /* strips.py scenery form (GeometryHeader small bit 2): vb / vb_lod are the near / far vertices in draw order, idx /
     * idx_lod the clip lists into them */
    u8 scn;
    /* strips | single triangles' vertices << 16, the strips' vertex counts */
    const void *vb_lod;
    u32 nv_lod, scn_prims[2];
    const u16 *scn_cnt[2];
    /* flags 0x04: offline nonindexed UV16/XYZ16 rigid streams: near, far, far2 (a missing level = the one before) */
    const void *unv[3];
    u32 unc[3], unprim[3];
    u8 unvs; /* the unindexed streams' stride: 10 (no normal) or 14 */
    /* gx/model_renderer.inl geometry_trim: only the head and the unindexed streams are left (vb, idx, strip, ... freed)
     */
    u8 trimmed;
    int lit; /* static coloured parts: the live colours copied in (once) */
    /* part_big: the matrix scale the long-triangle split was made for (0 = not made yet) */
    f32 lscale;
    /* the triangles with all edges short / with a long edge (CLIP_EDGE in view units); NULL when none is long */
    u16 *sidx, *lidx;
    u32 nlong, nsidx; /* triangles in lidx; indices in sidx */
    f32 lmax;         /* the longest edge, view units (at lscale) */
    /* per CLIP_GRP long triangles: bounding sphere x, y, z, r (raw units; clip_part's group test) */
    f32 *lgrp;
    /* cliptab.py: idx in spatial cells, nck rows of u32 first, u32 count, s16 bmin[3], bmax[3] */
    const u8 *ck;
    u32 nck;
    VramVertices clip_vertices[2];  /* what the clipper and the cells draw from: near, far */
    u8 skin_seen[2], skin_resident; /* geometry_residency.inl, per detail level: last draw; bit: in eDRAM */
} GeometryEntry;
#define DL_HASH 2048
static void skin_packets_free(GeometryEntry *e);
static void skin_packets_reset_index(void);
static GeometryEntry *geometry_table[DL_HASH];
static u32 dl_model_key;
extern unsigned char re4_lc[];

static u32 fnv1a_hash(const u8 *p, u32 n, u32 h)
{
    for (u32 i = 0; i < n; i++) {
        h = (h ^ p[i]) * 0x01000193u;
    }
    return h;
}
/* the sidecar k1 of a list: stamped by the converter into the list's first words (gemodel.py STAMP), else the
 * FNV-1a of its bytes (unconverted data; counted in stat_dl_hashes, should stay 0) */
#define DL_STAMP 0x44494547u

static u32 dl_content_key(const u8 *dl, u32 n)
{
    if (n >= 12 && ((const u32 *)dl)[0] == DL_STAMP) {
        return ((const u32 *)dl)[1];
    }
    stat_dl_hashes++;
    return fnv1a_hash(dl, n, 0x811C9DC5u);
}
/* trans.cpp: mode 1 static positions (the model's), 0 skinned (per-frame buffers); model = its cModelData */
void glue_gx_model_arrays(int mode, const void *model) { GX_ENTER(); }

/* memory probe (cModInfoMgr::create, after the bounding box): counts the GC geometry a model holds that the
 * native renderer never reads (positions, normals, colours, texcoords, list bytes past the 12-byte stamp) for models
 * whose every list is stamped, without shape data, and (skinned) GE-skinned (flags bit 28). stripprobe.txt next to the
 * EBOOT also points their array pointers at unmapped memory, so every remaining reader faults with a PC (CORE=2). */
static int probe_on = -1;
static u32 probe_models, probe_strip, probe_bytes[5];
#define PROBE_BAD(p_) (((u32)(p_) >> 26) == 3) /* 0x0C000000..0x0FFFFFFF: poisoned (unmapped) */
/* before the bounding box of a bin created again: the real pointers back (create re-poisons) */
void glue_model_unpoison(void *dv)
{
    static const int off[3] = {0x30, 0x34, 0x10};
    for (int a = 0; a < 3; a++) {
        u32 *q = (u32 *)((u8 *)dv + off[a]);
        if (PROBE_BAD(*q)) {
            *q = (*q & 0x03FFFFFFu) | 0x08000000u;
        }
    }
}
static u32 probe_again;
void glue_model_probe(void *dv)
{
    u8 *d = dv;
    if (d[0x29] == 0xA5) { /* probed before: poison again only */
        probe_again++;
        if (!probe_on) {
            return;
        }
        static const int off[3] = {0x30, 0x34, 0x10};
        for (int a = 0; a < 3; a++) {
            u32 *q = (u32 *)(d + off[a]);
            if (*q) {
                *q = 0x0C000000u | (*q & 0x03FFFFFFu);
            }
        }
        return;
    }
    if (probe_on < 0) {
        SceUID f = glue_switch_open("stripprobe.txt");
        probe_on = f >= 0;
        if (f >= 0) {
            sceIoClose(f);
        }
    }
    probe_models++;
    u32 flags = *(u32 *)(d + 0x20), shape = *(u32 *)(d + 0x2C), np = *(u16 *)(d + 0x1A);
    int skinned = d[0x18] > 1 || d[0x19] > 1 || *(u16 *)(d + 0x2A) > 0xFF;
    if (shape || (skinned && !(flags & 0x10000000))) {
        return;
    }
    const u8 *p = *(u8 **)(d + 0x1C);
    u32 dl = 0;
    for (u32 i = 0; i < np; i++) {
        u32 n = *(const u32 *)(p + 0x18);
        if (n < 12 || *(const u32 *)(p + 0x20) != DL_STAMP) {
            return;
        }
        dl += n - 12;
        p += 0x20 + ((n + 31) & ~31u);
    }
    /* section sizes: distance to the next section start (file order) */
    u32 st[10] = {*(u32 *)(d + 0x00), *(u32 *)(d + 0x0C), *(u32 *)(d + 0x10), *(u32 *)(d + 0x14), *(u32 *)(d + 0x1C),
                  *(u32 *)(d + 0x30), *(u32 *)(d + 0x34), *(u32 *)(d + 0x40), *(u32 *)(d + 0x44), (u32)p};
    u32 arr[4] = {*(u32 *)(d + 0x30), *(u32 *)(d + 0x34), (flags & 0x80000000) ? *(u32 *)(d + 0x0C) : 0,
                  *(u32 *)(d + 0x10)};
    for (int a = 0; a < 4; a++) {
        if (!arr[a]) {
            continue;
        }
        u32 nx = 0xFFFFFFFFu;
        for (int b = 0; b < 10; b++) {
            if (st[b] > arr[a] && st[b] < nx) {
                nx = st[b];
            }
        }
        if (nx != 0xFFFFFFFFu && nx - arr[a] < 0x200000) {
            probe_bytes[a] += nx - arr[a];
        }
    }
    probe_bytes[4] += dl;
    probe_strip++;
    /* unmapped: 0x0C000000 + the low 26 bits (glue_model_unpoison reverses it) */
    if (probe_on) {
        static const int off[4] = {0x30, 0x34, 0x0C, 0x10};
        /* pClr stays: it marks the relocation state */
        for (int a = 0; a < 4; a++) {
            if (arr[a] && a != 2) {
                *(u32 *)(d + off[a]) = 0x0C000000u | (arr[a] & 0x03FFFFFFu);
            }
        }
    }
    d[0x29] = 0xA5; /* header pad byte: probed */
    if ((probe_strip & 7) == 1) {
        glue_log("strip probe: %u models, %u strippable: vtx %u KB nrm %u KB clr %u KB tex %u KB lists %u KB%s\n",
                 probe_models, probe_strip, probe_bytes[0] >> 10, probe_bytes[1] >> 10, probe_bytes[2] >> 10,
                 probe_bytes[3] >> 10, probe_bytes[4] >> 10, probe_on ? " (pointers unmapped)" : "");
    }
}

static void nr_flush(void);
static void dl_free_all(void)
{
    u32 before = mallinfo().uordblks, cache = dl_cache_bytes;
    nr_flush();
    geometry_residency_forget(1);
    bone_used = 0;
    memset(bone_tab, 0, sizeof bone_tab);
    for (int i = 0; i < DL_HASH; i++) {
        GeometryEntry *e = geometry_table[i];
        while (e) {
            GeometryEntry *n = e->next;
            if (e->twin) {
                skin_packets_free(e->twin);
                free((void *)e->twin->h);
                free(e->twin->gpu_skin);
                free(e->twin);
            }
            skin_packets_free(e);
            free((void *)e->h);
            free(e->gpu_skin);
            free(e->sidx);
            free(e->lidx);
            free(e->lgrp);
            free(e->bbv);
            free(e);
            e = n;
        }
        geometry_table[i] = 0;
    }
    dl_cache_bytes = 0;
    skin_packets_reset_index();
    glue_log("gx: draw caches (%u KB) emptied, C heap %u -> %u KB, %d blocks freed later\n", cache >> 10, before >> 10,
             (u32)mallinfo().uordblks >> 10, late_free_count);
}

static u32 dl_checksum(const u8 *dl, u32 n)
{
    return *(const u32 *)dl ^ *(const u32 *)(dl + (n / 2 & ~3)) * 3 ^ *(const u32 *)(dl + n - 4) * 7;
}

static inline u32 avg_rgba(u32 a, u32 b)
{
    return ((a >> 1) & 0x7F7F7F7Fu) + ((b >> 1) & 0x7F7F7F7Fu) + (a & b & 0x01010101u);
}
/* the entry's section pointers into `blob` (gemodel.py layout); with `compact` a GE-skinned entry (skin section) keeps
 * only the head, the first 8 position indices (the LOD depth) and the skin section: the CPU-only arrays (vb, vb_plain,
 * pidx, idx, idx_lod, par, cidx, nidx) are not kept in the cache. A CPU draw of such an entry (a part without the SKIN
 * palette: the shadow model) expands it again (dl_expand, counted in skin_reload_count). */
static void dl_parse_entry(GeometryEntry *e, void *blob, u32 size, int compact)
{
    const GeometryHeader *h = blob;
    int vs = vertex_stride(h->col, h->flags & 1);
    const u8 *p = (const u8 *)blob + 32;
    if (h->small & 4) {
        const u32 *sh = (const u32 *)p;
        u32 kn = sh[1] & 0xFFFF, kf = sh[2] & 0xFFFF;
        e->scn = 1;
        e->nv_lod = sh[0];
        e->scn_prims[0] = sh[1];
        e->scn_prims[1] = sh[2];
        e->scn_cnt[0] = (const u16 *)(p + 16);
        e->scn_cnt[1] = e->scn_cnt[0] + kn;
        p += 16 + (((kn + kf) * 2 + 15) & ~15u);
        e->vb = p;
        p += (h->nv * vs + 15) & ~15u;
        e->idx = (const u16 *)p;
        p += (h->ni * 2 + 15) & ~15u;
        e->vb_lod = h->ni_lod ? p : 0;
        if (h->ni_lod) {
            p += (sh[0] * vs + 15) & ~15u;
        }
        e->idx_lod = h->ni_lod ? (const u16 *)p : 0;
        if ((h->small & 2) && size >= 8) {
            const u32 *t = (const u32 *)((const u8 *)blob + size - 8);
            if (t[1] == 0x4B4E4843u && t[0] && t[0] * 20u + 8u <= size) {
                e->nck = t[0];
                e->ck = (const u8 *)t - t[0] * 20u;
            }
        }
        e->h = h;
        e->bytes = size + sizeof *e;
        sceKernelDcacheWritebackRange(blob, size);
        return;
    }
    e->vb = p;
    p += (h->nv * vs + 15) & ~15u;
    e->pidx = (const u16 *)p;
    p += (h->nv * 2 + 15) & ~15u;
    e->idx = (const u16 *)p;
    p += (h->ni * 2 + 15) & ~15u;
    e->idx_lod = h->ni_lod ? (const u16 *)p : 0;
    p += (h->ni_lod * 2 + 15) & ~15u;
    if (h->nv > h->nv0) {
        e->par = (const u16 *)p;
        p += ((h->nv - h->nv0) * 4 + 15) & ~15u;
    } else {
        e->par = 0;
    }
    e->vb_plain = h->col ? p : 0;
    if (h->col) {
        p += (h->nv * vertex_stride(0, h->flags & 1) + 15) & ~15u;
        e->cidx = (const u16 *)p;
        p += (h->nv * 2 + 15) & ~15u;
    } else {
        e->cidx = 0;
    }
    e->nidx = h->flags & 1 ? (const u16 *)p : 0;
    if (h->flags & 1) {
        p += (h->nv * 2 + 15) & ~15u;
    }
    e->strip = e->strip_lod = 0;
    e->ns = e->ns_lod = 0;
    e->ck = 0;
    e->nck = 0;
    /* cliptab.py: the cell table ends the entry, then u32 cells, 'CHNK' */
    if ((h->small & 2) && size >= 8 && !((u32)blob & 3) && !(size & 3)) {
        const u32 *t = (const u32 *)((const u8 *)blob + size - 8);
        if (t[1] == 0x4B4E4843u && t[0] && t[0] * 20u + 8u <= size) {
            e->nck = t[0];
            e->ck = (const u8 *)t - t[0] * 20u;
        }
    }
    if ((h->flags & 0x40) && !(gx_dbg & 0x10000000)) { /* gxdbg 0x10000000: the triangle lists */
        const u32 *sh = (const u32 *)p;
        e->ns = sh[0];
        e->ns_lod = sh[1];
        e->strip = (const u16 *)(p + 16);
        e->strip_lod = e->ns_lod ? (const u16 *)(p + 16 + ((e->ns * 2 + 15) & ~15u)) : 0;
    }
    if (h->flags & 0x40) {
        const u32 *sh = (const u32 *)p;
        p += 16 + ((sh[0] * 2 + 15) & ~15u) + ((sh[1] * 2 + 15) & ~15u);
    }
    e->btex = (h->flags & 0x80) ? (const u32 *)p : 0;
    e->sk = (h->flags & 0x10) ? (const SkinHeader *)p : 0;
    e->unvs = 0;
    if ((h->flags & 0x94) == 0x04 && p + 16 <= (const u8 *)blob + size) {
        const u32 *uh = (const u32 *)p;
        /* stride: 10 (UV, XYZ), 14 (with the normal; unindex_rigid.py) */
        u32 vs_un = uh[2] >> 8 & 0xFF ? uh[2] >> 8 & 0xFF : 10, p0 = uh[2] & 0xFF, p1 = uh[3] & 0xFF;
        u32 near_bytes = (uh[0] * vs_un + 15) & ~15u;
        u32 far_bytes = (uh[1] * vs_un + 15) & ~15u;
        /* far2: unindex_rigid.py */
        u32 n2 = uh[2] >> 16, p2 = uh[3] >> 16 & 0xFF, far2_bytes = (n2 * vs_un + 15) & ~15u;
        if (n2 && (p2 != GU_TRIANGLES || p + 16 + near_bytes + far_bytes + far2_bytes > (const u8 *)blob + size)) {
            n2 = 0;
        }
        if (uh[0] <= 65535 && uh[1] <= 65535 && (p0 == GU_TRIANGLES || p0 == GU_TRIANGLE_STRIP) &&
            (!uh[1] || p1 == GU_TRIANGLES || p1 == GU_TRIANGLE_STRIP) && (vs_un == 10 || vs_un == 14) &&
            p + 16 + near_bytes + far_bytes <= (const u8 *)blob + size) {
            e->unv[0] = p + 16;
            e->unc[0] = uh[0];
            e->unprim[0] = p0;
            e->unv[1] = uh[1] ? p + 16 + near_bytes : e->unv[0];
            e->unc[1] = uh[1] ? uh[1] : uh[0];
            e->unprim[1] = uh[1] ? p1 : p0;
            e->unv[2] = n2 ? p + 16 + near_bytes + far_bytes : e->unv[1];
            e->unc[2] = n2 ? n2 : e->unc[1];
            e->unprim[2] = n2 ? p2 : e->unprim[1];
            e->unvs = (u8)vs_un;
        }
    }
    e->compact = 0;
    e->h = h;
    e->bytes = size + sizeof *e;
    if (compact && e->sk && !(gx_dbg & 0x4000)) {
        u32 sko = (u32)((const u8 *)e->sk - (const u8 *)blob), csize = 48 + (size - sko);
        u8 *c = malloc(csize);
        if (c) {
            memcpy(c, blob, 32);
            memcpy(c + 32, e->pidx, h->nv * 2 < 16 ? h->nv * 2 : 16);
            memcpy(c + 48, e->sk, size - sko);
            SkinHeader *sk = (SkinHeader *)(c + 48);
            u32 delta = sko - 48;
            for (u32 q = 0; q < sk->nb_full + sk->nb_lod; q++) {
                sk->b[q].vb_off -= delta;
                sk->b[q].idx_off -= delta;
                sk->b[q].pi_off -= delta;
            }
            h = (const GeometryHeader *)c;
            e->h = h;
            e->sk = sk;
            e->pidx = (const u16 *)(c + 32);
            e->vb = e->vb_plain = 0;
            e->idx = 0;
            e->par = 0;
            e->cidx = 0;
            e->nidx = 0;
            /* only "has a LOD list" is asked; the batches carry the indices */
            e->idx_lod = h->ni_lod ? (const u16 *)c : 0;
            e->compact = 1;
            e->bytes = csize + sizeof *e;
            skin_compact_saved_bytes += size - csize;
            free(blob);
            blob = c;
            size = csize;
        }
    }
    if (e->sk) {
        u32 nb = e->sk->nb_full + e->sk->nb_lod;
        e->gpu_skin = calloc(nb, sizeof *e->gpu_skin);
        if (e->gpu_skin) {
            for (u32 i = 0; i < nb; i++) {
                const SkinBatch *b = &e->sk->b[i];
                u32 stride = ((b->nw + 1) & ~1u) + (h->flags & 1 ? 14 : 10);
                /* eDRAM copy at the first draw (skin_promote), not here: loading every model of a file filled it */
                (void)stride;
                e->gpu_skin[i].vb = (const u8 *)blob + b->vb_off;
                int un = e->sk->unindexed;
                e->gpu_skin[i].idx = un ? 0 : (const u8 *)blob + b->idx_off;
                u32 vt = GU_TEXTURE_16BIT | (h->flags & 1 ? GU_NORMAL_8BIT : 0) | GU_VERTEX_16BIT |
                         (un ? 0 : GU_INDEX_16BIT) | GU_TRANSFORM_3D | GU_WEIGHTS(b->nw) | GU_WEIGHT_8BIT;
                u32 va = (u32)e->gpu_skin[i].vb, ia = (u32)e->gpu_skin[i].idx;
                u32 *cmd = e->gpu_skin[i].draw;
                cmd[0] = 0x12000000u | vt;
                if (un) {
                    cmd[1] = cmd[2] = 0;
                } /* NOP x2 */
                else {
                    cmd[1] = 0x10000000u | ((ia >> 8) & 0xF0000u);
                    cmd[2] = 0x02000000u | (ia & 0xFFFFFFu);
                }
                cmd[3] = 0x10000000u | ((va >> 8) & 0xF0000u);
                cmd[4] = 0x01000000u | (va & 0xFFFFFFu);
                cmd[5] = 0x04000000u | (wireframe_on ? GU_LINE_STRIP : GU_TRIANGLES) << 16 | b->nidx;
                cmd[6] = 0x0B000000u;
                cmd[7] = 0;
                if (e->sk->strips) {
                    u32 pa = (u32)blob + b->idx_off;
                    /* JUMP: the PRIM words end in the RET */
                    cmd[5] = 0x10000000u | ((pa >> 8) & 0xF0000u);
                    cmd[6] = 0x08000000u | (pa & 0xFFFFFFu);
                }
            }
        }
        if (e->gpu_skin) {
            sceKernelDcacheWritebackRange(e->gpu_skin, nb * sizeof *e->gpu_skin);
            e->bytes += nb * sizeof *e->gpu_skin;
        } else {
            glue_gx_out_of_memory();
        }
    }
    sceKernelDcacheWritebackRange(blob, size);
}
static GeometryEntry *dl_load(const u8 *list, u32 nbytes)
{
    u32 k1 = dl_content_key(list, nbytes);
    void *blob;
    u32 size;
    if (gx_dbg & 0x80) {
        glue_log("gx: load list %p %u bytes k1 %08x\n", list, nbytes, k1); /* debug */
    }
    if (!ge_store_find(k1, dl_model_key, &blob, &size)) {
        if (stat_dl_misses++ < 16) {
            glue_log("gx: no GE sidecar entry for list %p (%u bytes, keys %08x %08x)\n", list, nbytes, k1,
                     dl_model_key);
        }
        return 0;
    }
    GeometryEntry *e = calloc(1, sizeof *e);
    if (!e) {
        glue_gx_out_of_memory();
        free(blob);
        return 0;
    }
    e->dl = list;
    e->nbytes = nbytes;
    e->k2 = dl_model_key;
    e->chk = dl_checksum(list, nbytes);
    dl_parse_entry(e, blob, size, 1);
    dl_cache_bytes += e->bytes;
    stat_dl_loads++;
    return e;
}
/* the shadow mesh of the model dl_model_key (shadowmesh.py): a skinned entry of its own, freed with the others. 0: none
 */
#define SHADOW_K1 0x5AAD0DE5u
static int dl_shadows_found; /* the disc folder has them */
static const GeometryEntry *dl_load_shadow(void)
{
    u32 h = (SHADOW_K1 ^ dl_model_key) % DL_HASH, size;
    for (GeometryEntry *e = geometry_table[h]; e; e = e->next) {
        if (e->k2 == dl_model_key && !e->dl) {
            return e;
        }
    }
    void *blob;
    if (!ge_store_find(SHADOW_K1, dl_model_key, &blob, &size)) {
        return 0;
    }
    GeometryEntry *e = calloc(1, sizeof *e);
    if (!e) {
        glue_gx_out_of_memory();
        free(blob);
        return 0;
    }
    dl_shadows_found = 1;
    e->k2 = dl_model_key;
    dl_parse_entry(e, blob, size, 0);
    dl_cache_bytes += e->bytes;
    e->next = geometry_table[h];
    geometry_table[h] = e;
    return e;
}
