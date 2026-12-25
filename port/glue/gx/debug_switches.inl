/* debug_switches.inl: reads the switch files next to the EBOOT (debug options), once at start. Part of gx.c. */
/* debug toggles from ms0:/PSP/GAME/RE4PSP/gxdbg.txt (a hex number, optional): 1 alpha test off, 2 blending off,
 * 4 depth test off, 8 face culling off, 0x10 model parts only (no immediate draws), 0x20 log big particle quads
 * (gx/immediate_draw.inl ge_cap), 0x40 no texture on model parts, 0x80 log each sidecar load, 0x200 each model part a
 * flat colour by draw order (logged at frame 1200, with its key), 0x400 no box culling, 0x800 ID units (HUD) through
 * the game's GX path instead of glue_id_quad, 0x1000 level 0 only (no mipmaps), 0x8000 C skinning instead of the VFPU
 * (func_patches.py), 0x1000000 run both and log the difference, 0x400000 per-part cull log at the paint frame
 * (dl_probe), 0x800000 never the far-view LOD list, 0x2000000 no billboards (gx/model_renderer.inl), 0x80000000 the
 * game's own far plane (prep.py light.cpp re4_far), 0x4000 GE skin self check: the CPU position skinning runs as well,
 * "skin check" logs the difference (shares the bit with dvd.c's slow opens), 0x10000 x n: LOD bias -n/2 (default -1),
 * 0x200000 nearest-level instead of trilinear filtering */
int gx_dbg; /* also read by dvd.c / thread.c / os.c (stress 0x1000) */
/* the debug toggles: <root>gxdbg.txt holds one hex number (README); read once, on first use */
static u32 gx_dbg_frame = 1200;
int glue_dbg_flags(void)
{
    static int loaded;
    if (loaded) {
        return gx_dbg;
    }
    loaded = 1;
    char b[96];
    if (glue_switch_text("gxdbg.txt", b, sizeof b)) {
        char *e;
        gx_dbg = (int)strtoul(b, &e, 16); /* strtol clamps 80000000 to 7fffffff */
        /* optional second number: the frame of the 0x200 paint log */
        gx_dbg_frame = (u32)strtol(e, &e, 10);
        if (!gx_dbg_frame) {
            gx_dbg_frame = 1200;
        }
        glue_log("gx: debug toggles %x (paint log at frame %u)\n", gx_dbg, gx_dbg_frame);
    }
    {
        SceUID g3;
        glue_fnprof_init();
        if (glue_switch_present("novram.txt")) {
            vram_textures_on = 0;
        }
        if (glue_switch_present("mip.txt")) {
            mipmaps_on = 1;
        }
        /* default (device r103: swap 96.5 -> 74.6 ms, GE wait 42.8 -> 8.3): textures with levels sample them, as the
         * GameCube does */
        mip_filter_on = 1;
        if (glue_switch_present("nomipf.txt")) {
            mip_filter_on = 0;
            glue_log("gx: nomipf.txt: mip filter off\n");
        }
        if (glue_switch_present("texprobe.txt")) {
            tex_probe = 1;
            glue_log("gx: texprobe on\n");
        }
        mip_blend_on = !glue_switch_present("nomipblend.txt");
        g3 = glue_switch_open("meshlvl.txt");
        if (g3 >= 0) {
            char b[4] = {0};
            sceIoRead(g3, b, 1);
            sceIoClose(g3);
            glue_mesh_level = b[0] - '0';
        }
        if (glue_switch_present("proftm.txt")) {
            glue_tm_on = 1;
        }
        if (glue_switch_present("hermite.txt")) {
            glue_motion_hermite = 1;
            glue_log("gx: compact Hermite kernel on (hermite.txt)\n");
        }
        /* A/B: far-list (idx_lod) switch distance */
        g3 = glue_switch_open("lod.txt");
        if (g3 >= 0) {
            char b[16] = {0};
            sceIoRead(g3, b, 15);
            sceIoClose(g3);
            dl_lod_dist = (f32)atoi(b);
            glue_log("gx: lod.txt: far list from %.0f\n", dl_lod_dist);
        }
        if (glue_switch_present("wire.txt")) {
            wireframe_on = 1;
        }
        if (glue_switch_present("noosd.txt")) {
            osd_on = 0;
        }
    }
    {
        gx_state_groups = 1;
        if (glue_switch_present("perfbaseline.txt")) {
            gx_state_groups = 0;
            gx_cpu_baseline = 1;
            gx_view_epoch_mode = 0;
        }
        char value[16];
        if (glue_switch_text("perfcombo.txt", value, sizeof value)) {
            gx_perf_combo_frame = 1;
            sscanf(value, "%u %u", &gx_perf_combo_frame, &gx_perf_combo_me);
            if (gx_perf_combo_frame == 0) {
                gx_perf_combo_frame = 1;
            }
            gx_view_epoch_mode = 0;
            glue_log("gx: combined CPU trial from frame %u\n", gx_perf_combo_frame);
        }
        if (glue_switch_text("stategroups.txt", value, sizeof value)) {
            gx_state_groups_frame = (u32)strtoul(value, NULL, 10);
            gx_state_groups = gx_state_groups_frame == 0;
            glue_log("gx: grouped draw state updates from frame %u\n", gx_state_groups_frame);
        }
#ifdef RE4_SCRATCH_CONCAT
        if (glue_switch_text("scratchconcat.txt", value, sizeof value)) {
            gx_scratch_concat_frame = (u32)strtoul(value, NULL, 10);
            if (gx_scratch_concat_frame == 0) {
                gx_scratch_concat_frame = 1;
            }
        }
#endif
        if (glue_switch_present("viewepoch.txt")) {
            gx_view_epoch_mode = 1;
        }
        if (glue_switch_present("lightrecip.txt")) {
            gx_light_recip = 1;
            glue_log("gx: reciprocal directional light normalization\n");
        }
        if (glue_switch_present("immtime.txt")) {
            imm_timing = 1;
            glue_log("gx: immediate draw timers on\n");
        }
        if (glue_switch_present("gxcall.txt")) {
            gx_call_trace_on = 1;
        }
        if (glue_switch_present("scopeperf.txt")) {
            glue_scope_profile = 1;
        }
        if (glue_switch_present("satcache.txt")) {
            glue_sat_cache = 1;
            glue_log("sat: exact floor and route query caches enabled\n");
        }
        int fd = glue_switch_open("posevfpu.txt");
        if (fd >= 0) {
            char args[24] = {0};
            unsigned frame = 0;
            int mode = 1;
            sceIoRead(fd, args, sizeof args - 1);
            sceIoClose(fd);
            sscanf(args, "%d %u", &mode, &frame);
            gx_pose_nonuniform_frame = frame;
            gx_pose_nonuniform_mode = mode == 3 && frame > 8 ? 3 : mode == 0 || mode == 2 ? mode : 1;
            glue_pose_nonuniform = frame == 0 ? gx_pose_nonuniform_mode : 0;
        }
        fd = glue_switch_open("rotvfpu.txt");
        if (fd >= 0) {
            char args[24] = {0};
            unsigned frame = 0;
            int mode = 1;
            sceIoRead(fd, args, sizeof args - 1);
            sceIoClose(fd);
            sscanf(args, "%d %u", &mode, &frame);
            gx_rot_vfpu_frame = frame;
            gx_rot_vfpu_mode = mode == 0 || mode == 2 ? mode : 1;
            glue_rot_vfpu = frame == 0 ? gx_rot_vfpu_mode : 0;
        }
        if (glue_switch_present("hokanscale.txt")) {
            glue_hokan_scale_only = 1;
            glue_log("gx: scale-only pre-Hokan pass enabled\n");
        }
        if (glue_switch_present("lightpart.txt")) {
            light_per_part = 1;
            glue_log("gx: light selection per part box\n");
        }
        if (glue_switch_present("locktime.txt")) {
            extern int glue_lock_timing;
            glue_lock_timing = 1;
            glue_log("gx: big-lock hold timing on\n");
        }
        if (glue_switch_present("noposeskip.txt")) {
            glue_pose_skip = 0;
            glue_log("gx: off-screen pose skip off\n");
        }
        if (glue_switch_present("hokanverify.txt")) {
            glue_hokan_verify = 1;
        }
        fd = glue_switch_open("posefuse.txt");
        if (fd >= 0) {
            char frame[16] = {0};
            sceIoRead(fd, frame, sizeof frame - 1);
            sceIoClose(fd);
            glue_pose_fused = 1;
            glue_pose_fused_frame = (u32)strtoul(frame, NULL, 10);
            glue_log("gx: combined pose traversal enabled from frame %u\n", glue_pose_fused_frame);
        }
        fd = glue_switch_open("kick.txt");
        if (fd >= 0) {
            char value[16] = {0};
            sceIoRead(fd, value, sizeof value - 1);
            sceIoClose(fd);
            int interval = atoi(value);
            if (interval >= 1 && interval <= 120) {
                kick_every = interval;
            }
            glue_log("gx: kick interval %d\n", kick_every);
        }
    }
    {
        extern float mtx_vfpu_check(void);
        glue_log("gx: VFPU MTXConcat self-check: max difference %f\n", (double)mtx_vfpu_check());
    }
    {
        if (glue_switch_present("noround.txt")) {
            light_round = 0;
        }
    }
    {
        char value[16] = {0};
        if (glue_switch_text("cachedlist.txt", value, sizeof value)) {
            cached_list_frame = (u32)strtoul(value, NULL, 10);
            glue_log("gx: cached command writer from frame %u\n", cached_list_frame);
        }
    }
    {
        extern int glue_twopass;
        if (glue_switch_present("tp0.txt")) {
            glue_twopass = 0;
            glue_log("gx: two-pass render off (tp0.txt)\n");
        }
        if (glue_switch_present("tpv.txt")) {
            glue_twopass = 2;
            glue_log("gx: two-pass render verified per model (tpv.txt)\n");
        }
    }
    {
        char v[16] = {0};
        if (glue_switch_text("enemyoff.txt", v, sizeof v)) {
            re4_enemyoff = strtoul(v, 0, 16);
        }
        glue_log("gx: enemyoff %08x (E1 Ganado cap: off by default, bit4 = cap on; bit1 = test kills)\n", re4_enemyoff);
    }
    {
        char v[16] = {0};
        if (glue_switch_text("r2off.txt", v, sizeof v)) {
            re4_r2off = strtoul(v, 0, 16);
            glue_log("gx: r2off %08x (round-2 speedups off)\n", re4_r2off);
        }
    }
    {
        char v[16] = {0};
        if (glue_switch_text("worldoff.txt", v, sizeof v)) {
            char *e_;
            re4_worldoff = strtoul(v, &e_, 16);
            u32 d_ = strtoul(e_, 0, 10);
            if (d_ > 1000) {
                draw_distance_fixed = (f32)d_;
            }
        }
        glue_log("gx: worldoff %08x (world-render items off: W0 1 W1 2 W2 4 W3 8), fixed draw distance %.0f\n",
                 re4_worldoff, draw_distance_fixed);
    }
    {
        char v[16] = {0};
        if (glue_switch_text("smalloff.txt", v, sizeof v)) {
            re4_smalloff = strtoul(v, 0, 16);
        }
        glue_log("gx: smalloff %08x\n", re4_smalloff);
    }
    {
        char v[16] = {0};
        if (glue_switch_text("kernoff.txt", v, sizeof v)) {
            re4_kernoff = strtoul(v, 0, 16);
        }
        glue_log("gx: kernoff %08x\n", re4_kernoff);
    }
    {
        char v[16] = {0};
        if (glue_switch_text("staticoff.txt", v, sizeof v)) {
            re4_staticoff = strtoul(v, 0, 16);
        }
        glue_log("gx: staticoff %08x\n", re4_staticoff);
    }
    {
        if (glue_switch_present("ltabv.txt")) {
            glue_ltab_verify = 1;
            glue_log("gx: ltabv on (light table checked against the full scan)\n");
        }
    }
    {
        if (glue_switch_present("nobake.txt")) {
            glue_baked_off = 1;
            glue_log("gx: nobake on (per-model light selection, not the baked LIT lights)\n");
        }
    }
    {
        if (glue_switch_present("litfast.txt")) {
            light_slow = 0;
            glue_log("gx: litfast on (lights_select_nat)\n");
        }
    }
    {
        if (glue_switch_present("gebusy.txt")) {
            ge_busy = 1;
            glue_log("gx: gebusy on (ge wait = GE busy time)\n");
        }
    }
    {
        if (glue_switch_present("gesync.txt")) {
            ge_sync_probe = 1;
            glue_log("gx: gesync on (GE waited for at the frame end: no CPU/GE overlap)\n");
        }
    }
    {
        SceUID bf = glue_switch_open("fogramp.txt");
        fog_ramp = !(re4_worldoff & 2); /* W1: fog ends at the W1 draw distance */
        if (bf >= 0) {
            sceIoClose(bf);
            fog_ramp = 1;
            glue_log("gx: fogramp on\n");
        }
    } /* off by default: any end before the game's steepens the whole ramp (r101 s -7075 e 175030, far 13629: 82 % fog
         at 10 m instead of 9 %) */
    {
        char v[16] = {0};
        if (glue_switch_text("fdelay.txt", v, sizeof v)) {
            frame_delay_us = atoi(v);
            glue_log("gx: fdelay %d us (probe: idle wait at the frame end, counted as ge wait)\n", frame_delay_us);
        }
    }
    {
        SceUID gf = glue_switch_open("gecycle.txt");
        if (gf >= 0) {
            char b[4] = {0};
            sceIoRead(gf, b, 1);
            sceIoClose(gf);
            ge_cycle = 1;
            if (b[0] >= '0' && b[0] <= '9') {
                ge_probe_fixed = 1;
                ge_probe_mode = b[0] - '0';
            }
            glue_log("gx: gecycle probe %s mode %d\n", ge_probe_fixed ? "fixed" : "cycling", ge_probe_mode);
        }
    }
    {
        char b[12];
        if (glue_switch_text("getimeout.txt", b, sizeof b)) {
            ge_force_timeout = (u32)atoi(b);
            glue_log("gx: getimeout test: forced GE wait timeout at frame %u\n", ge_force_timeout);
        }
    }
    {
        if (glue_switch_present("nolight.txt")) {
            world_light = 0;
            glue_log("gx: nolight.txt: view-space lighting\n");
        }
    }
    /* far.txt next to the EBOOT: "<draw distance> <for small parts>" (game units; device frame-rate tests) */
    {
        extern f32 glue_dl_far, glue_dl_far_prop;
        char b[64];
        if (glue_switch_text("far.txt", b, sizeof b)) {
            char *e;
            f32 a = (f32)strtol(b, &e, 10), c = (f32)strtol(e, &e, 10);
            if (a > 1000.0f) {
                glue_dl_far = a;
            }
            glue_dl_far_prop = c > 1000.0f ? c : glue_dl_far * 0.75f;
            glue_log("gx: far.txt: draw distance %.0f, small parts %.0f\n", glue_dl_far, glue_dl_far_prop);
        }
    }
    { /* sceneryfar.txt: render-only maximum view depth for scenery models, in game units */
        extern f32 glue_dl_far, glue_scenery_far;
        char b[32];
        if (glue_switch_text("sceneryfar.txt", b, sizeof b)) {
            f32 cap = (f32)strtol(b, NULL, 10);
            if (cap > 1000.0f) {
                glue_scenery_far = cap < glue_dl_far ? cap : glue_dl_far;
                glue_log("gx: sceneryfar.txt: scenery render cap %.0f\n", glue_scenery_far);
            }
        }
    }
    return gx_dbg;
}
