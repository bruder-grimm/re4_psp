/* frame_trace.inl: frametrace.txt = one record per presented frame, written as frametrace.bin at QUIT (test scripts;
 * about a minute and a half fits). The 120-frame lines of the log average a single slow frame away. Reader:
 * port/tools/debug/frame_trace.py, which has the same field order. Part of gx.c. */
#define TRACE_PROF 20
#define TRACE_FRAMES 3000
typedef struct {
    u16 interval, wait; /* 10 us: from swap to swap, of that waiting for the GE */
    u16 vblanks;
    u16 tris, draws, far /* draw distance, 10 mm */, skinned, culled, clipped;
    u16 loads;     /* display lists read from their sidecar */
    u16 built;     /* meshes built */
    u16 opens;     /* files opened */
    u16 tested;    /* occlusion tests */
    u16 copied;    /* KB copied into VRAM */
    s16 x, z, yaw; /* 10 mm, 10 mm, degrees */
    u16 prof[TRACE_PROF];
} TraceFrame;
static TraceFrame *trace_frames;
static int trace_count = -1;
/* what a counter grew by since the last frame; the log lines set most of them back to 0 */
static u16 trace_delta(u32 now, u32 *last, u32 unit)
{
    u32 d = (now >= *last ? now - *last : now) / unit;
    *last = now;
    return (u16)(d > 0xFFFF ? 0xFFFF : d);
}
static void frame_trace(void)
{
    if (trace_count < 0) {
        trace_count = 0;
        if (glue_switch_present("frametrace.txt")) {
            trace_frames = memalign(64, TRACE_FRAMES * sizeof *trace_frames);
            glue_log("gx: frame trace %s\n", trace_frames ? "on" : "off: no memory");
        }
    }
    if (!trace_frames || trace_count >= TRACE_FRAMES) {
        return;
    }
    extern int re4_test_player_pos(float *);
    extern void glue_dvd_stats(u32 *, u32 *);
    extern u32 re4_occl_tested_n;
    static u32 last[12], prof_seen[TRACE_PROF], vblank, packet_us;
    if (skin_packet_us - packet_us >= 300) {
        glue_log("skin packets: frame %u: %u us\n", stat_frames, skin_packet_us - packet_us);
    }
    packet_us = skin_packet_us;
    TraceFrame *f = &trace_frames[trace_count++];
    u32 opens = 0, retries, vb = sceDisplayGetVcount();
    f32 p[3] = {0, 0, 0};
    const f32(*cv)[4] = (const f32(*)[4])osd_camera;
    glue_dvd_stats(&opens, &retries);
    re4_test_player_pos(p);
    f->interval = (u16)(swap_dt_us / 10 > 0xFFFF ? 0xFFFF : swap_dt_us / 10);
    f->wait = trace_delta(ge_wait_total_us, &last[0], 10);
    f->vblanks = (u16)(vb - vblank);
    vblank = vb;
    f->tris = trace_delta(stat_tris, &last[1], 1);
    f->draws = trace_delta(stat_draws, &last[2], 1);
    f->far = (u16)fminf(glue_dl_far / 10.0f, 65535.0f);
    f->skinned = trace_delta(nr_skinned, &last[4], 1);
    f->culled = trace_delta(stat_culled, &last[5], 1);
    f->clipped = trace_delta(nr_clip_parts, &last[6], 1);
    f->loads = trace_delta(stat_dl_loads, &last[7], 1);
    f->built = trace_delta(nr_built, &last[8], 1);
    f->opens = trace_delta(opens, &last[9], 1);
    f->tested = trace_delta(re4_occl_tested_n, &last[10], 1);
    f->copied = trace_delta(copy_bytes[0] + copy_bytes[1] + copy_bytes[2] + copy_bytes[3], &last[11], 1024);
    f->x = (s16)(p[0] / 10.0f);
    f->z = (s16)(p[2] / 10.0f);
    f->yaw = (s16)(atan2f(-cv[2][0], -cv[2][2]) * 57.29578f);
    for (int k = 0; k < TRACE_PROF; k++) {
        f->prof[k] = trace_delta(prof_us[k], &prof_seen[k], 10);
    }
}
static void frame_trace_write(void)
{
    if (!trace_frames) {
        return;
    }
    char path[192], names[TRACE_PROF * 16] = {0};
    for (int k = 0; k < TRACE_PROF && prof_name[k]; k++) {
        snprintf(names + k * 16, 16, "%s", prof_name[k]);
    }
    snprintf(path, sizeof path, "%sframetrace.bin", glue_root);
    SceUID fd = sceIoOpen(path, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
    if (fd >= 0) {
        sceIoWrite(fd, names, sizeof names);
        sceIoWrite(fd, trace_frames, (u32)trace_count * sizeof *trace_frames);
        sceIoClose(fd);
    }
    glue_log("gx: frame trace: %d frames, %s\n", trace_count, fd >= 0 ? "written" : "not written");
}
