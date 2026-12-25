/* gx/texture_binding.inl: binds converted textures and palettes and keeps them in video memory. Part of gx.c (included
 * there, uses its statics). */
/* ------------------------------------------------------------------ native textures (conv.py / texconv.py)
 * TPL texels on the disc are converted to GE layout in place; the rule (texconv.native_ok) decides per level:
 * GX format -> GE format, padded size (whole GX tiles), linear rows of pw texels (a multiple of 16 bytes) or DXT1,
 * swizzled when ph is a multiple of 8. CLUTs: header format 0x10 + GE format. */
static const u8 gx_tile[15][4] = {/* tw, th, bpp, GE format; bpp 0 = not converted */
                                  {8, 8, 4, GU_PSM_T4},
                                  {8, 4, 8, GU_PSM_T8},
                                  {8, 4, 8, GU_PSM_T8},
                                  {4, 4, 16, GU_PSM_4444},
                                  {4, 4, 16, GU_PSM_5650},
                                  {4, 4, 16, GU_PSM_4444},
                                  {4, 4, 32, GU_PSM_8888},
                                  {0},
                                  {8, 8, 4, GU_PSM_T4},
                                  {8, 4, 8, GU_PSM_T8},
                                  {0},
                                  {0},
                                  {0},
                                  {0},
                                  {8, 8, 4, GU_PSM_DXT1}};
typedef struct {
    int psm, pw, ph, swz;
} NatTex;
/* conv.py stamps each TPL image header (minFilter / magFilter / LODBias words, unused on the PSP): TEX_STAMP, the
 * FNV-1a of the level-0 block as converted (the sidecar k1 of its T4 palette / mips / side copy / pair) and the level-0
 * GE descriptor: psm | swizzled << 4 | native << 5 | pw / 4 << 6 | ph / 4 << 18. nr_init_texture copies them into the
 * TexObj.
 */
static int tex_native(const TexObj *t, NatTex *n)
{
    if (t->desc) {
        if (!(t->desc & 0x20)) {
            return 0;
        }
        n->psm = t->desc & 15;
        n->swz = t->desc >> 4 & 1;
        n->pw = (t->desc >> 6 & 0xFFF) * 4;
        n->ph = (t->desc >> 18 & 0xFFF) * 4;
        return 1;
    }
    if (t->fmt > 14 || !gx_tile[t->fmt][2]) {
        return 0;
    }
    const u8 *g = gx_tile[t->fmt];
    n->pw = (t->w + g[0] - 1) / g[0] * g[0];
    n->ph = (t->h + g[1] - 1) / g[1] * g[1];
    n->psm = g[3];
    if (t->fmt == 14) {
        n->swz = 0;
        return 1;
    }
    if (n->pw * g[2] / 8 % 16) {
        return 0;
    }
    n->swz = n->ph % 8 == 0;
    return 1;
}
static u32 __attribute__((aligned(16))) clut_grey16[16], clut_grey256[256], clut_ia4[256];
static void cluts_init(void)
{
    for (int i = 0; i < 16; i++) {
        clut_grey16[i] = (u32)(i * 17) * 0x01010101u;
    }
    for (int i = 0; i < 256; i++) {
        clut_grey256[i] = (u32)i * 0x01010101u;
        u32 v = (i & 15) * 17, a = (i >> 4) * 17;
        clut_ia4[i] = a << 24 | v << 16 | v << 8 | v;
    }
    sceKernelDcacheWritebackRange(clut_grey16, sizeof clut_grey16);
    sceKernelDcacheWritebackRange(clut_grey256, sizeof clut_grey256);
    sceKernelDcacheWritebackRange(clut_ia4, sizeof clut_ia4);
}
/* binds a native texture: 1, or 0 when it is not native (the caller decodes it) */
/* the CLUT a T4 / T8 texture samples: the TPL's (converted offline) or a fixed one for I4 / I8 / IA4; 0 = none usable
 */
/* clut_load: ge_clut is the CLUT the GE holds (0 = unknown); CLOAD reads up to 1 KB, so a repeat is skipped */
static void clut_load(int mode, int nb, const void *p)
{
    u32 key = (u32)mode << 8 | (u32)nb;
    static u32 ge_clut_key;
    if (p == ge_clut && key == ge_clut_key) {
        return;
    }
    ge_clut_pre();
    sceGuClutMode(mode, 0, 0xFF, 0);
    sceGuClutLoad(nb, p);
    ge_clut = p;
    ge_clut_key = key;
}
static int clut_bind(const TexObj *t, int psm)
{
    if (t->fmt == 8 || t->fmt == 9) {
        const TlutObj *tl = &tluts[t->tlut & 31];
        if (!tl->lut || tl->fmt < 0x10) {
            return 0; /* a CLUT the converter did not see */
        }
        int nb = (tl->n + 15) / 16;
        clut_load(tl->fmt - 0x10, nb > 32 ? 32 : nb, tl->lut);
    } else if (psm == GU_PSM_T4 || psm == GU_PSM_T8) {
        static int cl;
        if (!cl) {
            cl = 1;
            cluts_init();
        }
        clut_load(GU_PSM_8888, t->fmt == 0 ? 2 : 32, t->fmt == 0 ? clut_grey16 : t->fmt == 1 ? clut_grey256 : clut_ia4);
    }
    return 1;
}
/* sceGuTexImage; probe mode 2 drops its TFLUSH */
static void tex_img(int lv, int w, int h, int pw, const void *p) { sceGuTexImage(lv, w, h, pw, p); }
/* levels the last tex_bind_native sent (1 for every other path) */
static int bound_mip_levels;
/* Resident VRAM textures: CPU uploads once into a monotonic arena above depth.
 * Reset only after GE completion; persistent CALL lists contain no transfers. novram.txt: off. */
/* the GXCopyTex target first (gx.c efb_copy_vram_offset): GE render targets stay in the low 2 MB */
#define VT_BASE (RE4_FB_END + EFFECT_MAP_BYTES)
/* 4 MB eDRAM (PSP-2000+, edram4.prx loaded by the stub): textures get TEXTURE_BYTES, geometry gets the
 * rest */
#define VT_SIZE vram_tex_arena_size
#define NVT 1024
static struct {
    const u8 *src;
    u32 off, size, frame;
    u8 written; /* a load wrote over src: compare before the next use (tex_written_apply) */
} vt[NVT];
/* resident: no eviction, so recorded mesh blocks can keep VRAM addresses; emptied with the blocks
 * (frame_end flush, room change). Before, blocks textured from main RAM: the GE's texel reads slowed every CPU cache
 * miss (device probe: ~21 ms a frame in the village). */
static void mip_reset(void);
static void t4_reset(void);
static void nr_flush(void);
/* effect and 2D textures (immediate path): a ring of their own at the arena's end. The resident part is
 * full in the village, and full-screen effects textured from main RAM cost ~half the title's 39 ms GE time (device,
 * texprobe A/B). Entries used in the last two frames are never overwritten (the GE may still read them). */
static int vt_imm;
static struct {
    const u8 *src;
    u32 off, size, frame;
} vi[64];
static u32 vram_imm_head;
static const u8 *flip_next[8]; /* expected next frame of each animated sheet */
static int vram_flip_ram = 1;
/* textures the ring does not hold: a copy only in the 4th frame of use. Frames of an animated sheet that the rule below
 * misses (several flames at different phases, each frame held for 2-3 game frames) were copied and never used again:
 * 3 a frame, 35 KB uncached, 0.8 ms (PSP, r101 look view). One copy a frame at most: many new textures at once (a new
 * effect, a menu) do not add up to a long frame, the GE reads the others from RAM meanwhile */
#define VI_WARM_FRAMES 4
static struct {
    const u8 *src;
    u32 frame, uses;
} vi_warm[64];
static int vram_imm_warm(const u8 *src)
{
    static u32 copy_frame = ~0u;
    u32 i = ((u32)src >> 7 ^ (u32)src >> 13) & 63;
    if (vi_warm[i].src != src || vi_warm[i].frame + 4 < stat_frames) {
        vi_warm[i].src = src;
        vi_warm[i].uses = 0;
        vi_warm[i].frame = stat_frames - 1;
    }
    if (vi_warm[i].frame != stat_frames) {
        vi_warm[i].frame = stat_frames;
        vi_warm[i].uses++;
    }
    if (vi_warm[i].uses < VI_WARM_FRAMES || copy_frame == stat_frames) {
        return 0;
    }
    copy_frame = stat_frames;
    return 1;
}
static const u8 *vram_imm(const u8 *src, u32 size)
{
    /* runs of sprites bind one texture: the last hit first, then the scan */
    static int vram_imm_last;
    if (vi[vram_imm_last].src == src && vi[vram_imm_last].size >= size) {
        vi[vram_imm_last].frame = stat_frames;
        return (const u8 *)(0x04000000u + VT_BASE + VT_SIZE - VI_SIZE + vi[vram_imm_last].off);
    }
    for (int i = 0; i < 64; i++) {
        if (vi[i].src == src && vi[i].size >= size) {
            vi[i].frame = stat_frames;
            vram_imm_last = i;
            return (const u8 *)(0x04000000u + VT_BASE + VT_SIZE - VI_SIZE + vi[i].off);
        }
    }
    /* Animated sheets (fire, smoke) bind the next frame each game frame: src moves by exactly the frame size, so this
     * cache never hits and every frame was a 16 KB uncached copy (r101 house: ~7 a frame, ~3 ms CPU). The GE samples
     * those frames from RAM instead, like any other miss. noflipram.txt: copy them as before. */
    if (vram_flip_ram) {
        for (int i = 0; i < 8; i++) {
            if (flip_next[i] == src) {
                flip_next[i] = src + size;
                vram_imm_flip++;
                return src;
            }
        }
        for (int i = 0; i < 64; i++) {
            if (vi[i].src && vi[i].src + size == src && vi[i].frame + 2 > stat_frames) {
                static int flip_head;
                flip_next[flip_head] = src + size;
                flip_head = (flip_head + 1) & 7;
                vram_imm_flip++;
                return src;
            }
        }
        if (!vram_imm_warm(src)) {
            vram_imm_flip++;
            return src;
        }
    }
    u32 sz = (size + 511) & ~511u;
    if (sz > VI_SIZE) {
        vram_imm_misses++;
        return src;
    }
    /* first gap from the head that no entry of the last two frames overlaps. Before (fix) a miss left the head
     * where it was: one small in-use entry after it sent a big texture to main RAM every frame (village HUD, 32 KB). */
    int wraps = 0;
    for (int tries = 0;; tries++) {
        if (vram_imm_head + sz > VI_SIZE) {
            vram_imm_head = 0;
            if (++wraps > 1) {
                vram_imm_misses++;
                return src;
            }
        }
        int blk = -1;
        for (int i = 0; i < 64; i++) {
            if (vi[i].src && vi[i].frame + 2 > stat_frames && vi[i].off < vram_imm_head + sz &&
                vram_imm_head < vi[i].off + vi[i].size) {
                blk = i;
                break;
            }
        }
        if (blk < 0) {
            break;
        }
        if (tries >= 64) {
            vram_imm_misses++;
            return src;
        }
        vram_imm_head = vi[blk].off + vi[blk].size;
    }
    int slot = -1;
    for (int i = 0; i < 64; i++) {
        if (!vi[i].src || (vi[i].off < vram_imm_head + sz && vram_imm_head < vi[i].off + vi[i].size)) {
            vi[i].src = 0;
            if (slot < 0) {
                slot = i;
            }
        }
    }
    /* all 64 entries live: reuse the least recently used one that is not in use */
    if (slot < 0) {
        for (int i = 0; i < 64; i++) {
            if (vi[i].frame + 2 <= stat_frames && (slot < 0 || vi[i].frame < vi[slot].frame)) {
                slot = i;
            }
        }
        if (slot < 0) {
            vram_imm_misses++;
            return src;
        }
    }
    u8 *dst = (u8 *)(0x04000000u + VT_BASE + VT_SIZE - VI_SIZE + vram_imm_head);
    /* by the CPU. sceGuCopyImage in the list left these textures scrambled on the PSP (HUD, menu footer, map legend;
     * not in PPSSPP). The range is free: no entry of the last two frames overlaps it, and the GE is at most one frame
     * behind */
    memcpy((void *)((u32)dst | 0x40000000u), src, size);
    copy_bytes[0] += size;
    copy_count[0]++;
    __asm__ volatile("sync" ::: "memory");
    sceGuTexFlush();
    vi[slot].src = src;
    vi[slot].off = vram_imm_head;
    vi[slot].size = sz;
    vi[slot].frame = stat_frames;
    vram_imm_head += sz;
    vram_imm_copies++;
    return dst;
}
/* bytes of the 2D ring bound within the last 60 frames */
static u32 vram_ring_live(void)
{
    u32 live = 0;
    for (int i = 0; i < 64; i++) {
        live += vi[i].src && vi[i].frame + 60 > stat_frames ? vi[i].size : 0;
    }
    return live;
}
/* native lists hold VRAM texture addresses */
static void vram_tex_reset(void)
{
    memset(vt, 0, sizeof vt);
    memset(vi, 0, sizeof vi);
    memset(flip_next, 0, sizeof flip_next);
    vram_imm_head = 0;
    vram_tex_head = 0;
    mip_reset();
    t4_reset();
    nr_flush();
}
/* its VRAM stays used until the reset */
static void vram_tex_forget(const u8 *src)
{
    for (int i = 0; i < NVT; i++) {
        if (vt[i].src == src) {
            vt[i].src = 0;
        }
    }
}
static const u8 *vram_tex_any(const u8 *src, u32 size, int unaligned_ok)
{
    if (tex_probe) {
        return (const u8 *)(0x04000000u + VT_BASE);
    }
    if (!vram_textures_on || (((u32)src & 15) && !unaligned_ok) || size > 128 * 1024) {
        return src;
    }
    if (vt_imm) {
        return vram_imm(src, size);
    }
    u32 h = ((u32)src >> 5) % NVT, slot = NVT;
    for (int k = 0; k < 8; k++) {
        u32 i = (h + k) % NVT;
        if (vt[i].src == src && vt[i].size >= size && vt[i].written) {
            if (memcmp((const void *)(0x44000000u + VT_BASE + vt[i].off), src, size)) {
                vt[i].src = 0; /* recorded lists still use this copy: it stays, the new texels get another place */
            }
            vt[i].written = 0;
        }
        if (vt[i].src == src && vt[i].size >= size) {
            vt[i].frame = stat_frames;
            vram_tex_hits++;
            return (const u8 *)(0x04000000u + VT_BASE + vt[i].off);
        }
        if (!vt[i].src && slot == NVT) {
            slot = i;
        }
    }
    u32 sz = (size + 511) & ~511u;
    if (vram_tex_head + sz > VT_SIZE - VI_SIZE || slot == NVT) {
        vram_tex_full_count++;
        return src;
    }
    u8 *dst = (u8 *)(0x04000000u + VT_BASE + vram_tex_head);
    /* Upload once, outside the recorded GE command stream. This function also
     * runs while nr_record_fragments records a persistent GU_CALL: a CopyImage recorded
     * there would copy the texture again on EVERY instance/frame. Allocations
     * are monotonic, and the arena resets only after GE completion, so this
     * newly reserved range cannot be in use by an earlier draw. */
    u8 *uncached = (u8 *)((u32)dst | 0x40000000u);
    memcpy(uncached, src, size);
    copy_bytes[2] += size;
    copy_count[2]++;
    if (sz > size) {
        memset(uncached + size, 0, sz - size);
    }
    __asm__ volatile("sync" ::: "memory");
    vt[slot].src = src;
    vt[slot].off = vram_tex_head;
    vt[slot].size = sz;
    vt[slot].frame = stat_frames;
    vt[slot].written = 0;
    vram_tex_head += sz;
    vram_tex_copies++;
    vram_tex_bytes += sz;
    return dst;
}
/* the GE needs 16-byte aligned texels: an unaligned src is only good for a VRAM copy (callers treat p == src as "not
 * copied") */
static const u8 *vram_tex(const u8 *src, u32 size) { return vram_tex_any(src, size, 0); }
/* offline DXT1 mip levels of single-level CMPR textures (gemodel.texture_mips), found by the hash of level 0 and
 * copied into VRAM at once; the RAM copy is freed (the PSP heap has no room for ~340 KB of levels: dev_46 lost display
 * lists to it). VRAM full: the texture keeps one level. Remembered per address, misses too (no rehash); emptied with
 * the VRAM textures. */
#define MIP_SALT 0x3A1F00D5u
/* off: dev_47 GE wait -1 ms only, textures blurrier vs the GameCube */
static int mipmaps_on;
typedef struct {
    const u8 *img;
    u16 w, h;
    const u8 *vp;
    u8 nl, written;
    u32 used, key;
} MipTex;
static MipTex mip_tex[256]; /* 64 sets x 4 ways, LRU */
static u32 tex_hash(const TexObj *t);
/* an entry found by its address: does the texture there still have the entry's key? Only looked at after a load wrote
 * over it (tex_written_apply) */
static int tex_same(u8 *written, u32 key, const TexObj *t)
{
    if (__builtin_expect(!*written, 1)) {
        return 1;
    }
    *written = 0;
    return tex_hash(t) == key;
}
static void mip_reset(void) { memset(mip_tex, 0, sizeof mip_tex); }
static int mip_find(const TexObj *t, const u8 **vp)
{
    MipTex *set = &mip_tex[((u32)t->img >> 5 ^ t->w * 7) % 64 * 4], *e = 0;
    for (int k = 0; k < 4 && !e; k++) {
        if (set[k].img == t->img && set[k].w == t->w && set[k].h == t->h) {
            if (tex_same(&set[k].written, set[k].key, t)) {
                e = &set[k];
            } else {
                set[k].img = 0;
            }
        }
    }
    if (!e) {
        e = &set[0];
        for (int k = 1; k < 4; k++) {
            if (set[k].used < e->used) {
                e = &set[k];
            }
        }
        e->img = t->img;
        e->w = t->w;
        e->h = t->h;
        e->vp = 0;
        e->nl = 1;
        e->written = 0;
        e->key = tex_hash(t);
        void *b = 0;
        u32 sz;
        if (ge_store_find(e->key, ((u32)t->w | (u32)t->h << 12 | 14u << 24) ^ MIP_SALT, &b, &sz)) {
            const u32 *mb = (const u32 *)b;
            if (mb[0] == 8 && mb[1] == t->w && mb[2] == t->h && mb[3] > 1 && mb[3] <= 8) {
                u32 total = 0;
                for (u32 i = 1; i < mb[3]; i++) {
                    total += (t->w >> i) * (t->h >> i) / 2;
                }
                if (16 + total <= sz) {
                    sceKernelDcacheWritebackRange(b, sz);
                    const u8 *p = vram_tex((const u8 *)(mb + 4), total);
                    if (p != (const u8 *)(mb + 4)) {
                        e->vp = p;
                        e->nl = (u8)mb[3];
                    }
                }
            }
            /* the blob's address can come back for another texture */
            vram_tex_forget((const u8 *)(mb + 4));
            free_late(b);
        } else if (glue_ge_try_again) {
            e->img = 0; /* look again at the next bind */
        }
    }
    e->used = ++tex_tick;
    *vp = e->vp;
    return e->nl;
}
/* CMPR textures the converter made swizzled T4 in place (texconv.cmpr_t4, R1): their 16-colour palette (8888) from the
 * sidecar, found by the hash of the texels once per address; misses remembered (old DXT1 data: no palette) */
#define T4_SALT 0x7C1A40D5u
/* mp: levels 1.. in VRAM, or a RAM copy (mpram). nl 0: T8 (gemodel.texture_t8), pal = 256 colours, then the texels */
typedef struct {
    const u8 *img;
    u16 w, h;
    void *pal;
    const u8 *mp;
    u8 nl, mpram, written;
    u32 used, key;
} T4Tex;
/* sets of 8, LRU. 64 sets of 4 were too few: with five textures of one set in view, one palette was read every frame */
#define T4_SETS 128
#define T4_WAYS 8
static T4Tex t4_tex[T4_SETS * T4_WAYS];
/* thrown out of the cache. Draw lists still point to their palettes and levels, so they live until the lists go
 * (nr_flush); a texture that comes back takes its entry from here. (Before, it was read again and the old one stayed:
 * the C heap grew by a palette a frame until it was full and the inventory and the HUD broke, 2026-12-23.) */
#define T4_OLD 1024
static T4Tex t4_old[T4_OLD];
static void t4_free(T4Tex *e)
{
    if (e->pal && !e->nl) {
        vram_tex_forget(e->pal); /* a later blob can get this address */
    }
    free_late(e->pal);
    if (e->mpram) {
        free_late((void *)e->mp);
    }
    memset(e, 0, sizeof *e);
}
static void t4_old_free(void)
{
    for (int i = 0; i < t4_old_count; i++) {
        t4_free(&t4_old[i]);
    }
    t4_old_count = 0;
}
static void t4_reset(void)
{
    for (int i = 0; i < T4_SETS * T4_WAYS; i++) {
        t4_free(&t4_tex[i]);
    }
}
/* img 0 in the result: no memory for the palette now, do not draw the texture (its texels are not DXT1) */
static const T4Tex *t4_find(const TexObj *t)
{
    T4Tex *set = &t4_tex[(((u32)t->img >> 4) * 0x9E3779B1u >> 16) % T4_SETS * T4_WAYS], *e = 0;
    for (int k = 0; k < T4_WAYS && !e; k++) {
        if (set[k].img == t->img && set[k].w == t->w && set[k].h == t->h) {
            if (tex_same(&set[k].written, set[k].key, t)) {
                e = &set[k];
            } else {
                set[k].img = 0;
            }
        }
    }
    if (!e) {
        e = &set[0];
        for (int k = 1; k < T4_WAYS; k++) {
            if (set[k].used < e->used) {
                e = &set[k];
            }
        }
        T4Tex out = *e;
        u32 key = tex_hash(t);
        int back = 0;
        while (back < t4_old_count && (t4_old[back].key != key || t4_old[back].w != t->w || t4_old[back].h != t->h)) {
            back++;
        }
        int found_old = back < t4_old_count;
        if (found_old) {
            *e = t4_old[back];
            e->img = t->img;
            e->written = 0;
            t4_old[back] = t4_old[--t4_old_count];
        }
        if (out.pal) {
            if (t4_old_count < T4_OLD) {
                t4_old[t4_old_count++] = out;
            } else {
                t4_free(&out);
            }
        }
        if (found_old) {
            e->used = ++tex_tick;
            return e;
        }
        t4_misses++;
        void *b = 0;
        u32 sz;
        const u8 *mp = 0;
        u8 nl = 1, mpram = 0;
        int found = ge_store_find(key, ((u32)t->w | (u32)t->h << 12 | 14u << 24) ^ T4_SALT, &b, &sz);
        if (found && sz == 1024u + (u32)t->w * t->h) {
            nl = 0;
            sceKernelDcacheWritebackRange(b, sz);
        } else if (found && sz >= 64) {
            /* offline mip levels (texconv.t4_mips): into VRAM, then only the palette stays in RAM */
            if (sz >= 68) {
                u32 n = ((const u32 *)b)[16], total = 0;
                for (u32 i = 1; i <= n && i < 8; i++) {
                    total += ((u32)t->w >> i) * ((u32)t->h >> i) / 2;
                }
                /* not on the immediate path: its VRAM ring is reused within frames (mp is cached) and its GE copy needs
                 * a 16-aligned src */
                if (n && n < 8 && 68 + total <= sz && !vt_imm) {
                    /* +68: never 16-aligned, so the levels are dropped. vram_tex_any(src, total, 1) took them, neutral
                     * on r100 and the suspect of the dev_mip103 device freeze (r102 load): reverted until proven */
                    const u8 *src = (const u8 *)b + 68, *p = vram_tex(src, total);
                    if (p != src) {
                        mp = p;
                        nl = (u8)(1 + n);
                    } else {
                        /* +68 is never 16-aligned, so every level was dropped (no T4 mips anywhere: census
                         * 4:N/0 on device). The GE samples the levels from a 16-aligned RAM copy instead */
                        u8 *r = (gx_dbg & 0x1000) ? 0 : memalign(16, total);
                        if (r) {
                            memcpy(r, src, total);
                            copy_bytes[3] += total;
                            copy_count[3]++;
                            sceKernelDcacheWritebackRange(r, total);
                            mp = r;
                            mpram = 1;
                            nl = (u8)(1 + n);
                        } else {
                            t4_nomip_vram++;
                        }
                    }
                    vram_tex_forget(src); /* the blob's address can come back for another texture */
                }
                void *pal = memalign(64, 64);
                if (pal) {
                    memcpy(pal, b, 64);
                    free_late(b);
                    b = pal;
                }
            } else {
                t4_nomip_none++;
            }
            sceKernelDcacheWritebackRange(b, 64);
        } else {
            free_late(b);
            b = 0;
        }
        e->img = !found && glue_ge_try_again ? 0 : t->img;
        e->key = key;
        e->w = t->w;
        e->h = t->h;
        e->pal = b;
        e->mp = mp;
        e->nl = nl;
        e->mpram = mpram;
        e->written = 0;
    }
    e->used = ++tex_tick;
    return e;
}
static u32 tex_census[16][2]; /* binds by psm, [1] = with mip levels (CLUT4/8 census; gx/model_renderer.inl logs it) */
#define TEX_CENSUS(p, l) (tex_census[(p) & 15][(l) > 1]++)
/* TPL formats 7 and 10 (GX does not use them; ps2swap.pal_block): a 256 or 16 colour 8888 CLUT, then swizzled T8 / T4
 * texels. The PS2's own picture and palette: as RGBA8 it took four to eight times the memory. */
static int tex_bind_palette(const TexObj *t)
{
    int t8 = t->fmt == 7, psm = t8 ? GU_PSM_T8 : GU_PSM_T4;
    u32 clut_bytes = t8 ? 1024 : 64, texels = (u32)t->w * t->h;
    clut_load(GU_PSM_8888, t8 ? 32 : 2, t->img);
    ge_tex_mode(psm, 0, 1);
    tex_img(0, t->w, t->h, t->w, vram_tex(t->img + clut_bytes, t8 ? texels : texels / 2));
    bound_mip_levels = 1;
    TEX_CENSUS(psm, 1);
    return 1;
}
static int tex_bind_native(const TexObj *t)
{
    if (t->fmt == 7 || t->fmt == 10) {
        return tex_bind_palette(t);
    }
    if (t->fmt == 14 && t->lv <= 1 && t->w >= 32 && t->h >= 8 && !(t->w & (t->w - 1)) && !(t->h & (t->h - 1)) &&
        !(gx_dbg & 0x20000000)) {
        const T4Tex *e = t4_find(t);
        const void *pal = e->pal;
        if (!e->img) {
            return 0;
        }
        if (pal && !e->nl) { /* CLUT and texels into VRAM together, as in the pair texture's T8 */
            const u8 *p = vram_tex(pal, 1024 + (u32)t->w * t->h);
            if (ge_clut != p) {
                ge_clut_pre();
                sceGuClutMode(GU_PSM_8888, 0, 0xff, 0);
                sceGuClutLoad(32, p);
                ge_clut = p;
            }
            ge_tex_mode(GU_PSM_T8, 0, 1);
            tex_img(0, t->w, t->h, t->w, p + 1024);
            bound_mip_levels = 1;
            TEX_CENSUS(GU_PSM_T8, 1);
            return 1;
        }
        if (pal) {
            int nl = (gx_dbg & 0x1000) ? 1 : e->nl; /* gxdbg 1000: one level */
            if (ge_clut != pal) {
                ge_clut_pre();
                sceGuClutMode(GU_PSM_8888, 0, 0xff, 0);
                sceGuClutLoad(2, pal);
                ge_clut = pal;
            }
            ge_tex_mode(GU_PSM_T4, nl - 1, 1);
            tex_img(0, t->w, t->h, t->w, vram_tex(t->img, (u32)t->w * t->h / 2));
            const u8 *p = e->mp;
            for (int i = 1; i < nl; i++) {
                tex_img(i, t->w >> i, t->h >> i, t->w >> i, p);
                p += ((u32)t->w >> i) * ((u32)t->h >> i) / 2;
            }
            bound_mip_levels = nl;
            bound_mip_filter = nl > 1;
            TEX_CENSUS(GU_PSM_T4, nl);
            return 1;
        }
    }
    NatTex n;
    if (!tex_native(t, &n)) {
        return 0;
    }
    if (!clut_bind(t, n.psm)) {
        return 0;
    }
    /* more levels only while texconv.native_ok holds for each (and the swizzle flag, which is per texture, agrees);
     * the GX data of the rest is not GE layout */
    int lv = 1, bpp = gx_tile[t->fmt][2];
    struct {
        int w, h, pw;
        u32 off;
    } L[12];
    u32 off = 0, end = n.pw * n.ph * bpp / 8;
    NatTex m = n;
    for (; lv < ((gx_dbg & 0x1000) ? 1 : t->lv) && lv < 12; lv++) {
        TexObj l = *t;
        l.key = l.desc = 0;
        l.w = t->w >> lv ? t->w >> lv : 1;
        l.h = t->h >> lv ? t->h >> lv : 1;
        if (t->w >> lv == 0 && t->h >> lv == 0) {
            break;
        }
        if (t->fmt == 14 && (l.w < 4 || l.h < 4)) {
            break;
        }
        off += m.pw * m.ph * bpp / 8; /* the previous level's padded size */
        if (!tex_native(&l, &m) || m.swz != n.swz) {
            break;
        }
        L[lv].w = pow2(l.w);
        L[lv].h = pow2(l.h);
        L[lv].pw = m.pw;
        L[lv].off = off;
        end = off + m.pw * m.ph * bpp / 8;
    }
    /* desc bit 30: texels change every frame (mov.c), no VRAM copy */
    const u8 *base = (t->desc & 0x40000000u) ? t->img : vram_tex(t->img, end);
    for (int i = 1; i < lv; i++) {
        tex_img(i, L[i].w, L[i].h, L[i].pw, base + L[i].off);
    }
    if (lv == 1 && t->fmt == 14 && t->w >= 16 && t->h >= 16 && !(t->w & (t->w - 1)) && !(t->h & (t->h - 1)) &&
        mipmaps_on) {
        const u8 *p;
        int nl = mip_find(t, &p);
        for (int i = 1; i < nl; i++) {
            tex_img(i, t->w >> i, t->h >> i, t->w >> i, p);
            p += (t->w >> i) * (t->h >> i) / 2;
        }
        if (nl > 1) {
            lv = nl;
        }
    }
    bound_mip_levels = lv;
    /* gecycle 8: DXT1 sampled as swizzled T4 (same bytes and size, no DXT decode): format probe */
    if (ge_probe_mode == 8 && ge_probe_fixed && n.psm == GU_PSM_DXT1) {
        static u16
            __attribute__((aligned(16))) gray[16] = {0x0000, 0x1082, 0x2104, 0x3186, 0x4208, 0x528a, 0x630c, 0x738e,
                                                     0x8410, 0x9492, 0xa514, 0xb596, 0xc618, 0xd69a, 0xe71c, 0xffff};
        ge_clut_pre();
        sceGuClutMode(GU_PSM_5650, 0, 0xff, 0);
        sceGuClutLoad(2, gray);
        ge_clut = gray;
        ge_tex_mode(GU_PSM_T4, 0, 1);
        tex_img(0, pow2(t->w), pow2(t->h), n.pw, base);
        bound_mip_levels = 1;
        return 1;
    }
    ge_tex_mode(n.psm, lv - 1, n.swz);
    tex_img(0, pow2(t->w), pow2(t->h), n.pw, base);
    TEX_CENSUS(n.psm, lv);
    return 1;
}
/* textures whose level 0 the converter could not convert in place (rows not a multiple of 16 bytes): a padded GE copy
 * from the sidecars (gemodel.py texture), found by the hash of the GX texels; remembered per address */
/* blob 0: none */
typedef struct {
    const u8 *img;
    u16 w, h;
    u8 fmt, written;
    const u32 *blob;
    u32 used, bsz, key;
} SideTex;
/* 128 sets x 4 ways (direct-mapped thrashed: every miss re-reads the sidecar) */
#define NSIDE 512
/* colour from one texture, alpha from a mask (tev_alphamap): the converter's DXT3 copy of both (gemodel.texture_pair)
 */
#define PAIR_SALT 0x5A17F00Du
typedef struct {
    const u8 *img, *mimg;
    const u32 *blob;
    u32 used, key, mkey;
    u8 written, mwritten;
} PairTex;
static PairTex pair_tex[128]; /* 32 sets x 4 ways, LRU */
static u32 tex_hash_full(const TexObj *t)
{
    const u8 *g = gx_tile[t->fmt];
    u32 pw = (t->w + g[0] - 1) / g[0] * g[0], ph = (t->h + g[1] - 1) / g[1] * g[1], n = pw * ph * g[2] / 8,
        h = 0x811C9DC5u;
    for (u32 i = 0; i < n; i++) {
        h = (h ^ t->img[i]) * 0x01000193u;
    }
    return h;
}
/* tex_hash walks the whole texture (up to 128 KB, ~3 ms in PPSSPP) and every pair-table refill needs two; the 64-entry
 * table thrashes with ~50 pairs in view (village). The hash is memoised per address, validated by 16 sampled words. */
static struct {
    const u8 *img;
    u32 w, h, fmt, sig, hash;
} hash_memo[256];
static u32 tex_hash(const TexObj *t)
{
    if (t->key) {
        return t->key;
    }
    stat_tex_hashes++;
    const u8 *g = gx_tile[t->fmt];
    u32 n = (t->w + g[0] - 1) / g[0] * g[0] * ((t->h + g[1] - 1) / g[1] * g[1]) * g[2] / 8, sig = n;
    u32 step = n >= 128 ? (n / 16) & ~3u : 4, k = n >= 128 ? 16 : n / 4;
    for (u32 i = 0; i < k; i++) {
        sig = (sig ^ *(const u32 *)(t->img + i * step)) * 0x01000193u;
    }
    typeof(hash_memo[0]) *m = &hash_memo[((u32)t->img >> 5) * 0x9E3779B1u >> 24];
    if (m->img != t->img || m->w != t->w || m->h != t->h || m->fmt != t->fmt || m->sig != sig) {
        m->img = t->img;
        m->w = t->w;
        m->h = t->h;
        m->fmt = t->fmt;
        m->sig = sig;
        m->hash = tex_hash_full(t);
    }
    return m->hash;
}
/* level 0 kept as GX by the converter (rows not a multiple of 16 bytes: HUD strips, small icons): the padded GE copy
 * from the sidecar (gemodel.texture: u32 psm, pitch, height, swizzled, texels). Restored for the immediate path. */
static SideTex side_tex[NSIDE];
/* every texture cache here finds its entry by the texture's address (and size). A file read into memory
 * that held another texture of that size (sub screens, file pages, the codec: no room change, so no reset) kept the
 * old entry: on the device the codec's top-left background tile was drawn with the palette of the texture that had
 * been there (PPSSPP: other heap addresses, not seen). dvd.c / io.c report each range they write, and DCFlushRange the
 * ranges the game copies a file to: it reads most files into a buffer first (glue_tex_range_written, gx.c). Their
 * entries are compared with the new contents on the next use. Most are unchanged (the inventory swaps 3 MB out and
 * back), and keep their palette and place in VRAM. */
static void tex_written_apply(void)
{
    typeof(tex_written_queue[0]) r[16];
    int st = sceKernelCpuSuspendIntr();
    int n = tex_written_count > 16 ? 1 : tex_written_count;
    memcpy(r, tex_written_queue, sizeof r);
    tex_written_count = 0;
    sceKernelCpuResumeIntr(st);
    for (int j = 0; j < n; j++) {
        const u8 *a = r[j].p;
        u32 len = r[j].len;
        nr_meshes_rewritten(a, len);
        for (int i = 0; i < 64; i++) {
            if (vi[i].src && (u32)(vi[i].src - a) < len) {
                vi[i].src = 0;
            }
        }
        for (int i = 0; i < 256; i++) {
            if ((u32)(hash_memo[i].img - a) < len) {
                hash_memo[i].img = 0;
            }
        }
        for (int i = 0; i < NVT; i++) {
            if (vt[i].src && (u32)(vt[i].src - a) < len) {
                vt[i].written = 1;
            }
        }
        for (int i = 0; i < T4_SETS * T4_WAYS; i++) {
            if (t4_tex[i].img && (u32)(t4_tex[i].img - a) < len) {
                t4_tex[i].written = 1;
            }
        }
        for (int i = 0; i < 256; i++) {
            if (mip_tex[i].img && (u32)(mip_tex[i].img - a) < len) {
                mip_tex[i].written = 1;
            }
        }
        for (int i = 0; i < NSIDE; i++) {
            if (side_tex[i].img && (u32)(side_tex[i].img - a) < len) {
                side_tex[i].written = 1;
            }
        }
        for (int i = 0; i < 128; i++) {
            pair_tex[i].written |= (u32)(pair_tex[i].img - a) < len;
            pair_tex[i].mwritten |= (u32)(pair_tex[i].mimg - a) < len;
        }
    }
    imm_tex_ok = 0; /* the immediate path's "same texture as the last draw" */
}
static int tex_bind_side(const TexObj *t)
{
    if (t->fmt > 9 || !gx_tile[t->fmt][2] || (u32)t->img < 0x08000000u || (u32)t->img >= 0x0C000000u) {
        return 0;
    }
    SideTex *set = &side_tex[((u32)t->img >> 5 ^ t->fmt * 31 ^ t->w * 7) % (NSIDE / 4) * 4], *e = 0;
    for (int k = 0; k < 4 && !e; k++) {
        if (set[k].img == t->img && set[k].w == t->w && set[k].h == t->h && set[k].fmt == t->fmt) {
            if (tex_same(&set[k].written, set[k].key, t)) {
                e = &set[k];
            } else {
                set[k].img = 0;
            }
        }
    }
    if (!e) {
        e = &set[0];
        for (int k = 1; k < 4; k++) {
            if (set[k].used < e->used) {
                e = &set[k];
            }
        }
        if (e->blob) {
            vram_tex_forget((const u8 *)(e->blob + 4));
            free_late(e->blob);
        }
        void *b = 0;
        u32 sz;
        e->written = 0;
        e->key = tex_hash(t);
        if (ge_store_find(e->key, t->w | t->h << 12 | (u32)t->fmt << 24, &b, &sz) && sz > 16) {
            sceKernelDcacheWritebackRange(b, sz);
        } else {
            free(b);
            b = 0;
        }
        e->img = !b && glue_ge_try_again ? 0 : t->img;
        e->w = t->w;
        e->h = t->h;
        e->fmt = t->fmt;
        e->blob = b;
        e->bsz = b ? sz : 0;
    }
    e->used = ++tex_tick;
    if (!e->blob) {
        return 0;
    }
    int psm = (int)e->blob[0];
    if (!clut_bind(t, psm)) {
        return 0;
    }
    ge_tex_mode(psm, 0, (int)e->blob[3]);
    tex_img(0, pow2(t->w), pow2(t->h), (int)e->blob[1], e->blob + 4);
    bound_mip_levels = 1;
    TEX_CENSUS(psm, 1);
    return 1;
}
static int tex_bind_pair(const TexObj *t, const TexObj *m)
{
    if (t->fmt != 14 || (m->fmt != 0 && m->fmt != 1) || t->w != m->w || t->h != m->h) {
        return 0;
    }
    PairTex *set = &pair_tex[((u32)t->img >> 5 ^ (u32)m->img >> 7) % 32 * 4], *e = 0;
    for (int k = 0; k < 4 && !e; k++) {
        if (set[k].img == t->img && set[k].mimg == m->img) {
            if (tex_same(&set[k].written, set[k].key, t) && tex_same(&set[k].mwritten, set[k].mkey, m)) {
                e = &set[k];
            } else {
                set[k].img = 0;
            }
        }
    }
    if (!e) {
        e = &set[0];
        for (int k = 1; k < 4; k++) {
            if (set[k].used < e->used) {
                e = &set[k];
            }
        }
        e->img = 0;
    }
    e->used = ++tex_tick;
    if (e->img != t->img || e->mimg != m->img) {
        void *b = 0;
        u32 sz;
        vram_tex_forget((const u8 *)e->blob + 16); /* a later blob can get this address */
        free_late(e->blob);
        e->written = e->mwritten = 0;
        e->key = tex_hash(t);
        e->mkey = tex_hash(m);
        if (!ge_store_find(e->key, e->mkey ^ PAIR_SALT, &b, &sz)) {
            b = 0;
            static int nmiss; /* the dark layer is then drawn without its mask */
            if (nmiss++ < 16) {
                glue_log("gx: no colour + mask pair for %dx%d %p + fmt %d %p (keys %08x %08x)\n", t->w, t->h, t->img,
                         m->fmt, m->img, tex_hash(t), tex_hash(m) ^ PAIR_SALT);
            }
        } else {
            sceKernelDcacheWritebackRange(b, sz);
        }
        e->img = !b && glue_ge_try_again ? 0 : t->img;
        e->mimg = m->img;
        e->blob = b;
    }
    if (!e->blob) {
        return 0;
    }
    /* gemodel.texture_pair_t8: swizzled T8 levels + 256 x 8888 CLUT, no DXT decode in the GE */
    if (e->blob[0] == 5) {
        int nl = e->blob[3] > 1 && e->blob[3] < 8 && !(gx_dbg & 0x1000) ? (int)e->blob[3] : 1, w = (int)e->blob[1],
            h = (int)e->blob[2];
        u32 total = 1024;
        for (int lv = 0; lv < nl; lv++) {
            total += (u32)(w >> lv) * (u32)(h >> lv);
        }
        /* CLUT and texels into VRAM together: recorded native fragments keep both addresses after the blob is freed */
        const u8 *p = vram_tex((const u8 *)(e->blob + 4), total);
        const void *pal = p;
        p += 1024;
        if (ge_clut != pal) {
            ge_clut_pre();
            sceGuClutMode(GU_PSM_8888, 0, 0xff, 0);
            sceGuClutLoad(32, pal);
            ge_clut = pal;
        }
        ge_tex_mode(GU_PSM_T8, nl - 1, 1);
        for (int lv = 0; lv < nl; lv++) {
            tex_img(lv, w >> lv, h >> lv, w >> lv, p);
            p += (u32)(w >> lv) * (u32)(h >> lv);
        }
        bound_mip_levels = nl;
        bound_mip_filter = nl > 1;
        TEX_CENSUS(GU_PSM_T8, nl);
        return 1;
    }
    /* levels: gemodel.texture_pair (DXT3, 1 byte a texel) */
    int nl = e->blob[3] > 1 ? (int)e->blob[3] : 1, w = t->w, h = t->h;
    u32 total = e->blob[1] * e->blob[2];
    for (int lv = 1, lw = w, lh = h; lv < nl; lv++) {
        lw >>= 1;
        lh >>= 1;
        total += ((lw + 3) & ~3) * ((lh + 3) & ~3);
    }
    const u8 *p = vram_tex((const u8 *)(e->blob + 4), total);
    tex_img(0, pow2(w), pow2(h), (int)e->blob[1], p);
    p += e->blob[1] * e->blob[2];
    for (int lv = 1; lv < nl; lv++) {
        w >>= 1;
        h >>= 1;
        int pw = (w + 3) & ~3, ph = (h + 3) & ~3;
        tex_img(lv, pow2(w), pow2(h), pw, p);
        p += pw * ph;
    }
    ge_tex_mode(GU_PSM_DXT3, nl - 1, 0);
    bound_mip_levels = nl;
    TEX_CENSUS(GU_PSM_DXT3, nl);
    return 1;
}
