#!/usr/bin/env python3
"""PS2 room bodies (BIO4DAT.AFS rNNN.dat, little-endian) -> GameCube-shaped big-endian bodies, so conv.room converts
them like a decompressed GC room. No GameCube disc involved (maintainer, 2026-12-04: PS2 assets only).

Per entry:
  SMD   rebuilt: works 0x40 (16-byte vectors, ids at 0x30, flags at 0x38) -> GC 0x48 (flags at 0x44); its BINs, TPLs
        and motions converted like the top-level entries
  BIN   ps2swap.ps2_mesh (template-free) -> meshbin.serialise
  TPL   ps2swap.gc_tpl (no GC template)
  tags in SWAP: conv's own converter run with the read order flipped (conv.E = "<"): its byte swaps turn LE into BE
  other tags: dropped (offset 0, tag blanked) until their PS2 layout has a converter (docs/ps2_assets.md)

Ps2Disc gives conv.py GC paths (st1/r103.das) whose bytes are a stub 1 KB header + "PS2B" + the converted body;
conv.room sees the marker and skips the yz2 decode."""
import math
import os
import struct
import sys
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(HERE, "..", "..", "decomp", "tools", "motion"))
import meshbin
import ps2swap

# conv converters that are plain byte swaps of the same layout on PS2 (checked 2026-12-04 on r102-r105/r200/r201:
# BLK CNS SAR FCV FSE give the GC bytes; the others run clean, offsets inside the entry; UWF: wep files, all 30 clean, 2026-12-04;
# PTH: the jet-ski's course in r333, 2026-12-22; DMY is never read: dropped). Override: PS2SWAP=A,B,...
SWAP = set(os.environ.get("PS2SWAP", "BLK,CNS,SAR,FCV,SEQ,FSE,SAT,EAT,AEV,RTP,ETS,EAR,EMI,CAM,SMX,ITA,UWF,MDT,VIB,EFF,PTH").split(","))
KEEP = {"OSD", "TEX", "SHD", "EVS"}        # identical bytes on both discs (TEX 36/36, SHD 31/36 rooms, OSD u8 data)
# the game's own structs, already little-endian: STB distance curves and reverb of the room's sounds (without them every
# sound of the room played at full volume whatever its distance, until 2026-12-22), DSE door sounds. conv.py keeps them
KEEP |= {"STB", "DSE"}
MARK = b"PS2B"
STATS = {"rooms": 0, "dropped": {}}


def swap_entry(tag, b):
    """conv.ENTRY[tag] on PS2 bytes with the read order flipped -> big-endian bytes (None if it refuses)"""
    import conv
    d = bytearray(b) + bytearray(64)
    st = (len(conv.FIELDS), len(conv.CUTS), len(conv.STRIPPED))
    conv.E, conv.O = "<", ">"
    try:
        conv.ENTRY[tag](d, 0, len(b))
        return bytes(d[:len(b)])
    except Exception as ex:
        print("ps2body: %s %s: %s" % (NAME[0], tag, ex))
        return None
    finally:
        conv.E, conv.O = ">", "<"
        del conv.FIELDS[st[0]:], conv.CUTS[st[1]:], conv.STRIPPED[st[2]:]
        conv.DONE.clear()


NAME = [""]


def ets_be(b):
    """PS2 ETS (LE): u16 num, pad to 0x10; records of 0x40 {Vec4 scale, Vec4 ang, Vec4 pos, u16 id, u16 no, pad} ->
    GC EtcList (BE): u16 num, pad to 0x10; ETS_DATA 0x28 {u16 id, no; Vec scale, ang, pos} (2026-12-04: swapped as GC
    records, EtcModelSet read float halves as numbers: "Invalid EtcModel No[16256]", r101 never drew)"""
    n = struct.unpack_from("<H", b, 0)[0]
    if 0x10 + 0x40 * n > len(b):
        return None
    out = bytearray(struct.pack(">H", n)) + bytearray(0x0E)
    for i in range(n):
        o = 0x10 + 0x40 * i
        v = [struct.unpack_from("<3f", b, o + 0x10 * k) for k in range(3)]
        out += struct.pack(">HH9f", *struct.unpack_from("<HH", b, o + 0x30), *v[0], *v[1], *v[2])
    return bytes(out)


def emi_be(b):
    """PS2 EMI (LE): int n, pad to 0x10; entries of 0x40 {Vec4 pos, f32 angle, u8 type, sub, state, pad, zeros} -> GC EmiData
    (BE, embarrel.h): int n, pad to 8; {u8 type, sub, state, pad, Vec pos, f32 rotY, zeros}. 2026-12-19: was swapped as GC
    entries, so the type read 0 and no route / hide / wait point of 58 rooms was ever found (r227: the barrel vanished)"""
    n = struct.unpack_from("<I", b, 0)[0]
    if 0x10 + 0x40 * n > len(b):
        return None
    out = bytearray(struct.pack(">II", n, 0))
    for i in range(n):
        o = 0x10 + 0x40 * i
        out += b[o + 0x14:o + 0x18] + struct.pack(">4f", *struct.unpack_from("<3f4xf", b, o)) + bytes(0x2C)
    return bytes(out) + bytes(8)


def ese_le(b):
    """PS2 ESE (ambient sound emitters): 16-byte head as SeAtHead, records of 0x30 {Vec4 pos, u8 be_flg, at_no, u16 flag,
    u32 blk, u32 se_no, u16 interval, delay, ctr, s16 call_num, u16 rnd_base, rnd_interval, 8 bytes} -> SE_AT_DATA (snd.h,
    0x2C), little-endian: conv.py keeps the entry as it is. 2026-12-22, before that dropped"""
    ver, n = struct.unpack_from("<2H", b, 4)
    if b[:4] != b"ESE\0" or ver != 0x100 or 0x10 + 0x30 * n > len(b):
        return None
    out = bytearray(b[:0x10])
    for i in range(n):
        o = 0x10 + 0x30 * i
        blk, se = struct.unpack_from("<2I", b, o + 0x14)
        out += b[o + 0x10:o + 0x14] + b[o:o + 12] + struct.pack("<4H", 0, blk, 0, se) + b[o + 0x1C:o + 0x30]
    return bytes(out)


def option_label(b, otpl, i):
    """PSP port: option.dat labels of the Screen Adjust menu, cut from the game's own letters and written over textures of
    the 33-texture pack (big boss, 2026-12-21 / 22): 4 "BRIGHTNESS ADJUST" -> "SHARPNESS" (the slider sets the picture
    sharpness): S H A R and NESS of texture 4, P of "CONTROLLER SETUP" (3), centred; 15 "WIDESCREEN" -> "SCREEN INFO" (the
    numbers on the screen): SCREEN of texture 15, I N F O of "BUTTON CONFIG" (16). None for every other texture and pack."""
    labels = {4: ((128, 16), None, [(4, 68, 75), (4, 29, 37), (4, 80, 87), (4, 9, 16), (3, 115, 123), (4, 45, 75)]),
              15: ((256, 32), 1, [(15, 57, 140), None, (16, 143, 154), (16, 114, 129), (16, 129, 143), (16, 100, 115)])}
    if i not in labels:
        return None
    u = lambda o: struct.unpack_from("<I", b, o)[0]
    if u(otpl) != 33:
        return None                              # the other pack (the background, 6 textures)
    size, left, cuts = labels[i]                 # cuts: (texture, first column, end), None: a word space
    tex = {k: ps2swap.ps2_textures(bytes(b[otpl + u(otpl + 4 + 4 * k):]))[0] for k in {c[0] for c in cuts if c}}
    w, h = size
    if any(t[:2] != size for t in tex.values()):
        return None
    cols = []
    for c in cuts:
        cols += [[tex[c[0]][2][y * w + x] for y in range(h)] for x in range(c[1], c[2])] if c else [[[0, 0, 0, 0]] * h] * 9
    img = [[0, 0, 0, 0] for _ in range(w * h)]
    left = (w - len(cols)) // 2 if left is None else left
    for x, c in enumerate(cols):
        for y in range(h):
            img[y * w + left + x] = list(c[y])
    return [(w, h, img, None, None)]


def eff_be(b):
    """PS2 EFF (IdTexData version 0xB, LE; conv.tex_pack / efm_tables layout) -> GC EFF (BE), 2026-12-04. The PS2 TPLs
    (TPL table at 0x18) and the EFM models / TPLs (EffEfmEnt at the 0x2C table) change size: each is converted
    (gc_tpl / bin_be) and appended, its offset rewritten; then conv's EFF walker swaps the rest (tables, scripts,
    motions) with its TPL / model steps off (the appended blobs are GC already). None if any part fails."""
    import conv
    d = bytearray(b)
    a32 = lambda: d.extend(bytes(-len(d) & 31))
    u = lambda o: struct.unpack_from("<I", d, o)[0]
    try:
        otpl, oobj = u(0x18), u(0x2C)
        if otpl and otpl + 4 <= len(b):
            k = u(otpl)
            for i in range(k):
                o = u(otpl + 4 + 4 * i)
                if o:
                    texs = option_label(b, otpl, i) if NAME[0] == "option.dat" else None
                    t = ps2swap.gc_tpl(bytes(b[otpl + o:]), soft_t4=True, texs=texs)
                    a32()
                    struct.pack_into("<I", d, otpl + 4 + 4 * i, len(d) - otpl)
                    d += t
        if oobj and oobj + 4 <= len(b):
            k = u(oobj)
            for o in sorted(set(u(oobj + 4 + 4 * i) for i in range(k)) - {0}):
                e = oobj + o
                _, om, ot, _, _ = struct.unpack_from("<5I", b, e)
                if om:
                    m = bin_be(bytes(b[e + om:]))
                    a32()
                    struct.pack_into("<I", d, e + 4, len(d) - e)
                    d += m
                if ot:
                    t = ps2swap.gc_tpl(bytes(b[e + ot:]), soft_t4=True)
                    a32()
                    struct.pack_into("<I", d, e + 8, len(d) - e)
                    d += t
    except (ValueError, struct.error, IndexError) as ex:
        print("ps2body: %s EFF: %s" % (NAME[0], ex))
        return None
    a32()
    # PS2 writes 0 for an empty id table (core item EFF has no textures); EspDataLoad reads the table at data + offset
    # unchecked, so offset 0 would read the header (num 0xB). Point them at an empty {num 0} table, as the GC files had.
    empty = None
    for o in range(0x04, 0x18, 4):
        if not u(o):
            if empty is None:
                empty = len(d)
                d += bytes(32)
            struct.pack_into("<I", d, o, empty)
    keep = conv.tpl, conv.model_bin
    conv.tpl, conv.model_bin = (lambda *x, **k: None), (lambda *x, **k: None)
    try:
        return swap_entry("EFF", bytes(d))
    finally:
        conv.tpl, conv.model_bin = keep


def raw_tpl(i, b):
    """core.dat entries 14 / 15 (GC core slots 0x12 / 0x13: SpecularInit ind2 and thermo) hold raw PS2 RGBA, the GC game
    calls calcTplAddr / CalcTplAddrC8 on them (2026-12-04: kept raw, SpecularInit read garbage and PPSSPP crashed).
    14 (indirect map, no indirect texturing on PS2): one neutral 8x8 texture (offset 0x80 = none).
    15 (thermo-scope palette): GX C8 8x4 texture + 256-entry RGB5A3 CLUT from the first 256 PS2 colours (CSM1 order)."""
    if i == 14:
        return ps2swap.gc_tpl(None, texs=[(8, 8, [[128, 128, 128, 255]] * 64, None, None)])
    raw = [struct.unpack_from("<4B", b, 4 * k) for k in range(256)]
    pal = [raw[(k & 0xE7) | ((k & 8) << 1) | ((k & 16) >> 1)] for k in range(256)]
    def rgb5a3(r, g, bb, a):
        a = min(255, a * 2)
        if a >= 0xE0:
            return 0x8000 | (r >> 3) << 10 | (g >> 3) << 5 | bb >> 3
        return (a >> 5) << 12 | (r >> 4) << 8 | (g >> 4) << 4 | bb >> 4
    out = bytearray(0x60)
    struct.pack_into(">III", out, 0, 0x0020AF30, 1, 12)
    struct.pack_into(">II", out, 12, 0x20, 0x44)                       # texture header, CLUT header
    struct.pack_into(">HHIIIIIIfBBBB", out, 0x20, 4, 8, 9, 0x60, 0, 0, 1, 1, 0.0, 0, 0, 0, 0)
    struct.pack_into(">HBBII", out, 0x44, 256, 0, 0, 2, 0x80)          # C8 data 32 bytes at 0x60, CLUT at 0x80
    out += bytes(range(32))
    out += b"".join(struct.pack(">H", rgb5a3(*c)) for c in pal)
    return bytes(out)


def swap_light_path(b):
    """lightPath.h cLightPathHeader {u8 nPath, pad[3]; u32 ofs[nPath]} LE -> BE, None if b is not one (conv.light_path)"""
    n = b[0]
    if not n or b[1:4] != bytes(3) or 4 + 4 * n > len(b):
        return None
    offs = struct.unpack_from("<%dI" % n, b, 4)
    if list(offs) != sorted(offs) or not 4 + 4 * n <= offs[0] or offs[-1] >= len(b):
        return None
    import conv
    d = bytearray(b)
    conv.sw32(d, 4, n)
    return bytes(d)


def cam_vec3(b):
    """PS2 CAM (2026-12-04): CAMERA_DATA pCampos / pTarget hold 16-byte vectors (x, y, z, w); the game code
    (cam_ctrl.h) reads 12-byte Vec. Repacked in place (n * 12 fits in n * 16), offsets unchanged. Without it the
    rail cameras read shifted keys: NaN camera in r10a."""
    d = bytearray(b)
    if bytes(d[:2]) != b"B4":
        return bytes(d)
    nc, na = d[4], d[5]
    c0, done = 0x10 + 0x40 * na, set()
    for k in range(nc):
        n = struct.unpack_from("<i", d, c0 + 0x34 * k + 0x20)[0]
        for a in struct.unpack_from("<2I", d, c0 + 0x34 * k + 0x24):
            if n <= 0 or not a or a in done or a + 16 * n > len(d):
                continue
            done.add(a)
            v = [struct.unpack_from("<3f", d, a + 16 * i) for i in range(n)]
            for i, x in enumerate(v):
                struct.pack_into("<3f", d, a + 12 * i, *x)
    return bytes(d)


def bin_be(b, table=True):
    indexed = len(b) >= 0x40 and struct.unpack_from("<I", b, 4)[0] == 0x40      # the indexed (morph head) layout
    m = idx_mesh(b) if indexed else headset_cut(ps2swap.ps2_mesh(b))
    return meshbin.serialise(shine(m, b) if table else m)


SHINE = {}


def shine(m, b):
    """The shine of the parts whose numbers the PS2 disc lost (shine.tsv, made by shinetable.py)"""
    if not SHINE:
        with open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "shine.tsv")) as f:
            for line in f:
                if line[0] != "#":
                    v = line.split("\t")
                    SHINE.setdefault(int(v[0], 16), []).append([int(x) for x in v[1:7]])
        SHINE.setdefault(0, [])
    for k, tex, red, green, blue, size in SHINE.get(zlib.crc32(b), ()):
        p = m.parts[k]
        p.flags, p.spec_tex, p.spec_rgb, p.spec_type, p.spec_pow = p.flags | 2, tex, (red, green, blue), 0, size
    return m


def headset_cut(m):
    """Hunnigan's headset (codec, 15 calls, the same part in each) without the arch over her head: it lies 1-4 mm under the
    edge of the hair. The PS2 shows a few white pixels of it too (GS dump), lost in the TV's softness; at 480 x 272 they
    were a white outline around the hair (2026-12-22)."""
    k = 2.0 ** -m.shift
    for p in m.parts:
        used = {v[0] for q in p.prims for v in q.verts}
        if len(used) != 170 or p.tex_id != 9 or abs(max(m.vtx[i][1] for i in used) * k - 1718.4) > 0.5:
            continue
        for q in p.prims:
            if q.op & 0xF8 != 0x90:              # triangles
                raise ValueError("headset: opcode %#x" % q.op)
            t = [q.verts[i:i + 3] for i in range(0, len(q.verts), 3)]
            q.verts = [v for tri in t if min(m.vtx[v[0]][1] for v in tri) * k < 1632.0 for v in tri]
        p.size = meshbin.align(p.stream_len())
        p.n_poly = len(p.triangles())
    return m


def idx_mesh(b):
    """PS2 indexed model (2026-12-17; header word 1 = 0x40; the codec heads: ss_term 8, ss_ocNNN 5) -> meshbin.Mesh. No
    VIF packets: the GC ModelData little-endian with its words reordered: +4 pHead, +0xC pParts, +0x10 pWeight, +0x14
    weight count, +0x18 version, +0x1C blend (0), +0x20 shapeOfs, +0x24 flags, +0x2C pClr, +0x30 pTex, +0x34 vtxOrig,
    +0x38 nrmOrig, +0x3C u16 nVtx, nNrm; bytes 2 nTex, 8 shift, 9 nParts, 0xA display lists. Differences to GC:
    normals s16 x4 with the s8 values (flag bit29 set all the same), colours 0x80 = 1.0, weight padding 0xCD, shape
    deltas (dx, dy, dz, vertex), part header 0x10 (the 12 material bytes without GC's 0x16, u32 prim count) and
    display lists of u16 op, u16 count, u16 x4 per vertex. Checked against the GC ss_term 8 / ss_oc101 5: heads,
    vertices, normals, texcoords, display lists and shape tables equal."""
    (_w0, p_head, _w2, p_parts, p_wgt, nw, version, _blend, shape_ofs, flags, _w10, p_clr, p_tex, p_vtx, p_nrm,
     nvn) = struct.unpack_from("<16I", b, 0)
    n_tex, shift, n_parts, n_dl = b[2], b[8], b[9], b[0xA]
    n_vtx, n_nrm = nvn & 0xFFFF, nvn >> 16
    heads = [meshbin.Head(*b[p_head + 16 * i:p_head + 16 * i + 4], struct.unpack_from("<3f", b, p_head + 16 * i + 4))
             for i in range(n_parts)]
    vtx = [struct.unpack_from("<4h", b, p_vtx + 8 * i) for i in range(n_vtx)]
    s8 = flags & meshbin.FLAG_NRM_S8
    nrm = []
    for i in range(n_nrm):
        x, y, z, m = struct.unpack_from("<4h", b, p_nrm + 8 * i)
        nrm.append((x, y, z, m & 0xFF) if s8 else (x, y, z, m))
    weights = []
    for i in range(nw):
        w = b[p_wgt + 8 * i:p_wgt + 8 * i + 8]
        weights.append(meshbin.Weight(tuple(w[:3]), w[3], tuple(0 if x == 0xCD else x for x in w[4:8])))
    parts, o, mc, mt = [], p_parts, -1, -1
    for _ in range(n_dl):
        h = b[o:o + 16]
        q, prims = o + 16, []
        for _ in range(struct.unpack_from("<I", h, 12)[0]):
            op, cnt = struct.unpack_from("<HH", b, q)
            if op not in meshbin.OPCODES:
                raise ValueError("indexed model: opcode %#x at %#x" % (op, q))
            vs = [struct.unpack_from("<4H", b, q + 4 + 8 * i) for i in range(cnt)]
            prims.append(meshbin.Prim(op, vs))
            q += 4 + 8 * cnt
            mc, mt = max([mc] + [v[2] for v in vs]), max([mt] + [v[3] for v in vs])
        part = meshbin.Part(h[0], h[1], h[2], h[3], h[4], tuple(h[5:8]), h[8], h[9], h[10], 0, h[11], 0, 0, prims)
        part.size = meshbin.align(part.stream_len())
        part.n_poly = len(part.triangles())
        parts.append(part)
        o = q
    clr = [0xFFFFFFFF if c == 0x80808080 else c for c in struct.unpack_from("<%dI" % (mc + 1), b, p_clr)]
    tex = [struct.unpack_from("<2h", b, p_tex + 4 * i) for i in range(mt + 1)]
    shapes = None
    if shape_ofs:
        tbl, shapes = shape_ofs + 4, []
        for k in range(struct.unpack_from("<I", b, shape_ofs)[0]):
            ofs, num = struct.unpack_from("<Ii", b, tbl + 8 * k)
            shapes.append([(e[3], e[0], e[1], e[2]) for e in
                           (struct.unpack_from("<4h", b, tbl + ofs + 8 * i) for i in range(num))])
    return meshbin.Mesh(version=version, flags=flags, shift=shift, n_tex=n_tex, weight_palette_num=nw, weight_ext_num=nw,
                        x8=0x50, heads=heads, vtx=vtx, nrm=nrm, clr=clr, tex=tex, weights=weights, parts=parts,
                        shapes=shapes)


def tpl_be(b):
    return ps2swap.gc_tpl(b)


def etm_be(b):
    """PS2 ETM (EtcModel.cpp EtcArc, LE): u32 num, pad to 0x20; files {u32 size, u32 kind, pad, char name[0x20] at 0x20,
    data at 0x40} -> GC ETM (BE), each file's data converted by its extension (bin model, tpl, fcv motion, seq, eff pack)
    and its size rewritten (2026-12-04: without ETM EtcModelSet failed for every etc object, "Init failed")"""
    n = struct.unpack_from("<I", b, 0)[0]
    conv_fn = {"bin": bin_be, "tpl": tpl_be, "fcv": lambda x: swap_entry("FCV", x), "seq": seq_be,
               "eff": eff_be}
    out = bytearray(struct.pack(">I", n)) + bytearray(0x1C)
    o = 0x20
    for _ in range(n):
        sz, kind = struct.unpack_from("<II", b, o)
        if sz < 0x40 or o + sz > len(b):
            raise ValueError("ETM file past the end")
        name = bytes(b[o + 0x20:o + 0x40]).split(b"\0")[0].decode("latin-1")
        fn = conv_fn.get(name.rsplit(".", 1)[-1].lower())
        data = fn(bytes(b[o + 0x40:o + sz])) if fn else None
        if data is None:
            print("ps2body: %s ETM %s not converted" % (NAME[0], name))
            data = b""
        data = bytes(data) + bytes(-len(data) & 31)
        out += struct.pack(">II", 0x40 + len(data), kind) + b[o + 8:o + 0x40] + data
        o += sz
    return bytes(out)


def uwf_be(b):
    """PS2 UWF (screen id table, LE) -> GC UWF (BE), 2026-12-04. PS2 (SLUS_211.34 fn_0021c748 = IDSystem::set): header
    0x10, units of 0xA0 for v1 and v2 (Vec4 pos / vtx[4] / rot), dir after blendType, ofs[6] at 0x84 (v1) / 0x88 (v2);
    path0 (FUNC_PATH_PTR) points at +0x10 instead of +8. GC: header 8, units 0x88 / 0x8C (conv.uwf, id_sys.h). The data
    after the units keeps its offsets (offsets are from the file start; the GC unit table is shorter, the gap stays).
    Swapped as GC units before: ofs read from floats, FuncPathParametrize allocated garbage sizes ("Ainv")."""
    v2 = b[0] != ord("1")
    n = b[5]
    if 0x10 + 0xA0 * n > len(b):
        raise ValueError("UWF: %d units past the end" % n)
    d = bytearray(len(b))
    d[0:8] = b[0:8]
    f = lambda o, k: struct.unpack_from("<%df" % k, b, o)
    paths, curves = set(), set()
    for i in range(n):
        p, g = 0x10 + 0xA0 * i, 8 + (0x8C if v2 else 0x88) * i
        d[g + 3] = b[p]
        d[g + 4:g + 0x10] = b[p + 4:p + 0x10]
        d[g + 0x10] = b[p + (0x81 if v2 else 0x7D)]
        struct.pack_into(">15f", d, g + 0x14, *f(p + 0x10, 3), *[x for k in range(4) for x in f(p + 0x20 + 0x10 * k, 3)])
        struct.pack_into(">2f", d, g + 0x50, *f(p + 0x60, 2))
        d[g + 0x58:g + 0x5C] = b[p + 0x68:p + 0x6C]
        if v2:
            d[g + 0x5C:g + 0x60] = b[p + 0x6C:p + 0x70]
            struct.pack_into(">3f", d, g + 0x60, *f(p + 0x70, 3))
            d[g + 0x6C] = b[p + 0x80]
            d[g + 0x6D:g + 0x71] = b[p + 0x82:p + 0x86]
            ofs = struct.unpack_from("<6I", b, p + 0x88)
            struct.pack_into(">6I", d, g + 0x74, *ofs)
        else:
            struct.pack_into(">3f", d, g + 0x5C, *f(p + 0x70, 3))
            d[g + 0x68] = b[p + 0x7C]
            d[g + 0x69:g + 0x6D] = b[p + 0x7E:p + 0x82]
            ofs = struct.unpack_from("<6I", b, p + 0x84)
            struct.pack_into(">6I", d, g + 0x70, *ofs)
        if ofs[0]:
            paths.add(ofs[0])
        curves |= {c for c in ofs[2:] if c}
    tail = 0x10 + 0xA0 * n
    d[tail:] = b[tail:]                          # path1 work buffers (the game fills them) and anything else as is
    for o in paths:
        k = max(0, struct.unpack_from("b", b, o + 7)[0])
        d[o:o + 0x10 + 12 * k] = bytes(0x10 + 12 * k)
        d[o] = b[o]
        d[o + 7] = b[o + 7]
        struct.pack_into(">%df" % (3 * k), d, o + 8, *f(o + 0x10, 3 * k))
    for o in curves:
        k = struct.unpack_from("<i", b, o)[0]
        if not (0 <= k and o + 4 + 16 * k <= len(b)):
            raise ValueError("UWF curve at %#x: %d keys" % (o, k))
        struct.pack_into(">i%df" % (4 * k), d, o, k, *f(o + 4, 4 * k))
    return bytes(d)


def seq_be(b):
    """PS2 SEQ (motion sequence, LE): u16 count, u8 flags, pad; keys {u8 Free, u8 Se, u16 Frame} -> GC (BE) keys
    {u16 Frame, u8 Se, u8 Free} (2026-12-04: swapped as GC keys, the frame's low byte became Se, then Free / Se swapped: SE 63 / 127 / 191
    every frame from emMove / seqSeCtrl). op/*.das codec SEQs (ope_seq) are another layout and not handled here."""
    n = struct.unpack_from("<H", b, 0)[0]
    if 4 + 4 * n > len(b):
        return None
    out = bytearray(b)
    struct.pack_into(">H", out, 0, n)
    for i in range(n):
        o = 4 + 4 * i
        free, se, frame = struct.unpack_from("<BBH", b, o)   # PS2 cPlayer::seqSeCtrl: Se at +1, Free (& 7) at +0
        struct.pack_into(">HBB", out, o, frame, se, free)
    return bytes(out)


def ope_seq_be(b):
    """PS2 op*.dat SEQ (LE) -> GC (BE): 16-byte records {u16 be_flag; s16 No; s32 Frame, NoMes, Timer} up to the one
    with Timer -1 (conv.ope_seq reverses it; 2026-12-17: seq_be read them as motion keys, the codec call stalled)"""
    out = bytearray(b)
    for o in range(0, len(b) - 15, 16):
        struct.pack_into(">hh3i", out, o, *struct.unpack_from("<hh3i", b, o))
        if struct.unpack_from("<i", b, o + 12)[0] == -1:
            return bytes(out)
    raise ValueError("op SEQ: no end record")


def write_smd(head, tables, blobs):
    """(from the removed ps2room.py) rebuild a big-endian GC SMD: head (header + groups + works), then each table and its entries, 32-aligned"""
    a32 = lambda x: (x + 31) & ~31
    out = bytearray(head) + bytes(a32(len(head)) - len(head))
    hdr_off = {"bin": 4, "tpl": 8, "mot": 12}
    for k in ("bin", "tpl", "mot"):
        if k not in tables:
            continue
        lst = blobs[k]
        t = len(out)
        struct.pack_into(">I", out, hdr_off[k], t)
        out += bytes(a32(4 * len(lst)))
        for i, b in enumerate(lst):
            if b is None:
                continue
            out += bytes(a32(len(out)) - len(out))
            struct.pack_into(">I", out, t + 4 * i, len(out) - t)
            out += b
        out += bytes(a32(len(out)) - len(out))
    return bytes(out)


def mdt_be(b):
    """PS2 MDT -> GC (BE). Most have the GC layout (u32 nlang, ofs[nlang], blocks); menu bodies (ss_cmmn ...) hold one
    MesTblBlock {u32 x0; u32 count; u32 ofs[count]; u16 text} without the language table (2026-12-17): wrapped in a
    6-language table whose entries all point at it."""
    n = struct.unpack_from("<I", b, 0)[0]
    if not 1 <= n <= 16:
        b = struct.pack("<7I", 6, *([0x1C] * 6)) + bytes(b)
    return swap_entry("MDT", b)


def rgb5a3(c):
    r, g, b, a = c
    if a >= 0xF0:
        return 0x8000 | (r >> 3) << 10 | (g >> 3) << 5 | b >> 3
    return (a >> 5) << 12 | (r >> 4) << 8 | (g >> 4) << 4 | b >> 4


def fnt_be(b):
    """PS2 FNT (font sheet: u32 TPL offset, u32 glyph width table offset; PS2 TPL, C4 1024 wide) -> GC FNT (BE): the
    same header, a GC TPL (C4 in 8x8 tiles, RGB5A3 palette, the layout conv.fnt / fnt_split read) and the PS2 width
    table as it is (2026-12-17: dropped FNT left the menu text without glyphs: "Message [0]: Overflow!", hang). The
    PS2 sheets carry their own glyph set (more glyphs than GC: button icons), which the PS2 MDT text indexes."""
    to, wo = struct.unpack_from("<II", b, 0)
    (w, h, img, pal, idx), = ps2swap.ps2_textures(bytes(b[to:wo]), linear=True)
    if pal is None or len(pal) > 16 or w % 8:
        raise ValueError("FNT: %dx%d, palette %s: not C4" % (w, h, None if pal is None else len(pal)))
    hp = (h + 7) // 8 * 8
    data = bytearray(w * hp // 2)
    o = 0
    for ty in range(0, hp, 8):                   # GX C4: 8x8 tiles, rows of 4 bytes, high nibble = left pixel
        for tx in range(0, w, 8):
            for y in range(ty, ty + 8):
                for x in range(tx, tx + 8, 2):
                    a = idx[y * w + x] if y < h else 0
                    c = idx[y * w + x + 1] if y < h else 0
                    data[o] = a << 4 | c
                    o += 1
    tpl = bytearray(0x80)
    struct.pack_into(">III", tpl, 0, 0x0020AF30, 1, 0x0C)
    struct.pack_into(">II", tpl, 0x0C, 0x40, 0x14)
    struct.pack_into(">HBxII", tpl, 0x14, 16, 0, 2, 0x20)
    for i in range(16):
        struct.pack_into(">H", tpl, 0x20 + 2 * i, rgb5a3(pal[i]) if i < len(pal) else 0)
    struct.pack_into(">HHII", tpl, 0x40, h, w, 8, 0x80)
    struct.pack_into(">IIII", tpl, 0x4C, 0, 0, 1, 1)   # wrap S / T clamp, filters linear
    tpl += data
    widths = bytes(b[wo:])
    out = bytearray(struct.pack(">II", 0x20, 0x20 + len(tpl))) + bytes(0x18) + tpl + widths
    return bytes(out + bytes(-len(out) & 0x1F))


def itm_be(b):
    """PS2 ITM (ItemModelPack, LE) -> GC ITM (BE): u32 x0, ofsId, ofsBin, ofsTpl; ids {u32 num; {u16 id, pad; u32}};
    bin / TPL tables {u32 num; u32 ofs[num]} (from the table) -> PS2 model bins / TPLs, rebuilt with GC ones (2026-12-04:
    a dropped ITM left the item models out: "not a model", Leon without his gun arm, HUD "EMPTY")"""
    x0, oid, obin, otpl = struct.unpack_from("<4I", b, 0)
    if oid + 4 > len(b) and struct.unpack_from(">I", b, 4)[0] + 4 <= len(b):
        return bytes(b)    # empty ITM stored big-endian already (r313 r314 r322 r323 r324 r328: x0 3, ofsId 0x20, num 0)
    n = struct.unpack_from("<I", b, oid)[0]
    ids = struct.pack(">I", n) + b"".join(struct.pack(">HHI", *struct.unpack_from("<HHI", b, oid + 4 + 8 * i)) for i in range(n))
    out = bytearray(0x20) + ids
    heads = [0, 0x20]

    def table(t, fn, end):
        while len(out) % 0x20:
            out.append(0)
        if not t:
            heads.append(0)
            return
        k = struct.unpack_from("<I", b, t)[0]
        offs = struct.unpack_from("<%dI" % k, b, t + 4)
        start = len(out)
        heads.append(start)
        out.extend(bytes(4 + 4 * k))
        done = {}
        for i, o in enumerate(offs):
            if o not in done:
                while len(out) % 0x20:
                    out.append(0)
                nxt = min([x for x in offs if x > o] + [end - t])
                done[o] = len(out) - start
                out.extend(fn(b[t + o:t + nxt]))
            struct.pack_into(">I", out, start + 4 + 4 * i, done[o])
        struct.pack_into(">I", out, start, k)

    ends = sorted(x for x in (obin, otpl) if x) + [len(b)]
    table(obin, bin_be, ends[ends.index(obin) + 1] if obin else 0)
    table(otpl, tpl_be, ends[ends.index(otpl) + 1] if otpl else 0)
    struct.pack_into(">4I", out, 0, x0, *heads[1:])
    return bytes(out)


ZONE_R = 50000.0           # parallel / ambient lights with a smaller radius are zones, left out of the bake (shortcut: no
                           # per-position pick; upgrade with a runtime zone test if a zone-lit spot looks wrong). r208: 106856 = whole room
# PS2 cLightEnv tev_scale takes 0..5; setEnv rejects > 2 and keeps gxCsScale {2, 2} (x4: r101's 3 drew Leon near white,
# 2026-12-05). Per value the GC value most of the paired cuts carry (all rooms, PS2 vs GC LIT): 0->1 (580 of 587), 1->2 (408
# of 490), 2->2, 3->0 (197 of 197), 4->1 (32 of 51), 5->1 (86 of 144). r101 then matches the PCSX2 GS dump (Leon x ~1)
PS2_TEV = (1, 2, 2, 0, 1, 1)
# 2026-12-18: the PS2's colour factor per tev_scale value (calc_src_col 0x25c490, room models: group 0). The GS takes
# vertex colour = baked colour x factor (clamped 255), modulate 128 = 1.0; the GE's 255 = 1.0 makes the port's x1 the PS2's
# x0.5. Baked rooms: colours x the LIT's largest factor offline (ps2swap.BAKE_GAIN), env 0x4C = this cut's value + 1,
# 0x4D = the largest's + 1; gx/model_renderer.inl draws them doubled with the ambient factor / largest (light.cpp re4_bake_l).
PS2_FACTOR = (1.0, 2.0, 4.0, 0.5, 0.75, 1.5)


def lit_fmax(b):
    """PS2 LIT bytes -> the tev_scale[0] value with the largest colour factor over its cuts (None: no cut)"""
    ncut = struct.unpack_from("<H", b, 0)[0]
    cuts = [(i, b[o + 0x40]) for i, o in enumerate(struct.unpack_from("<%dI" % ncut, b, 4)) if o and b[o + 0x40] < len(PS2_FACTOR)]
    # 2026-12-19: not the spare cuts from 59 up (110 rooms: only theirs is the largest, r40b 4.0 against 1.0): every colour
    # over 255 / factor clipped, bright walls at half the PS2's. Such a cut then draws at the largest of the others
    vals = {v for i, v in cuts if i < 59} or {v for i, v in cuts}
    return max(vals, key=lambda v: PS2_FACTOR[v]) if vals else None


def lit_amb(b):
    """PS2 LIT bytes -> half the room's base light (AmbientScr), which the PS2 adds to every baked colour: drawn = factor x
    (colour + AmbientScr / 2). Exact on 24,688 corners of the r202 GS dump; the 4 overlay models (flag 0x40000000) get none
    (2026-12-19; without it whole walls were black: r30a, r40a, r511).
    shortcut: one value a room, the most common over its cuts; 31 rooms change it by more than 8 of 255: add the difference at
    run time (GE emissive colour) when one of them looks wrong"""
    ncut = struct.unpack_from("<H", b, 0)[0]
    cuts = [tuple(b[o:o + 3]) for i, o in enumerate(struct.unpack_from("<%dI" % ncut, b, 4)) if o and i < 59]
    return tuple(x / 2 for x in max(cuts, key=cuts.count)) if cuts else (0.0, 0.0, 0.0)


BAKE_MAGIC = b"BKL1"       # cLightEnv pad 0x50 (light.h pad_49, copied whole by cLightMgr::setEnv): baked model lights


def bake_cut(env, works):
    """One baked light per EnableMask bit (maintainer 2026-12-04: all lights reduced to one offline, no light work on the
    PSP; flicker and moving lights given up). Written little-endian into env[0x50:0xD4] (conv.lit leaves the pad as is):
    "BKL1", then 8 x 16 bytes: s16 dir[3] (unit x 32767, towards the light; world, or camera space with flag 1), u8 r, g, b,
    flags (0x80 valid, 1 camera-relative), u8 local ambient r, g, b (max of the type-7 lights), u8 fold r, g, b (added).
    Per bit: the static (Id 0) lights with that bit. Parallel lights (type 5): one direction = their colour-weighted mean,
    the world or the camera group, whichever is stronger (the other dropped; type 7 local ambient only without one). Point / spot lights:
    no direction for a moving model, folded into the ambient (0.5 x colour when global, radius 0; 0.35 x the brightest
    local one otherwise)."""
    import math
    rec = bytearray(BAKE_MAGIC)
    for bit in range(8):
        grp = {0: [0.0, 0.0, 0.0, [0, 0, 0]], 1: [0.0, 0.0, 0.0, [0, 0, 0]]}
        dirs = {0: [], 1: []}
        local = [0, 0, 0]; fold = [0.0, 0.0, 0.0]; loc_max = [0.0, 0.0, 0.0]
        for w in works:
            typ, lid, em = w[1], w[2], w[3]
            if not em & (1 << bit) or lid or typ > 7:
                continue
            col = w[0x14:0x18]
            rad, inten = struct.unpack_from(">f", w, 0x10)[0], struct.unpack_from(">f", w, 0x18)[0]
            s = col[3] / 128.0
            if typ in (5, 7) and 0.0 < rad < ZONE_R:
                continue                             # a zone light (light.cpp: on a model only within its radius): r101's cloth bit
                                                     # summed 11 of them to 255 light + 255 ambient, Leon near white (2026-12-05)
            if typ == 7:
                local = [max(local[k], min(255, int(col[k] * s))) for k in range(3)]
                continue
            c = [min(255.0, col[k] * s * inten) for k in range(3)]
            if max(c) <= 0:
                continue
            if typ == 5:
                q = struct.unpack_from(">3f", w, 0x2C)
                n = math.sqrt(sum(x * x for x in q))
                if not n:
                    continue
                cam = struct.unpack_from(">I", w, 0x38)[0] & 1
                dirs[cam].append(([x / n for x in q], c))
            elif rad == 0.0:
                fold = [fold[k] + 0.5 * c[k] for k in range(3)]
            elif sum(c) > sum(loc_max):
                loc_max = c
        fold = [fold[k] + 0.35 * loc_max[k] for k in range(3)]
        en = {g: sum(sum(c) for _, c in dirs[g]) for g in (0, 1)}
        cam = 1 if en[1] > en[0] else 0
        flags, d16, rgb = 0, (0, 0, 0), [0, 0, 0]
        if dirs[cam]:
            v = [sum(sum(c) * q[k] for q, c in dirs[cam]) for k in range(3)]
            n = math.sqrt(sum(x * x for x in v)) or 1.0
            d = [x / n for x in v]
            for q, c in dirs[cam]:
                f = max(0.0, sum(q[k] * d[k] for k in range(3)))
                rgb = [rgb[k] + c[k] * f for k in range(3)]
            d16 = tuple(int(round(x * 32767)) for x in d)
            flags = 0x80 | cam
            # 2026-12-05: the other group is no longer folded into the ambient (0.5 x colour) and the type 7 local ambient
            # only stands in when no parallel light: PCSX2 GS dump at r101, Leon's vertex colours floor 21/128 (= AmbientEm
            # 35 + a little), peak 150/128 (= the camera light alone, 312); the fold + local gave ambient 184, Leon near white
            local = [0, 0, 0]
        elif any(local) or any(fold):
            flags = 0x80
        rec += struct.pack("<3h", *d16) + bytes(min(255, int(x)) for x in rgb) + bytes([flags]) + bytes(local) + \
            bytes(min(255, int(x)) for x in fold)
    env[0x50:0x50 + len(rec)] = rec


def lit_be(b):
    """PS2 LIT (version 0x31) -> GC LIT version 0x2C (light.h cLit / cLightEnv / cLightWork), big-endian.
    PS2 cut header 0x64 = the GC cLightEnv 0x104 without the gap 0x49..0xEB (0x00..0x48 same; 0x4C..0x64 = GC 0xEC..0x104,
    the cPenWind bytes reversed). PS2 light 0x70: u8 x4, f32 radius, colour, f32 intensity, Vec pos, then GC 0x1C..0x2C
    as is, the spot block (0x24 of GC's 0x40) and the move block (0x1C of GC's 0x80); no path block (GC 0xEC, zero).
    Decoded on r103 2026-12-04 (light 0: pos 1171 0 824, radius 111537, colour 9d9b8d80 on both discs)."""
    import conv
    ncut, ver, nmax = struct.unpack_from("<HBB", b, 0)
    if ver != 0x31:
        raise ValueError("LIT version %#x" % ver)
    offs = struct.unpack_from("<%dI" % ncut, b, 4)
    w32 = lambda x, o: struct.unpack_from("<I", x, o)[0]
    out = bytearray(struct.pack(">HBB", ncut, 0x2C, nmax)) + bytes(4 * ncut)
    out += bytes(-len(out) & 3)
    done = {}
    for k, o in enumerate(offs):
        if not o:
            continue
        if o in done:
            struct.pack_into(">I", out, 4 + 4 * k, done[o]); continue
        nl = w32(b, o + 4)
        if o + 0x64 + 0x70 * nl > len(b):
            raise ValueError("LIT cut %d: %d lights past the entry" % (k, nl))
        env = bytearray(0x104)
        h = b[o:o + 0x64]
        env[0:4] = h[0:4]
        for f in (0x04, 0x08, 0x0C, 0x10, 0x18, 0x1C, 0x20, 0x28, 0x44):
            env[f:f + 4] = h[f:f + 4][::-1]
        env[0x14:0x18] = h[0x14:0x18]; env[0x24:0x28] = h[0x24:0x28]
        env[0x2C:0x44] = h[0x2C:0x44]; env[0x48:0x4C] = h[0x48:0x4C]
        env[0xEC:0xF0] = h[0x4C:0x50][::-1]
        env[0xF0:0xF8] = h[0x50:0x58]
        # PS2 0x58 (379.8 on r103) is no GX lod bias (the game clamps -5..10): keep GC's versionUp default 0
        env[0xFC:0x104] = h[0x5C:0x64]
        fm = lit_fmax(b)
        if fm is not None and h[0x40] < len(PS2_FACTOR):
            env[0x4C], env[0x4D] = h[0x40] + 1, fm + 1
        if h[0x41] < len(PS2_FACTOR):
            env[0x4E] = h[0x41] + 1                  # group 1 (Leon, Ashley): light.cpp re4_cs_fac
        env[0x40:0x42] = bytes(PS2_TEV[v] if v < len(PS2_TEV) else 0 for v in env[0x40:0x42])
        # filter00 contrast pow (contrast[1]): the PS2 adds 0.5 x As x max(0, half copy - bias) (GS dump at r101: pow 200,
        # As 0x40, FIX 0x40: gain 0.25); GC gain = pow / 255 x 2^(level - 1). shortcut: one sample (level 1), PS2 pow x 0.32;
        # upgrade with a second GS dump (level 2 room, e.g. r200) if a room's bloom looks off (2026-12-06)
        env[0xF6] = min(255, int(env[0xF6] * 64 / 200 + 0.5))
        for j in range(nl):
            L = b[o + 0x64 + 0x70 * j:o + 0x64 + 0x70 * (j + 1)]
            w = bytearray(0x12C)
            w[0:4] = L[0:4]
            for g, p in ((0x04, 0x10), (0x08, 0x14), (0x0C, 0x18), (0x10, 0x04), (0x18, 0x0C), (0x20, 0x20), (0x28, 0x28)):
                w[g:g + 4] = L[p:p + 4][::-1]
            w[0x14:0x18] = L[0x08:0x0C]; w[0x1C:0x20] = L[0x1C:0x20]
            w[0x24:0x26] = L[0x24:0x26][::-1]; w[0x26:0x28] = L[0x26:0x28][::-1]
            for q in range(9):                       # the spot block: 32-bit words
                w[0x2C + 4 * q:0x30 + 4 * q] = L[0x2C + 4 * q:0x30 + 4 * q][::-1]
            mv = bytearray(L[0x50:0x6C]) + bytes(0x80 - 0x1C)
            for fo, fs, cnt in conv.LIT_SUB.get(L[2], ()):
                for c in range(cnt):
                    x = fo + fs * c
                    mv[x:x + fs] = mv[x:x + fs][::-1]
            w[0x6C:0xEC] = mv
            env += w
        bake_cut(env, [env[0x104 + 0x12C * j:0x104 + 0x12C * (j + 1)] for j in range(nl)])
        out += bytes(-len(out) & 3)
        done[o] = len(out)
        struct.pack_into(">I", out, 4 + 4 * k, len(out))
        out += env
    return bytes(out)


def aev_be(b):
    """PS2 AEV (records 0xA0) -> GC AEV (records 0x9C, sce_at.h SCE_AT_DATA), then conv's swap (2026-12-04: read as 0x9C
    records the areas after the first were garbage, "AREA_HIT_DATA : AREA_TYPE[0] invalid." every frame from
    sceAtHitCheck). PS2 record: 0x00..0x5C as GC, 4 zero bytes, payload at 0x60 (all 3,000 records of the disc: pad zero).
    Door: Vec + ang are one 16-byte vector = the GC order. Ladder (16): PS2 Vec4 (w 1.0), then ang, height: w dropped. Hide (18): PS2 pos (16-byte vector) first, then
    type / pos_set / area_set / status, hide_area[8], func, cam_no; GC has pos after hide_area."""
    n = struct.unpack_from("<H", b, 6)[0]
    if 0x10 + 0xA0 * n > len(b):
        raise ValueError("AEV: %d records past the entry" % n)
    out = bytearray(b[:0x10])
    for i in range(n):
        r = b[0x10 + 0xA0 * i:0x10 + 0xA0 * (i + 1)]
        if r[0x35] == 18:
            pay = r[0x70:0x74] + r[0x74:0x94] + r[0x60:0x6C] + r[0x94:0xA0]
            pay += bytes(0x40 - len(pay))
        elif r[0x35] == 16:                      # ladder: PS2 pos is x y z w=1.0, then ang, height (s8), type, pos_set, cam x3
            pay = r[0x60:0x6C] + r[0x70:0x7A]
            pay += bytes(0x40 - len(pay))
        else:
            pay = r[0x60:0xA0]
        out += r[0:0x5C] + pay
    return swap_entry("AEV", bytes(out))


def ita_be(b):
    """PS2 ITA (records 0xB0) -> GC ITA (records 0x9C, sce_at.h SCE_AT_ITEM), then conv's swap. PS2 record: 0x00..0x5C as
    GC; item_pos and eff_offset are 16-byte vectors (0x60, 0x70), pModel at 0x80, GC 0x78.. from 0x84. Matched on r103
    2026-12-04 (all 28 records); the 0xB0 records read as 0x9C hung the room load (SceAt list walk on garbage)."""
    n = struct.unpack_from("<H", b, 6)[0]
    if 0x10 + 0xB0 * n > len(b):
        raise ValueError("ITA: %d records past the entry" % n)
    out = bytearray(b[:0x10])
    for i in range(n):
        r = b[0x10 + 0xB0 * i:0x10 + 0xB0 * (i + 1)]
        out += r[0:0x5C] + r[0x60:0x6C] + r[0x80:0x84] + r[0x70:0x7C] + r[0x84:0xA8]
    return swap_entry("ITA", bytes(out))


def table(smd, t, size):
    """[(start, end) or None] of a PS2 SMD offset table at t (offsets from the table; the first one ends it)"""
    if not t or t + 4 > size:
        return []
    first = struct.unpack_from("<I", smd, t)[0]
    n = first // 4 if first and first % 4 == 0 else 0
    return [t + o if o and t + o < size else None for o in struct.unpack_from("<%dI" % n, smd, t)]


def smd_be(smd):
    """PS2 SMD -> GC SMD (big-endian)"""
    ver, flag, n = smd[0], smd[1], struct.unpack_from("<H", smd, 2)[0]
    bt, tt, mt = struct.unpack_from("<3I", smd, 4)
    head = bytearray(struct.pack(">BBH3I", ver, flag, n, 0, 0, 0))
    w = 16
    total = n
    if flag & 1:
        ng = struct.unpack_from("<I", smd, 16)[0]
        nums = struct.unpack_from("<%dI" % ng, smd, 20)
        head += struct.pack(">I%dI" % ng, ng, *nums)
        w += 4 + 4 * ng
        total += sum(nums)
    for k in range(total):
        e = w + 0x40 * k
        pos, ang, sc = (struct.unpack_from("<3f", smd, e + 16 * j) for j in range(3))
        ids = smd[e + 0x30:e + 0x34]
        x34, flags, x3c = struct.unpack_from("<3I", smd, e + 0x34)
        head += struct.pack(">9f", *pos, *ang, *sc) + ids + struct.pack(">II", x34, x3c) + bytes(0x14) + struct.pack(">I", flags)
    tabs = {k: t for k, t in (("bin", bt), ("tpl", tt), ("mot", mt)) if t}
    starts = sorted({x for t in tabs.values() for x in table(smd, t, len(smd)) if x} | set(tabs.values()) | {len(smd)})
    nxt = lambda a: next(x for x in starts if x > a)
    merged = merge_works(smd, head, w, total, table(smd, bt, len(smd)) if bt else [], nxt) if not flag & 1 else {}
    # 2026-12-18: transposed textures (PS2 record byte 6 bit 0) go back to GC order only for TPLs a lit model uses; baked
    # models sample them as stored (r214: studded door as streaks, ornate wall as another texture)
    # 2026-12-20: decided per texture, not per TPL: r101's one room TPL serves 5 lit and ~170 baked models, so all of it
    # went back to GC order and the tower walls (baked) drew as streaks. A texture goes back if a lit part uses it.
    bins, lit_tpl, baked_tpl, lit_tex, baked_tex = table(smd, bt, len(smd)) if bt else [], set(), set(), {}, {}
    for k in range(total):
        e = w + 0x40 * k
        b, t = smd[e + 0x30], smd[e + 0x31]
        if b < len(bins) and bins[b] and t != 0xFF and struct.unpack_from("<I", smd, bins[b] + 0x18)[0] in (meshbin.VERSION_NEW, meshbin.VERSION_OLD):
            lit = ps2swap.ps2_header(smd[bins[b]:])[1] & 0x10000200
            (lit_tpl if lit else baked_tpl).add(t)
            try:
                ids = {x for rec, _, _ in ps2swap.ps2_parts(smd[bins[b]:]) for x in (rec[1], rec[3]) if x != 0xFF}
            except (ValueError, struct.error, IndexError):
                ids = set()
            (lit_tex if lit else baked_tex).setdefault(t, set()).update(ids)
    for t in lit_tex.keys() & baked_tex.keys():
        STATS["tex_lit_and_baked"] = STATS.get("tex_lit_and_baked", 0) + len(lit_tex[t] & baked_tex[t])
    if lit_tpl & baked_tpl:
        STATS["tpl_lit_and_baked"] = STATS.get("tpl_lit_and_baked", 0) + len(lit_tpl & baked_tpl)
    blobs = {}
    for k, t in tabs.items():
        conv_fn = {"bin": bin_be, "tpl": tpl_be, "mot": lambda b: swap_entry("FCV", b)}[k]
        out = []
        for j, a in enumerate(table(smd, t, len(smd))):
            if k == "bin" and j in merged:
                out.append(merged[j])                # a merged cluster (bytes) or None (merged away)
            elif k == "tpl" and a:
                out.append(ps2swap.gc_tpl(bytes(smd[a:nxt(a)]), transpose=lit_tex.get(j, set()) if j in baked_tpl else True))
            else:
                out.append(conv_fn(bytes(smd[a:nxt(a)])) if a else None)
        blobs[k] = out
    return write_smd(bytes(head), tabs, blobs)


MERGE_MM = float(os.environ.get("PS2_MERGE", "24000"))    # cluster size (world units); 0 = off
MERGE_PARTS = 120                                           # parts per merged model (gx/model_renderer.inl packet mode takes <= 128)


def merge_works(smd, head, w, total, bins, nxt):
    """2026-12-06 (CPU: ~90 us per model instance a frame on the device, r101 draws 130 SMD models): the PS2 room
    pieces that no script can address (WorkNo 0xFE, no motion, own BIN / TPL, placed at the origin with one scale and TPL)
    are merged into one model per MERGE_MM grid cell (by bounding-box centre). The first work of a cell keeps the merged
    BIN, the others become unused (WorkNo 0xFF: scroll.cpp setObj skips them) and their BINs are dropped.
    Returns {bin id: merged BIN bytes or None}; `head` (the GC works, big-endian) is edited in place."""
    if not MERGE_MM or not bins:
        return {}
    use = {}
    for k in range(total):
        e = w + 0x40 * k
        use[smd[e + 0x30]] = use.get(smd[e + 0x30], 0) + 1
    cand = []
    for k in range(total):
        e = w + 0x40 * k
        pos, ang, sc = (struct.unpack_from("<3f", smd, e + 16 * j) for j in range(3))
        b, t, m, n = smd[e + 0x30:e + 0x34]
        flags = struct.unpack_from("<I", smd, e + 0x38)[0]
        if n != 0xFE or m != 0xFF or b == 0xFF or t == 0xFF or flags & 0x50 or pos != (0.0, 0.0, 0.0) or ang != (0.0, 0.0, 0.0):
            continue
        if b >= len(bins) or not bins[b] or use[b] != 1:
            continue
        try:
            mesh = ps2swap.ps2_mesh(bytes(smd[bins[b]:nxt(bins[b])]))
        except ValueError:
            continue
        if len(mesh.heads) != 1 or len(mesh.weights) != 1 or mesh.blend_table or any(v[3] for v in mesh.vtx) or not mesh.vtx:
            continue
        cand.append((k, b, t, sc, flags & 0xFF, mesh))
    cells = {}
    for c in cand:
        k, b, t, sc, fl, mesh = c
        s = sc[0] / (1 << mesh.shift)
        mid = [(min(v[a] for v in mesh.vtx) + max(v[a] for v in mesh.vtx)) * 0.5 * s for a in (0, 2)]
        key = (t, sc, fl, mesh.version, mesh.flags, mesh.n_tex, int(mid[0] // MERGE_MM), int(mid[1] // MERGE_MM))
        cells.setdefault(key, []).append(c)
    out = {}
    for key, cl in cells.items():
        cl.sort(key=lambda c: c[0])
        groups, cur, parts = [], [], 0
        for c in cl:                                  # split a cell over MERGE_PARTS parts (in work order)
            if cur and parts + len(c[5].parts) > MERGE_PARTS:
                groups.append(cur); cur, parts = [], 0
            cur.append(c); parts += len(c[5].parts)
        groups.append(cur)
        for g in groups:
            if len(g) < 2:
                continue
            mesh = merge_meshes([c[5] for c in g])
            if mesh is None:
                continue
            out[g[0][1]] = meshbin.serialise(mesh)
            for k, b, *_ in g[1:]:
                out[b] = None
                head[16 + 0x48 * k + 0x27] = 0xFF        # WorkNo: unused
            STATS["merged"] = STATS.get("merged", 0) + len(g) - 1
    return out


def merge_meshes(ms):
    """one rigid baked Mesh from several with one head / weight (same version, flags, TPL): vertex arrays appended,
    positions brought to one shift (the largest the summed range allows; s16)"""
    big = max(abs(v[a]) / float(1 << m.shift) for m in ms for v in m.vtx for a in range(3)) or 1.0
    shift = min(max(m.shift for m in ms), 15)
    while shift > 0 and big * (1 << shift) > 32000:
        shift -= 1
    vtx, nrm, clr, tex, parts = [], [], [], [], []
    for m in ms:
        f = 2.0 ** (shift - m.shift)
        o = (len(vtx), len(nrm), len(clr), len(tex))
        vtx += [(int(round(x * f)), int(round(y * f)), int(round(z * f)), 0) for x, y, z, _ in m.vtx]
        nrm += m.nrm; clr += m.clr; tex += m.tex
        for p in m.parts:
            q = meshbin.Part(p.flags, p.tex_id, p.bump_tex, p.alpha_tex, p.spec_tex, p.spec_rgb, p.spec_type, p.alpha_ref,
                             p.spec_pow, p.pad_16, p.spec_tex_org, p.n_poly, p.size,
                             [meshbin.Prim(pr.op, [(a + o[0], b + o[1], c + o[2], d + o[3]) for a, b, c, d in pr.verts]) for pr in p.prims])
            parts.append(q)
    if max(len(vtx), len(nrm), len(clr), len(tex)) > 0xFFFF:
        return None
    m0 = ms[0]
    return meshbin.Mesh(version=m0.version, flags=m0.flags, shift=shift, n_tex=m0.n_tex, weight_palette_num=m0.weight_palette_num,
                        weight_ext_num=m0.weight_ext_num, x8=m0.x8, heads=m0.heads, vtx=vtx, nrm=nrm, clr=clr, tex=tex,
                        weights=m0.weights, parts=parts, blend_table=None, flip_table=m0.flip_table, shapes=None, fill=m0.fill)


def body_be(p):
    """PS2 container body (LE) -> GC container body (BE); untranslatable entries dropped"""
    n, rel, ents = ps2swap.parse_body(p, False)
    if rel:
        raise ValueError("PS2 body with a module (rel %#x)" % rel)
    new, drop, byofs, masks, bumps = {}, set(), {}, set(), set()
    for i, (tag, o) in enumerate(ents):          # alpha_tex ids of every model part become I8 masks (as ps2swap.build_body); 2026-12-04: without them a mask stayed CMPR and nr refused the colour + mask pair (why 27)
        if tag == "BIN" and o:
            try:
                bumps |= ps2swap.part_bumps(ps2swap.entry_bytes(p, ents, rel, i))
                masks |= {r[0][3] for r in ps2swap.ps2_parts(ps2swap.entry_bytes(p, ents, rel, i)) if r[0][3] != 255 and r[0][3] == r[0][1] + 1}
            except Exception:
                pass                             # not a model (BIN is a generic tag)
    for i, (tag, o) in enumerate(ents):
        if not o or not tag:
            continue
        if o in byofs:                           # entries sharing data: converted once, written once (build_body)
            new[i] = byofs[o]
            continue
        b = ps2swap.entry_bytes(p, ents, rel, i)
        r = None
        if tag == "SMD":
            r = smd_be(b)
        elif tag == "FNT":
            r = fnt_be(b)
        elif tag == "MDT":
            r = mdt_be(b)
        elif tag == "BIN":
            try:
                r = bin_be(b)
            except ValueError:                   # not a model: core.dat slot 11 is the light path (cLightPathHeader), the rest drop
                r = swap_light_path(b)
        elif tag == "MAP":                       # map_obj*.dat: one room of the map screen, a body of its own (BIN.. MHT MHT)
            r = body_be(b)
        elif tag == "MHT":                       # the map's floor tables: a cSatHeader, as SAT
            r = swap_entry("SAT", b)
        elif tag == "TPL" and struct.unpack_from("<I", b, 4)[0] > 0x1000:
            r = raw_tpl(i, b)                    # core.dat 14 / 15: tagged TPL, raw RGBA tables (PS2 has no TPL there)
        elif tag == "TPL":
            r = ps2swap.gc_tpl(b, None, masks, bumps=bumps)
        elif tag == "LIT":
            r = lit_be(b)
        elif tag == "ITM":
            r = itm_be(b)
        elif tag == "AEV" and tag in SWAP:
            r = aev_be(b)
        elif tag == "ITA" and tag in SWAP:
            r = ita_be(b)
        elif tag == "ETS":
            r = ets_be(b)
        elif tag == "SEQ" and NAME[0].startswith("op"):
            r = ope_seq_be(b)                    # op/*.das: the codec's subtitle timing, another layout (conv.ope_seq)
        elif tag == "SEQ":
            r = seq_be(b)
        elif tag == "PTH" and NAME[0].startswith("em"):
            r = None                             # em36's four paths: no code reads them
        elif tag == "EMI" and tag in SWAP:
            r = emi_be(b)
        elif tag == "UWF":
            r = uwf_be(b)
        elif tag == "ETM":
            r = etm_be(b)
        elif tag == "EFF" and tag in SWAP:
            r = eff_be(b)
        elif tag == "CAM" and tag in SWAP:
            r = swap_entry(tag, cam_vec3(b))
        elif tag in SWAP:
            r = swap_entry(tag, b)
        elif tag == "SHD" and (len(b) < 8 or struct.unpack_from(">I", b, 4)[0] >= len(b)):
            # r107 r10c r10d r10e r118: an older LE layout (version 0x10 / 0x20), not the GC bytes; conv swapped it and
            # ShdInit followed a 0x50000000 table offset (bus error on the PSP, 2026-12-17). Dropped: SHD only feeds the
            # projected shadows, which need the A8 copy the PSP port does not have.
            r = None
        elif tag == "ESE":
            r = ese_le(b)
        elif tag in KEEP:
            r = b
        if r is None:
            drop.add(i)
            STATS["dropped"][tag] = STATS["dropped"].get(tag, 0) + 1
        else:
            new[i] = byofs[o] = r
    for i, (tag, o) in enumerate(ents):          # untagged slots (em/pl/wep motions read by slot): aliases of a
        if o and not tag:                        # tagged entry's data share it; the rest (offset at the end) drop
            if o in byofs:
                new[i] = byofs[o]
            else:
                drop.add(i)
    ents = [("" if i in drop else t, 0 if i in drop else o) for i, (t, o) in enumerate(ents)]
    return ps2swap.build_body(p, n, 0, ents, new)


def room_file(name):
    """AFS rNNN.dat -> stub .das bytes: 1 KB header (one record: the body at 0x400, EOF) + MARK + body"""
    NAME[0] = name
    ps2swap.T4.clear(); ps2swap.T4_BAD.clear(); ps2swap.T4_FX.clear()
    raw = bytes(ps2swap.afs().get(name))
    n_, rel, ents = ps2swap.parse_body(raw, False)
    lits = [ps2swap.entry_bytes(raw, ents, rel, k) for k, (t, o) in enumerate(ents) if t == "LIT"]
    fm = lit_fmax(lits[0]) if lits else None
    ps2swap.BAKE_GAIN = PS2_FACTOR[fm] if fm is not None else 1.0
    ps2swap.BAKE_AMB = lit_amb(lits[0]) if lits else (0.0, 0.0, 0.0)
    try:
        body = body_be(raw)
    finally:
        ps2swap.BAKE_GAIN, ps2swap.BAKE_AMB = 1.0, (0.0, 0.0, 0.0)
    hdr = bytearray(b"\xca\xb6\xbe\x20" * 8) + bytearray(0x3E0)
    struct.pack_into(">4I", hdr, 0x20, 0, 0x20 + len(body), 0, 0x400)
    struct.pack_into(">I", hdr, 0x40, 0xFFFFFFFF)
    STATS["rooms"] += 1
    import ps2snd                                # the room's sound banks (rNNN.snd) as a nest after the body
    return bytes(ps2snd.add_nest(bytearray(hdr) + MARK + bytes(0x1C) + body, name.split(".")[0]))


# files that run another file's code module (decomp/config/G4BE08/config.yml, the pairs of FileTbl in read.cpp). Without the
# module's header the game waits forever at the load ("BSS SIZE OVER"): the scoped and stocked weapons, Ashley's other
# costume, Assignment Ada, the Mercenaries (2026-12-23)
SHARED_MODULE = {"em16": "em46 em56 em66", "em1c": "em4c em5c em6c", "em1d": "em4d em5d em6d", "em1f": "em4f em5f em6f",
                 "em20": "em50 em60 em70", "pl02": "pl0b pl0c", "pl11": "pl15", "wep02": "wep03 wep18", "wep11": "wep20",
                 "wep09": "wep21 wep24", "wep14": "wep25", "wep10": "wep31 wep32", "wep13": "wep46"}


def module_ids():
    """REL module name -> id of the modules linked into the program (build/manifest.json, build.py)"""
    import json
    try:
        m = json.load(open(os.path.join(HERE, "..", "..", "build", "manifest.json")))["modules"]
    except OSError:
        return {}
    ids = {k.lower(): v["id"] for k, v in m.items()}
    ids.update({n: ids[k] for k, names in SHARED_MODULE.items() for n in names.split()})
    return ids


def drs_file(name):
    """AFS emNN / plNN / wepNN.dat -> GC-shaped .drs bytes (2026-12-04): 1 KB header (one record: the body at 0x400,
    EOF) + the BE body. The PS2 keeps the code module in a separate .rel (SN "SNR2"); the PSP links the native module
    by id (port/src/psp/rel.cpp), so a module of the program gets a GC module header (id, version 3) after the
    entries, its offset in body+4. Sound: NAME.snd as a nest (ps2snd.py)."""
    NAME[0] = name
    ps2swap.T4.clear(); ps2swap.T4_BAD.clear(); ps2swap.T4_FX.clear()
    body = bytearray(body_be(bytes(ps2swap.afs().get(name))))
    mid = module_ids().get(name.split(".")[0].lower())
    if mid is not None:
        rel = len(body)
        hdr = bytearray(0x4C)
        struct.pack_into(">I", hdr, 0, mid)
        struct.pack_into(">I", hdr, 0x1C, 3)
        body += hdr + bytes(-(len(hdr)) & 0x1F)
        struct.pack_into(">I", body, 4, rel)
    out = bytearray(b"\xca\xb6\xbe\x20" * 8) + bytearray(0x3E0)
    struct.pack_into(">4I", out, 0x20, 0, len(body), 0, 0x400)
    struct.pack_into(">I", out, 0x40, 0xFFFFFFFF)
    STATS["models"] = STATS.get("models", 0) + 1
    import ps2snd                                # the actor's sound banks (NAME.snd) as a nest after the body
    return ps2snd.add_nest(out + body, name.split(".")[0])


ACTOR = ("em", "pl", "wep")


# The PS2's five 64x64 pictures of highlights are made for its own lookup; with the GameCube's lookup, which the port uses
# (specular.inl), the shine lands in the wrong places at a third of the strength. The GameCube's are round dots, drawn here:
# (x, y, brightness, radius of the full part, radius where it ends)
HIGHLIGHTS = (
    ((31.8, 18.7, 222, 0, 10),),
    ((31.8, 18.5, 255, 2.8, 8.4),),
    ((31.8, 18.8, 255, 5.4, 7.3),),
    ((4.6, 4.0, 175, .2, 4.2), (9.4, 10.3, 175, .2, 4.2), (4.7, 53.7, 205, .2, 4.2), (11.0, 58.3, 205, .2, 4.2),
     (51.7, 52.9, 205, .2, 4.2), (57.9, 59.5, 180, .2, 4.2)),
    ((12, 4, 255, 1.4, 3.1), (52.5, 8.5, 255, 2, 4), (5.5, 8.5, 255, 1.2, 2.9), (28, 10, 255, 1.4, 3.1), (10, 31.5, 255, 1.3, 3),
     (26, 33, 255, 1.4, 3.1), (33.5, 36.5, 255, 2, 4), (26.5, 56.5, 255, 2, 4)),
)


def highlights(body):
    """core.dat body (big-endian): its highlight pictures (a TPL at 0x140) replaced by the GameCube's"""
    import texconv
    tpl = 0x140
    magic, n, table = struct.unpack_from(">3I", body, tpl)
    assert magic == 0x0020AF30 and n == len(HIGHLIGHTS), "core.dat: no highlight pictures"
    body = bytearray(body)
    for i, dots in enumerate(HIGHLIGHTS):
        h, w, fmt, data = struct.unpack_from(">HHII", body, tpl + struct.unpack_from(">I", body, tpl + table + 8 * i)[0])
        assert (w, h, fmt) == (64, 64, 14), "core.dat: highlight picture %d is %dx%d, format %d" % (i, w, h, fmt)
        img = []
        for y in range(h):
            for x in range(w):
                v = 0
                for cx, cy, top, full, end in dots:
                    k = min(max((end - math.hypot(x - cx, y - cy)) / (end - full), 0), 1)
                    v = max(v, round(top * k * k * (3 - 2 * k)))
                img.append((v, v, v, 255))
        blob = texconv._cmpr_encode(img, w, h)
        body[tpl + data:tpl + data + len(blob)] = blob
    return body


def core_file(name):
    """AFS core.dat -> etc/core.das (conv.hakase path, as GC): 1 KB header (body at 0x400, EOF) + BE body + core.snd as a nest"""
    NAME[0] = name
    ps2swap.T4.clear(); ps2swap.T4_BAD.clear(); ps2swap.T4_FX.clear()
    ps2swap.T8.clear()
    ps2swap.KEEP_STRIPS[0] = ps2swap.KEEP_T8[0] = True
    try:
        body = body_be(bytes(ps2swap.afs().get(name)))
    finally:
        ps2swap.KEEP_STRIPS[0] = ps2swap.KEEP_T8[0] = False
    body = highlights(body)
    out = bytearray(b"\xca\xb6\xbe\x20" * 8) + bytearray(0x3E0)
    struct.pack_into(">4I", out, 0x20, 0, len(body), 0, 0x400)
    struct.pack_into(">I", out, 0x40, 0xFFFFFFFF)
    import ps2snd
    return bytearray(ps2snd.add_nest(out + body, "core"))


def das_file(name):
    """AFS NAME.dat (a bare body, no sound) -> .das: 1 KB header (body at 0x400, EOF) + BE body"""
    NAME[0] = name
    ps2swap.T4.clear(); ps2swap.T4_BAD.clear(); ps2swap.T4_FX.clear()
    body = body_be(bytes(ps2swap.afs().get(name)))
    out = bytearray(b"\xca\xb6\xbe\x20" * 8) + bytearray(0x3E0)
    struct.pack_into(">4I", out, 0x20, 0, len(body), 0, 0x400)
    struct.pack_into(">I", out, 0x40, 0xFFFFFFFF)
    return out + body


SS_ENG = ("chap", "id", "omk_", "ss_cap", "ss_cmmn", "ss_file", "ss_item", "ss_map", "ss_pzzl", "ss_shop", "ss_term")
SS_CMN = ("save_", "ss_oc", "ss_tel", "ss_wep")


# Menu files that keep their 256-colour pictures: 16 colours drew them grainy (error 8 to 14 of 255; the title lost its colours).
# Full-screen pages have the memory of a room to spare; the menus opened in a room take 14 to 190 KB more
T8_MENUS = tuple("ss/eng/" + n for n in ("ss_term", "chap", "result", "title", "omk_", "ss_item", "ss_pzzl", "ss_cap", "ss_shop"))


class Ps2Disc:
    """conv.Disc stand-in over the PS2 BIO4DAT.AFS: GC paths of what the PS2 disc can supply so far (rooms)"""
    id = "SLUS21134"

    def __init__(self):
        self.afs = ps2swap.afs()
        self.map = {}
        for name in self.afs.index:
            st = os.path.splitext(name)[0]
            if name.endswith(".dat") and len(st) == 4 and st[0] == "r" and st[1] in "123456789":
                self.map["st%s/%s.das" % (st[1], st)] = name
            elif name.endswith(".dat") and st.startswith(ACTOR) and st[-1] in "0123456789abcdef" and \
                    all(c in "0123456789abcdef" for c in st.lstrip("empwl")):
                self.map["em/%s.drs" % st] = name          # GC keeps pl / wep files in em/ too
            elif name.startswith("map_obj") and name.endswith(".dat"):
                self.map["ss/cmn/" + name] = name          # 2026-12-16: the map screen's models (a bare body, conv.bare)
            elif len(st) == 4 and st[0] == "f" and st[1:3].isdigit() and name.endswith(".tpl"):
                self.map["ss/eng/" + name] = name          # 2026-12-17: the playing manual pages (PS2 pad), a bare TPL
            elif name.endswith(".dat") and (st.startswith(SS_ENG) or st in ("option", "result", "title")):
                self.map["ss/eng/" + name] = name          # 2026-12-17: menu screens (bodies, conv.bare), GC folders
            elif (name.endswith(".dat") and st.startswith(SS_CMN)) or (name.endswith((".tpl", ".bin")) and st.startswith("itm")):
                self.map["ss/cmn/" + name] = name
            elif name.endswith((".tpl", ".bin")) and st.startswith(("idm", "cap")):   # the items to examine
                self.map["ss/item/" + name] = name
            elif name == "title.snd":
                self.map["ss/cmn/title.snd"] = name        # 2026-12-17: the title screen's sound banks (title.cpp reads it)
            elif name.endswith(".fnt"):
                self.map["font/" + name] = name            # 2026-12-17: fonts (fnt_be)
            elif name.endswith(".esl"):
                self.map["etc/" + name] = name             # enemy lists: the GC layout, little-endian (conv.esl swaps)
            elif name in ("moji8.tpl", "pl010a.tpl", "pl050a.tpl"):
                self.map["etc/" + name] = name
            elif name == "memcard.dat":
                self.map["etc/memcard.das"] = name         # memory card screens: a bare body
            elif len(st) == 4 and st[:2] == "op" and name.endswith(".dat"):
                self.map["op/%s.das" % st] = name          # 2026-12-17: the controls screens (PS2 pad), a bare body
        self.map["etc/core.das"] = "core.dat"                  # system body + core.snd (sndType CORE) as its nest (2026-12-04)
        self.files = {p: (0, len(self.afs.get(n))) for p, n in self.map.items()}

    def file(self, path):
        ps2swap.PALETTED[0] = not path.startswith("em/") or path.startswith("em/pl")
        if path == "etc/core.das":
            return core_file(self.map[path])
        if path.endswith(".tpl"):
            NAME[0] = self.map[path]
            ps2swap.T4.clear(); ps2swap.T4_BAD.clear(); ps2swap.T4_FX.clear()
            import texconv
            cap = None if path in ("etc/pl010a.tpl", "etc/pl050a.tpl") else texconv.GE_MAX   # 2D (menus, moji8): full size
            model = self.map.get(path[:-4] + ".bin")     # an item's pictures: its model is a file of its own
            bumps = ps2swap.part_bumps(bytes(self.afs.get(model))) if model else ()
            return bytearray(ps2swap.gc_tpl(bytes(self.afs.get(self.map[path])), cap=cap, bumps=bumps))
        if path.endswith(".bin"):
            NAME[0] = self.map[path]
            return bytearray(bin_be(bytes(self.afs.get(self.map[path]))))
        if path.endswith(".fnt"):
            NAME[0] = self.map[path]
            return bytearray(fnt_be(bytes(self.afs.get(self.map[path]))))
        if path.endswith(".esl"):
            import conv
            return conv.esl(bytearray(self.afs.get(self.map[path])))
        if path.endswith(".snd"):                # a sound-only nest file: empty GC 1 KB header + the PS2 banks (ps2snd)
            import ps2snd
            hdr = bytearray(b"\xca\xb6\xbe\x20" * 8) + bytearray(0x3E0)
            struct.pack_into(">I", hdr, 0x20, 0xFFFFFFFF)
            return ps2snd.add_nest(hdr, self.map[path].split(".")[0])
        if path == "etc/memcard.das":
            return das_file(self.map[path])
        if path.startswith("op/"):
            return das_file(self.map[path])
        if path.startswith("ss/"):
            NAME[0] = self.map[path]
            ps2swap.T4.clear(); ps2swap.T4_BAD.clear(); ps2swap.T4_FX.clear()
            raw = bytes(self.afs.get(self.map[path]))
            if struct.unpack_from("<I", raw, 0)[0] > 0xFFFF and struct.unpack_from(">I", raw, 0)[0] < 0x400:
                return bytearray(raw)            # already a GC (big-endian) body: PS2 ss_tel01.dat is the GC file byte for byte
            # 2026-12-19: menu art keeps its size (GE limit 512) like conv.tpl; the 3D cap of 128 blurred every menu (codec 512x256 -> 128x64)
            old, ps2swap.DEFAULT_CAP[0] = ps2swap.DEFAULT_CAP[0], 512
            ps2swap.T8.clear()
            ps2swap.KEEP_T8[0] = path.startswith(T8_MENUS)
            try:
                return bytearray(body_be(raw))
            finally:
                ps2swap.DEFAULT_CAP[0], ps2swap.KEEP_T8[0] = old, False
        if path.startswith(("em/pl", "st")):     # Leon, Ashley: conv.PL_CAP; rooms: conv.ROOM_CAP
            import conv
            old, ps2swap.DEFAULT_CAP[0] = ps2swap.DEFAULT_CAP[0], max(ps2swap.DEFAULT_CAP[0], conv.PL_CAP if path.startswith("em") else conv.ROOM_CAP)
            try:
                return drs_file(self.map[path]) if path.endswith(".drs") else room_file(self.map[path])
            finally:
                ps2swap.DEFAULT_CAP[0] = old
        return drs_file(self.map[path]) if path.endswith(".drs") else room_file(self.map[path])


if __name__ == "__main__":
    import collections
    for nm in sys.argv[1:]:
        b = room_file(nm)
        print(nm, len(b), STATS)
