/* present.inl: presents a frame and logs the renderer's statistics. Part of gx.c. */
/* VIFlush (io.c): show the finished frame */
u32 glue_frames_presented; /* io.c watchdog */
void glue_gx_present(void)
{
    if (!swap_pending) {
        return;
    }
    swap_pending = 0;
    glue_frames_presented++;
    if (letterbox_now && holes_on()) {
        holes_scan();
    }
    letterbox_prev = letterbox_now;
    letterbox_now = 0;
    vp_dirty = 1;
    if (__builtin_expect(near_pass_off < 0, 0)) {
        SceUID f = glue_switch_open("nearoff.txt");
        near_pass_off = f >= 0;
        if (f >= 0) {
            sceIoClose(f);
        }
    }
    near_pass_on = near_pass_wanted && !near_pass_off;
    near_pass_wanted = 0;
    stat_near_frames += near_pass_on;
    glue_fnprof_frame(stat_frames + 1);
    ++stat_frames;
    if (__builtin_expect(stat_frames == gx_state_groups_frame, 0)) {
        gx_state_groups = 1;
    }
    if (__builtin_expect(stat_frames == gx_rot_vfpu_frame, 0)) {
        glue_rot_vfpu = gx_rot_vfpu_mode;
    }
    if (__builtin_expect(gx_pose_nonuniform_mode == 3 && stat_frames == gx_pose_nonuniform_frame - 8, 0)) {
        glue_pose_nonuniform = 2;
    }
    if (__builtin_expect(stat_frames == gx_pose_nonuniform_frame, 0)) {
        if (gx_pose_nonuniform_mode == 3) {
            glue_pose_nonuniform = glue_pose_nonuniform_checks != 0 && !glue_pose_nonuniform_bad;
            glue_log("pose scaled device guard %s: %u checked, %u mismatches\n",
                     glue_pose_nonuniform ? "passed" : "failed", glue_pose_nonuniform_checks, glue_pose_nonuniform_bad);
        } else {
            glue_pose_nonuniform = gx_pose_nonuniform_mode;
        }
    }
#ifdef RE4_SCRATCH_CONCAT
    if (__builtin_expect(stat_frames == gx_scratch_concat_frame, 0)) {
        int ok = glue_mtx_concat_scratch();
        glue_log("motion: scratchpad concat self-check %s\n", ok ? "passed" : "failed");
    }
#endif
    if (__builtin_expect(stat_frames == gx_perf_combo_frame, 0)) {
        gx_view_epoch_mode = 1;
        if (gx_perf_combo_me) {
            me_use_published_clip_inputs();
        }
    }
    { /* the real CPU clock: COP0 Count (profiler word 2) over one frame of wall time (no 32-bit wrap), once cpusamp.prx
       * mapped the counters */
        static u32 c0;
        static u64 t0;
        if (glue_prf_flag == 0x31465250 && (stat_frames % 120 == 0 || t0)) {
            u32 c = ((volatile u32 *)0x5C400000)[2];
            u64 t = sceKernelGetSystemTimeWide();
            if (t0) {
                if (t > t0) {
                    glue_log("clock: measured %u MHz (cycle counter)\n", (unsigned)((u64)(c - c0) / (t - t0)));
                }
                t0 = 0;
            } else {
                c0 = c;
                t0 = t;
            }
        }
    }
    extern int glue_fog_probe;
    if (glue_fog_probe && stat_frames % 10 == 0 && stat_frames < 900) { /* fogprobe.txt: early frames, finer */
        glue_log("fogf: frame %u ", stat_frames);
        {
            void glue_fog_report(void);
            glue_fog_report();
        }
    }
    if (stat_frames % 120 == 0 && glue_stats) {
        glue_log("occl: per 120 frames parts hidden %u, cells tested %u hidden %u\n", nr_occl_parts,
                 nr_occl_cells_tested, nr_occl_cells_hidden);
        nr_occl_parts = nr_occl_cells_tested = nr_occl_cells_hidden = 0;
        glue_log("kicks per frame %u: %u us, stall update %u us\n", kick_n / 120, kick_us / 120, kick_stall_us / 120);
        kick_n = kick_us = kick_stall_us = 0;
        glue_log("copies per 120 frames: flipbook from RAM %u, imm %u x %u KB, geometry %u x %u KB, tex %u x %u KB, "
                 "mips %u x %u KB\n",
                 vram_imm_flip, copy_count[0], copy_bytes[0] >> 10, copy_count[1], copy_bytes[1] >> 10, copy_count[2],
                 copy_bytes[2] >> 10, copy_count[3], copy_bytes[3] >> 10);
        memset(copy_bytes, 0, sizeof copy_bytes);
        memset(copy_count, 0, sizeof copy_count);
        vram_imm_flip = 0;
        if (ge_cycle) {
            vp_dirty = 1;
        }
        prof_report(120);
        glue_log("gx calls (per frame): %u\n", gx_call_count / 120);
        if (gx_call_trace_on) { /* top call sites, per frame */
            for (int r = 0; r < 24; r++) {
                int b = -1;
                for (int k = 0; k < 512; k++) {
                    if (gx_call_sites[k].n && (b < 0 || gx_call_sites[k].n > gx_call_sites[b].n)) {
                        b = k;
                    }
                }
                if (b < 0) {
                    break;
                }
                glue_log("gxcall %08x %u\n", (unsigned)gx_call_sites[b].ra, (unsigned)gx_call_sites[b].n / 120);
                gx_call_sites[b].n = 0;
            }
            memset(gx_call_sites, 0, sizeof gx_call_sites);
        }
        gx_call_count = 0;
        glue_log("gx: lists %u loaded / %u missing, %u culled per frame, cache %u KB, key hashes %u\n", stat_dl_loads,
                 stat_dl_misses, stat_culled / 120, dl_cache_bytes >> 10, stat_dl_hashes);
        glue_log("gx: palettes read in 120 frames %u, thrown out but still held %d\n", t4_misses, t4_old_count);
        t4_misses = 0;
        /* sccount.c: syscall counts (RE4_SCCOUNT=1 link.py only) */
        {
            extern void glue_sc_report(int);
            glue_sc_report(120);
        }
        glue_log("gx: triangles per frame: mesh blocks %u, static parts %u, skinned %u, immediate %u\n",
                 stat_tris_by_kind[0] / 120, stat_tris_by_kind[2] / 120, stat_tris_by_kind[1] / 120,
                 stat_tris_by_kind[3] / 120);
        glue_log("gx: GE main-RAM vertex+index bytes per frame: mesh blocks %u KB, static parts %u KB, skinned %u KB, "
                 "immediate %u KB; vpool peak %u of %u KB\n",
                 stat_bytes_by_kind[0] / 120 >> 10, stat_bytes_by_kind[2] / 120 >> 10,
                 stat_bytes_by_kind[1] / 120 >> 10, stat_bytes_by_kind[3] / 120 >> 10, vpool_peak >> 10,
                 (u32)VP_CAP >> 10);
        vpool_peak = 0;
        memset(stat_tris_by_kind, 0, sizeof stat_tris_by_kind);
        memset(stat_bytes_by_kind, 0, sizeof stat_bytes_by_kind);
        stat_culled = 0;
        if (ge_cycle) {
            glue_log("gecycle: mode %d\n", ge_probe_mode);
        }
        {
            void glue_fog_report(void);
            glue_fog_report();
        }
        imm_report();
        if (ge_cycle && !ge_probe_fixed) {
            ge_probe_mode = stat_frames / 120 % 6;
        }
    }
    if (stat_frames % (glue_stats ? 120 : 1200) == 0) { /* in every log: speed, memory and place */
        static u32 t_last, frame_last;
        u32 now = sceKernelGetSystemTimeLow(), frames = stat_frames - frame_last;
        u32 fps10 = t_last ? (u32)(10000000ull * frames / (u32)(now - t_last)) : 0;
        t_last = now;
        frame_last = stat_frames;
        struct mallinfo mi = mallinfo();
        glue_log("gx: frame %u: %u.%u fps, %u draws, heap used %u KB of %u KB, free mem %u KB\n", stat_frames,
                 fps10 / 10, fps10 % 10, frames ? stat_draws / frames : 0, (u32)mi.uordblks >> 10, (u32)mi.arena >> 10,
                 (u32)sceKernelMaxFreeMemSize() >> 10);
        stat_draws = 0;
        { /* the game's heaps (main_mem.cpp): size and highest allocated end of each live one */
            /* main_mem.cpp: bounds-checked walk (a load task may be allocating) */
            extern unsigned re4_mem_heap_end_safe(int);
            extern void *MemGetHeapStartAddr(int) __asm__("_Z19MemGetHeapStartAddri");
            extern void *MemGetHeapEndAddr(int) __asm__("_Z17MemGetHeapEndAddri");
            static u32 peak[13];
            extern unsigned char MemGetCurrentHeap(void) __asm__("_Z17MemGetCurrentHeapv");
            char b[768];
            int n = 0;
            b[0] = 0;
            for (int h = 0; h < 13; h++) {
                u32 s0 = (u32)MemGetHeapStartAddr(h), e0 = (u32)MemGetHeapEndAddr(h), t = re4_mem_heap_end_safe(h);
                if (!s0 || e0 <= s0) {
                    continue;
                }
                /* destroyed (-1) or suspended: walk the saved descriptor */
                if (t < s0 || t > e0) {
                    extern int Heap[];
                    extern u32 heap_backup[]; /* OSHeapDescriptor {size, free, allocated} */
                    int hd = Heap[h * 4];
                    u32 hops = 0;
                    t = 0;
                    if (hd >= 0 && (Heap[h * 4 + 3] & 0xFF) == 1) {
                        for (const u32 *c = (const u32 *)heap_backup[hd * 3 + 2];
                             c && (u32)c >= s0 && (u32)c < e0 && t != ~0u; c = (const u32 *)c[1]) {
                            if ((u32)c + c[2] > t) {
                                t = (u32)c + c[2];
                            }
                            if (++hops > 20000) {
                                t = ~0u; /* a stale or circular list: give up */
                            }
                        }
                    }
                    if (t < s0 || t > e0) { /* suspended: its free cells */
                        u32 fr = 0;
                        if (hd < 0) {
                            continue;
                        }
                        for (const u32 *c = (const u32 *)heap_backup[hd * 3 + 1]; c && hops < 40000;
                             c = (const u32 *)c[1], hops++) {
                            fr += c[2];
                        }
                        n += snprintf(b + n, sizeof b - n, " h%d(suspended) %u KB free of %u", h, fr >> 10,
                                      (e0 - s0) >> 10);
                        continue;
                    }
                }
                if (t - s0 > peak[h]) {
                    peak[h] = t - s0;
                }
                n += snprintf(b + n, sizeof b - n, " h%d %u/%u/%u", h, (t - s0) >> 10, peak[h] >> 10, (e0 - s0) >> 10);
                if (n > 640) {
                    break;
                }
            }
            extern void glue_dvd_stats(u32 *, u32 *);
            u32 fo, fr;
            glue_dvd_stats(&fo, &fr);
            glue_log("mem: current heap %d; heaps (top/peak/size KB)%s; partition free %u KB total, %u KB largest; "
                     "files %u opens, %u retries\n",
                     MemGetCurrentHeap(), b, (u32)sceKernelTotalFreeMemSize() >> 10,
                     (u32)sceKernelMaxFreeMemSize() >> 10, fo, fr);
            /* glue_memmap only on a fatal error: on the device it hung the title (dev_124..131) */
        }
        extern unsigned char *pG; /* game state (global.h GLOBAL_WK), for the test log */
        {
            extern int re4_test_player_pos(float *);
            f32 pp[3];
            if (re4_test_player_pos(pp)) {
                glue_log("gx: player at %.0f %.0f %.0f\n", pp[0], pp[1], pp[2]);
            }
        }
        /* G3.4 */
        if (pG) {
            extern void re4_test_counts(unsigned *);
            unsigned c[2];
            re4_test_counts(c);
            glue_log("gx: kills %u peseta %u\n", c[0], c[1]);
        }
        /* global.h stage_no / room_no as one LE halfword: G3.1 room tests */
        if (pG) {
            glue_log("gx: room r%03x\n", *(u16 *)(pG + 0x4F9C));
        }
        if (pG) {
            glue_log("gx: game Rno %d.%d.%d sys %08x sta %08x %08x stop %08x disp %08x\n", pG[0x20], pG[0x21], pG[0x22],
                     *(u32 *)(pG + 0x54), *(u32 *)(pG + 0x500C), *(u32 *)(pG + 0x5010), *(u32 *)(pG + 0x170),
                     *(u32 *)(pG + 0x58));
        }
        glue_log_request();
    }
    extern unsigned char *pG;
    /* debug: the probe frame counts from the sub screen opening (second gxdbg number = frames after) */
    if (pG && (gx_dbg & 0x4000000)) {
        static u32 sub_at, off = 0xFFFFFFFFu;
        /* >= 1000: an absolute frame */
        if (off == 0xFFFFFFFFu) {
            off = gx_dbg_frame;
            if (off < 1000) {
                gx_dbg_frame = 0xFFFFFFF0u;
            } else {
                off = 0xFFFFFFF0u;
            }
        }
        if (*(u32 *)(pG + 0x500C) & 0x02000000) {
            if (!sub_at) {
                sub_at = stat_frames;
            }
        } else {
            sub_at = 0;
        }
        if (sub_at && stat_frames == sub_at + off) {
            gx_dbg_frame = stat_frames + 1;
        }
    }
    swap_now(); /* the frame before, when no draw came since */
    swap_deferred = 1;
    if (nr_draw_id_on) {
        nr_draw_id_on = 0;
        nr_draw_id_ready = 1;
    } /* this frame's swap counts its ID pixels */
}
