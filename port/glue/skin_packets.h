/* Immutable native GE dispatch packets. Geometry and palette addresses stay
 * pinned by GeometryEntry / bone_pool; matrix CONTENTS remain live animation data.
 * No vertex conversion or source display-list interpretation occurs here. */
#define SK_PACKET_BUDGET (1536u * 1024u) /* 512 KB was 85 % full with the r103 crowd (2026-12-24) */
#define SK_PACKET_HASH 512u
/* NOPs between a draw and the next matrices read from the eDRAM. Without them the GE loads the matrices while it still
 * skins the draw before them (spikes at Leon's elbows, PSP only, 2026-12-22: 0 wrong, 4 right); RAM is slow enough */
#define BONE_GAP 16u
typedef struct SkPacket {
    struct SkPacket *next, *hash_next;
    GeometryEntry *owner;
    const u32 *palette; /* its blocks: eDRAM or RAM */
    u32 matrices, lod, charge, *commands, mask, words, gap;
    u16 tail[8];
    u32 triangles, batches, bytes, bones, skipped, used;
} SkPacket;
static SkPacket *sk_packet_index[SK_PACKET_HASH];
static void skin_packets_reset_index(void) { memset(sk_packet_index, 0, sizeof sk_packet_index); }
static void skin_packets_free(GeometryEntry *e)
{
    SkPacket *p = e->packets;
    while (p) {
        SkPacket *next = p->next;
        skin_packet_bytes -= p->charge;
        free(p->commands);
        free(p);
        p = next;
    }
    e->packets = NULL;
}
/* the budget filled with packets of palettes no longer drawn (24-32 fallbacks a frame on the rapid route, each a full
 * chain walk plus the slow bone path): packets unused for 4 frames are freed (the GE is past them, two lists in flight)
 */
static u32 sk_packet_evict_frame = ~0u;
static void sk_packets_evict(void)
{
    if (sk_packet_evict_frame == stat_frames) {
        return;
    }
    sk_packet_evict_frame = stat_frames;
    for (u32 h = 0; h < SK_PACKET_HASH; ++h) {
        for (SkPacket **pp = &sk_packet_index[h], *p; (p = *pp) != NULL;) {
            if (stat_frames - p->used < 4) {
                pp = &p->hash_next;
                continue;
            }
            *pp = p->hash_next;
            for (SkPacket **op = &p->owner->packets; *op; op = &(*op)->next) {
                if (*op == p) {
                    *op = p->next;
                    break;
                }
            }
            skin_packet_bytes -= p->charge;
            free(p->commands);
            free(p);
        }
    }
}
static SkPacket *sk_packet_add(SkPacket *p, u32 hash)
{
    sceKernelDcacheWritebackRange(p->commands, (p->words * 4 + 63) & ~63u);
    p->used = stat_frames;
    p->next = p->owner->packets;
    p->owner->packets = p;
    p->hash_next = sk_packet_index[hash];
    sk_packet_index[hash] = p;
    skin_packet_bytes += p->charge;
    skin_packet_builds++;
    return p;
}
static int sk_packet_room(u32 charge)
{
    if (charge > SK_PACKET_BUDGET - skin_packet_bytes) {
        sk_packets_evict();
    }
    return charge <= SK_PACKET_BUDGET - skin_packet_bytes;
}
/* the same mesh with another palette (the next Ganado of the kind, the other frame's palette): only the matrix
 * addresses differ */
static SkPacket *sk_packet_copy(const SkPacket *from, const u32 *blocks, u32 hash)
{
    SkPacket *p = malloc(sizeof *p);
    u32 *out = p ? memalign(64, (from->words * 4 + 63) & ~63u) : NULL;
    if (!out) {
        free(p);
        return NULL;
    }
    *p = *from;
    p->commands = out;
    p->palette = blocks;
    const u32 *in = from->commands;
    const u32 old = (u32)(uintptr_t)from->palette & 0x0fffffffu, new = (u32)(uintptr_t)blocks & 0x0fffffffu;
    const u32 size = from->matrices * 64, words = from->words;
    out[0] = in[0];
    for (u32 i = 1; i < words; ++i) {
        u32 word = in[i];
        if (word >> 24 == 0x0au) { /* CALL, its BASE before it */
            u32 at = ((in[i - 1] & 0xf0000u) << 8 | (word & 0xffffffu)) - old;
            if (at < size) {
                out[i - 1] = 0x10000000u | (((new + at) >> 8) & 0xf0000u);
                word = 0x0a000000u | ((new + at) & 0xffffffu);
            }
        }
        out[i] = word;
    }
    skin_packet_copies++;
    return sk_packet_add(p, hash);
}
static SkPacket *sk_packet_make(GeometryEntry *e, const u32 *blocks, u32 np, int lod, u32 gap, u32 hash);
static SkPacket *sk_packet_get(GeometryEntry *e, const u8 *pal, int lod)
{
    u32 np = ((const u32 *)pal)[1];
    const u32 *blocks = bone_words(pal);
    u32 hash = (((u32)(uintptr_t)e >> 5) ^ ((u32)(uintptr_t)blocks >> 6) ^ np ^ (u32)lod) & (SK_PACKET_HASH - 1);
    for (SkPacket *p = sk_packet_index[hash]; p; p = p->hash_next) {
        if (p->owner == e && p->palette == blocks && p->matrices == np && p->lod == (u32)lod) {
            skin_packet_hits++;
            p->used = stat_frames;
            return p;
        }
    }
    const u32 gap = blocks == (const u32 *)(pal + 16) ? 0 : BONE_GAP, start = sceKernelGetSystemTimeLow();
    const SkPacket *like = NULL;
    if (!(gx_dbg & 0x40000000u)) { /* gxdbg 40000000: every packet from the mesh, as before */
        for (SkPacket *p = e->packets; p && !like; p = p->next) {
            like = p->matrices == np && p->lod == (u32)lod && p->gap == gap ? p : NULL;
        }
    }
    /* making room may free `like`: look first whether there is room */
    SkPacket *p = like && like->charge <= SK_PACKET_BUDGET - skin_packet_bytes
                      ? sk_packet_copy(like, blocks, hash)
                      : sk_packet_make(e, blocks, np, lod, gap, hash);
    skin_packet_us += sceKernelGetSystemTimeLow() - start;
    return p;
}
static SkPacket *sk_packet_make(GeometryEntry *e, const u32 *blocks, u32 np, int lod, u32 gap, u32 hash)
{
    const SkinHeader *sk = e->sk;
    u32 first = lod ? sk->nb_full : 0, end = lod ? sk->nb_full + sk->nb_lod : sk->nb_full;
    if (!np || end < first || end - first > (0xffffffffu - 1) / 26u) {
        return NULL;
    }
    u32 words = 1, local[8], bones = 0, skipped = 0;
    for (u32 j = 0; j < 8; ++j) {
        local[j] = 0xffffu;
    }
    for (u32 q = first; q < end; ++q) {
        const SkinBatch *b = sk->b + q;
        if (b->nw > 8) {
            return NULL;
        }
        u32 loaded = bones;
        for (u32 j = 0; j < b->nw; ++j) {
            if (b->mats[j] != 0xffffu) {
                u32 mi = b->mats[j] < np ? b->mats[j] : 0;
                if (local[j] == mi) {
                    skipped++;
                    continue;
                }
                words += j == mi % 8 ? 2 : 3;
                local[j] = mi;
                bones++;
            }
        }
        words += 2 + (bones > loaded ? gap : 0);
    }
    if (words > (SK_PACKET_BUDGET - sizeof(SkPacket)) / 4) {
        return NULL;
    }
    u32 bytes = (words * 4 + 63) & ~63u, charge = bytes + sizeof(SkPacket);
    if (!sk_packet_room(charge)) {
        return NULL;
    }
    SkPacket *p = calloc(1, sizeof *p);
    u32 *commands = p ? memalign(64, bytes) : NULL;
    if (!commands) {
        free(p);
        return NULL;
    }
    memset(commands, 0, bytes);
    u32 *out = commands;
    for (u32 j = 0; j < 8; ++j) {
        local[j] = 0xffffu;
    }
    for (u32 q = first; q < end; ++q) {
        const SkinBatch *b = sk->b + q;
        u32 wait = gap; /* the buffer is zero: NOPs */
        for (u32 j = 0; j < b->nw; ++j) {
            if (b->mats[j] != 0xffffu) {
                u32 mi = b->mats[j] < np ? b->mats[j] : 0;
                if (local[j] == mi) {
                    continue;
                }
                out += wait;
                wait = 0;
                const u32 *entry = blocks + mi * 16;
                if (j != mi % 8) {
                    *out++ = 0x2a000000u | j * 12;
                    entry++;
                }
                u32 address = (u32)(uintptr_t)entry & 0x0fffffffu;
                *out++ = 0x10000000u | ((address >> 8) & 0xf0000u);
                *out++ = 0x0a000000u | (address & 0xffffffu);
                local[j] = mi;
            }
        }
        u32 address = (u32)(uintptr_t)e->gpu_skin[q].draw & 0x0fffffffu;
        *out++ = 0x10000000u | ((address >> 8) & 0xf0000u);
        *out++ = 0x0a000000u | (address & 0xffffffu);
        p->triangles += b->nidx / 3;
        p->bytes += b->nidx * (2 + ((b->nw + 1) & ~1u) + (e->h->flags & 1 ? 14 : 10));
    }
    *out++ = 0x0b000000u;
    if ((u32)(out - commands) != words) {
        free(commands);
        free(p);
        return NULL;
    }
    for (u32 j = 0; j < 8; ++j) {
        if (local[j] != 0xffffu) {
            p->mask |= 1u << j;
            p->tail[j] = local[j];
        }
    }
    p->palette = blocks;
    p->matrices = np;
    p->lod = lod;
    p->owner = e;
    p->charge = charge;
    p->commands = commands;
    p->batches = end - first;
    p->bones = bones;
    p->skipped = skipped;
    p->words = words;
    p->gap = gap;
    return sk_packet_add(p, hash);
}
static int sk_packet_emit(GeometryEntry *e, const u8 *pal, int lod, int frac)
{
    SkPacket *p = sk_packet_get(e, pal, lod);
    if (!p) {
        skin_packet_fallbacks++;
        return 0;
    }
    sceGuCallList(p->commands);
    for (u32 j = 0; j < 8; ++j) {
        if (p->mask & (1u << j)) {
            ge_bone[j].pal = pal;
            ge_bone[j].mi = p->tail[j];
            ge_bone[j].frame = stat_frames;
            ge_bone[j].frac = frac;
        }
    }
    stat_tris += p->triangles;
    stat_tris_by_kind[1] += p->triangles;
    stat_bytes_by_kind[1] += p->bytes;
    skin_batch_count += p->batches;
    skin_bones_sent += p->bones;
    skin_bones_skipped += p->skipped;
    return 1;
}
