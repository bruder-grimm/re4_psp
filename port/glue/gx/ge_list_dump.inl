/* gedump.txt: walk one finished frame's GE list (CALLs followed) every 120 frames and log what the GE
 * executes: commands per opcode, redundant state writes, vertices by vertex type / weights / lights / texture format,
 * texture flushes, CLUT loads, matrix uploads. Included by gx.c; ge_dump_frame() runs after the frame's sceGuSync. */
/* ge_probe_no_light_copies: nocopy.txt probe (ge_set_lights without the overbright light copies) */
static int ge_dump_on, ge_dump_frame_count, ge_probe_no_light_copies, ge_probe_no_lights;
static void ge_dump_vertex_type(const char *what, const u32 *v, int n)
{
    char b[400];
    int o = snprintf(b, sizeof b, "gedump: %s", what);
    for (int i = 0; i < n && o < (int)sizeof b - 16; i++) {
        if (v[i]) {
            o += snprintf(b + o, sizeof b - o, " %d:%u", i, v[i]);
        }
    }
    glue_log("%s\n", b);
}
/* who reads main RAM: list words and vertices by the kind of list they are in */
enum { GD_MAIN, GD_BONE, GD_SKIN, GD_PART, GD_PACKET, GD_KINDS };
static const char *const gd_kind_name[GD_KINDS] = {"main", "bones", "skin", "part", "packet"};
/* a called address (and its kind) already seen in this frame? */
static int gd_seen(u32 *table, u32 address)
{
    u32 i = (address >> 4) * 2654435761u >> 20;
    for (int k = 0; k < 64; k++, i = (i + 1) & 4095) {
        if (table[i] == address) {
            return 1;
        }
        if (!table[i]) {
            table[i] = address;
            return 0;
        }
    }
    return 0;
}
/* the vertex buffers read from main RAM: bytes and vertices of each */
static struct GdBuffer {
    u32 address, bytes, count, vtype, kind;
} gd_buffer[256];
static u32 gd_buffer_count;
static void gd_buffer_add(u32 address, u32 bytes, u32 count, u32 vtype, u32 kind)
{
    u32 i = 0;
    while (i < gd_buffer_count && gd_buffer[i].address != address) {
        i++;
    }
    if (i == 256) {
        return;
    }
    if (i == gd_buffer_count) {
        gd_buffer_count++;
        gd_buffer[i] = (struct GdBuffer){address, 0, 0, vtype, kind};
    }
    gd_buffer[i].bytes += bytes;
    gd_buffer[i].count += count;
}
static void gd_buffer_log(void)
{
    for (int r = 0; r < 24; r++) {
        u32 best = 0;
        for (u32 i = 1; i < gd_buffer_count; i++) {
            if (gd_buffer[i].bytes > gd_buffer[best].bytes) {
                best = i;
            }
        }
        if (!gd_buffer_count || !gd_buffer[best].bytes) {
            return;
        }
        glue_log("gedump: RAM vertices at %08x: %u B read, %u vertices, type %06x, %s\n", gd_buffer[best].address,
                 gd_buffer[best].bytes, gd_buffer[best].count, gd_buffer[best].vtype,
                 gd_kind_name[gd_buffer[best].kind]);
        gd_buffer[best].bytes = 0;
    }
}
static void ge_dump_frame(const u32 *start)
{
    /* every ~120 frames: lists alternate main frame / OSD, so up to 240 calls */
    if (!ge_dump_on || ++ge_dump_frame_count < 240) {
        return;
    }
    static u32 last[256], set[256], ncmd[256], nred[256];
    memset(set, 0, sizeof set);
    memset(ncmd, 0, sizeof ncmd);
    memset(nred, 0, sizeof nred);
    u32 vt_w[9] = {0}, vt_lights[5] = {0}, lt_type[3] = {0}, psm_v[16] = {0}, prim_v[8] = {0}, prim_n[8] = {0};
    u32 v_tex = 0, v_unswz = 0, v_ram_tex = 0, v_blend = 0, v_idx = 0, v_nrm = 0, v_col = 0, v_through = 0, v_nomip = 0;
    u32 v_big = 0, v_total = 0, prims = 0, cmds = 0, calls = 0, clut_words = 0, small_prims = 0;
    u32 base = 0, offset = 0, vtype = 0, lte = 0, len[4] = {0}, ltype[4] = {0}, tme = 0, abe = 0, tpsm = 0, tmode = 0;
    u32 tbp = 0, tbw = 0, tsize = 0, alpha = 0, lpos[4][3] = {{0}}, v_duplight = 0, bw[8] = {0}, bv[8] = {0}, nbw = 0,
        ate = 0, v_ate = 0, n_ram_tex = 0, zte = 0, depth_gone = 0, v_bad_depth = 0;
    const u32 *stack[16];
    u32 sbase[16], soff[16];
    int sp = 0;
    /* bytes the GE reads per frame, main RAM vs eDRAM (bus congestion: what still streams from RAM) */
    /* 0 list words, 1 vertices, 2 indices, 3 texels */
    u32 vaddr = 0, iaddr = 0, b_vram[4] = {0}, b_ram[4] = {0}, ntex = 0;
    static u32 tex_seen[512];
    /* lint (renderer tests, checks/R2-gelint.json): addresses the GE would read outside RAM / eDRAM, empty prims, CALL
     * overflow */
    static u32 gd_lists[4096], gd_vertices[4096];
    gd_buffer_count = 0;
    u32 vstart = 0;
    memset(gd_lists, 0, sizeof gd_lists);
    memset(gd_vertices, 0, sizeof gd_vertices);
    u32 kind = GD_MAIN, skind[16], first_visit = 1, svisit[16];
    u32 k_words[GD_KINDS] = {0}, k_unique[GD_KINDS] = {0}, k_plain[GD_KINDS] = {0}, k_indexed[GD_KINDS] = {0},
        k_vertex_unique[GD_KINDS] = {0};
    u32 l_vaddr = 0, l_iaddr = 0, l_tex = 0, l_empty = 0, l_deep = 0;
#define GD_OK(x)                                                              \
    ((((x) & 0x1FFFFFFF) >= 0x04000000 && ((x) & 0x1FFFFFFF) < 0x04400000) || \
     (((x) & 0x1FFFFFFF) >= 0x08000000 && ((x) & 0x1FFFFFFF) < 0x0C000000))
    const u32 *pc = start;
    for (int guard = 0; guard < 400000; guard++) {
        {
            u32 pa = (u32)pc & 0x1FFFFFFF;
            if (pa >= 0x04000000 && pa < 0x04800000) {
                b_vram[0] += 4;
            } else {
                b_ram[0] += 4;
                k_words[kind] += 4;
                k_unique[kind] += first_visit * 4;
            }
        }
        u32 w = *pc++, op = w >> 24, a = w & 0xFFFFFF;
        cmds++;
        ncmd[op]++;
        if (set[op] & 1 && last[op] == w && op != 0x04 && op != 0x0A && op != 0x2B && op != 0x3B && op != 0x3D &&
            op != 0x3F && op != 0x41 && op != 0x0E) {
            nred[op]++;
        }
        set[op] |= 1;
        last[op] = w;
        u32 rel = (((base & 0x0F0000) << 8) | a) + offset;
        switch (op) {
        case 0x0F:
        case 0x0C: goto done;   /* FINISH / END */
        case 0x0E: pc++; break; /* SIGNAL: its END pair */
        case 0x10: base = w; break;
        case 0x13: offset = a << 8; break;
        case 0x0A:
            calls++;
            if (sp >= 16) {
                l_deep++;
            }
            if (sp < 16) {
                stack[sp] = pc;
                sbase[sp] = base;
                soff[sp] = offset;
                skind[sp] = kind;
                svisit[sp] = first_visit;
                sp++;
                {
                    const u32 *to = (const u32 *)(rel | 0x40000000u);
                    u32 op0 = to[0] >> 24;
                    kind = op0 == 0x2A || op0 == 0x2B           ? GD_BONE
                           : op0 == 0x12 && to[0] & (3 << 9)    ? GD_SKIN
                           : op0 == 0x10 && to[1] >> 24 == 0x0A ? GD_PACKET
                                                                : GD_PART;
                    first_visit = !gd_seen(gd_lists, rel);
                }
                pc = (const u32 *)(rel | 0x40000000u);
            }
            break;
        case 0x0B:
            if (!sp) {
                goto done;
            }
            sp--;
            kind = skind[sp];
            first_visit = svisit[sp];
            pc = stack[sp];
            base = sbase[sp];
            offset = soff[sp];
            break;
        case 0x08: pc = (const u32 *)(rel | 0x40000000u); break;
        case 0x12: vtype = a; break;
        case 0x01: vaddr = vstart = rel; break;
        case 0x02: iaddr = rel; break;
        case 0x17: lte = a & 1; break;
        case 0x18:
        case 0x19:
        case 0x1A:
        case 0x1B: len[op - 0x18] = a & 1; break;
        case 0x5F:
        case 0x60:
        case 0x61:
        case 0x62: ltype[op - 0x5F] = (a >> 8) & 3; break;
        case 0x1E: tme = a & 1; break;
        case 0x21: abe = a & 1; break;
        case 0x23: zte = a & 1; break;
        case 0x22: ate = a & 1; break;
        case 0xDF: alpha = a; break;
        case 0x63:
        case 0x64:
        case 0x65:
        case 0x66:
        case 0x67:
        case 0x68:
        case 0x69:
        case 0x6A:
        case 0x6B:
        case 0x6C:
        case 0x6D:
        case 0x6E: lpos[(op - 0x63) / 3][(op - 0x63) % 3] = a; break;
        case 0xA0: tbp = a; break;
        case 0xA8: tbw = a; break;
        case 0xB8: tsize = a; break;
        case 0xC2: tmode = a; break;
        case 0xC3: tpsm = a & 15; break;
        case 0xC4: clut_words += (a & 0x3F) * 8; break;
        case 0x04: {
            u32 n = a & 0xFFFF, pt = (a >> 16) & 7;
            prims++;
            prim_n[pt]++;
            prim_v[pt] += n;
            v_total += n;
            if (n < 12) {
                small_prims++;
            }
            if (!n) {
                l_empty++;
            }
            if (n) {
                if (!GD_OK(vaddr)) {
                    l_vaddr++;
                }
                if (vtype & (3 << 11) && !GD_OK(iaddr)) {
                    l_iaddr++;
                }
            }
            u32 nw = vtype & (3 << 9) ? ((vtype >> 14) & 7) + 1 : 0;
            vt_w[nw] += n;
            if (vtype & (3 << 11)) {
                v_idx += n;
            }
            { /* vertex stride: each component aligned to its own size, the whole to the largest */
                static const u8 tcs[4] = {0, 1, 2, 4}, cls[8] = {0, 0, 0, 0, 2, 2, 2, 4}, ns[4] = {0, 1, 2, 4},
                                ws[4] = {0, 1, 2, 4};
                u32 st = 0, mx = 1, sz;
#define GD_ADD(cnt, s1)                 \
    if (s1) {                           \
        sz = s1;                        \
        st = (st + sz - 1) & ~(sz - 1); \
        st += (cnt) * sz;               \
        if (sz > mx)                    \
            mx = sz;                    \
    }
                GD_ADD(nw, ws[(vtype >> 9) & 3]);
                GD_ADD(2, tcs[vtype & 3]);
                GD_ADD(1, cls[(vtype >> 2) & 7]);
                GD_ADD(3, ns[(vtype >> 5) & 3]);
                GD_ADD(3, ns[(vtype >> 7) & 3]);
#undef GD_ADD
                st = (st + mx - 1) & ~(mx - 1);
                u32 ix = (vtype >> 11) & 3, isz = ix == 1 ? 1 : ix == 2 ? 2 : ix == 3 ? 4 : 0;
                u32 vb = st * n; /* indexed: upper bound_textures (shared vertices counted per index) */
                if ((vaddr & 0x1FFFFFFF) >= 0x04000000 && (vaddr & 0x1FFFFFFF) < 0x04800000) {
                    b_vram[1] += vb;
                } else {
                    b_ram[1] += vb;
                    gd_buffer_add(vstart, vb, n, vtype, kind);
                    *(isz ? &k_indexed[kind] : &k_plain[kind]) += vb;
                    if (!isz && !gd_seen(gd_vertices, vaddr)) {
                        k_vertex_unique[kind] += vb;
                    }
                }
                if (isz) {
                    if ((iaddr & 0x1FFFFFFF) >= 0x04000000 && (iaddr & 0x1FFFFFFF) < 0x04800000) {
                        b_vram[2] += isz * n;
                    } else {
                        b_ram[2] += isz * n;
                    }
                    iaddr += isz * n;
                } else {
                    vaddr += vb;
                }
            }
            if (vtype & (3 << 5)) {
                v_nrm += n;
            }
            if (vtype & (7 << 2)) {
                v_col += n;
            }
            if (vtype & (1 << 23)) {
                v_through += n;
            }
            if (lte && !(vtype & (1 << 23))) {
                u32 nl = 0;
                for (int i = 0; i < 4; i++) {
                    if (len[i]) {
                        nl++;
                        lt_type[ltype[i] < 3 ? ltype[i] : 2] += n;
                    }
                }
                vt_lights[nl] += n;
                int dup = 0;
                for (int i = 0; i < 4; i++) {
                    for (int j = i + 1; j < 4; j++) {
                        if (len[i] && len[j] && !memcmp(lpos[i], lpos[j], sizeof lpos[0])) {
                            dup = 1;
                        }
                    }
                }
                if (dup) {
                    v_duplight += n;
                }
            }
            if (zte && depth_gone && !(vtype & (3 << 7) && (vtype >> 2 & 7) == 4)) {
                v_bad_depth += n; /* not the occluders (5650 colours), they bring their own */
            }
            if (tme) {
                if ((((tbw & 0x0F0000) << 8) | tbp) == 0x04000000 + RE4_FB_DEPTH) {
                    depth_gone = 1;
                }
                v_tex += n;
                psm_v[tpsm] += n;
                if (!(tmode & 1)) {
                    v_unswz += n;
                }
                if (!((tmode >> 16) & 7)) {
                    v_nomip += n;
                }
                u32 ta = ((tbw & 0x0F0000) << 8) | tbp;
                if (!(ta >= 0x04000000 && ta < 0x04800000)) {
                    v_ram_tex += n;
                }
                if (!GD_OK(ta)) {
                    l_tex++;
                }
                { /* each distinct texture once: its level-0 size */
                    u32 k;
                    for (k = 0; k < ntex && tex_seen[k] != ta; k++) {
                    }
                    if (k == ntex && ntex < 512) {
                        tex_seen[ntex++] = ta;
                        /* bits per pixel / 4 */
                        static const u8 bpp4[16] = {4, 4, 4, 8, 1, 2, 4, 8, 1, 2, 2};
                        u32 tb = ((1u << (tsize & 15)) * (1u << ((tsize >> 8) & 15)) * bpp4[tpsm]) / 2;
                        if (ta >= 0x04000000 && ta < 0x04800000) {
                            b_vram[3] += tb;
                        } else {
                            b_ram[3] += tb;
                            if (n_ram_tex++ < 24) {
                                glue_log("gedump: RAM texture %08x psm %u %ux%u levels %u kind %s 2D %u\n", ta, tpsm,
                                         1u << (tsize & 15), 1u << ((tsize >> 8) & 15), (tmode >> 16 & 7) + 1,
                                         gd_kind_name[kind], vtype >> 23 & 1);
                            }
                        }
                    }
                }
                if ((tsize & 15) + ((tsize >> 8) & 15) >= 16) {
                    v_big += n; /* 256x256 and up */
                }
            }
            if (ate) {
                v_ate += n;
            }
            if (abe) {
                v_blend += n;
                u32 k;
                for (k = 0; k < nbw && bw[k] != alpha; k++) {
                }
                if (k == nbw && nbw < 8) {
                    bw[nbw++] = alpha;
                    bv[k] = 0;
                }
                if (k < 8) {
                    bv[k] += n;
                }
            }
            break;
        }
        default: break;
        }
    }
done:
    static int gd_dbg;
    if (cmds < 500 && gd_dbg++ < 2) {
        glue_log("gedump: short walk %u cmds, start %p stop %p word %08x prev %08x sp %d\n", cmds, start, pc, pc[-1],
                 pc[-2], sp);
    }
    if (cmds < 500) {
        return; /* the OSD's own short list: wait for the main one */
    }
    ge_dump_frame_count = 0;
    glue_log("gedump: %u cmds, %u calls, %u prims (%u under 12 verts), %u verts, %u indexed, %u normals, %u colours, "
             "%u 2D\n",
             cmds, calls, prims, small_prims, v_total, v_idx, v_nrm, v_col, v_through);
    glue_log("gedump: prim type verts (0 pt 1 line 2 lstrip 3 tri 4 strip 5 fan 6 sprite): %u/%u %u/%u %u/%u %u/%u "
             "%u/%u %u/%u %u/%u (verts/prims)\n",
             prim_v[0], prim_n[0], prim_v[1], prim_n[1], prim_v[2], prim_n[2], prim_v[3], prim_n[3], prim_v[4],
             prim_n[4], prim_v[5], prim_n[5], prim_v[6], prim_n[6]);
    glue_log("gedump: GE read KB main RAM / eDRAM: lists %u/%u, vertices %u/%u, indices %u/%u, textures %u/%u (%u "
             "distinct); %u vertices test a depth buffer the filter has overwritten\n",
             b_ram[0] >> 10, b_vram[0] >> 10, b_ram[1] >> 10, b_vram[1] >> 10, b_ram[2] >> 10, b_vram[2] >> 10,
             b_ram[3] >> 10, b_vram[3] >> 10, ntex, v_bad_depth);
    for (u32 k = 0; k < GD_KINDS; k++) {
        glue_log("gedump: RAM %s: list %u B (each once %u), vertices %u B (each once %u), indexed %u B\n",
                 gd_kind_name[k], k_words[k], k_unique[k], k_plain[k], k_vertex_unique[k], k_indexed[k]);
    }
    gd_buffer_log();
    glue_log(
        "gedump: lint bad vertex addr %u, bad index addr %u, bad texture addr %u, empty prims %u, call overflow %u\n",
        l_vaddr, l_iaddr, l_tex, l_empty, l_deep);
#undef GD_OK
    ge_dump_vertex_type("verts by bone weights:", vt_w, 9);
    ge_dump_vertex_type("lit verts by lights on:", vt_lights, 5);
    glue_log("gedump: lit verts with two GE lights at one position (overbright copy): %u; alpha-tested verts %u\n",
             v_duplight, v_ate);
    for (u32 k = 0; k < nbw; k++) {
        glue_log("gedump: blend word %06x (src %u dst %u op %u): %u verts\n", bw[k], bw[k] & 15, (bw[k] >> 4) & 15,
                 (bw[k] >> 8) & 15, bv[k]);
    }
    glue_log("gedump: light-vertex work by type: dir %u point %u spot %u\n", lt_type[0], lt_type[1], lt_type[2]);
    glue_log("gedump: textured %u: unswizzled %u, no mip levels %u, texture in main RAM %u, 256+ size %u; blended %u; "
             "CLUT words loaded %u\n",
             v_tex, v_unswz, v_nomip, v_ram_tex, v_big, v_blend, clut_words);
    ge_dump_vertex_type("verts by texture format (0 565 1 5551 2 4444 3 8888 4 T4 5 T8 8 DXT1 9 DXT3 10 DXT5):", psm_v,
                        16);
    { /* top opcodes and redundant writes */
        char b[600];
        int o = snprintf(b, sizeof b, "gedump: opcode count/redundant:");
        for (int r = 0; r < 24; r++) {
            u32 best = 0, bk = 0;
            for (int k = 0; k < 256; k++) {
                if (ncmd[k] > best) {
                    best = ncmd[k];
                    bk = k;
                }
            }
            if (!best) {
                break;
            }
            o += snprintf(b + o, sizeof b - o, " %02x:%u/%u", bk, best, nred[bk]);
            ncmd[bk] = 0;
        }
        glue_log("%s\n", b);
    }
}
