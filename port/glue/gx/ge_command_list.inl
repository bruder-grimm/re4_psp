/* ge_command_list.inl: GE command lists: registers, vertex pool, kicks to the GE, stepping and hang dumps for
 * debugging. Part of gx.c. */
u8 *gx_vpool_tail(int list) { return vpool[list] + VP_CAP; }
static void *ge_vmem(u32 n)
{
    n = (n + 15) & ~15u;
    if (vpool_used + n <= VP_CAP) {
        void *p = vpool[current_list] + vpool_used;
        vpool_used += n;
        return p;
    }
    static int warned;
    if (!warned++) {
        glue_log("gx: vertex pool full (%u bytes), using the GE list\n", vpool_used);
    }
    return sceGuGetMemory(n); /* pool full: in the list (ge_vertices_done writes it back) */
}
/* after filling vertices from ge_vmem: list memory is written back now, the pool at the next kick */
static void ge_vertices_done(void *p, u32 n)
{
    if ((u8 *)p < vpool[0] || (u8 *)p >= vpool[2]) {
        sceKernelDcacheWritebackRange(p, n);
    }
}
static void vpool_writeback(void)
{
    if (vpool_used > vpool_written_back) {
        sceKernelDcacheWritebackRange(vpool[current_list] + vpool_written_back, vpool_used - vpool_written_back);
    }
    vpool_written_back = vpool_used;
}
static u8 *list_written_back;
static void list_writeback(void)
{
    u8 *end = (u8 *)gu_list->current;
    if (end > list_written_back) {
        sceKernelDcacheWritebackRange(list_written_back, end - list_written_back);
    }
    list_written_back = end;
}
static void kick_begin(void)
{
    if (vpool_used > vpool_peak) {
        vpool_peak = vpool_used;
    }
    vpool_used = vpool_written_back = 0;
    gu_object_stack_depth++;
    kick_hold = 1;
    kick_draw_count = kick_every - 1;
    /* sceGuStart emits its prologue uncached. Discard clean aliases left from
     * this buffer's previous use before switching the writer to cached RAM. */
    u32 *start = (u32 *)((u32)gu_list->start & ~0x40000000u);
    u32 *cur = (u32 *)((u32)gu_list->current & ~0x40000000u);
    sceKernelDcacheInvalidateRange(start, (cur - start) * 4 + 64);
    gu_list->start = start;
    gu_list->current = cur;
    list_written_back = (u8 *)gu_list->current;
    kick_last_position = gu_list->current;
    me_list_begin(current_list);
}
static void kick_end(void)
{
    if (nr_billboard_queue_count) {
        nr_billboard_flush();
    }
    if (kick_hold) {
        me_drain(); /* ME sublists complete before the GE may pass their CALLs */
        stat_tris += me_st_tris;
        osd_me_tri_count += me_st_tris;
        me_st_tris = 0;
        list_writeback();
        /* Finish emits FINISH/END and publishes immediately: return to the
         * uncached writer only after all preceding commands are visible. */
        gu_list->start = (u32 *)((u32)gu_list->start | 0x40000000u);
        gu_list->current = (u32 *)((u32)gu_list->current | 0x40000000u);
        gu_object_stack_depth--;
        kick_hold = 0;
    }
}
/* gestep.txt (r102 console freeze): from pad read N ("N" in the file) for 12 reads every draw goes to the GE alone;
 * its commands are logged before it starts and the GE must reach the stall address before the next. Needs logsync.txt.
 */
/* "N t": one line per kick / phase with the GE's own position instead, no waits (the timing stays close) */
static int ge_step_from = -1, ge_step_trace;
static void ge_step_line(const char *w, const void *to)
{
    const volatile u32 *glue_ge_hw(void), *h = glue_ge_hw();
    extern u32 pad_reads;
    glue_log("gt: %u %s to %08x last %08x | GE pc %08x stall %08x ctrl %08x\n", pad_reads, w, (unsigned)to,
             (unsigned)kick_last_position, h ? (unsigned)h[0] : 0, h ? (unsigned)h[1] : 0, h ? (unsigned)h[4] : 0);
}
static void ge_step_words(const char *w, const u32 *a, const u32 *b)
{
    char l[128];
    for (; a < b; a += 8) {
        int o = snprintf(l, sizeof l, "gs%s %08x:", w, (unsigned)a);
        for (int i = 0; i < 8 && a + i < b; i++) {
            o += snprintf(l + o, sizeof l - o, " %08x", (unsigned)a[i]);
        }
        glue_log("%s\n", l);
    }
}
static int ge_step_armed(void)
{
    extern u32 pad_reads;
    if (ge_step_from < 0) {
        SceUID f = glue_switch_open("gestep.txt");
        ge_step_from = 0;
        if (f >= 0) {
            char v[12] = {0};
            sceIoRead(f, v, sizeof v - 1);
            sceIoClose(f);
            ge_step_from = atoi(v);
            ge_step_trace = strchr(v, 't') != 0;
            glue_log("gx: gestep from pad read %d\n", ge_step_from);
        }
    }
    return ge_step_from && pad_reads >= (u32)ge_step_from && pad_reads < (u32)ge_step_from + 12;
}
static void ge_step_before(const u32 *cur)
{
    extern u32 pad_reads;
    static u32 seen[512];
    static int nseen;
    const u32 *a = (const u32 *)((u32)kick_last_position & ~0x40000000u), *b = (const u32 *)((u32)cur & ~0x40000000u);
    glue_log("gs: pad %u phase %u kick %08x..%08x%s\n", pad_reads, *(volatile unsigned *)0x00013FFCu, (unsigned)a,
             (unsigned)b, b < a ? " BACKWARD" : "");
    ge_step_words("", a, b);
    u32 base = 0;
    for (; a < b; a++) {
        if (*a >> 24 == 0x10) {
            base = (*a << 8) & 0x0F000000u;
        }
        if (*a >> 24 != 0x0A) {
            continue;
        }
        const u32 *c = (const u32 *)(0x40000000u | base | (*a & 0xFFFFFFu)), *e = c;
        int k;
        for (k = 0; k < nseen && seen[k] != (u32)c; k++) {
        }
        if (k < nseen) {
            continue;
        }
        if (nseen < 512) {
            seen[nseen++] = (u32)c;
        }
        while (e < c + 512 && *e >> 24 != 0x0B) {
            e++;
        }
        ge_step_words("c", c, e + 1);
    }
    /* sublists inside sublists (bone palettes, rebuilt every frame): only the broken ones are logged */
    a = (const u32 *)((u32)kick_last_position & ~0x40000000u);
    base = 0;
    for (; a < b; a++) {
        if (*a >> 24 == 0x10) {
            base = (*a << 8) & 0x0F000000u;
        }
        if (*a >> 24 != 0x0A) {
            continue;
        }
        const u32 *c = (const u32 *)(0x40000000u | base | (*a & 0xFFFFFFu));
        u32 b2 = base;
        for (int i = 0; i < 512 && c[i] >> 24 != 0x0B; i++) {
            if (c[i] >> 24 == 0x10) {
                b2 = (c[i] << 8) & 0x0F000000u;
            }
            if (c[i] >> 24 != 0x0A) {
                continue;
            }
            u32 t = b2 | (c[i] & 0xFFFFFFu);
            if ((t < 0x08800000u || t >= 0x0C000000u) && t >> 22 != 0x04000000u >> 22) {
                glue_log("gs: nested CALL to %08x from %08x\n", (unsigned)t, (unsigned)&c[i]);
                continue;
            }
            const u32 *n = (const u32 *)(0x40000000u | t);
            int j, bad = 0;
            for (j = 0; j < 512 && n[j] >> 24 != 0x0B; j++) {
                if (n[j] >> 24 >= 0x2A && n[j] >> 24 <= 0x41 && (n[j] >> 15 & 0xFF) == 0xFF) {
                    bad = 1;
                }
            }
            if (bad || j == 512) {
                ge_step_words("bad", n, n + (j < 64 ? j + 1 : 64));
            }
        }
    }
}
static void ge_step_after(void)
{
    u32 t0 = sceKernelGetSystemTimeLow();
    int st;
    while ((st = sceGeListSync(ge_list_executed[0], 1)) == 2 && sceKernelGetSystemTimeLow() - t0 < 500000) {
        sceKernelDelayThread(100);
    }
    glue_log("gs: state %d after %u us\n", st, (unsigned)(sceKernelGetSystemTimeLow() - t0));
}
static u32 kick_n, kick_us, kick_stall_us; /* per 120 frames (present.inl) */
static void kick(void)
{
    int gs = ge_step_armed() && !ge_step_trace;
    /* gecycle 9: the GE starts at the frame end, so ge wait = its busy time */
    if (!kick_hold || ge_busy || (ge_probe_mode == 9 && ge_probe_fixed) ||
        (++kick_draw_count < (ge_probe_mode == 5 ? 1 : kick_every) && !gs)) {
        return;
    }
    kick_draw_count = 0;
    u32 kt0 = sceKernelGetSystemTimeLow();
    u32 *cur = gu_list->current;
    vpool_writeback();
    list_writeback();
    cur = me_stall_limit(cur); /* not past the first unfinished ME job's CALL */
    if (ge_step_armed()) {
        if (ge_step_trace) {
            ge_step_line("kick", cur);
        } else {
            ge_step_before(cur);
        }
    }
    kick_last_position = cur;
    u32 kt1 = sceKernelGetSystemTimeLow();
    sceGeListUpdateStallAddr(ge_list_executed[0], cur);
    u32 kt2 = sceKernelGetSystemTimeLow();
    kick_n++;
    kick_us += kt2 - kt0;
    kick_stall_us += kt2 - kt1;
    if (ge_step_armed() && !ge_step_trace) {
        ge_step_after();
    }
}
/* r3b: Render() emits the frame at the loop start, but the list closes only at Render_done after the move
 * phase; draws after the last kick (and past an ME job unfinished at that kick) reached the GE only at the close, so
 * the next frame's first draw waited for that tail (device r103: tail 6.3 ms, swap wait 6.2 ms). glue_prof_mark hands
 * the GE everything emitted so far at each phase mark (non-blocking). r2off 0x2000000: off. */
static void kick_flush(void)
{
    if (!frame_open || !kick_hold || ge_busy || (ge_probe_mode == 9 && ge_probe_fixed) || (re4_r2off & 0x2000000)) {
        return;
    }
    u32 *cur = me_stall_limit(gu_list->current);
    if (cur == kick_last_position) {
        return;
    }
    vpool_writeback();
    list_writeback();
    if (ge_step_armed()) {
        if (ge_step_trace) {
            ge_step_line("kick", cur);
        } else {
            ge_step_before(cur);
        }
    }
    kick_last_position = cur;
    sceGeListUpdateStallAddr(ge_list_executed[0], cur);
    if (ge_step_armed() && !ge_step_trace) {
        ge_step_after();
    }
}
static int ge_lighting_on, ge_light_count, ge_double_color;
/* the texture as it is, for full-screen passes: the GE doubles colours here too when the last model draw left that on
 * (the contrast filter and the shadow maps came out up to twice as bright, frame by frame; r20e) */
static void ge_tex_replace(int tcc)
{
    sceGuDisable(GU_FRAGMENT_2X);
    ge_double_color = 0;
    sceGuTexFunc(GU_TFX_REPLACE, tcc);
}
static void ge_lighting_off(void);
/* the GE list id last started in each buffer (device GE hang: a third list per presented frame reused a buffer
 * the GE was still running; frame_begin syncs only when a present came between) */
static int list_qid[2] = {-1, -1};
static u32 list_reuse_waits;
/* hang dump (thread.c, device GE hang): where the GE list stands. List state 3 = stalled at the stall address. */
void glue_ge_hang_dump(void)
{
    int ls = sceGeListSync(ge_list_executed[0], 1), ds = sceGeDrawSync(1);
    glue_log("hang: buffer lists %d state %d, %d state %d, reuse waits %u\n", list_qid[0],
             list_qid[0] >= 0 ? sceGeListSync(list_qid[0], 1) : -1, list_qid[1],
             list_qid[1] >= 0 ? sceGeListSync(list_qid[1], 1) : -1, list_reuse_waits);
    glue_log("hang: ge list %d state %d drawsync %d | depth %d hold %d frame_open %d cur_list %d | start %p current %p "
             "kick_last %p gelist %p %p | me stall %p\n",
             ge_list_executed[0], ls, ds, gu_object_stack_depth, kick_hold, frame_open, current_list, gu_list->start,
             gu_list->current, kick_last_position, ge_command_lists[0], ge_command_lists[1],
             me_stall_limit(gu_list->current));
    /* where the GE itself stands and its registers (codec / map hang) */
    static int full;
    if (full) {
        return;
    }
    full = 1;
    const volatile u32 *glue_ge_hw(void), *h = glue_ge_hw();
    if (h) {
        glue_log("hang: GE pc %08x stall %08x ret %08x %08x ctrl %08x\n", h[0], h[1], h[2], h[3], h[4]);
        /* the commands before each return address and at the pc (uncached: what the GE read) */
        for (int k = 0; k < 4; k++) {
            u32 a = (k == 3 ? h[0] : h[k == 0 ? 2 : k == 1 ? 3 : 0] - (k == 2 ? 0x40 : 0x20)) & 0x0FFFFFFCu;
            if (a >= 0x08800000u && a < 0x0BFFFF00u) {
                const volatile u32 *w = (const volatile u32 *)(a | 0x40000000u);
                glue_log("hang: list at %08x: %08x %08x %08x %08x %08x %08x %08x %08x | %08x %08x %08x %08x\n",
                         (unsigned)a, w[0], w[1], w[2], w[3], w[4], w[5], w[6], w[7], w[8], w[9], w[10], w[11]);
            }
        }
    }
    PspGeStack sk;
    int nsk = sceGeGetStack(-1, 0);
    for (int i = 0; i < nsk && i < 8; i++) {
        if (sceGeGetStack(i, &sk) >= 0) {
            glue_log("hang: GE call %d of %d: %08x %08x %08x %08x %08x %08x %08x %08x\n", i, nsk, sk.stack[0],
                     sk.stack[1], sk.stack[2], sk.stack[3], sk.stack[4], sk.stack[5], sk.stack[6], sk.stack[7]);
        }
    }
    for (int i = 0; i < 256; i += 8) {
        glue_log("hang: GE reg %02x: %08x %08x %08x %08x %08x %08x %08x %08x\n", i, sceGeGetCmd(i), sceGeGetCmd(i + 1),
                 sceGeGetCmd(i + 2), sceGeGetCmd(i + 3), sceGeGetCmd(i + 4), sceGeGetCmd(i + 5), sceGeGetCmd(i + 6),
                 sceGeGetCmd(i + 7));
    }
}

/* on the PSP (not PPSSPP) a CLUT loaded after a DXT texture was bound_textures is sampled as entry (index | 2) by the
 * next T4 / T8 draws: the codec glow band. Reloading the CLUT does not clear it, binds of other formats (5650) in
 * between do not either; a T8 texture set (mode, image, flush, sync) before the CLUT load does (device runs cb_t8mode,
 * README). ge_clut_pre runs before every CLUT load. staticoff 8: off (old path). */
static int ge_tex_dxt;
/* (defined below) the CLUT the GE holds; a DXT bind makes the next CLUT texture load it again */
static const void *ge_clut;
static void ge_tex_mode(int psm, int mm, int swz)
{
    if (psm >= GU_PSM_DXT1 && psm <= GU_PSM_DXT5) {
        ge_tex_dxt = 1;
        if (!(re4_staticoff & 8)) {
            ge_clut = 0;
        }
    }
    sceGuTexMode(psm, mm, 0, swz);
}
static void ge_clut_reset(void)
{
    static u32 __attribute__((aligned(16))) dummy[16];
    sceGuTexMode(GU_PSM_T8, 0, 0, 0);
    sceGuTexImage(0, 8, 8, 16, dummy);
    sceGuTexFlush();
    sceGuTexSync();
}
static void ge_clut_pre(void)
{
    if (!ge_tex_dxt || (re4_staticoff & 8)) {
        return;
    }
    ge_tex_dxt = 0;
    ge_clut_reset();
}

/* Bounded GE waits (after two device hard freezes): every wait polls the list state for at most GE_WAIT_US
 * instead of blocking in sceGeDrawSync / sceGeListSync(.., 0). No sceGeBreak as the fallback: its kernel code spins on
 * HW_GE_EXEC / HW_GE_RESET without a timeout (uOFW src/kd/ge/ge.c), so a wedged GE would freeze the whole PSP. On a
 * timeout: an error line and one hang dump, then the caller goes on (the picture may break, the PSP stays up and logs).
 * getimeout.txt (frame number): the first wait at or after that frame takes the timeout path (PPSSPP test of the path).
 */
#define GE_WAIT_US 1000000u
static u32 ge_timeouts, ge_force_timeout = ~0u;
/* GE wait per call site (r3b): CPU us blocked in ge_wait by `where`; the frame list's FINISH interrupt time
 * after its close (frame_close: sceGuFinishId(1)) = the GE's tail after the CPU closed the frame. Logged as "gewait:".
 */
static const char *ge_wait_names[8];
static u32 ge_wait_by_site_us[8], ge_wait_by_site_count[8], swap_tag_us[32], ge_list_state_counts[5];
static volatile u32 ge_list_closed_at, ge_close_at[2], ge_after_close_us, ge_after_close_max_us, ge_finish_count,
    ge_list_close_count, ge_idle_gap_us, ge_idle_gap_count, ge_closed;
static void ge_finish_callback(int id) /* GE finish interrupt: id 1 / 2 = frame list buffer 0 / 1 */
{
    if (id == 1 || id == 2) {
        u32 t = sceKernelGetSystemTimeLow() - ge_close_at[id - 1];
        ge_after_close_us += t;
        if (t > ge_after_close_max_us) {
            ge_after_close_max_us = t;
        }
        ge_finish_count++;
    }
}
static void frame_close(void)
{
    ge_list_closed_at = ge_close_at[current_list] = sceKernelGetSystemTimeLow();
    ge_list_close_count++;
    ge_closed = 1;
    sceGuFinishId(1 + current_list);
}
u32 ge_wait_total_us; /* occl.c */
static void ge_wait_add(const char *where, u32 t0)
{
    u32 dt = sceKernelGetSystemTimeLow() - t0;
    ge_wait_total_us += dt;
    for (int i = 0; i < 8; i++) {
        if (ge_wait_names[i] == where || !ge_wait_names[i]) {
            ge_wait_names[i] = where;
            ge_wait_by_site_us[i] += dt;
            ge_wait_by_site_count[i]++;
            return;
        }
    }
}
static int ge_wait(int qid, const char *where)
{
    u32 t0 = sceKernelGetSystemTimeLow();
    int forced = stat_frames >= ge_force_timeout;
    if (forced) {
        ge_force_timeout = ~0u;
    }
    for (;;) {
        int st = qid < 0 ? sceGeDrawSync(1) : sceGeListSync(qid, 1);
        /* 0 done, < 0 no such list: nothing to wait for */
        if (!forced && (st <= 0 || st > 4)) {
            ge_wait_add(where, t0);
            return 0;
        }
        if (forced || sceKernelGetSystemTimeLow() - t0 >= GE_WAIT_US) {
            if (ge_timeouts++ < 4) {
                glue_log("gx: GE wait timeout%s (%s, list %d state %d) at frame %u: going on without the GE\n",
                         forced ? " (forced)" : "", where, qid, st, stat_frames);
                glue_ge_hang_dump();
            }
            ge_wait_add(where, t0);
            return -1;
        }
        sceKernelDelayThread(100);
    }
}

static const void *ge_clut;
static void shadows_reset(void)
{
    ge_ext_gen++; /* nr_model_state: depth / fog / blend no longer known */
    imm_state_ok = imm_tex_ok = 0;
    ge_clut = 0;
    state_shadow_valid = texture_shadow_valid = model_shadow_valid = texscale_shadow_valid = 0;
    ge_lighting_on = ge_light_count = ge_double_color = -1;
}
