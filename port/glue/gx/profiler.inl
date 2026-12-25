/* profiler.inl: time per phase of the frame and the report in the log. Part of gx.c. */
static u32 vram_ring_live(void); /* texture_binding.inl */
int glue_scope_begin(int id)
{
    if (glue_prf_flag != 0x31465250) {
        return 0;
    }
    u32 call = ++scope_counters[id].calls;
    /* One sample per 32 calls, with the offset varying to avoid selecting the same skeleton. */
    if ((call & 31u) != ((call >> 5) & 31u)) {
        return 0;
    }
    for (int i = 0; i < NPC; ++i) {
        scope_counters[id].start[i] = ((volatile u32 *)0x5C400000)[perf_counter_pair[i]];
    }
    return 1;
}

void glue_scope_end(int id)
{
    u32 end[NPC];
    for (int i = 0; i < NPC; ++i) {
        end[i] = ((volatile u32 *)0x5C400000)[perf_counter_pair[i]];
    }
    for (int i = 0; i < NPC; ++i) {
        scope_counters[id].sum[i] += (u32)(end[i] - scope_counters[id].start[i]);
    }
    ++scope_counters[id].samples;
}

#define BONE_CALLER_SLOTS 64
static struct {
    u32 pc, calls;
} bone_callers[BONE_CALLER_SLOTS];
static u32 bone_caller_overflow;
void glue_bone_caller(const void *return_pc)
{
    u32 pc = (u32)return_pc;
    u32 slot = ((pc >> 3) ^ (pc >> 11)) & (BONE_CALLER_SLOTS - 1);
    for (u32 i = 0; i < BONE_CALLER_SLOTS; i++, slot = (slot + 1) & (BONE_CALLER_SLOTS - 1)) {
        if (!bone_callers[slot].pc || bone_callers[slot].pc == pc) {
            bone_callers[slot].pc = pc;
            bone_callers[slot].calls++;
            return;
        }
    }
    bone_caller_overflow++;
}

static void scope_report(void)
{
    for (int id = 0; id < SCOPE_COUNT; ++id) {
        u32 n = scope_counters[id].samples;
        if (n) {
            const u64 *c = scope_counters[id].sum;
            glue_log("scope %s: %u calls, %u samples; per sample cycles %u stall %u I-miss %u D-miss %u D-wb %u\n",
                     scope_names[id], scope_counters[id].calls, n, (u32)(c[0] / n), (u32)(c[1] / n), (u32)(c[4] / n),
                     (u32)(c[5] / n), (u32)(c[6] / n));
        }
        memset(&scope_counters[id], 0, sizeof scope_counters[id]);
    }
}

/* What the last frame needed of its 33.3 ms: all but the wait for the vertical blank. That lies between main.cpp's
 * marks 3
 * ("DRAW REMAIN") and 0 ("PROCESS TOTAL", the frame's end), together with the swap. A wait for the GE in there counts
 * as work. */
static u32 frame_busy_us;
static void frame_busy_mark(int no, u32 now)
{
    static u32 started_at, waited;
    if (no == 3) {
        waited = ge_wait_total_us;
    } else if (no == 0) {
        frame_busy_us = prof_last - started_at + (ge_wait_total_us - waited);
        started_at = now;
    }
}
void glue_prof_mark(int no, const char *name)
{
    u32 now = sceKernelGetSystemTimeLow();
    frame_busy_mark(no, now);
    u32 pc[NPC];
    int pc_on = glue_prf_flag == 0x31465250;
    if (pc_on) {
        for (int i = 0; i < NPC; i++) {
            pc[i] = ((volatile u32 *)0x5C400000)[perf_counter_pair[i]];
        }
    }
    if (ge_step_armed() && ge_step_trace) {
        ge_step_line(name ? name : "-", 0);
    }
    kick_flush();
    /* GE state at the marks (poll, no wait) */
    if (frame_open && list_qid[current_list] >= 0) {
        int st = sceGeListSync(list_qid[current_list], 1);
        ge_list_state_counts[st >= 0 && st < 4 ? st : 4]++;
    }
    if (no >= 0) {
        int k;
        for (k = 0; k < NPROF && prof_name[k] && prof_name[k] != name; k++) {
        }
        if (k < NPROF) {
            prof_name[k] = name;
            prof_us[k] += now - prof_last;
        }
        if (k < NPROF && pc_on && perf_counter_last[0]) {
            for (int i = 0; i < NPC; i++) {
                perf_counter_sum[k][i] += pc[i] - perf_counter_last[i];
            }
        }
        /* phase tag for cpusamp.prx (scratchpad, unused by the game) */
        *(volatile u32 *)0x00013FFCu = k + 1;
    } else {
        *(volatile u32 *)0x00013FFCu = 0;
    }
    prof_last = now;
    if (pc_on) {
        for (int i = 0; i < NPC; i++) {
            perf_counter_last[i] = pc[i];
        }
    }
}
/* proftm.txt: the timers (trans.cpp, mesh_begin) and the part-loop top list */
int glue_tm_on;
#define GTM() (glue_tm_on ? sceKernelGetSystemTimeLow() : 0u)
u32 glue_tm[8];
/* game/motion.cpp MotionMoveCore, trans.cpp commonScreenMatSub */
u32 glue_anim_us, glue_bone_us;
static void prof_report(int frames)
{
    if (glue_rot_vfpu == 2) {
        glue_log("pose rotation: %u checked, %u mismatches\n", glue_rot_vfpu_checks, glue_rot_vfpu_bad);
        glue_rot_vfpu_checks = glue_rot_vfpu_bad = 0;
    }
    if (glue_pose_nonuniform == 2 && gx_pose_nonuniform_mode != 3) {
        glue_log("pose scaled: %u checked, %u mismatches\n", glue_pose_nonuniform_checks, glue_pose_nonuniform_bad);
        glue_pose_nonuniform_checks = glue_pose_nonuniform_bad = 0;
    }
    if (glue_pose_fused) {
        glue_log("pose fuse: %u combined traversals in %d frames\n", glue_pose_fused_count, frames);
        glue_pose_fused_count = 0;
    }
    if (glue_hokan_verify) {
        glue_log("hokan digest: %u poses %08x\n", glue_hokan_poses, glue_hokan_hash);
        glue_hokan_poses = 0;
        glue_hokan_hash = 2166136261u;
    }
    glue_log("pose skip: %u skipped, %u full poses, %u posed late, %u stale drawn in %d frames\n", glue_pose_skipped,
             glue_pose_full, glue_pose_late, glue_pose_stale_drawn, frames);
    glue_pose_skipped = glue_pose_full = glue_pose_stale_drawn = glue_pose_late = 0;
    if (glue_hokan_scale_only) {
        glue_log("hokan: %u full world traversals skipped in %d frames\n", glue_hokan_skipped, frames);
        glue_hokan_skipped = 0;
    }
    if (glue_scope_profile) {
        scope_report();
        for (u32 i = 0; i < BONE_CALLER_SLOTS; i++) {
            if (bone_callers[i].calls) {
                glue_log("bone caller %08x %u\n", bone_callers[i].pc, bone_callers[i].calls);
            }
        }
        if (bone_caller_overflow) {
            glue_log("bone caller overflow %u\n", bone_caller_overflow);
        }
        memset(bone_callers, 0, sizeof bone_callers);
        bone_caller_overflow = 0;
    }
    glue_log("prof anim (us/frame): motion %u, bone matrices %u\n", glue_anim_us / frames, glue_bone_us / frames);
    glue_anim_us = glue_bone_us = 0;
    char b[800];
    int o = 0;
    for (int k = 0; k < NPROF && prof_name[k]; k++) {
        o += snprintf(b + o, sizeof b - o, " %s %u", prof_name[k], prof_us[k] / frames / 100);
        prof_us[k] = 0;
    }
    /* per phase: cpu ms x10, memory / internal stall %, per frame uncached loads, I-miss, D-miss, D-wb */
    if (glue_prf_flag == 0x31465250) {
        for (int k = 0; k < NPROF && prof_name[k]; k++) {
            u32 *c = perf_counter_sum[k];
            glue_log("pc %-10s cpu %4u mem %2u%% int %2u%% unc %6u imiss %6u dmiss %6u dwb %6u ust %6u\n", prof_name[k],
                     c[0] / frames / 33300, c[0] ? (u32)((u64)c[1] * 100 / c[0]) : 0,
                     c[0] ? (u32)((u64)c[2] * 100 / c[0]) : 0, c[3] / frames, c[4] / frames, c[5] / frames,
                     c[6] / frames, c[7] / frames);
            for (int i = 0; i < NPC; i++) {
                c[i] = 0;
            }
        }
    }
    glue_log("prof (0.1 ms/frame):%s | ge wait %u | sk %u (%u verts)\n", b, gx_wait_us / frames / 100,
             re4_sk_us / frames / 100, re4_sk_n / frames);
    re4_sk_us = re4_sk_n = 0;
    /* gewait: CPU us/frame blocked per ge_wait site, vblank wait, GE tail after the frame close, CPU close -> next
     * first draw */
    {
        static u32 vs0, tail0, fin0, cl0, gap0, gapn0;
        char b2[512];
        int o = 0;
        for (int i = 0; i < 8 && ge_wait_names[i]; i++) {
            o += snprintf(b2 + o, sizeof b2 - o, " %s %u (%u)", ge_wait_names[i], ge_wait_by_site_us[i] / frames,
                          ge_wait_by_site_count[i]);
            ge_wait_by_site_us[i] = ge_wait_by_site_count[i] = 0;
            if (o >= 300) {
                break;
            }
        }
        if (o < 400) {
            o += snprintf(b2 + o, sizeof b2 - o, " | swap wait by phase tag:");
        }
        for (int i = 0; i < 32 && o < (int)sizeof b2 - 16; i++) {
            if (swap_tag_us[i] / frames) {
                o += snprintf(b2 + o, sizeof b2 - o, " %d:%u", i, swap_tag_us[i] / frames);
            }
        }
        memset(swap_tag_us, 0, sizeof swap_tag_us);
        if (o < 400) {
            o += snprintf(b2 + o, sizeof b2 - o,
                          " | frame list at marks: done %u queued %u drawing %u stalled %u other %u",
                          ge_list_state_counts[0], ge_list_state_counts[1], ge_list_state_counts[2],
                          ge_list_state_counts[3], ge_list_state_counts[4]);
        }
        memset(ge_list_state_counts, 0, sizeof ge_list_state_counts);
        u32 fin = ge_finish_count - fin0, gn = ge_idle_gap_count - gapn0;
        glue_log("gewait (us/frame):%s | vsync %u | GE tail after close %u us max %u (finish %u, close %u) | close -> "
                 "next draw %u us\n",
                 b2, (glue_vsync_us - vs0) / frames, fin ? (ge_after_close_us - tail0) / fin : 0, ge_after_close_max_us,
                 fin, ge_list_close_count - cl0, gn ? (ge_idle_gap_us - gap0) / gn : 0);
        vs0 = glue_vsync_us;
        tail0 = ge_after_close_us;
        ge_after_close_max_us = 0;
        fin0 = ge_finish_count;
        cl0 = ge_list_close_count;
        gap0 = ge_idle_gap_us;
        gapn0 = ge_idle_gap_count;
    }
    glue_log("vram textures (per frame): hits %u, copies %u (%u KB), full %u; resident %u KB | imm ring copies %u, in "
             "use %u; tex key hashes %u\n",
             vram_tex_hits / frames, vram_tex_copies / frames, vram_tex_bytes / frames >> 10,
             vram_tex_full_count / frames, vram_tex_head >> 10, vram_imm_copies / frames, vram_imm_misses / frames,
             stat_tex_hashes);
    static u32 full_total;
    full_total += vram_tex_full_count;
    glue_log("vram textures: 2D ring used in the last 60 frames %u KB; not taken in since the start %u\n",
             vram_ring_live() >> 10, full_total);
    glue_log("vram textures: T4 without levels (total): VRAM full %u, none offline %u\n", t4_nomip_vram, t4_nomip_none);
    vram_tex_hits = vram_tex_copies = vram_tex_bytes = vram_tex_full_count = vram_imm_copies = vram_imm_misses = 0;
    glue_log("geometry VRAM: %u / %u KB; lists begun with the GE busy since the start %u\n", vram_geometry_used >> 10,
             vram_geometry_capacity >> 10, ge_busy_starts);
    glue_log("bone palettes: %u KB, %u KB copied a frame\n", bone_used >> 10, bone_copied_bytes / frames >> 10);
    bone_copied_bytes = 0;
    occl_log(frames);
    glue_log("skin packets: %u hits/frame, %u built, %u fallback/frame, %u KB\n", skin_packet_hits / frames,
             skin_packet_builds, skin_packet_fallbacks / frames, skin_packet_bytes >> 10);
    glue_log("skin packets: %u of the built copied, %u us in all since the start\n", skin_packet_copies,
             skin_packet_us);
    skin_packet_hits = skin_packet_builds = skin_packet_copies = skin_packet_fallbacks = 0;
    glue_log("light regs (per frame): ge_lit_set %u, registers written %u; GE light slots point %u, directional %u\n",
             ge_light_set_calls / frames, ge_light_sends / frames, ge_point_light_count / frames,
             ge_directional_light_count / frames);
    ge_light_set_calls = ge_light_sends = 0;
    ge_point_light_count = ge_directional_light_count = 0;
    glue_log("prof skin (per frame): GE batches %u, entry reloads %u (saved %u KB) | bones sent %u skipped %u | "
             "us/frame: skin_draw %u (bone matrices %u)\n",
             skin_batch_count / frames, skin_reload_count, skin_compact_saved_bytes >> 10, skin_bones_sent / frames,
             skin_bones_skipped / frames, skin_draw_us / frames, skin_bones_us / frames);
    skin_batch_count = skin_draw_us = skin_bones_us = skin_bones_sent = skin_bones_skipped = 0;
    {
        extern u32 glue_n_lock, glue_n_libc;
        glue_log("prof calls (per frame): dcache writeback %u (%u KB), GE stall update %u, timer %u, glue lock %u, "
                 "libc lock %u, state skip %u\n",
                 dcache_writeback_count / frames, dcache_writeback_bytes / frames / 1024,
                 ge_stall_update_count / frames, timer_call_count / frames, glue_n_lock / frames, glue_n_libc / frames,
                 state_cache_hits / frames);
        dcache_writeback_count = dcache_writeback_bytes = ge_stall_update_count = timer_call_count = glue_n_lock =
            glue_n_libc = state_cache_hits = 0;
    }
    gx_wait_us = 0;
}
