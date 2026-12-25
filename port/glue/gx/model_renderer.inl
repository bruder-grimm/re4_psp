/* gx/model_renderer.inl - the native renderer: draws all 3D models, static and skinned. Part of gx.c (included at its
 * end, uses its helpers: sidecar entries, texture binding, lights, matrices).
 *
 * The game's ModelRender (trans.cpp) hands a static model here instead of running commonModelTrans. Per
 * (model data, texture set) one GE call list is built once: per part the texture words (swizzled T4 / CLUT, VRAM),
 * alpha test, vertex type and the sidecar's strip or list. Per instance and frame the CPU writes only the matrices,
 * the lights, the material colour and one CALL. No GX state, no TEV, no per-part lookups. */

/* nostatic.txt (probe r4, render state only): 1 no rigid model parts drawn, 2 only the guard-band clipped ones drawn */
static int nr_nearest_filter, nr_nostatic;
/* nr_nearest_filter: texnear.txt (probe): model textures sampled GU_NEAREST (texture-fetch share of the GE time; wrong
 * look)
 */

typedef struct NrMesh {
    struct NrMesh *next;
    const void *d, *tpl, *atpl;
    GeometryHeader box; /* all parts: model-space box (lights_select) */
    u8 frac, col, nrm, bad, skin, vc, dyn;
    /* hash of the model's texture-change table the fragments were built with */ /* vc: 0 not drawn yet, 1 vertex
                                                                                    colours, 2 plain (nr_plain) */
    u32 tchg;
    /* parts; per part a GE fragment (CALL, RET) and its sidecar entry */
    u16 np;
    /* rigid: [2i] near, [2i+1] far (texture state + draw); skinned: [2i] texture state */
    u32 **frag;
    /* rigid: triangles of frag[3i] near, frag[3i+1] far, frag[3i+2] far2 (NR_LEVELS) */
    u32 *ptri;
    const GeometryEntry **ent;
    const GeometryEntry *shadow; /* skinned: the mesh that casts (shadowmesh.py) or 0 */
    /* big parts (flags 0x20): the texture state alone, for the guard-band clipper (nr_clip_part) */
    u32 **sfrag;
    /* entry after immutable texture state in each rigid fragment */
    u32 **draw;
    /* exact equal command prefixes share an id within this mesh */
    u16 *state_id;
    u8 *bb; /* billboard blob (bbbake.py, sidecar key BB_K1 / k2) or 0 */
    /* hybrid far level (hybrid.py, key CROWN_K1): the twigs as billboards, drawn with the far lists */
    u8 *crown;
    struct {
        u32 *list;
        u32 parts, tris, own;
    } packet[3];
    u32 *billboard_state[2]; /* texture lists for the mesh billboard and crown */
    u32 billboard_tris;      /* far LOD triangles behind a whole-model billboard */
    u32 k2;                  /* model content key (trisdump.txt) */
    u32 content;             /* nr_content_key when it was built */
    u8 rewritten;            /* a load wrote over the model or its textures: compare `content` before the next use */
    /* a part binds a DXT texture: the next CLUT load needs ge_clut_pre (nr_state_call) */
    u8 dxt;
    u8 cut; /* a part is alpha-tested: drawn after the solid models (trans.cpp nb_order) */
    u8 solid; /* a part is not */
    /* rigid: the part boxes in draw order, the only thing read for a part out of view */
    struct NrPBox {
        s16 bmin[3], bmax[3];
        u16 part;
        u8 seen; /* geometry_stamp of the last draw from its list */
        u8 small : 1, skip : 1, cutout : 1; /* skip: no entry (ent[] NULL); cutout: alpha-tested */
    } *pbox;
    /* rigid, NR_GROUP_MIN parts or more: draw order (solid parts by NR_GROUP_CELL cell, then the cut-out ones) and one box
     * and call list per cell, so a far cell is one test and one call (nr_submit_rigid). place: a part's index in pbox;
     * 0 = the parts' own order */
    u16 *place;
    struct NrGroup {
        s16 bmin[3], bmax[3];
        u16 first, n;
        u8 seen;
        u32 *list[3];
        u32 tris[3];
    } *grp;
    u16 ngrp, nsolid; /* nsolid: with `place`, the cut-out parts begin there in draw order */
    /* sun shadows (sun_shadows.inl): part indices, receivers (flat) first then casters, built on first use */
    u16 *sunp, sun_nr, sun_nc;
    /* character shadows (character_shadows.inl csh_floor): per part, near and far, its triangles that face up; on first use */
    struct NrFloor {
        u16 *ix; /* kind 3: their vertices */
        u16 ni;
        u8 kind; /* 0 not looked at, 1 all, 2 none, 3 some */
    } *floor;
    /* shiny parts (specular.inl) */
    struct NrSpecular {
        u16 part;
        u8 own, tex, decay; /* own: a texture of the model's own set, not one of core.das */
        u8 bump;            /* the model's texture that shifts the highlight per pixel, 0xFF: none */
        u32 color;
    } *specular;
    u16 nspecular;
    u8 *resident; /* per part and level: its vertices are in eDRAM (geometry_residency.inl) */
    u8 packet_seen;
} NrMesh;
static inline struct NrPBox *part_box(const NrMesh *m, u32 part) { return &m->pbox[m->place ? m->place[part] : part]; }
/* nr_draw draws 0 = all parts, 1 = the solid ones, 2 = the alpha-tested ones: a run of models draws all its solid parts
 * first, so that no wire or leaf blends its soft edge with a picture still empty behind it (trans.cpp nb_order) */
int nr_part_phase;
static inline int nr_phase_skips(const NrMesh *m, u32 part) { return nr_part_phase && m->pbox && part_box(m, part)->cutout != (nr_part_phase == 2); }
/* the q-th part in draw order */
static inline u32 part_at(const NrMesh *m, u32 q) { return m->pbox ? m->pbox[q].part : q; }

/* (r50d candle glow in wrong colours, PSP only): the DXT -> CLUT reset (gx.c ge_clut_pre) was recorded into a fragment
 * only when a DXT texture happened to be bound_textures while recording; replayed in another order it was missing. Now
 * fragments never hold it: the mesh draw does it before, the few meshes with a DXT part before every state list and for
 * the next draw after them. */
static int nr_dxt_bound;
static const u32 *gu_state_end; /* list position after the last state list, or the start of a part (character_shadows.inl) */
static inline void nr_state_call(const void *list)
{
    ge_clut_pre();
    sceGuCallList(list);
    ge_tex_dxt = nr_dxt_bound;
    if (__builtin_expect(target_shown >= 0, 0)) {
        target_bind();
    }
    gu_state_end = gu_list->current;
}

#define NR_HASH 256
static NrMesh *nr_mesh_table[NR_HASH];
/* built meshes: vertices, list indices, strip indices (sharing check) */
static u32 nr_built_verts, nr_built_list_indices, nr_built_strip_indices;
static u32 nr_small, nr_skinned, nr_culled, nr_instances, nr_built, nr_bad_count, nr_reject_counts[32], nr_frame_tris;
static u32 nr_upload_cmds;
static u32 nr_frame_tri_total, nr_budget_frame_no; /* triangle budget state (nr_budget_frame) */
static f32 nr_far_scale = 1.0f;
static u32 nr_budget_over, nr_budget_peak;
static u32 nr_shadow_n, nr_shadow_miss;
static int nr_color_material_on; /* nr_draw left the GE's colour material on */
/* entry bytes of meshes drawn plain / with vertex colours (memory study) */
static u32 nr_plain_color_bytes, nr_vertex_color_bytes, nr_trimmed_count, nr_trimmed_bytes;
/* nr_record_part: texture state only (the clipper draws the part itself) */
static int nr_nodraw;
static u32 nr_clip_parts, nr_clip_tris, nr_clip_new, nr_clip_verts, nr_clip_idx;
/* cliptab.py cells per log period: drawn whole, clipped, skipped */
static u32 nr_cells_inside, nr_cells_clipped, nr_cells_outside;

/* crowns: meshes with one; per 120 frames: drawn, far instances without a fitting view (full mesh) */
static u32 nr_crown_count, nr_crown_draws, nr_crown_near_draws;
/* billboards: meshes with one, blob bytes; per 120 frames: draws, mesh tris they replaced, instances with one drawn as
 * mesh */
static u32 nr_billboard_count, nr_billboard_bytes, nr_billboard_draws, nr_billboard_tris_saved, nr_billboard_near_draws,
    nr_billboard_queue_runs;
static u32 nr_billboard_density_keep = 100, nr_billboard_density_drop;
#define NR_LEVELS 3 /* fragment levels per rigid part: near, far, far2 */
/* level probe (per 120 frames): draws, triangles, draws whose level has its own fragment */
static u32 nr_level_draws[NR_LEVELS], nr_level_tris[NR_LEVELS], nr_level_own_parts[NR_LEVELS];
/* nr_draw_far: off (nofar.txt); per log period: models drawn / culled there */
static int nr_far_off;
static u32 nr_far_models, nr_far_culled, nr_far_groups;
static u32 nr_billboard_fast_frame = ~0u, nr_billboard_texlist_frame = ~0u;
static u32 nr_packet_bytes;
#define NR_PACKET_BUDGET (64u * 1024u)
#define NR_GROUP_MIN 4
#define NR_GROUP_CELL 24000.0f

/* room change / sidecar entries freed: the lists point into them */
static void nr_flush(void)
{
    geometry_residency_forget(0);
    near_cells_forget();
    t4_old_free();
    nr_billboard_count = nr_billboard_bytes = nr_crown_count = 0;
    for (int i = 0; i < NR_HASH; i++) {
        NrMesh *m = nr_mesh_table[i];
        while (m) {
            NrMesh *n = m->next;
            for (u32 i = 0; m->frag && i < NR_LEVELS * m->np; i++) {
                if (i % NR_LEVELS == 0 ||
                    (m->frag[i] != m->frag[i - 1] && (i % NR_LEVELS < 2 || m->frag[i] != m->frag[i - 2]))) {
                    free_late(m->frag[i]);
                }
            }
            for (u32 i = 0; m->sfrag && i < m->np; i++) {
                free_late(m->sfrag[i]);
            }
            for (int l = 0; l < NR_LEVELS; ++l) {
                free_late(m->packet[l].list);
            }
            for (u32 g = 0; g < m->ngrp; g++) {
                for (int l = 0; l < NR_LEVELS; ++l) {
                    free_late(m->grp[g].list[l]);
                }
            }
            free(m->grp);
            free(m->place);
            free_late(m->billboard_state[0]);
            free_late(m->billboard_state[1]);
            free_late(m->bb);
            free_late(m->crown);
            free(m->sfrag);
            free(m->frag);
            free(m->ent);
            free(m->ptri);
            free(m->draw);
            free(m->state_id);
            free(m->pbox);
            free(m->sunp);
            for (int i = 0; m->floor && i < 2 * m->np; i++) {
                free_late(m->floor[i].ix);
            }
            free(m->floor);
            free(m->resident);
            free(m->specular);
            free(m);
            m = n;
        }
        nr_mesh_table[i] = 0;
    }
    nr_packet_bytes = 0;
}

int nr_enabled(void)
{
    if (stat_frames % 120 == 0 && glue_stats) {
        static u32 lf;
        if (lf != stat_frames) {
            lf = stat_frames;
            glue_log("nr: per 120 frames: %u instances (%u culled, %u small, %u skinned), %u tris/frame; meshes built "
                     "%u, refused %u; fallbacks:",
                     nr_instances, nr_culled, nr_small, nr_skinned, nr_frame_tris / 120, nr_built, nr_bad_count);
            for (int i = 0; i < 32; i++) {
                if (nr_reject_counts[i]) {
                    glue_log(" %d:%u", i, nr_reject_counts[i]);
                }
            }
            glue_log(" | tex psm:nomip/mip");
            for (int i = 0; i < 16; i++) {
                if (tex_census[i][0] | tex_census[i][1]) {
                    glue_log(" %d:%u/%u", i, tex_census[i][0], tex_census[i][1]);
                }
            }
            glue_log(" | shadow quads %u (no texture %u) |", nr_shadow_n, nr_shadow_miss);
            nr_shadow_n = nr_shadow_miss = 0;
            glue_log(" | budget scale %.2f over %u peak %u | fog %d %.0f..%.0f col %06x far %.0f/%.0f lod %.0f |",
                     nr_far_scale, nr_budget_over, nr_budget_peak, fog_on, fog_start, fog_end, (unsigned)fog_color,
                     dl_far, dl_far_prop, dl_lod_dist);
            nr_budget_over = nr_budget_peak = 0;
            nr_clip_tris += me_st_kept;
            nr_clip_new += me_st_new;
            me_st_kept = me_st_new = 0;
            glue_log(" | clip %u parts %u kept %u new tris, %u verts %u idx tested | cells in %u "
                     "clip %u out %u |",
                     nr_clip_parts, nr_clip_tris, nr_clip_new, nr_clip_verts, nr_clip_idx,
                     nr_cells_inside, nr_cells_clipped, nr_cells_outside);
            nr_clip_parts = nr_clip_tris = nr_clip_new = nr_clip_verts = nr_clip_idx = 0;
            nr_cells_inside = nr_cells_clipped = nr_cells_outside = 0;
            glue_log(" vc plain %u KB col %u KB, trimmed %u entries %u KB |", nr_plain_color_bytes >> 10,
                     nr_vertex_color_bytes >> 10, nr_trimmed_count, nr_trimmed_bytes >> 10);
            if (stat_near_frames) {
                glue_log(" near clip: %u frames, %u draws |", stat_near_frames, stat_near_draws);
            }
            stat_near_frames = stat_near_draws = 0;
            glue_log(" billboards %u draws in %u queue runs (%u tris/frame replaced, %u as mesh), density drops %u, "
                     "keep %u%%, %u meshes %u KB | crowns %u draws, %u far as full mesh, %u meshes |",
                     nr_billboard_draws, nr_billboard_queue_runs, nr_billboard_tris_saved / 120,
                     nr_billboard_near_draws, nr_billboard_density_drop, nr_billboard_density_keep, nr_billboard_count,
                     nr_billboard_bytes >> 10, nr_crown_draws, nr_crown_near_draws, nr_crown_count);
            nr_billboard_draws = nr_billboard_tris_saved = nr_billboard_near_draws = nr_crown_draws =
                nr_crown_near_draws = nr_billboard_queue_runs = nr_billboard_density_drop = 0;
            glue_log(" lv draws %u/%u/%u own %u/%u tris/frame %u/%u/%u lod2 %.0f |", nr_level_draws[0],
                     nr_level_draws[1], nr_level_draws[2], nr_level_own_parts[1], nr_level_own_parts[2],
                     nr_level_tris[0] / 120, nr_level_tris[1] / 120, nr_level_tris[2] / 120, dl_lod2_dist);
            memset(nr_level_draws, 0, sizeof nr_level_draws);
            memset(nr_level_tris, 0, sizeof nr_level_tris);
            memset(nr_level_own_parts, 0, sizeof nr_level_own_parts);
            glue_log(" built: %u verts, %u list idx, %u strip idx; persistent transfers %u\n", nr_built_verts,
                     nr_built_list_indices, nr_built_strip_indices, nr_upload_cmds);
            glue_log("nr far path: %u models, %u groups drawn, %u culled in 120 frames, lists %u bytes\n", nr_far_models,
                     nr_far_groups, nr_far_culled, nr_packet_bytes);
            nr_far_models = nr_far_groups = nr_far_culled = 0;
            nr_instances = nr_culled = nr_small = nr_skinned = nr_frame_tris = 0;
            memset(nr_reject_counts, 0, sizeof nr_reject_counts);
        }
    }
    return 1;
}

void nr_reject(u32 why) { nr_reject_counts[why < 32 ? why : 31]++; }

/* the game's per-model texture change (cTexChg::move: texObj[dst] = texObj[src], in order; costumes: Leon's vest,
 * gloves): the mapping applies to every mesh built while it is set, and is part of the mesh key. */
static u8 nr_texchange_map[256];
static u32 nr_texchange_hash;
void nr_set_texchg(const u8 *tbl, u32 n)
{
    u32 h = 0;
    if (n && tbl && n <= 64) {
        for (u32 i = 0; i < 256; i++) {
            nr_texchange_map[i] = (u8)i;
        }
        h = 0x811C9DC5u;
        for (u32 k = 0; k < n; k++) {
            nr_texchange_map[tbl[2 * k]] = nr_texchange_map[tbl[2 * k + 1]];
            h = (h ^ tbl[2 * k]) * 0x01000193u;
            h = (h ^ tbl[2 * k + 1]) * 0x01000193u;
        }
    }
    nr_texchange_hash = h;
}

/* the GX texture object of texture i of the info's texture set (trans.cpp commonModelTrans) */
static int nr_init_texture(TexObj *t, const u8 *tpl, const u8 *atpl, u32 i, int s16uv)
{
    if (nr_texchange_hash && i < 256) {
        i = nr_texchange_map[i];
    }
    u32 n = *(const u32 *)(tpl + 4); /* TEXPalette: version, count, descriptor array */
    const u8 *set = tpl;
    if (n == 0 || i >= n) {
        if (!atpl) {
            return 0;
        }
        set = atpl;
        if (n) {
            i -= n;
        }
    }
    if (i >= *(const u32 *)(set + 4)) {
        return 0;
    }
    const u8 *desc = *(const u8 *const *)(set + 8) + i * 8;
    const u8 *th = *(const u8 *const *)desc;
    if (!th) {
        return 0;
    }
    int ws = s16uv ? 1 : (int)*(const u32 *)(th + 0x0C), wt = s16uv ? 1 : (int)*(const u32 *)(th + 0x10);
    GXInitTexObj(t, *(void *const *)(th + 8), *(const u16 *)(th + 2), *(const u16 *)th, (int)*(const u32 *)(th + 4), ws,
                 wt, 0);
    if (*(const u32 *)(th + 0x14) == TEX_STAMP) {
        t->key = *(const u32 *)(th + 0x18);
        t->desc = *(const u32 *)(th + 0x1C);
    }
    return 1;
}

static int nr_tex_wrap(int w) { return w == 0 ? GU_CLAMP : GU_REPEAT; }

/* a compact GE-skinned entry (only the skin section kept) used rigidly: models the game draws rigidly (be_flag 0x4000)
 * with data converted skinned need the entry's own vertex / index arrays. A second, full entry (twin); the compact one
 * stays (GE skinned draws of the same list hold pointers into it). Leon's missing parts. */
static GeometryEntry *geometry_rigid_twin(GeometryEntry *e)
{
    if (e->twin) {
        return e->twin;
    }
    void *blob;
    u32 size;
    if (!ge_store_find(dl_content_key(e->dl, e->nbytes), e->k2, &blob, &size)) {
        return 0;
    }
    GeometryEntry *t = calloc(1, sizeof *t);
    if (!t) {
        glue_gx_out_of_memory();
        free(blob);
        return 0;
    }
    t->dl = e->dl;
    t->nbytes = e->nbytes;
    t->k2 = e->k2;
    t->chk = e->chk;
    dl_parse_entry(t, blob, size, 0);
    dl_cache_bytes += t->bytes;
    skin_reload_count++;
    return e->twin = t;
}
