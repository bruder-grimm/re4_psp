/* geometry_residency.inl: which vertices the GE reads from the upper eDRAM (4 MB, PSP-2000 and later). Part of gx.c.
 *
 * Vertices in main RAM share the bus with the CPU, whose cache misses get 2 to 3 times as dear while the GE fetches
 * (docs/performance.md, r208). The arena is smaller than a room's geometry, and filled in the order of first draws it
 * kept what the loading camera saw. So it is a ring of slots: draws leave a time stamp (geometry_stamp), and at the
 * start of a frame, with the GE idle, what was drawn lately from RAM is copied in over what has not been drawn for a
 * while. The CPU copies. Block transfers by the GE at the list's start hung it (PSP, 2026-12-22): after a transfer the
 * GE runs past the stall address, and sceGuTexSync does not hold back what follows in the list (devtest/gelist). A slot
 * belongs to one draw list and is entered by patching the vertex address in it; the CPU keeps its own copy. */
#define GV_SLOTS 1536
#define GV_FRAME_BYTES (16u * 1024u) /* copied per frame */
#define GV_KEEP 8                    /* stamps (8 frames each) a slot outlives its last draw */
#define GV_RECENT 2
#define GV_NONE 0xFFFFu
static struct GvSlot {
    NrMesh *mesh;     /* rigid: part * NR_LEVELS + level, and the part's group; else 0 */
    GeometryEntry *e; /* skinned: index = detail level */
    VramVertices *v;  /* a plain buffer */
    u32 offset, size, ram;
    u16 index, group, next;
    u8 levels; /* rigid: bit per detail level that draws this list */
} gv_slot[GV_SLOTS];
static u16 gv_first = GV_NONE, gv_free = GV_NONE, gv_ready;
static u16 gv_last = GV_NONE; /* the slot placed last: the next one goes behind it */
static u32 gv_pause_until, gv_scan;
static struct {
    GeometryEntry *e;
    int lod;
} gv_wanted[32];
static u32 gv_wanted_count;

static void gv_copy(u32 to, const void *from, u32 size) { memcpy((void *)(to | 0x40000000u), from, size); }
static VramVertices *gv_wanted_vertices[64];
static u32 gv_wanted_vertices_count;

static inline int gv_age(u8 stamp) { return (geometry_stamp(0) - stamp) & 63; }

static int gv_lately_drawn(const struct GvSlot *s, int stamps)
{
    if (s->v) {
        return gv_age(s->v->seen) <= stamps;
    }
    if (s->e) {
        return gv_age(s->e->skin_seen[s->index]) <= stamps;
    }
    u8 part = part_box(s->mesh, s->index / NR_LEVELS)->seen;
    return ((s->levels >> (part >> 6) & 1) && gv_age(part & 63) <= stamps) ||
           (s->group != GV_NONE && (s->levels >> (s->mesh->grp[s->group].seen >> 6) & 1) &&
            gv_age(s->mesh->grp[s->group].seen & 63) <= stamps) ||
           ((s->levels >> (s->mesh->packet_seen >> 6) & 1) && gv_age(s->mesh->packet_seen & 63) <= stamps);
}

static inline void gv_patch(u32 *base_vaddr, u32 address)
{
    base_vaddr[0] = 0x10000000u | ((address >> 8) & 0xF0000u);
    base_vaddr[1] = 0x01000000u | (address & 0xFFFFFFu);
}
/* the BASE, VADDR pair of a rigid draw list; *size: the bytes its draws read */
static u32 *gv_rigid_vertices(const NrMesh *m, u32 index, u32 *address, u32 *size)
{
    u32 *u = (u32 *)((u32)m->frag[index] | 0x40000000u), *pair = 0, vtype = 0, count = 0;
    for (; *u >> 24 != 0x0B; u++) {
        u32 op = *u >> 24;
        if (op == 0x12) {
            vtype = *u;
        } else if (op == 0x01 && u[-1] >> 24 == 0x10) {
            pair = u - 1;
        } else if (op == 0x04) {
            count += *u & 0xFFFF;
        }
    }
    if (!pair) {
        return 0;
    }
    *address = (pair[0] & 0xF0000u) << 8 | (pair[1] & 0xFFFFFFu);
    if (vtype >> 11 & 3) { /* indexed: any of them */
        count = m->ent[index / NR_LEVELS]->h->nv;
    }
    *size = count * vertex_stride(vtype >> 2 & 7, vtype >> 5 & 3);
    return pair;
}
/* a skinned entry's batches of one detail level: their bytes; copied to `to`; their lists pointed there, or (to 0) to
 * RAM */
enum { GV_SIZE, GV_COPY, GV_PATCH };
static u32 gv_skin(GeometryEntry *e, int lod, u32 to, int step)
{
    const SkinHeader *sk = e->sk;
    u32 first = lod ? sk->nb_full : 0, end = lod ? sk->nb_full + sk->nb_lod : sk->nb_full, used = 0;
    for (u32 q = first; q < end; q++) {
        const SkinBatch *b = &sk->b[q];
        u32 stride = ((b->nw + 1) & ~1u) + (e->h->flags & 1 ? 14 : 10);
        u32 vertices = b->nvert * stride, indices = sk->unindexed ? 0 : b->nidx * 2;
        /* strips: their PRIM words stay in RAM (47 KB a village frame; a JUMP into the eDRAM is not proven on the PSP)
         */
        const u8 *ram = (const u8 *)e->h + b->vb_off, *ram_index = (const u8 *)e->h + b->idx_off;
        u32 at = to ? to + used : (u32)ram & 0x0FFFFFFFu;
        u32 at_index = to ? at + ((vertices + 15) & ~15u) : (u32)ram_index & 0x0FFFFFFFu;
        if (step == GV_COPY) {
            gv_copy(at, ram, vertices);
            if (indices) {
                gv_copy(at_index, ram_index, indices);
            }
        } else if (step == GV_PATCH) {
            u32 *cmd = e->gpu_skin[q].draw;
            gv_patch(cmd + 3, at);
            if (indices) {
                cmd[1] = 0x10000000u | ((at_index >> 8) & 0xF0000u);
                cmd[2] = 0x02000000u | (at_index & 0xFFFFFFu);
            }
        }
        used += ((vertices + 15) & ~15u) + ((indices + 15) & ~15u);
    }
    if (step == GV_PATCH && end > first) {
        sceKernelDcacheWritebackRange(&e->gpu_skin[first], (end - first) * sizeof *e->gpu_skin);
    }
    return used;
}

static void gv_release(u16 *link)
{
    u16 n = *link;
    struct GvSlot *s = &gv_slot[n];
    vram_geometry_used -= s->size;
    *link = s->next;
    s->next = gv_free;
    gv_free = n;
    if (n == gv_last) {
        gv_last = GV_NONE;
    }
}
/* takes slot *link out of the list; its owner reads from RAM again (the GE must be idle) */
static void gv_evict(u16 *link)
{
    struct GvSlot *s = &gv_slot[*link];
    if (s->v) {
        s->v->vram = 0;
    } else if (s->e) {
        gv_skin(s->e, s->index, 0, GV_PATCH);
        s->e->skin_resident &= ~(1u << s->index);
    } else {
        u32 address, size;
        gv_patch(gv_rigid_vertices(s->mesh, s->index, &address, &size), s->ram);
        s->mesh->resident[s->index] = 0;
    }
    gv_release(link);
}
/* a slot of `size` bytes, over slots not drawn lately; 0 = no room. The list is in the order of the offsets */
static struct GvSlot *gv_place(u32 size)
{
    size = (size + 15) & ~15u;
    u32 start = vram_geometry_head;
    int wrapped = 0;
    u16 *link = gv_last != GV_NONE ? &gv_slot[gv_last].next : &gv_first;
    while (*link != GV_NONE && gv_slot[*link].offset < start) {
        link = &gv_slot[*link].next;
    }
    for (;;) {
        if (start + size > vram_geometry_capacity) {
            if (wrapped++) {
                return 0;
            }
            start = 0;
            link = &gv_first;
            continue;
        }
        if (*link != GV_NONE && gv_slot[*link].offset < start + size) {
            const struct GvSlot *s = &gv_slot[*link];
            if (gv_lately_drawn(s, GV_KEEP)) {
                start = s->offset + s->size;
                link = &gv_slot[*link].next;
            } else {
                gv_evict(link);
            }
            continue;
        }
        if (gv_free == GV_NONE) {
            return 0;
        }
        u16 n = gv_free;
        struct GvSlot *s = &gv_slot[n];
        gv_free = s->next;
        s->next = *link;
        *link = n;
        s->offset = start;
        s->size = size;
        gv_last = n;
        vram_geometry_head = start + size;
        vram_geometry_used += size;
        return s;
    }
}
static inline u32 gv_address(const struct GvSlot *s) { return 0x04000000u + vram_geometry_base + s->offset; }

/* the copy is made: draw from it */
static void gv_activate(struct GvSlot *s)
{
    if (s->v) {
        s->v->vram = gv_address(s);
    } else if (s->e) {
        gv_skin(s->e, s->index, gv_address(s), GV_PATCH);
    } else {
        u32 address, size;
        gv_patch(gv_rigid_vertices(s->mesh, s->index, &address, &size), gv_address(s));
    }
}

static u32 gv_admit_rigid(NrMesh *m, u32 part, u32 level, u32 group)
{
    u32 index = NR_LEVELS * part + level, address, size;
    while (index % NR_LEVELS && m->frag[index] == m->frag[index - 1]) {
        index--; /* a level without a list of its own */
    }
    if (m->resident[index] || !m->frag[index]) {
        return 0;
    }
    u32 *pair = gv_rigid_vertices(m, index, &address, &size);
    if (!pair || !size) {
        return 0;
    }
    struct GvSlot *s = gv_place(size);
    if (!s) {
        gv_pause_until = stat_frames + 30;
        return 0;
    }
    s->mesh = m;
    s->e = 0;
    s->v = 0;
    s->index = (u16)index;
    s->group = (u16)group;
    s->ram = address;
    s->levels = 0;
    for (u32 l = index % NR_LEVELS; l < NR_LEVELS && m->frag[NR_LEVELS * part + l] == m->frag[index]; l++) {
        s->levels |= 1u << l;
    }
    gv_copy(gv_address(s), (const void *)address, size);
    gv_activate(s);
    m->resident[index] = 1;
    return size;
}
static u32 gv_admit_mesh(NrMesh *m)
{
    u32 bytes = 0;
    if (!m->pbox || !m->resident || m->dyn || !m->vc) { /* vc 0: not drawn yet, nr_plain still edits the lists */
        return 0;
    }
    int whole = gv_age(m->packet_seen & 63) <= GV_RECENT;
    for (u32 q = 0, g = 0; q < m->np && bytes < GV_FRAME_BYTES && gv_pause_until <= stat_frames; q++) {
        u32 part = part_at(m, q), group = GV_NONE;
        while (m->grp && g + 1u < m->ngrp && m->grp[g + 1].first <= q) {
            g++;
        }
        if (m->grp && q < m->grp[g].first + (u32)m->grp[g].n) {
            group = g;
        }
        if (m->pbox[q].skip) {
            continue;
        }
        u8 seen = m->pbox[q].seen;
        if (gv_age(seen & 63) <= GV_RECENT) {
            bytes += gv_admit_rigid(m, part, seen >> 6, group);
        }
        if (group != GV_NONE && gv_age(m->grp[group].seen & 63) <= GV_RECENT) {
            bytes += gv_admit_rigid(m, part, m->grp[group].seen >> 6, group);
        }
        if (whole) {
            bytes += gv_admit_rigid(m, part, m->packet_seen >> 6, group);
        }
    }
    return bytes;
}
static void geometry_want_skin(GeometryEntry *e, int lod)
{
    if (vram_geometry_capacity && gv_wanted_count < 32) {
        gv_wanted[gv_wanted_count].e = e;
        gv_wanted[gv_wanted_count++].lod = lod;
    }
}
const void *vram_vertices(VramVertices *v, const void *ram, u32 size)
{
    if (!vram_geometry_capacity) {
        return ram;
    }
    v->seen = geometry_stamp(0);
    if (v->vram && v->ram == ram && v->size >= size) {
        return (const void *)v->vram;
    }
    if (!v->vram && !v->wanted && gv_wanted_vertices_count < 64) {
        v->ram = ram;
        v->size = size;
        v->wanted = 1;
        gv_wanted_vertices[gv_wanted_vertices_count++] = v;
    }
    return ram;
}
/* frame start, only with the GE idle: lists and buffers it may be reading change */
static void geometry_residency_update(void)
{
    if (!vram_geometry_capacity) {
        return;
    }
    if (!gv_ready) {
        gv_ready = 1;
        for (u32 i = 0; i < GV_SLOTS; i++) {
            gv_slot[i].next = gv_free;
            gv_free = (u16)i;
        }
    }
    u32 bytes = 0;
    for (u32 i = 0; i < gv_wanted_count && bytes < GV_FRAME_BYTES && gv_pause_until <= stat_frames; i++) {
        GeometryEntry *e = gv_wanted[i].e;
        int lod = gv_wanted[i].lod;
        if (e->skin_resident >> lod & 1) {
            continue; /* asked for by two models */
        }
        u32 size = gv_skin(e, lod, 0, GV_SIZE);
        struct GvSlot *s = size ? gv_place(size) : 0;
        if (!s) {
            continue;
        }
        s->mesh = 0;
        s->e = e;
        s->v = 0;
        s->index = (u16)lod;
        gv_skin(e, lod, gv_address(s), GV_COPY);
        gv_activate(s);
        e->skin_resident |= 1u << lod;
        bytes += size;
    }
    gv_wanted_count = 0;
    for (u32 i = 0; i < gv_wanted_vertices_count; i++) {
        VramVertices *v = gv_wanted_vertices[i];
        v->wanted = 0;
        if (bytes >= GV_FRAME_BYTES || gv_pause_until > stat_frames) {
            continue; /* asked for again at its next draw */
        }
        struct GvSlot *s = gv_place(v->size);
        if (!s) {
            continue;
        }
        s->mesh = 0;
        s->e = 0;
        s->v = v;
        gv_copy(gv_address(s), v->ram, v->size);
        gv_activate(s);
        bytes += v->size;
    }
    gv_wanted_vertices_count = 0;
    /* a sixteenth of the meshes a frame: a stamp lasts longer than that */
    for (u32 i = 0; i < NR_HASH / 16 && bytes < GV_FRAME_BYTES && gv_pause_until <= stat_frames; i++, gv_scan++) {
        for (NrMesh *m = nr_mesh_table[gv_scan % NR_HASH]; m; m = m->next) {
            bytes += gv_admit_mesh(m);
        }
    }
    if (bytes) {
        copy_bytes[1] += bytes;
        copy_count[1]++;
        __asm__ volatile("sync" ::: "memory");
    }
}
/* the meshes are about to be freed; entries: the skinned entries too */
static void geometry_residency_forget(int entries)
{
    for (u16 *link = &gv_first; *link != GV_NONE;) {
        struct GvSlot *s = &gv_slot[*link];
        if ((s->e || s->v) && !entries) {
            link = &s->next;
            continue;
        }
        if (s->v) {
            s->v->vram = 0;
        }
        gv_release(link);
    }
    if (entries) {
        gv_wanted_count = 0;
        for (u32 i = 0; i < gv_wanted_vertices_count; i++) {
            gv_wanted_vertices[i]->wanted = 0;
        }
        gv_wanted_vertices_count = 0;
    }
    gv_pause_until = 0;
}
void vram_vertices_forget(VramVertices *v, u32 n)
{
    for (u32 i = 0; i < gv_wanted_vertices_count;) {
        if (gv_wanted_vertices[i] - v < (int)n && gv_wanted_vertices[i] >= v) {
            gv_wanted_vertices[i] = gv_wanted_vertices[--gv_wanted_vertices_count];
        } else {
            i++;
        }
    }
    for (u16 *link = &gv_first; *link != GV_NONE;) {
        const struct GvSlot *s = &gv_slot[*link];
        if (s->v >= v && s->v < v + n) {
            gv_evict(link);
        } else {
            link = &gv_slot[*link].next;
        }
    }
    memset(v, 0, n * sizeof *v);
}
