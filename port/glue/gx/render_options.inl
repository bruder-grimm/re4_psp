/* render_options.inl: triangle budget per frame and the renderer's switch files. Part of gx.c. */
/* trans.cpp NatModelRender, per model info: view and model matrices (GX 3x4), the info's texture set, material colour
 * (RGBA bytes), the TEV colour scale index (0 x1, 1 x2, 2 x4), the GE bone palette of a skinned instance (0: rigid). 1
 * = drawn. */

/* Triangle budget (user rule: never more than 50k triangles on screen). The previous frame's native triangle count
 * steers the scale: over the budget it shrinks (at most 10 % a frame), under 90 % it grows back 2 % a frame while the
 * frame makes 30 fps. the scale no longer cuts big parts (ground, buildings): with full meshes the near geometry
 * dominates, the scale fell to 0.24 and the far ground went missing (fog-coloured holes) for ~15 % fewer triangles. It
 * now moves only the far-list switch (dl_lod_dist: parts past it draw their coarse idx_lod). */
/* the look view draws the whole valley, mostly tiny far triangles: the GE has room (PSP: 49k tris, wait 0.2 ms) */
#define NR_TRI_BUDGET (re4_look_view ? 60000u : 48000u)
/* The draw distance under fog (stage 1, trans.cpp Render) follows the time the frames need: nearer while they are too long,
 * further while there is room. The fog ends there (fog_fit), so what moves is haze, never an edge. A room without a sky
 * (r117's church) ends at its walls and starts with everything. */
#define BUSY_HIGH 31500.0f /* us of the 33.3 ms a frame has; between the two the distance stays */
#define BUSY_LOW 28500.0f
#define SKY_FAR 110000.0f /* the village's sky dome and the end of its fog are at 113 m */
#define START_FAR 30000.0f /* a new room with a sky */
static f32 draw_distance_follow(f32 distance, f32 farthest)
{
    f32 busy = (f32)frame_busy_us;
    if (busy > BUSY_HIGH) {
        /* a far view that turns into the crowd: twice as fast down to 40 m (r101, 2026-12-24: seven slow frames in half a second) */
        f32 fast = distance > FOG_SHIFTED ? 2.0f : 1.0f;
        distance *= 1.0f - fminf((busy - BUSY_HIGH) / BUSY_HIGH * 0.2f, 0.04f) * fast;
    } else if (busy < BUSY_LOW) {
        distance *= 1.0f + fminf((BUSY_LOW - busy) / BUSY_LOW * 0.02f, 0.005f);
    }
    return fmaxf(fminf(distance, farthest), DRAW_NEAREST);
}
static void draw_distance_frame(void)
{
    extern unsigned char *pG;
    static u32 room;
    static f32 distance = START_FAR;
    u32 now_in = pG ? *(u16 *)(pG + 0x4F9C) : 0;
    if (room != now_in) {
        room = now_in;
        distance = re4_room_sky ? START_FAR : ROOM_FAR;
    }
    if (draw_distance_fixed > 0.0f) {
        distance = draw_distance_fixed;
    } else if (re4_boss_alive) { /* never hidden by the fog (user, 2026-12-22); 3 % a frame, so the haze does not jump */
        distance = fminf(distance * 1.03f, NO_FAR);
    } else if (distance > ROOM_FAR) {
        distance *= 0.97f;
    } else {
        distance = draw_distance_follow(distance, re4_room_sky ? SKY_FAR : ROOM_FAR);
    }
    re4_w1_far = re4_look_view ? LOOK_FAR : distance;
    /* a closed room keeps the near fit: matched over 250 m, r102's haze at 5 m was gone */
    fog_fit_far = re4_look_view || re4_room_sky || re4_boss_alive ? re4_w1_far : fminf(re4_w1_far, DRAW_NEAREST);
}
static f32 nr_lod_base;
static void nr_budget_frame(void)
{
    if (nr_budget_frame_no == stat_frames) {
        return;
    }
    if (nr_lod_base == 0.0f) {
        nr_lod_base = dl_lod_dist;
    }
    /* farscale.txt: a fixed scale (A/B: the CPU cost of the draw distance) */
    if (nr_far_scale_pinned > 0.0f) {
        nr_far_scale = nr_far_scale_pinned;
    }
    u32 last = nr_frame_tri_total;
    nr_budget_frame_no = stat_frames;
    nr_frame_tri_total = 0;
    if (last > nr_budget_peak) {
        nr_budget_peak = last;
    }
    if (nr_far_scale_pinned > 0.0f) {
        if (last > NR_TRI_BUDGET) {
            nr_budget_over++;
        }
    } else if (last > NR_TRI_BUDGET) {
        nr_budget_over++;
        f32 f = sqrtf((f32)NR_TRI_BUDGET * 0.95f / (f32)last);
        nr_far_scale *= f < 0.9f ? 0.9f : f;
        if (nr_far_scale < 0.1f) {
            nr_far_scale = 0.1f;
        }
    } else if (last < NR_TRI_BUDGET / 10 * 9 && nr_far_scale < 1.0f && swap_dt_us <= 34000) {
        nr_far_scale *= 1.02f;
        if (nr_far_scale > 1.0f) {
            nr_far_scale = 1.0f;
        }
    }
    /* no distance cull. Everything draws up to the game's fog end (past it the fog covers it; no fog:
     * everything); the budget scale only moves the far-list switch (dl_lod_dist) nearer: far parts draw their low list.
     * Tried the game's own far plane (VIEW::setFarPlane, village 70 m): 1 instance a frame fewer, no gain. */
    f32 far = fog_on && fog_end > 0.0f ? fog_end : 1e9f;
    static f32 scenery_boot = -1.0f;
    if (scenery_boot < 0.0f) {
        scenery_boot = glue_scenery_far;
    }
    draw_distance_frame();
    if (re4_w1_on && !(re4_worldoff & 2) && fog_on && far > re4_w1_far) {
        /* W1: draw distance cut to re4_w1_far under fog (fog_fit ends the fog there); the game's scenery models
         * (trans.cpp kindid 2) past it get no batch, lights or draw. No fog (interiors): unchanged. worldoff 2: off */
        far = re4_w1_far;
        glue_scenery_far = scenery_boot > 0.0f && scenery_boot < far ? scenery_boot : far;
    } else {
        glue_scenery_far = scenery_boot;
    }
    dl_far = far;
    /* small parts too: at 0.75 they vanished before the fog covered them */
    dl_far_prop = far;
    f32 lod = nr_lod_base * nr_far_scale;
    dl_lod_dist = lod < 2000.0f ? 2000.0f : lod;
    dl_lod2_dist = dl_lod_dist * 2.5f; /* far2 (super-low) follows the far switch */
    /* fog ramp follows the cull distance */
    if (fog_ge_end != (fog_end > dl_far && fog_ramp ? dl_far : fog_end)) {
        fog_fit();
        state_generation++;
    }
}

/* nrvar.txt (two digits, A/B switches): first 1 = the old one-colour estimate for lit rigid parts, second 1 = the old
 * prelit vertex colour path (no GE lighting for vertex-colour parts) */
/* trans.cpp: the model being drawn is hidden by the occlusion bake (pvsdry.txt) */
int nr_pvs_cur;
static f32 nr_scenery_ratio_sq = 80.0f * 80.0f;
/* trisdump.txt: the frame (decimal) whose draws are logged one per line */
static u32 nr_dump_tris_frame, nr_dump_tris_step; /* trisdump.txt: "FRAME [STEP]" */
int nr_dumping(void) { return nr_dump_tris_frame && stat_frames == nr_dump_tris_frame; }
static int nr_popl; /* popl.txt: log instances that appear / vanish near the screen centre (pop-in probe, 2026-12-20) */
/* trisdump: this instance's parts at near / far / far2 / culled (skinned: [1] = LOD body) */
static u32 nr_draw_level_parts[4], nr_small_hit;
/* litprobe.txt (probe, dark scenes): 1 lighting off + white material, 2 colour x2 forced */
static int nr_switches_loaded, nr_old_rigid, nr_old_vcol, nr_skip_shadow, nr_light_probe, nr_light_probe_frame = 3893;
static NR_COLD void nr_load_switches(void)
{
    nr_switches_loaded = 1;
    char b[8];
    if (glue_switch_text("nrvar.txt", b, sizeof b)) {
        nr_old_rigid = b[0] == '1';
        nr_old_vcol = b[1] == '1';
        if (b[2] == '2') {
            nr_lit_limit = 2;
        }
        nr_skip_shadow = b[3] == '1';
        glue_log("nr: nrvar %d %d\n", nr_old_rigid, nr_old_vcol);
    }
    int f = glue_switch_open("bbdensity.txt");
    if (f >= 0) {
        char b[8] = {0};
        sceIoRead(f, b, sizeof b - 1);
        sceIoClose(f);
        int keep = atoi(b);
        if (keep >= 1 && keep <= 99) {
            nr_billboard_density_keep = (u32)keep;
            glue_log("nr: far static billboard density keep %u%%\n", nr_billboard_density_keep);
        } else {
            glue_log("nr: ignoring invalid bbdensity.txt value\n");
        }
    }
    if (glue_switch_present("texnear.txt")) {
        nr_nearest_filter = 1;
        glue_log("nr: texnear probe: model textures nearest\n");
    }
    f = glue_switch_open("nostatic.txt");
    if (f >= 0) {
        char b = '1';
        sceIoRead(f, &b, 1);
        sceIoClose(f);
        nr_nostatic = b == '2' ? 2 : 1;
        glue_log("nr: nostatic probe %d\n", nr_nostatic);
    }
    f = glue_switch_open("litprobe.txt");
    if (f >= 0) {
        char b[4] = {0};
        sceIoRead(f, b, 3);
        sceIoClose(f);
        nr_light_probe = b[0] - '0';
        if (b[1] >= '0' && b[1] <= '9') { /* "3N": from frame N x 500 (3895: the first shot of tour.py) */
            nr_light_probe_frame = (b[1] - '0') * 500;
        }
        glue_log("nr: litprobe %d from frame %d\n", nr_light_probe, nr_light_probe_frame);
    }
    f = glue_switch_open("bbtexlist.txt");
    if (f >= 0) {
        char value[16] = {0};
        sceIoRead(f, value, sizeof value - 1);
        sceIoClose(f);
        nr_billboard_texlist_frame = (u32)strtoul(value, NULL, 10);
        glue_log("nr: cached billboard texture lists from frame %u\n", nr_billboard_texlist_frame);
    }
    nr_billboard_fast_frame = !gx_cpu_baseline && gx_perf_combo_frame == ~0u ? 0 : gx_perf_combo_frame;
    f = glue_switch_open("bbfast.txt");
    if (f >= 0) {
        char value[16] = {0};
        sceIoRead(f, value, sizeof value - 1);
        sceIoClose(f);
        nr_billboard_fast_frame = (u32)strtoul(value, NULL, 10);
        glue_log("nr: billboard-only state setup from frame %u\n", nr_billboard_fast_frame);
    }
    f = glue_switch_open("bbrunstate.txt");
    if (f >= 0) {
        char value[24] = {0};
        sceIoRead(f, value, sizeof value - 1);
        sceIoClose(f);
        char *end;
        nr_billboard_run_state_pending = value[0] == '2' ? 2 : 1;
        nr_billboard_run_state_frame = (u32)strtoul(value + 1, &end, 10);
        if (end == value + 1) {
            nr_billboard_run_state = nr_billboard_run_state_pending;
            nr_billboard_run_state_pending = 0;
        } else {
            glue_log("nr: billboard run-state mode %d activates at frame %u\n", nr_billboard_run_state_pending,
                     nr_billboard_run_state_frame);
        }
    }
    f = glue_switch_open("scenerypx.txt");
    if (f >= 0) {
        char b[8] = {0};
        sceIoRead(f, b, sizeof b - 1);
        sceIoClose(f);
        int pixels = atoi(b);
        if (pixels >= 4 && pixels <= 8) {
            f32 ratio = 240.0f / pixels;
            nr_scenery_ratio_sq = ratio * ratio;
            glue_log("nr: far scenery threshold %d px\n", pixels);
        }
    }
    nr_far_off = glue_switch_present("nofar.txt");
    f = glue_switch_open("trisdump.txt");
    if (f >= 0) {
        char b[20] = {0}, *e;
        sceIoRead(f, b, 19);
        sceIoClose(f);
        nr_dump_tris_frame = strtoul(b, &e, 10);
        nr_dump_tris_step = strtoul(e, 0, 10);
        glue_log("nr: trisdump at frame %u\n", nr_dump_tris_frame);
    }
    nr_popl = glue_switch_present("popl.txt");
    nr_sbake_off = glue_switch_present("sbakeoff.txt");
    glue_order_off = glue_switch_present("orderoff.txt");
    extern int sun_shadow_on;
    { /* sun_shadows.inl. "2": casters only (cost split); "3": on in even seconds only (quickshot.py on / off pairs) */
        char v[4] = {0};
        sun_shadow_on = glue_switch_text("sunshadow.txt", v, sizeof v) ? (v[0] == '2' ? 2 : v[0] == '3' ? 3 : 1) : 0;
    }
    {
        extern f32 sun_dir[3];
        extern int sun_any_room;
        char v[64] = {0};
        if (glue_switch_text("sundir.txt", v, sizeof v)) {
            f32 x, y, z;
            if (sscanf(v, "%f %f %f", &x, &y, &z) == 3) {
                f32 n = sqrtf(x * x + y * y + z * z);
                sun_dir[0] = x / n, sun_dir[1] = y / n, sun_dir[2] = z / n;
                sun_any_room = 1;
            }
        }
    }
    extern int glue_fog_probe;
    glue_fog_probe = glue_switch_present("fogprobe.txt");
    vram_flip_ram = !glue_switch_present("noflipram.txt");
    {
        extern int glue_fog_var;
        char v[8] = {0};
        glue_fog_var = glue_switch_text("fogvar.txt", v, sizeof v) ? atoi(v) : 0;
        fill_cap_on = glue_switch_present("fillcap.txt");
        if (glue_switch_text("mipbias.txt", v, sizeof v)) {
            glue_mip_bias = atoi(v);
        }
        glue_near_haze_on = glue_switch_text("nearhaze.txt", v, sizeof v) ? atoi(v) : 1;
    }
    {
        extern int leaves_on; /* leaves.inl */
        extern int ripples_on; /* water_ripples.inl */
        extern int scenery_lights_on; /* scenery_lights.inl */
        extern int char_shadow_on; /* character_shadows.inl: "1 N" on for the N nearest, "2" tiles only (cost split) */
        extern f32 re4_char_shadow_light[3];
        char v[64] = {0};
        extern int char_shadow_max;
        if (glue_switch_text("roomlight.txt", v, sizeof v)) {
            sscanf(v, "%d", &scenery_lights_on);
        }
        if (glue_switch_text("ripples.txt", v, sizeof v)) {
            sscanf(v, "%d", &ripples_on);
        }
        if (glue_switch_text("leaves.txt", v, sizeof v)) {
            sscanf(v, "%d", &leaves_on);
        }
        if (glue_switch_text("charshadow.txt", v, sizeof v)) {
            sscanf(v, "%d %d", &char_shadow_on, &char_shadow_max);
        }
        memset(v, 0, sizeof v);
        if (glue_switch_text("shadowlight.txt", v, sizeof v)) { /* test: "x y z", a point light for every character */
            sscanf(v, "%f %f %f", &re4_char_shadow_light[0], &re4_char_shadow_light[1], &re4_char_shadow_light[2]);
        }
    }
    extern int glue_shd_probe;
    glue_shd_probe = glue_switch_present("shdprobe.txt");
    extern int sun_shadow_dbg;
    sun_shadow_dbg = glue_switch_present("sundbg1.txt") | glue_switch_present("sundbg2.txt") << 1;
    {
        extern int glue_scenelight_ambient;
        glue_scenelight_ambient = glue_switch_present("scenelight.txt"); /* A/B: the old ambient-only scenery */
    }
}
