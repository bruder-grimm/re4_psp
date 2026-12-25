/* frame.inl: frame begin and end: wait for the GE, swap, start the next list. Part of gx.c. */
/* logsync.txt: where a console freeze happened (list closed / GE done / swapped) */
#define SYNC_MARK(w)                                     \
    do {                                                 \
        extern u32 pad_reads;                            \
        if (glue_log_sync == 1 && pad_reads >= 1690)     \
            glue_log("mark: pad %u " w "\n", pad_reads); \
    } while (0)
static void frame_trace(void); /* gx/frame_trace.inl */
static void frame_trace_write(void);
static void swap_now(void)
{
    if (!swap_deferred) {
        return;
    }
    swap_deferred = 0;
    u32 t0 = sceKernelGetSystemTimeLow();
    ge_wait(-1, __func__);
    SYNC_MARK("ge done");
    t0 = sceKernelGetSystemTimeLow() - t0;
    gx_wait_us += t0;
    osd_ge_us += t0;
    /* prof phase current at the swap wait */
    {
        u32 tg = *(volatile u32 *)0x00013FFCu;
        swap_tag_us[tg < 32 ? tg : 31] += t0;
    }
    ge_marks_collect();
    /* the OSD has a list of its own: the main one is the other buffer */
    ge_dump_frame(ge_command_lists[current_list]);
    ge_dump_frame(ge_command_lists[current_list ^ 1]);
    for (int i = 0; i < late_free_count; i++) {
        free(late_free[i]);
    }
    late_free_count = 0;
    out_of_memory_flush();
    if (mesh_flush_requested) {
        mesh_flush_requested = 0;
        vram_tex_reset();
    }
    /* "<frame> SHOTF": shot by presented frame (test; pad reads stop on some screens) */
    {
        static u32 swaps;
        swaps++;
        for (int i = 0; i < glue_shotf_n; i++) {
            if (glue_shotf[i] == swaps) {
                extern u32 pad_reads;
                glue_shot_req = 1000000 + swaps;
                glue_log("shotf: frame %u pad read %u\n", swaps, pad_reads);
            }
        }
    }
    if (glue_quit_frame && stat_frames >= glue_quit_frame) {
        frame_trace_write();
        re4_exit("test script");
    }
    if (glue_shot_user) {
        shot_png();
    }
    if (glue_shot_req || nr_draw_id_ready) {
        shot_write(); /* trisdump: the ID frame as shot_00000.tga too */
    }
    if (nr_draw_id_ready) {
        nr_draw_id_ready = 0;
        draw_id_count();
    }
    gx_draw_fb = sceGuSwapBuffers();
    {
        u32 now = sceKernelGetSystemTimeLow();
        swap_dt_us = swap_stats.ready ? now - swap_stats.last_us : 0;
        re4_frame_stats_sample(&swap_stats, now, sceDisplayGetVcount());
    }
    frame_trace();
    if (swap_stats.count == 120) {
        glue_stat("cadence: frame %u swap %u intervals mean %u us min %u p95<=%u max %u | >34ms %u late-vblank %u "
                  "missed-vblanks %u fast-vblank %u\n",
                  stat_frames, swap_stats.count, (u32)(swap_stats.total_us / swap_stats.count), swap_stats.min_us,
                  re4_frame_stats_percentile(&swap_stats, 95), swap_stats.max_us, swap_stats.over_budget,
                  swap_stats.late_vblank, swap_stats.missed_vblanks, swap_stats.fast_vblank);
        re4_frame_stats_reset_window(&swap_stats);
    }
}
/* The frame's clear. The game starts a frame with full-screen 2D quads before any 3D draw: a sky fill (fog
 * colour added, z ALWAYS) and a depth reset (colour writes off). Each was a full-screen blended pass on the GE;
 * imm_draw folds such quads into this clear's colour and depth instead (clear_absorb). */
static u32 clear_color, clear_depth;
static int clear_defer;
static void frame_clear(void)
{
    ge_ext_gen++; /* nr_model_state: depth / fog / blend no longer known */
    clear_pending = 0;
    sceGuDisable(GU_SCISSOR_TEST);
    sceGuPixelMask(0);
    ge_clear(clear_color, clear_depth, GU_COLOR_BUFFER_BIT | GU_DEPTH_BUFFER_BIT | GU_STENCIL_BUFFER_BIT);
    sceGuEnable(GU_SCISSOR_TEST);
    shadows_reset();
}
/* memory rewritten by a load (dvd.c, io.c, DCFlushRange; any thread): queued here, the caches check what they made from
 * it after the next frame start (gx/texture_binding.inl tex_written_apply). A piece that touches a queued range extends
 * it; more than 16 ranges between two frames (room loads) mean all memory. */
static struct {
    const u8 *p;
    u32 len;
} tex_written_queue[16];
static volatile int tex_written_count;
void glue_tex_range_written(const void *p, u32 len)
{
    const u8 *start = p, *end = start + len;
    int st = sceKernelCpuSuspendIntr(), i = 0;
    int n = tex_written_count > 16 ? 0 : tex_written_count;
    while (i < n && (start > tex_written_queue[i].p + tex_written_queue[i].len || end < tex_written_queue[i].p)) {
        i++;
    }
    if (tex_written_count > 16 || !len) {
        ;
    } else if (i < n) {
        const u8 *old_end = tex_written_queue[i].p + tex_written_queue[i].len;
        if (start < tex_written_queue[i].p) {
            tex_written_queue[i].p = start;
        }
        tex_written_queue[i].len = (u32)((end > old_end ? end : old_end) - tex_written_queue[i].p);
    } else if (n < 16) {
        tex_written_queue[n].p = start;
        tex_written_queue[n].len = len;
        tex_written_count++;
    } else {
        tex_written_queue[0].p = 0;
        tex_written_queue[0].len = 0xFFFFFFFFu;
        tex_written_count = 17;
    }
    sceKernelCpuResumeIntr(st);
}
static void tex_written_apply(void);
static void nr_meshes_rewritten(const u8 *a, u32 len); /* mesh_cache.inl */
static u32 ge_busy_starts;                             /* frames begun with the GE still on the last list */
static void frame_begin(void)
{
    if (frame_open) {
        if (clear_pending && !clear_defer) {
            frame_clear();
        }
        return;
    }
    if (tex_written_count) {
        tex_written_apply(); /* a draw after quads the clear took in */
    }
    /* CPU: frame close -> next frame's first draw */
    if (ge_closed) {
        ge_closed = 0;
        ge_idle_gap_us += sceKernelGetSystemTimeLow() - ge_list_closed_at;
        ge_idle_gap_count++;
    }
    swap_now();
    gu_init();
    frame_open = 1;
    current_list ^= 1;
    /* a frame closed without a present (GXDrawDone, more draws) skips swap_now's sync */
    if (list_qid[current_list] >= 0) {
        /* 1 queued 2 drawing 3 stalled: the GE may still read this buffer */
        int st = sceGeListSync(list_qid[current_list], 1);
        if (st > 0 && st < 5) {
            if (!list_reuse_waits++) {
                glue_log("gx: list buffer %d still on the GE (state %d) at frame %u: waiting\n", current_list, st,
                         stat_frames);
            }
            u32 t0 = sceKernelGetSystemTimeLow();
            ge_wait(list_qid[current_list], "list reuse");
            t0 = sceKernelGetSystemTimeLow() - t0;
            gx_wait_us += t0;
            osd_ge_us += t0;
        }
    }
    /* closed without a present (GXDrawDone in the middle of a frame: esp09, esp0e): the GE may still draw the other
     * list, and nothing it reads may change (one-frame artifacts on the PSP, 2026-12-22; PPSSPP's GE is always done) */
    int ge_idle = sceGeDrawSync(1) == 0;
    ge_busy_starts += !ge_idle;
    sceGuStart(GU_DIRECT, ge_command_lists[current_list]);
    sceGuTexLevelMode(GU_TEXTURE_AUTO, (f32)glue_mip_bias * 0.1f);
    list_qid[current_list] = ge_list_executed[0];
    ge_mark_count = 0; /* gesig markers index this buffer's labels */
    kick_begin();
    occl_frame_end(); /* the map the last list ended with (swap_now waited for the GE): the ME builds its pyramid now */
    ge_mark_current_kind = 0;
    ge_mark_emit(0xFF000001u); /* frame start: clears */
    proj_dirty = vp_dirty = 1;
    /* emitted now, or by imm_draw after it took in the game's full-screen quads */
    if (clear_pending) {
        /* culled distance ends in fog colour (also with the ramp off; the game's clear colour, mostly black, filled
         * everything past the cut) */
        clear_color = fog_ramp_on() || fog_cut_on() ? 0xFF000000u | fog_color_now() : clear_rgba;
        clear_depth = clear_z;
        if (!clear_defer) {
            frame_clear();
        }
    }
    ScePspFMatrix4 id;
    gumLoadIdentity(&id);
    sceGuSetMatrix(GU_VIEW, &id);
    ge_view_id = 1;
    sceGuSetMatrix(GU_MODEL, &id);
    sceGuSetMatrix(GU_TEXTURE, &id);
    model_dirty = 0;
    shadows_reset();
    if (dl_cache_bytes > DL_CACHE_BUDGET || dl_flush_requested) {
        if (!ge_idle) { /* it may still run the lists freed here */
            ge_wait(list_qid[current_list ^ 1], "list flush");
        }
        dl_flush_requested = 0;
        dl_free_all();
    }
    if (ge_idle) {
        geometry_residency_update();
        bones_to_vram();
    }
    if (ge_mark_current != 0xFF000001u) {
        ge_mark_emit(ge_mark_current); /* the entry that opened the frame */
    }
}

/* texture blobs replaced mid-frame may still be read by GE lists already kicked: free them after the frame's sceGuSync
 */
static void *late_free[256];
static int late_free_count;
static void free_late(const void *b)
{
    if (!b) {
        return;
    }
    if (late_free_count == 256) { /* rare: drain the GE (as a draw too big for the list does), then free */
        sceKernelDcacheWritebackAll();
        if (frame_open) {
            kick_end();
            sceGuFinish();
        }
        ge_wait(-1, __func__);
        if (frame_open) {
            sceGuStart(GU_DIRECT, ge_command_lists[current_list]);
            kick_begin();
        }
        for (int i = 0; i < late_free_count; i++) {
            free(late_free[i]);
        }
        late_free_count = 0;
    }
    late_free[late_free_count++] = (void *)b;
}
/* Immediate draw batching: consecutive triangle / quad draws with the same material, state, texture and viewport state
 * go into one scratch array and one sceGuDrawArray. The vertices are transformed on the CPU (decode_verts,
 * position_matrices[current_position_matrix]) and the GE model matrix stays the identity, so a matrix change between
 * the draws does not matter. The batch is emitted (batch_emit) before anything else touches the GE: the next
 * non-matching draw, call_list (dl_draw), free_late, frame_end. imm_merge = 0 turns it off (A/B). */

static void frame_end(void)
{
    if (!frame_open) {
        return;
    }
    if (clear_pending) {
        frame_clear(); /* a frame of nothing but folded quads */
    }
    frame_open = 0;
    u32 t0 = sceKernelGetSystemTimeLow();
    occl_pass(gx_draw_fb); /* last in the list, see occl.c */
    sceKernelDcacheWritebackAll();
    ge_mark_emit(0xFF000003u); /* frame end */
    kick_end();
    frame_close();
    ge_wait(-1, __func__);
    ge_marks_collect();
    ge_dump_frame(ge_command_lists[current_list]);
    for (int i = 0; i < late_free_count; i++) {
        free(late_free[i]);
    }
    late_free_count = 0;
    out_of_memory_flush();
    if (mesh_flush_requested) {
        mesh_flush_requested = 0;
        vram_tex_reset();
    }
    t0 = sceKernelGetSystemTimeLow() - t0;
    gx_wait_us += t0;
    osd_ge_us += t0;
}
/* everything emitted so far is drawn and the GE reads no game memory (dvd.cpp MemorySwap) */
void glue_gx_drain(void)
{
    SYNC_MARK("drain");
    if (frame_open) {
        frame_end();
    } else {
        ge_wait(-1, __func__);
    }
    SYNC_MARK("drained");
}
static void frame_end_nowait(void)
{
    if (!frame_open) {
        return;
    }
    if (clear_pending) {
        frame_clear();
    }
    frame_open = 0;
    occl_pass(gx_draw_fb);         /* last in the list, see occl.c */
    sceKernelDcacheWritebackAll(); /* vertex pool and texture copies' sources */
    ge_mark_emit(0xFF000003u);     /* frame end */
    kick_end();
    SYNC_MARK("closing list");
    frame_close();
    /* gesync.txt: the GE runs alone (CPU waits here): CPU phases without GE bus contention; ge wait = GE busy */
    if (ge_sync_probe) {
        u32 t0 = sceKernelGetSystemTimeLow();
        ge_wait(-1, __func__);
        t0 = sceKernelGetSystemTimeLow() - t0;
        gx_wait_us += t0;
        osd_ge_us += t0;
    }
    /* fdelay.txt probe: does a long idle wait at the frame end change the next frame's CPU time? */
    if (frame_delay_us) {
        u32 t0 = sceKernelGetSystemTimeLow();
        sceKernelDelayThread(frame_delay_us);
        t0 = sceKernelGetSystemTimeLow() - t0;
        gx_wait_us += t0;
        osd_ge_us += t0;
    }
}

void GXDrawDone(void)
{
    GX_ENTER();
    /* was frame_end(), whose sceGuSync blocked ~35 ms a frame (device) and undid the two-list design; the wait is in
     * swap_now */
    frame_end_nowait();
    if (drawsync_pending && drawsync_cb) {
        drawsync_pending = 0;
        drawsync_cb(drawsync_token);
    }
}
void GXSetDrawSync(u16 token)
{
    GX_ENTER();
    drawsync_token = token;
    drawsync_pending = 1;
}
void *GXSetDrawSyncCallback(void (*cb)(u16))
{
    GX_ENTER();
    void *o = (void *)drawsync_cb;
    drawsync_cb = cb;
    return o;
}
void GXPixModeSync(void) { GX_ENTER(); }
void *GXSetCurrentGXThread(void)
{
    GX_ENTER();
    return 0;
}

void GXSetCopyClear(GXColor c, u32 z)
{
    GX_ENTER();
    clear_rgba = (u32)c.a << 24 | (u32)c.b << 16 | (u32)c.g << 8 | c.r;
    if (holes_on()) {
        clear_rgba = 0xFFFF00FFu;
    }
    clear_z = (u32)(65535 - (z >> 8)); /* GX 0xFFFFFF far -> GE 0 far */
    if (clear_z > 65535) {
        clear_z = 0;
    }
}
