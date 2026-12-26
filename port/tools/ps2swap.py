#!/usr/bin/env python3
"""PS2 (SLUS-21134) models and textures in place of the GameCube ones, offline (docs/ps2_assets.md).

conv.py --ps2 calls hakase() for every .das / .drs before converting it: when the PS2 BIO4DAT.AFS has the same file
(em/pl00.drs <-> pl00.dat) with the same entry count and tags, every BIN (model) and TPL entry of the container body is
rebuilt in GameCube layout from the PS2 data, and the normal converters (conv.model_bin -> gemodel sidecar,
conv.tpl -> GE textures) run on it unchanged. All or nothing per file: BIN <-> TPL pairing is code-defined (several
BINs share one TPL), so a file whose models do not all convert keeps its GameCube data.

Models (meshbin.Mesh): the GameCube header, heads, blend and flip tables stay; vertices, normals, texcoords, skin
weights and display lists come from the PS2 VIF batches (strips with ADC restart flags -> triangle lists; winding by
the vertex normals, GameCube rule: (b - a) x (c - a) along the normals). PS2 part header: u8 ?, u8 ?, u8 ?, u8 nBones,
u8 bone[nBones] (the parts each palette slot / 4 names), padded to 16. Batch weight palette: {u32 slot x3, count}
{f32 w x3, ?} pairs; vertex V0.w = 2 x palette entry. A batch without a palette uses the previous one (VU memory).
Shape (face morph) tables are dropped: they index GameCube vertices (no PS2 morph data found).

Textures: the PS2 CLUT4 / CLUT8 / 32-bit data decoded (CSM1 CLUT order, alpha x2), written as single-level GX CMPR
entries. T4-eligible entries also register their native palette and swizzled GE T4 payload against the CMPR bytes;
conv.tpl uses that optional entry when unchanged, while the container remains valid CMPR if T4 is disabled or resized.

  ps2swap.py check [NAME ...]   convert in memory, print triangle counts PS2 / GC per model (default pl00 em10 wep00)
"""
import math
import array, functools, os, struct, sys
HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "decomp", "tools", "motion"))
import meshbin

AFS_PATH = os.path.join(ROOT, "build/ps2/iso/DATA/BIO4DAT.AFS")
BAKE_AMB = (0.0, 0.0, 0.0)   # added before BAKE_GAIN (ps2body.lit_amb), not to models with the PS2 flag 0x40000000
BAKE_GAIN = 1.0              # baked room colours x this (ps2body.room_file: the room LIT's largest PS2 colour factor, 2026-12-18)
# warmer baked room colours (2026-12-22, closer to the GameCube version): x R G B / 256, the same as the model lights
# (gx/gx_lights.inl lwarm); "256 256 256" = the PS2's own colours
BAKE_WARM = tuple(int(x) / 256 for x in os.environ.get("PS2_BAKE_WARM", "276 256 226").split())
T4 = {}                      # valid CMPR bytes -> (GE palette, T4 texels, width, height)
T4_BAD = set()               # payloads ambiguous across palettes/dimensions; keep these as ordinary CMPR
T4_FX = set()                # effect-pack payloads (gc_tpl soft_t4): T4 on any path (conv.tpl gives etc/ files no T4 otherwise)
STATS = {"files": 0, "kept": 0, "models": 0, "textures": 0, "t4": 0}
LOG = []


class Afs:
    """BIO4DAT.AFS: u32 'AFS\\0', count, {ofs, size}[count], {name table ofs, size}; names 0x30 each (0x20 chars).
    Names repeat (language sets, size-0 placeholders): the first non-empty entry of a name wins."""
    def __init__(self, path=AFS_PATH):
        self.base = 0                    # byte offset of the archive in path
        if not os.path.exists(path):     # no extracted copy: read DATA/BIO4DAT.AFS inside the PS2 ISO (ps2iso.py)
            import ps2iso
            path = ps2iso.ISO
            self.base = ps2iso.find("DATA/BIO4DAT.AFS")[0]
        self.path = path
        self.f = open(path, "rb")
        self.f.seek(self.base)
        n = struct.unpack("<4xI", self.f.read(8))[0]
        t = struct.unpack("<%dI" % (2 * n), self.f.read(8 * n))
        self.ents = [(t[2 * i], t[2 * i + 1]) for i in range(n)]
        no, ns = struct.unpack("<II", self.f.read(8))
        self.f.seek(self.base + no)
        nb = self.f.read(ns)
        self.index = {}
        for i in range(n):
            name = nb[0x30 * i:0x30 * i + 0x20].split(b"\0")[0].decode("latin-1").lower()
            if self.ents[i][1] and name not in self.index:
                self.index[name] = i

    def get(self, name):
        i = self.index.get(name.lower())
        if i is None:
            return None
        o, s = self.ents[i]
        return os.pread(self.f.fileno(), s, self.base + o)   # not seek + read: forked workers (Linux) share the file position


_AFS = []


def afs():
    if not _AFS:
        _AFS.append(Afs())
    return _AFS[0]


# ------------------------------------------------------------------ containers
def parse_body(d, be):
    """container body -> (count, rel, [(tag, ofs)])"""
    e = ">" if be else "<"
    n, rel = struct.unpack_from(e + "II", d, 0)
    ofs = struct.unpack_from(e + "%dI" % n, d, 16)
    tags = [bytes(d[16 + 4 * n + 4 * i:20 + 4 * n + 4 * i]).rstrip(b"\0").decode("latin-1") for i in range(n)]
    return n, rel, list(zip(tags, ofs))


def entry_bytes(d, ents, rel, i):
    o = ents[i][1]
    if not o:
        return b""
    end = min([x for _, x in ents if x > o] + ([rel] if rel else []) + [len(d)])
    return bytes(d[o:end])


def ps2_smd_tpl_bytes(container, smd_i, tpl_i=0):
    """Extract a native little-endian PS2 TPL referenced by an SMD table.

    SMD TplTblOfs points at an offset directory (not a count prefix); each
    nonzero offset is relative to that directory. This is used by r100's
    shared 55-entry room texture bank.
    """
    _n, rel, ents = parse_body(container, False)
    smd = entry_bytes(container, ents, rel, smd_i)
    table = struct.unpack_from("<I", smd, 8)[0]
    off = struct.unpack_from("<I", smd, table + 4 * tpl_i)[0]
    if not off:
        raise ValueError("SMD TPL directory entry %d is empty" % tpl_i)
    start = table + off
    return smd[start:]


def build_body(d, n, rel, ents, new):
    """big-endian body with entries `new` {index: bytes} replaced; untouched entries keep their bytes (shared data
    stays shared), the module (rel) moves to the end"""
    a32 = lambda x: (x + 31) & ~31
    out = bytearray(a32(16 + 8 * n))
    where = {}
    offs = []
    put = {}                                     # id(new bytes) -> offset: one copy of data shared by several slots
    for i, (tag, o) in enumerate(ents):
        if i in new and id(new[i]) in put:
            offs.append(put[id(new[i])])
        elif i in new:
            out += bytes(a32(len(out)) - len(out))
            put[id(new[i])] = len(out)
            offs.append(len(out)); out += new[i]
        elif not o:
            offs.append(0)
        else:
            if o not in where:
                out += bytes(a32(len(out)) - len(out))
                where[o] = len(out); out += entry_bytes(d, ents, rel, i)
            offs.append(where[o])
    nrel = 0
    if rel:
        out += bytes(a32(len(out)) - len(out))
        nrel = len(out); out += d[rel:]
    out += bytes(a32(len(out)) - len(out))
    struct.pack_into(">IIII", out, 0, n, nrel, 0, 0)
    struct.pack_into(">%dI" % n, out, 16, *offs)
    for i, (tag, _o) in enumerate(ents):
        out[16 + 4 * n + 4 * i:20 + 4 * n + 4 * i] = tag.encode("latin-1").ljust(4, b"\0")
    return bytes(out)


# ------------------------------------------------------------------ PS2 models
def ps2_parts(b):
    """[(record 12 bytes, bones, batches)]; batch = (palette [((bone ids), (weights), count)] or None, verts)
    vert = (V0 x y z w, V1 nx ny nz adc, V2 s t q flag) s16 lanes"""
    if struct.unpack_from("<I", b, 0x18)[0] not in (meshbin.VERSION_NEW, meshbin.VERSION_OLD):
        raise ValueError("PS2 model version %#x (big-endian entry?)" % struct.unpack_from("<I", b, 0x18)[0])
    nparts, pparts = b[0xA], struct.unpack_from("<I", b, 0xC)[0]
    recs = [(bytes(b[pparts + 16 * k:pparts + 16 * k + 12]), struct.unpack_from("<I", b, pparts + 16 * k + 12)[0])
            for k in range(nparts)]
    out = []
    for k, (rec, off) in enumerate(recs):
        end = min([o for _, o in recs if o > off] + [len(b)])
        nb = b[off + 3]
        bones = list(b[off + 4:off + 4 + nb])
        p = off + ((4 + nb + 15) & ~15)
        batches, pal, cur = [], None, None
        while p + 16 <= end:
            w0, _w1, v0, v1 = struct.unpack_from("<4I", b, p)
            qwc, pay = w0 & 0xFFFF, p + 16
            for v in (v0, v1):
                cmd, imm = v >> 24, v & 0xFFFF
                if cmd == 0x6C and imm == 0x8000:            # V4-32 at 0: weight palette
                    pal = []
                    for j in range(qwc // 2):
                        sa, sb, sc, cnt = struct.unpack_from("<4I", b, pay + 32 * j)
                        wa, wb, wc = struct.unpack_from("<3f", b, pay + 32 * j + 16)
                        pal.append(((sa >> 2, sb >> 2, sc >> 2), (wa, wb, wc), cnt))
                elif cmd == 0x6D and imm == 0x8021:          # V4-16 at 0x21: the vertices
                    n = (v >> 16) & 0xFF
                    verts = [tuple(struct.unpack_from("<4h", b, pay + 8 * (3 * i + j)) for j in range(3)) for i in range(n // 3)]
                    batches.append((pal, verts))
            p = pay + qwc * 16
            if (w0 >> 28) & 7 == 7:                          # DMA end
                break
        out.append((rec, bones, batches))
    return out


def ps2_header(b):
    """The GameCube header fields the PS2 BIN carries itself (LE): version 0x18, blend 0x1C, flags 0x24, heads at 0x50
    (16 bytes each, b[9] of them). Checked against the GC BINs of pl00 and em10 (2026-12-04): heads and blend identical.
    The PS2 BINs have no flip table (no pointer, no table anywhere on the PS2 disc): flipTbl stays 0."""
    version, pblend, flags = struct.unpack_from("<II4xI", b, 0x18)
    heads = []
    for i in range(b[9]):
        r = b[0x50 + 16 * i:0x60 + 16 * i]
        heads.append(meshbin.Head(r[0], r[1], r[2], r[3], struct.unpack_from("<3f", r, 4)))
    blend = None
    if version == meshbin.VERSION_NEW and pblend:
        blend = [struct.unpack_from("<4H", b, pblend + 4 + 8 * k) for k in range(struct.unpack_from("<i", b, pblend)[0])]
    return version, flags, heads, blend


SOFT_MAX = 64 * 64       # gc_tpl: soft-alpha textures up to this many texels become RGBA8 (4 bytes a texel)
SOFT_SHARE = 0.10        # ... when more than this share of texels has a partial alpha (16 < a < 240)
FLAG_PS2_BAKED = 0x08000000     # BIN flag (unused by the game): PS2 baked vertex colours, 128 = 1.0 (gemodel col byte 2)


CELL_MM = float(os.environ.get("PS2_CELL", "2000"))   # room part split cell (mm); 0 = off. r101 PPSSPP: 4 m cells clip 4.1 M verts / 120 frames, 2 m 1.3 M (none 5.4 M)


def _cells(tris, vtx, shift):
    """2026-12-06: a big room part -> one part per CELL_MM grid cell (by triangle centroid). PS2 rooms keep large
    parts; on the PSP r101 clipped ~36 a frame against the guard band (GC rooms ~11), which overflowed the ME clip ring
    and put the clipping on the CPU. Smaller parts: only the cells near the camera cross the planes."""
    if not CELL_MM or len(tris) < 64:
        return [tris]
    pos = {i: k[:3] for k, i in vtx.items()}
    cell = CELL_MM * (1 << shift)
    cen = [tuple(sum(pos[t[j][0]][a] for j in range(3)) / 3.0 for a in range(3)) for t in tris]
    lo = [min(c[a] for c in cen) for a in range(3)]
    hi = [max(c[a] for c in cen) for a in range(3)]
    if all(hi[a] - lo[a] < cell for a in range(3)):
        return [tris]
    groups = {}
    for t, c in zip(tris, cen):
        groups.setdefault(tuple(int((c[a] - lo[a]) // cell) for a in range(3)), []).append(t)
    STATS["cells"] = STATS.get("cells", 0) + len(groups) - 1
    return [groups[k] for k in sorted(groups)]


def ps2_mesh(b, g=None):
    """PS2 model bytes (+ optionally the GameCube meshbin.Mesh of the same object, whose header tables are then kept)
    -> a GameCube Mesh with the PS2 geometry"""
    shift = b[8]
    parts = ps2_parts(b)
    version, flags, heads, blend = ps2_header(b)
    # PS2 part bone lists and GC weight ids are both joint numbers (head parts_no): GC pl08 hair weights go up to 83 with
    # 33 heads, its face uses {3, 4, 27, 28} = the PS2 face part's bones. A parts_no -> head index remap (2026-12-05) turned
    # Leon's face sideways; rebind() moves weights on joints the GC skeleton places differently.
    if g is None:
        rigid = all(pal is None for _, _, bt in parts for pal, _ in bt)
    else:
        rigid = g.weight_palette_num <= 1
    vtx, nrm, tex, wts = {}, {}, {}, {}
    # room / SMD BINs (no 0x200 flag): V1 = (s, t, 1, adc), V2 = RGBA baked vertex colour (128 = 1.0), no normals
    # (2026-12-04: the ground textures came from V2 = colour read as UVs). Colours kept raw; gx/model_renderer.inl draws them doubled.
    # 2026-12-11: flag 0x10000000 (136 room BINs: r100 r101 r20e r22b r400 r500 r504 r506, e.g. r101's dead trees) is the
    # lit layout without 0x200: V1 = normal + adc, V2 = (s, t, 1, flag), a weight palette first. Read as baked they took
    # their UVs from the normals and their colours from the STQ (blue 1, alpha 0): red / green trunks, billboards too.
    # 2026-12-19: 535 more BINs in 118 files (enemy and player weapons, some EFMs) have neither flag and are lit too: alpha 0,
    # so invisible. The data decides: V1 of a baked vertex is (s, t, 1, adc), a normal's z is not 1 all over a mesh.
    baked = not flags & 0x10000200 and all(v[1][2] == 1 for _, _, bt in parts for _, vs in bt for v in vs)
    clr = {}
    if rigid:
        wts = {i: i for i in range(len(g.weights) if g else len(heads))}
    m_parts = []
    for rec, bones, batches in parts:
        tris = []
        for pal, verts in batches:
            idx = []
            if baked:
                verts, fsum = [(v0, (0, 0, 0, v1[3]), (v1[0], v1[1]), v2) for v0, v1, v2 in verts], {}
                start = 0
                for i, (v0, v1, _, _) in enumerate(verts):
                    if v1[3] and (i == 0 or not verts[i - 1][1][3]):
                        start = i                            # strip restart: winding parity from here
                    if i < 2 or v1[3]:
                        continue
                    a, bb, c = verts[i - 2][0], verts[i - 1][0], v0
                    if (i - start) & 1:
                        a, bb = bb, a
                    u = (bb[0] - a[0], bb[1] - a[1], bb[2] - a[2]); w = (c[0] - a[0], c[1] - a[1], c[2] - a[2])
                    fn = (u[1] * w[2] - u[2] * w[1], u[2] * w[0] - u[0] * w[2], u[0] * w[1] - u[1] * w[0])
                    ln = sum(q * q for q in fn) ** 0.5
                    if ln:
                        for j in (i - 2, i - 1, i):
                            o = fsum.setdefault(j, [0.0, 0.0, 0.0])
                            for k in range(3):
                                o[k] += fn[k] / ln
                nv = []
                for i, (v0, v1, t, c) in enumerate(verts):
                    f = fsum.get(i, [0.0, 1.0, 0.0]); ln = sum(q * q for q in f) ** 0.5 or 1.0
                    nv.append((v0, (f[0] / ln * 127, f[1] / ln * 127, f[2] / ln * 127, v1[3]), t, c))
                verts = nv
            for vv in verts:
                v0, v1, v2 = vv[:3]
                ci = 0
                if baked:
                    r, g_, b_ = (max(0, min(255, int((q + (0 if flags & 0x40000000 else BAKE_AMB[k])) * BAKE_GAIN * BAKE_WARM[k] + 0.5))) for k, q in enumerate(vv[3][:3]))
                    a = max(0, min(255, vv[3][3]))
                    ci = clr.setdefault(r << 24 | g_ << 16 | b_ << 8 | min(255, a * 2), len(clr))
                wi = bones[0] if rigid and g is None and bones else 0    # rigid: one matrix per head, the part's bone
                if not rigid:
                    if pal is None:
                        raise ValueError("skinned batch without a weight palette")
                    ids, ws, cnt = pal[v0[3] >> 1]
                    inf = [(s, w) for s, w in zip(ids[:cnt], ws[:cnt]) if w > 0.0] or [(ids[0], 1.0)]   # weight-0 slots hold junk (em34: 30 of 12)
                    ids, ws, cnt = [s for s, _ in inf], [w for _, w in inf], len(inf)
                    if any(s >= len(bones) for s in ids[:cnt]):
                        # 2026-12-18: r202's EFF EFM model 1 (cannon debris) uses slots 11-16 with 7 bones (slots 0-6 are
                        # the heads); the IndexError dropped the whole EFF entry, and with it the room's placed effects
                        # (torch flames). Such pieces ride the part's first bone.
                        STATS["bad_slot"] = STATS.get("bad_slot", 0) + 1
                        ids = tuple(s if s < len(bones) else 0 for s in ids)
                    bid = [bones[s] for s in ids[:cnt]] + [0] * (3 - cnt)
                    pct = [int(round(w * 100)) for w in ws[:cnt]] + [0] * (4 - cnt)
                    key = (tuple(bid), cnt, tuple(pct))
                    wi = wts.setdefault(key, len(wts))
                n8 = tuple(max(-127, min(127, int(round(c * 126 / 127)))) for c in v1[:3])   # GameCube normals are length 2 (|n| ~126 at 64 = 1), and the lighting expects that: length 1 halved the diffuse light (dark Leon, 2026-11-20)
                pi = vtx.setdefault((v0[0], v0[1], v0[2], wi), len(vtx))
                ni = nrm.setdefault(n8 + (wi,), len(nrm))
                ti = tex.setdefault((v2[0], v2[1]), len(tex))
                idx.append(((pi, ni, ci, ti), v0, v1[3]))
            for i in range(2, len(idx)):
                if idx[i][2]:                                # ADC: strip restart, no triangle
                    continue
                a, bb, c = idx[i - 2], idx[i - 1], idx[i]
                pa, pb, pc = a[1], bb[1], c[1]
                u = (pb[0] - pa[0], pb[1] - pa[1], pb[2] - pa[2]); w = (pc[0] - pa[0], pc[1] - pa[1], pc[2] - pa[2])
                fn = (u[1] * w[2] - u[2] * w[1], u[2] * w[0] - u[0] * w[2], u[0] * w[1] - u[1] * w[0])
                if fn == (0, 0, 0):
                    continue                                 # degenerate (strip joins)
                vn = [sum(nrm_of[k] for nrm_of in (verts[i - 2][1], verts[i - 1][1], verts[i][1])) for k in range(3)]
                if fn[0] * vn[0] + fn[1] * vn[1] + fn[2] * vn[2] < 0:
                    a, bb = bb, a
                tris.append((a[0], bb[0], c[0]))
        for tris in (_cells(tris, vtx, shift) if baked and rigid else [tris]):
            prims = [meshbin.Prim(meshbin.OP_TRIANGLES, [v for t in tris[k:k + 21000] for v in t]) for k in range(0, len(tris), 21000)]
            f = rec
            part = meshbin.Part(f[0], f[1], f[2], f[3], f[4], (f[5], f[6], f[7]), f[8], f[9], f[10], 0, f[11], len(tris), 0, prims)
            part.size = (part.stream_len() + 31) & ~31
            m_parts.append(part)
    if rigid:
        weights = list(g.weights) if g else [meshbin.Weight((i, 0, 0), 1, (100, 0, 0, 0)) for i in range(len(heads))]
    else:
        if len(wts) > 0xFF:
            raise ValueError("%d weight entries (> 255)" % len(wts))
        weights = [None] * len(wts)
        for (bid, cnt, pct), i in wts.items():
            weights[i] = meshbin.Weight(bid, cnt, pct)
    if len(vtx) > 0xFFFF or len(nrm) > 0xFFFF or len(tex) > 0xFFFF:
        raise ValueError("over 65535 vertices")
    inv = lambda dct: [k for k, _ in sorted(dct.items(), key=lambda kv: kv[1])]
    # keep only entries a triangle uses (strip joins / ADC drop some): meshbin.parse sizes the arrays by the max index
    used = [sorted({v[k] for p in m_parts for pr in p.prims for v in pr.verts}) for k in (0, 1, 3)]
    clr_out = inv(clr) if baked else [0xFFFFFFFF]
    if len(clr_out) > 0xFFFF:
        raise ValueError("over 65535 colours")
    remap = [{o: n for n, o in enumerate(u)} for u in used]
    for p in m_parts:
        for pr in p.prims:
            pr.verts = [(remap[0][v[0]], remap[1][v[1]], v[2], remap[2][v[3]]) for v in pr.verts]
    vtx, nrm, tex = ({k: remap[j][i] for k, i in dct.items() if i in remap[j]} for j, dct in enumerate((vtx, nrm, tex)))
    if g is None:
        m = meshbin.Mesh(version=version, flags=flags | meshbin.FLAG_NRM_S8 | (FLAG_PS2_BAKED if baked else 0) | meshbin.FLAG_TEX_S16_CLR, shift=shift,
                         n_tex=struct.unpack_from("<H", b, 2)[0], weight_palette_num=len(weights), weight_ext_num=0,
                         x8=0x50 if version == meshbin.VERSION_NEW else 0, heads=heads, vtx=inv(vtx), nrm=inv(nrm),
                         clr=clr_out, tex=inv(tex), weights=weights, parts=m_parts, blend_table=blend, flip_table=None,
                         shapes=None, fill=meshbin.FILL)
        return m
    m = meshbin.Mesh(version=g.version, flags=g.flags | meshbin.FLAG_NRM_S8 | (FLAG_PS2_BAKED if baked else 0) | meshbin.FLAG_TEX_S16_CLR, shift=shift,
                     n_tex=struct.unpack_from("<H", b, 2)[0], weight_palette_num=len(weights) if not rigid else g.weight_palette_num,
                     weight_ext_num=0, x8=g.x8, heads=g.heads, vtx=inv(vtx), nrm=inv(nrm), clr=clr_out,
                     tex=inv(tex), weights=weights, parts=m_parts, blend_table=g.blend_table, flip_table=g.flip_table,
                     shapes=None, fill=g.fill)
    return m


# ------------------------------------------------------------------ PS2 textures
# GS memory layouts (PS2 GS manual / PCSX2 GSTables). RE4 PS2 uploads PSMT4 / PSMT8 textures as PSMCT32 rectangles
# (TPL header +8 = CT32 width, +0xC = qwords), so the file holds GS-swizzled bytes (2026-11-20, coat / hair stripes).
_BLK32 = [[0, 1, 4, 5, 16, 17, 20, 21], [2, 3, 6, 7, 18, 19, 22, 23], [8, 9, 12, 13, 24, 25, 28, 29], [10, 11, 14, 15, 26, 27, 30, 31]]
_COL32 = [[0, 1, 4, 5, 8, 9, 12, 13], [2, 3, 6, 7, 10, 11, 14, 15]]
_BLK8 = _BLK32
_COL8 = [[0, 4, 16, 20, 32, 36, 48, 52, 2, 6, 18, 22, 34, 38, 50, 54], [8, 12, 24, 28, 40, 44, 56, 60, 10, 14, 26, 30, 42, 46, 58, 62],
         [33, 37, 49, 53, 1, 5, 17, 21, 35, 39, 51, 55, 3, 7, 19, 23], [41, 45, 57, 61, 9, 13, 25, 29, 43, 47, 59, 63, 11, 15, 27, 31]]
_BLK4 = [[0, 2, 8, 10], [1, 3, 9, 11], [4, 6, 12, 14], [5, 7, 13, 15], [16, 18, 24, 26], [17, 19, 25, 27], [20, 22, 28, 30], [21, 23, 29, 31]]
_COL4 = [[0, 8, 32, 40, 64, 72, 96, 104, 2, 10, 34, 42, 66, 74, 98, 106, 4, 12, 36, 44, 68, 76, 100, 108, 6, 14, 38, 46, 70, 78, 102, 110],
         [16, 24, 48, 56, 80, 88, 112, 120, 18, 26, 50, 58, 82, 90, 114, 122, 20, 28, 52, 60, 84, 92, 116, 124, 22, 30, 54, 62, 86, 94, 118, 126],
         [65, 73, 97, 105, 1, 9, 33, 41, 67, 75, 99, 107, 3, 11, 35, 43, 69, 77, 101, 109, 5, 13, 37, 45, 71, 79, 103, 111, 7, 15, 39, 47],
         [81, 89, 113, 121, 17, 25, 49, 57, 83, 91, 115, 123, 19, 27, 51, 59, 85, 93, 117, 125, 21, 29, 53, 61, 87, 95, 119, 127, 23, 31, 55, 63]]


def _ct32(x, y, bw):
    """PSMCT32 word address"""
    page = (y >> 5) * bw + (x >> 6)
    return page * 2048 + _BLK32[(y >> 3) & 3][(x >> 3) & 7] * 64 + ((y >> 1) & 3) * 16 + _COL32[y & 1][x & 7]


def _t8(x, y, tbw):
    """PSMT8 byte address (page 128 x 64, blocks 16 x 16, columns 16 x 4; odd columns: 4-texel halves swapped)"""
    page = (y >> 6) * max(tbw >> 1, 1) + (x >> 7)
    c = (y >> 2) & 3
    return page * 8192 + _BLK8[(y >> 4) & 3][(x >> 4) & 7] * 256 + c * 64 + _COL8[y & 3][(x ^ 4 if c & 1 else x) & 15]


def _t4(x, y, tbw):
    """PSMT4 nibble address (page 128 x 128, blocks 32 x 16, columns 32 x 4; odd columns: 4-texel halves swapped, checked on pl00)"""
    page = (y >> 7) * max(tbw >> 1, 1) + (x >> 7)
    c = (y >> 2) & 3
    return page * 16384 + _BLK4[(y >> 4) & 7][(x >> 5) & 3] * 512 + c * 128 + _COL4[y & 3][(x ^ 4 if c & 1 else x) & 31]


@functools.lru_cache(maxsize=32)
def _gs_map(size, w, h, psm, cw, tbw):
    """gs_unswizzle's texel order, the same for every texture of these dimensions: per texel its byte in the file (PSMT4:
    x 2, + 1 for the high nibble); GS memory the upload does not touch -> byte `size` (reads 0)"""
    bw = max(cw >> 6, 1)
    word = {_ct32(x, y, bw): 4 * (y * cw + x) for y in range(size // 4 // cw) for x in range(cw)}
    def at(a):
        o = word.get(a >> 2)
        return size if o is None else o + (a & 3)
    if psm == 0x14:
        nib = (_t4(x, y, tbw) for y in range(h) for x in range(w))
        return array.array("I", (at(n >> 1) * 2 + (n & 1) for n in nib))
    return array.array("I", (at(_t8(x, y, tbw)) for y in range(h) for x in range(w)))


def gs_unswizzle(raw, w, h, psm, cw, tbw):
    """file bytes uploaded as a PSMCT32 rectangle cw wide -> linear PSMT4 / PSMT8 indices, w x h"""
    m = _gs_map(len(raw), w, h, psm, cw, tbw)
    raw = bytes(raw) + b"\0"
    if psm == 0x14:
        return [raw[i >> 1] >> 4 if i & 1 else raw[i >> 1] & 15 for i in m]
    return [raw[i] for i in m]


def ps2_textures(d, linear=False, transpose=True):
    """PS2 TPL -> [(w, h, [[r, g, b, a]] texels, palette or None, indices or None)]; linear: the texels are stored
    linear whatever their size (font sheets, 2026-12-17: their own upload path; unswizzled they came out scrambled)"""
    out = []
    for i in range(struct.unpack_from("<I", d, 4)[0]):
        o = 0x10 + 0x30 * i
        w, h = struct.unpack_from("<HH", d, o)
        po, co = struct.unpack_from("<II", d, o + 0x20)
        q, short = o + 0x28, False
        if po == 0 and co == 0 and struct.unpack_from("<I", d, o + 0x10)[0]:   # moji8.tpl: pointers + TEX0 0x10 earlier (2026-12-17)
            po, co = struct.unpack_from("<II", d, o + 0x10)
            q, short = o + 0x18, True              # and the texels linear (one GS page exactly, 256x64 C4)
        psm = (struct.unpack_from("<Q", d, q)[0] >> 20) & 0x3F
        if psm in (0x13, 0x14):
            n = 16 if psm == 0x14 else 256
            raw = [list(struct.unpack_from("<4B", d, co + 4 * k)) for k in range(max(n, 32))]
            pal = [raw[(k & 0xE7) | ((k & 8) << 1) | ((k & 16) >> 1)] for k in range(n)]
            pal = [[r, g, b, min(255, a * 2)] for r, g, b, a in pal]
            qwc = struct.unpack_from("<I", d, o + 0xC)[0]
            raw = d[po:po + qwc * 16]
            # record byte 6 bit 1 = stored GS-swizzled (uploaded as a PSMCT32 rect w / 2 wide); 2026-12-17: the old rule "one
            # GS page or more" scrambled the bit-1-clear big textures (r100-r102 sample: 219 of 2121 room textures, the
            # PS2 fonts, the codec faces, Hunnigan); linear decodes match the art for 0 / 1, swizzled for 2 / 3
            if qwc * 16 >= 8192 and d[o + 6] & 2 and not short and not linear:
                tbw = (struct.unpack_from("<Q", d, q)[0] >> 14) & 0x3F
                idx = gs_unswizzle(raw, w, h, psm, w // 2, tbw)
            elif psm == 0x14:      # linear (pl00 gloves, 2026-11-20)
                idx = [(raw[i >> 1] >> 4) if i & 1 else raw[i >> 1] & 15 for i in range(w * h)]
            else:
                idx = list(raw[:w * h])
            out.append((w, h, [pal[v] for v in idx], pal if n == 16 else None, idx if n == 16 else None))
        elif psm == 0:
            img = [[d[po + 4 * k], d[po + 4 * k + 1], d[po + 4 * k + 2], min(255, d[po + 4 * k + 3] * 2)] for k in range(w * h)]
            out.append((w, h, img, None, None))
        else:
            raise ValueError("PS2 texture psm %#x" % psm)
        if d[o + 6] & 1 and (transpose is True or (transpose and i in transpose)):   # transpose: bool or a set of indices
            # 2026-12-18: only for lit models (characters). Baked room models (SMD) sample the texture as stored: transposed
            # back, r214's studded door drew as streaks and its ornate wall as another texture (ps2body.smd_be).
            # 2026-12-05: record byte 6 bit 0 = stored transposed (the PS2 swaps the model's s / t); the decoded UVs are in
            # GC order, so transpose back (392 of 392 vs the GC dims; Leon's hair drew as a lumpy dome; PCSX2 GS dump)
            w, h, img, pal, idx = out[-1]
            out[-1] = (h, w, [img[x * w + y] for y in range(w) for x in range(h)], pal,
                       [idx[x * w + y] for y in range(w) for x in range(h)] if idx else idx)
            STATS["transposed"] = STATS.get("transposed", 0) + 1
    return out


def quantize_rgba(img, k=16):
    """Median cut over R, G, B and A (quant.quantize keeps only alpha 0 / 255): 16 colours for a soft-alpha CLUT8 texture
    that becomes T4 (2026-12-05: core.dat's 128x128 glow sprites drew as hard-edged discs around the torches)."""
    cnt = {}
    for q in img:
        t = tuple(q)
        cnt[t] = cnt.get(t, 0) + 1
    clear = [c for c in cnt if c[3] == 0]                  # a box of its own: the background stays exactly 0
    boxes = [b for b in (clear, [c for c in cnt if c[3]]) if b]
    def score(b):
        if b is clear:
            return -1
        r = max(max(c[ch] for c in b) - min(c[ch] for c in b) for ch in range(4))
        return r * sum(cnt[c] for c in b) if len(b) > 1 else -1
    while len(boxes) < k:
        b = max(boxes, key=score)
        if score(b) <= 0:
            break
        ch = max(range(4), key=lambda ch: max(c[ch] for c in b) - min(c[ch] for c in b))
        b.sort(key=lambda c: c[ch])
        half, acc, cut = sum(cnt[c] for c in b) / 2, 0, 1
        for i, c in enumerate(b[:-1]):
            acc += cnt[c]
            if acc >= half:
                cut = i + 1
                break
        boxes.remove(b)
        boxes += [b[:cut], b[cut:]]
    pal, where = [], {}
    for j, b in enumerate(boxes):
        n = sum(cnt[c] for c in b)
        pal.append([(sum(c[ch] * cnt[c] for c in b) + n // 2) // n for ch in range(4)])
        for c in b:
            where[c] = j
    pal += [[0, 0, 0, 0]] * (k - len(pal))
    return pal, [where[tuple(q)] for q in img]


PALETTED = [False]       # soft-alpha textures keep the PS2's palette (pal_block); off for em/, whose textures conv.tpl halves
FMT_PAL8, FMT_PAL4 = 7, 10   # TPL formats GX does not use (port/glue/gx/texture_binding.inl tex_bind_palette)


def pal_block(img, w, h):
    """RGBA texels -> (format, CLUT 8888 + swizzled T8 / T4 texels), the same pixels as RGBA8 in a quarter or an eighth of
    the memory; None when there are more than 256 colours, the GE cannot swizzle the size, or RGBA8 is not larger."""
    import texconv
    if w & (w - 1) or h & (h - 1) or w < 16 or h < 8:
        return None
    cols = sorted({tuple(q) for q in img})
    at = {c: i for i, c in enumerate(cols)}
    if len(cols) <= 16 and w >= 32:
        n, fmt, row = 16, FMT_PAL4, w // 2
        lin = bytes(at[tuple(img[k])] | at[tuple(img[k + 1])] << 4 for k in range(0, w * h, 2))
    elif len(cols) <= 256:
        n, fmt, row, lin = 256, FMT_PAL8, w, bytes(at[tuple(q)] for q in img)
    else:
        return None
    if 4 * n + len(lin) >= 4 * w * h:
        return None
    clut = b"".join(bytes(c) for c in cols + [(0, 0, 0, 0)] * (n - len(cols)))
    return fmt, clut + bytes(texconv._swizzle(lin, row, h))


KEEP_T8 = [False]        # ss_term.dat (the codec screen), core.dat (soft glows: the codec's backdrop, lamp halos): 256-colour
                         # pictures also go into T8 (16 colours or DXT1 drew their gradients as rings)
T8 = {}                  # valid CMPR bytes -> (256 x 8888 palette, swizzled T8 texels): for the sidecar
KEEP_STRIPS = [False]    # core.dat: 8-texel strips keep their length (the codec's 8 x 256 stripe mask averaged to grey at 128)
DEFAULT_CAP = [int(os.environ.get("TEX_CAP", "128"))]      # 3D models; ps2body sets GE_MAX for the menu files (ss/)


def part_bumps(b):
    """The bump pictures the parts of a PS2 model name (material flag 1)"""
    return {r[0][2] for r in ps2_parts(b) if r[0][0] & 1 and r[0][2] != 255}


def bump_patches(img, w, h):
    """A PS2 bump picture (grey, 128 = flat) as the two levels port/glue/gx/specular.inl sorts by: where it leans one way or the
    other. Its own 16 greys spent themselves on the seams and left the leather flat. None: not a bump picture"""
    import numpy as np
    p = np.array(img, dtype=float).reshape(h, w, -1)[..., :3]
    if (p.max(-1) != p.min(-1)).any() or not 112 <= np.median(p) <= 144:
        return None
    def blur(a, r):                              # wraps around, as the texture does
        n = math.ceil(3 * r)
        k = np.exp(-(np.arange(-n, n + 1) / r) ** 2 / 2)
        for axis in (0, 1):
            a = sum(c * np.roll(a, i - n, axis) for i, c in enumerate(k / k.sum()))
        return a
    lean = blur(p[..., 0], 0.6)
    lean -= blur(lean, 3)
    spread = np.sqrt(blur(lean * lean, 6)) + 0.5
    v = np.clip(np.rint(128 + 64 * np.clip(2 * lean / spread, -1, 1)), 64, 192).astype(int)
    return [[c, c, c, 255] for c in v.ravel().tolist()]


def gc_tpl(d, gc=None, masks=frozenset(), texs=None, soft_t4=False, cap=None, transpose=True, bumps=frozenset()):
    """PS2 TPL bytes -> GameCube TPL (big-endian, CMPR entries; T4 data + T4 registry where eligible).
    gc: the GameCube TPL of the same slot (wrap modes by texture index); texs: already decoded textures (ps2room.py);
    soft_t4: soft-alpha textures above SOFT_MAX go T4 with alpha (16 levels, 4 bpp) and T4 on any path (T4_FX: effect
    packs). Small ones stay RGBA8: as T4 (core.dat 146 soft textures, -1.7 MB) r208's torch stands, flames and the aim
    laser were not drawn (2026-12-05, cause not found)"""
    sys.path.insert(0, HERE)
    import texconv
    from quant import dither, quantize
    texs = ps2_textures(d, transpose=transpose) if texs is None else texs
    n = len(texs)
    gcn = struct.unpack_from(">I", gc, 4)[0] if gc else 0
    def gcmask(k):
        """Whether the GC slot is already an indexed intensity/alpha texture (no GC TPL: ps2room.py, masks decide)."""
        if gc is None:
            return True
        if k >= gcn:
            return False
        desc = struct.unpack_from(">I", gc, 8)[0]
        th = struct.unpack_from(">I", gc, desc + 8 * k)[0]
        return th != 0 and struct.unpack_from(">I", gc, th + 4)[0] in (0, 1, 2, 3)
    a32 = lambda x: (x + 31) & ~31
    hdr = bytearray(a32(12 + 8 * n + 0x24 * n))
    data = bytearray()
    struct.pack_into(">III", hdr, 0, 0x0020AF30, n, 12)
    for i, (w, h, img, pal, idx) in enumerate(texs):
        ws = wt = 1
        halved = False
        if i < gcn:
            th = struct.unpack_from(">I", gc, struct.unpack_from(">I", gc, 8)[0] + 8 * i)[0]
            ws, wt = struct.unpack_from(">II", gc, th + 0x10)
        if cap is None:                                 # menus / HUD pass texconv.GE_MAX (as conv.tpl keeps them at 512)
            cap = DEFAULT_CAP[0]                        # conv.TEX_CAP: conv.tpl would resample the slot as CMPR
        if (w > cap or h > cap) and not (KEEP_STRIPS[0] and min(w, h) <= 8):
            nw, nh = w, h
            while nw > cap or nh > cap:
                nw, nh = max(1, nw // 2), max(1, nh // 2)
            img, w, h, pal, idx = texconv._resize_rgba(img, w, h, nw, nh), nw, nh, None, None
            halved = True
        if i in bumps and i not in masks:
            lean = bump_patches(img, w, h)
            if lean:
                img, pal, idx, halved = lean, None, None, False
                STATS["bumps"] = STATS.get("bumps", 0) + 1
        fmt = 14
        soft = sum(1 for q in img if 16 < q[3] < 240) > SOFT_SHARE * w * h
        t4shape = not (w & (w - 1) or h & (h - 1) or w < 32 or h < 8)
        # 2026-12-06: masks are one set per file, so a colour texture at a mask's index in another TPL became I8 too (alpha
        # = brightness): the village women drew see-through (em15 tpl 473 tex 1, chroma 7). PS2 masks are pure grey (chroma 0).
        # 2026-12-26: a grey picture with full alpha at another TPL's mask number is a picture (Leon's armor pl09 tpl 5 drew see-through);
        # only an even grey (glass, one opacity for all of it) is a mask without alpha
        grey = [q[0] for q in img] if i in masks and min(q[3] for q in img) == 255 else [0]
        if i in masks and i > 0 and texs[i - 1][:2] == texs[i][:2] and w % 8 == 0 and h % 4 == 0 and gcmask(i) and \
                max(grey) - min(grey) <= 16 and sum(max(q[:3]) - min(q[:3]) for q in img) < 0.5 * len(img):
            # an alpha_tex mask: GX I8 after its colour, so conv.tpl pairs them into one DXT3 (Leon's hair cards, 2026-11-20)
            # 2026-12-24: a real mask also carries the alpha the PS2 draws with (the same as its colour picture's). Its strands reach further
            # than the RGB, which left a hole in Leon's nape. Solid alpha: no such mask, or a cloth picture under another model's mask number (em10)
            own = [q[3] for q in img]
            cut = min(own) > 200
            lum = [(q[0] * 77 + q[1] * 150 + q[2] * 29) >> 8 for q in img] if cut else own
            STATS["pair_alpha"] = STATS.get("pair_alpha", 0) + (not cut)
            blob = bytes(lum[(by + y) * w + bx + x] for by in range(0, h, 4) for bx in range(0, w, 8) for y in range(4) for x in range(8))
            fmt = 1
        elif i + 1 in masks and i + 1 < n and texs[i + 1][:2] == texs[i][:2] and gcmask(i + 1):
            blob = texconv._cmpr_encode(img, w, h)   # a pair colour: real CMPR (conv.tpl reads it as the DXT3 source), no T4
        elif soft and w * h <= SOFT_MAX and w % 4 == 0 and h % 4 == 0:
            # 2026-12-05: soft alpha (light glows, torch flames, PS2 alpha in the colour texture): GX RGBA8 -> GE 8888.
            # CMPR keeps 1 bit of alpha: effect flames and glows (core.dat EFF) drew jagged / hard-edged
            fmt, blob = (PALETTED[0] and pal_block(img, w, h)) or (6, None)
            blob = blob or bytes(c for ty in range(0, h, 4) for tx in range(0, w, 4)
                         for half in ((3, 0), (1, 2)) for t in range(16)
                         for c in (img[(ty + (t >> 2)) * w + tx + (t & 3)][half[0]], img[(ty + (t >> 2)) * w + tx + (t & 3)][half[1]]))
            STATS["soft"] = STATS.get("soft", 0) + 1
        elif t4shape and KEEP_T8[0] and pal is None and len({tuple(q) for q in img}) > 16:
            import numpy as np
            p8, i8 = texconv.quant_rgba(np.array(img, np.uint8))
            blob = texconv._cmpr_encode(img, w, h)
            T8[blob] = (p8.tobytes(), bytes(texconv._swizzle(i8.tobytes(), w, h)))
        elif t4shape:
            if pal is None:
                if halved and not soft:
                    # 2026-12-23: 16 colours by relative brightness (square root), what the lights multiply, and the grain kept
                    pal, idx = quantize([[round((c * 255) ** 0.5) for c in p[:3]] + [p[3]] for p in img], 16)
                    pal = [[round(c * c / 255) for c in p[:3]] + [p[3]] for p in pal]
                    idx = dither(img, pal, idx, w)
                else:
                    pal, idx = (quantize_rgba if soft else quantize)([list(p) for p in img], 16)
            lin = bytes(idx[k] | idx[k + 1] << 4 for k in range(0, w * h, 2))
            t4blob = bytes(texconv._swizzle(lin, w // 2, h))
            # Keep the container valid GX CMPR even if the optional T4 registry
            # is disabled, resized away, or ambiguous across source textures.
            blob = texconv._cmpr_encode(img, w, h)
            entry = ([list(c) for c in pal], t4blob, w, h)
            old = T4.get(blob)
            # Registry keys are exact CMPR bytes; ambiguous palettes or dimensions
            # cannot be represented by the sidecar hash, so keep ordinary CMPR.
            if blob in T4_BAD or (old and old != entry):
                T4_BAD.add(blob)
                T4.pop(blob, None)
                blob = texconv._cmpr_encode(img, w, h)
            else:
                T4[blob] = entry
                if soft_t4:
                    T4_FX.add(blob)
            STATS["t4"] += 1
        else:
            blob = texconv._cmpr_encode(img, w, h)
        STATS["textures"] += 1
        th = 12 + 8 * n + 0x24 * i
        struct.pack_into(">II", hdr, 12 + 8 * i, th, 0)
        dofs = len(hdr) + len(data)
        struct.pack_into(">HHIIIIIIfBBBB", hdr, th, h, w, fmt, dofs, ws, wt, 1, 1, 0.0, 0, 0, 0, 0)
        data += blob + bytes(a32(len(blob)) - len(blob))
    return bytes(hdr + data)


# ------------------------------------------------------------------ files
def _bone_world(tab):
    """{parts_no: (parent, local offset)} -> {parts_no: model-space position} (heads hold offsets from the parent)"""
    out = {}
    def w(b, depth=0):
        if b not in out:
            par, c = tab[b]
            pw = w(par, depth + 1) if par in tab and par != b and depth < 128 else (0.0, 0.0, 0.0)
            out[b] = tuple(x + y for x, y in zip(pw, c))
        return out[b]
    for b in tab:
        w(b)
    return out


def rebind(m, gm, p):
    """PS2 skeletons differ from the GameCube one in places (pl00: hair and jacket cloth bones 64.. have other parents
    and positions). The GameCube heads and cloth tables (pl_cloth.cpp) stay, so every weight on a PS2 bone that does not
    match its GameCube bone moves to the GameCube bone whose segment (joint to child joint) is nearest the vertex
    (2026-11-20, Leon hair / jacket)."""
    if m.weight_palette_num <= 1:
        return m, 0
    ho = struct.unpack_from("<I", p, 4)[0]
    gt = {h.parts_no: (h.parent_no, tuple(h.center)) for h in gm.heads}
    pt = {}
    for k in range(len(gm.heads)):
        r = p[ho + 16 * k:ho + 16 * k + 16]
        pt.setdefault(r[0], (r[1], struct.unpack("<3f", r[4:16])))
    gw, pw = _bone_world(gt), _bone_world(pt)
    bad = {b for b in pt if b not in gt or pt[b][0] != gt[b][0] or max(abs(x - y) for x, y in zip(gw[b], pw[b])) > 0.5}
    if not bad:
        return m, 0
    gbad = {b for b in gt if b in bad}
    cand = gbad | {gt[b][0] for b in gbad if gt[b][0] in gt}
    segs = []
    for c in cand:
        kids = [k for k in gt if gt[k][0] == c and k != c]
        segs += [(c, gw[c], gw[k]) for k in kids] or [(c, gw[c], gw[c])]

    def near(v):
        best = None
        for c, a, b in segs:
            ab = [y - x for x, y in zip(a, b)]; av = [y - x for x, y in zip(a, v)]
            l2 = sum(t * t for t in ab)
            t = max(0.0, min(1.0, sum(x * y for x, y in zip(ab, av)) / l2)) if l2 else 0.0
            d = sum((a[i] + t * ab[i] - v[i]) ** 2 for i in range(3))
            if best is None or d < best[0]:
                best = (d, c)
        return best[1]

    s = 1.0 / (1 << m.shift)
    wts, vtx, moved = {}, [], 0
    for W in m.weights:
        wts.setdefault((tuple(W.ids), W.num, tuple(W.wht)), len(wts))
    for x, y, z, wi in m.vtx:
        W = m.weights[wi]
        if any(W.ids[j] in bad for j in range(W.num)):
            acc = {}
            for b, r in W.pairs():
                b = near((x * s, y * s, z * s)) if b in bad else b
                acc[b] = acc.get(b, 0.0) + r
            top = sorted(acc.items(), key=lambda kv: -kv[1])[:3]
            tot = sum(r for _, r in top)
            ids = tuple(b for b, _ in top) + (0,) * (3 - len(top))
            wht = tuple(int(round(100 * r / tot)) for _, r in top) + (0,) * (4 - len(top))
            wi = wts.setdefault((ids, len(top), wht), len(wts)); moved += 1
        vtx.append((x, y, z, wi))
    if len(wts) > 0xFF:
        raise ValueError("%d weight entries after the rebind (> 255)" % len(wts))
    weights = [None] * len(wts)
    for (ids, n, wht), i in wts.items():
        weights[i] = meshbin.Weight(ids, n, wht)
    m.vtx, m.weights, m.weight_palette_num = vtx, weights, len(weights)
    return m, moved


# GameCube entries kept per file (shortcut: hand-picked; upgrade when the PS2 hair can be drawn without blending).
# pl00: Leon's PS2 hair is one soft-masked shell made for blending (a solid dome under the PSP's alpha test); the GC hair
# TPL 3 and every BIN that uses it (2, 4, 5, 7, 8) stay GC (user, 2026-11-20: no GE blending for hair)
KEEP_GC = {"pl00": {2, 3, 4, 5, 7, 8}}
NAME = [""]


def swap_body(gc_body, ps2):
    """GameCube container body (big-endian) + PS2 .dat -> the body with PS2 models / textures, or None"""
    n, rel, ge = parse_body(gc_body, True)
    pn, _prel, pe = parse_body(ps2, False)
    # entries are indexed by number in game code: every GameCube BIN / TPL needs the same tag at the same PS2 index and
    # the same part / texture count (BIN-TPL pairs are code-defined, so all or nothing); other tags may differ (2026-11-20)
    for i, (tag, o) in enumerate(ge):
        if tag in ("BIN", "TPL") and o and (i >= pn or pe[i][0] != tag or not pe[i][1]):
            raise ValueError("entry %d %s has no PS2 counterpart (%d / %d entries)" % (i, tag, n, pn))
    new, masks, bumps = {}, set(), set()   # shortcut: one alpha_tex set per file, not per BIN-TPL pair; the same-size rule in gc_tpl guards it
    for i, (tag, o) in enumerate(pe):                 # alpha_tex ids of every PS2 model part: those textures become I8 masks
        if tag == "BIN" and o:
            try:
                bumps |= part_bumps(entry_bytes(ps2, pe, 0, i))
                masks |= {r[0][3] for r in ps2_parts(entry_bytes(ps2, pe, 0, i)) if r[0][3] != 255 and r[0][3] == r[0][1] + 1}   # gc_tpl pairs a mask with the colour right before it
            except Exception:
                pass
    keep = KEEP_GC.get(NAME[0], ())
    for i, (tag, o) in enumerate(ge):
        if tag not in ("BIN", "TPL") or not o or i in keep:
            continue
        g, p = entry_bytes(gc_body, ge, rel, i), entry_bytes(ps2, pe, 0, i)
        if tag == "BIN":
            try:
                gm = meshbin.parse(g)
            except Exception:
                continue                                     # not a model (BIN is a generic tag)
            m, moved = rebind(ps2_mesh(p, gm), gm, p)
            STATS["rebound"] = STATS.get("rebound", 0) + moved
            miss = {b for w in m.weights for b in w.ids[:w.num]} - {h.parts_no for h in gm.heads} if gm.weight_palette_num > 1 else set()
            if miss:                                          # weight ids are bone numbers (Head.parts_no); a shifted index pairs another skeleton
                raise ValueError("entry %d: PS2 bones %s not in the GameCube skeleton" % (i, sorted(miss)))
            new[i] = meshbin.serialise(m)
            STATS["models"] += 1
        else:
            new[i] = gc_tpl(p, g, masks, bumps=bumps)
    return build_body(gc_body, n, rel, ge, new) if new else None


def hakase(path, d):
    """conv.py hook: a .das / .drs (1 KB header + parts) with its container body rebuilt from the PS2 file of the same
    name; the other parts (sound nests) are copied. Returns d unchanged when there is no PS2 file or it does not fit."""
    # Payload mappings are only needed while conv.py converts this container's
    # TPLs. Clearing here bounds memory across full --ps2 disc runs.
    T4.clear(); T4_BAD.clear(); T4_FX.clear()
    name = os.path.splitext(os.path.basename(path))[0] + ".dat"
    NAME[0] = name[:-4]
    ps2 = afs().get(name)
    if ps2 is None:
        return d
    recs, o = [], 0x20
    while o + 32 <= 0x400:
        t, size, _x, ofs = struct.unpack_from(">4I", d, o)
        recs.append((o, t, size, ofs))
        o += 32
        if t == 0xFFFFFFFF:
            break
    out = bytearray(d[:0x400])
    try:
        done = False
        for ro, t, size, ofs in recs:
            if t == 0xFFFFFFFF:
                break
            blob = bytes(d[ofs:ofs + size]) if size else b""
            if t == 0 and size >= 0x20 and not done and struct.unpack_from(">I", d, ofs + 8)[0] == 0:
                nb = swap_body(blob, ps2)
                if nb is not None:
                    blob, done = nb, True
            out += bytes(-len(out) & 31)
            if size:
                struct.pack_into(">I", out, ro + 4, len(blob))
                struct.pack_into(">I", out, ro + 12, len(out))
                out += blob
    except Exception as ex:
        STATS["kept"] += 1
        LOG.append("%s: kept GameCube data (%s)" % (path, ex))
        print("ps2swap: %s: kept GameCube data (%s)" % (path, ex))
        return d
    if not done:
        return d
    STATS["files"] += 1
    return out


def main():
    sys.path.insert(0, HERE)
    import conv, rooms
    names = sys.argv[2:] or ["pl00", "em10", "wep00"]
    disc = conv.Disc(rooms.DISC1)
    for nm in names:
        path = next((f for f in sorted(disc.files) if f.startswith("em/") and os.path.basename(f).split(".")[0] == nm), None)
        ps2 = afs().get(nm + ".dat")
        if not path or ps2 is None:
            print(nm, "missing", path, ps2 is not None); continue
        d = bytes(disc.file(path))
        o, body = 0x20, None
        while o < 0x400:
            t, size, _x, ofs = struct.unpack_from(">4I", d, o); o += 32
            if t == 0 and size >= 0x20:
                body = d[ofs:ofs + size]; break
        n, rel, ge = parse_body(body, True)
        _pn, _r, pe = parse_body(ps2, False)
        tot = [0, 0]
        for i, (tag, of) in enumerate(ge):
            if tag != "BIN" or not of:
                continue
            try:
                gm = meshbin.parse(entry_bytes(body, ge, rel, i))
            except Exception:
                continue
            try:
                pm = ps2_mesh(entry_bytes(ps2, pe, 0, i), gm)
                rt = meshbin.parse(meshbin.serialise(pm))
                tot[0] += rt.n_triangles(); tot[1] += gm.n_triangles()
                print("%s[%d] PS2 %d tris %d verts %d weights | GC %d tris %d verts %d weights%s" % (
                    path, i, rt.n_triangles(), len(rt.vtx), len(rt.weights), gm.n_triangles(), len(gm.vtx), len(gm.weights),
                    " (shapes dropped)" if gm.shapes else ""))
            except Exception as ex:
                print("%s[%d] FAILED %s" % (path, i, ex))
        print("%s: PS2 %d / GC %d triangles" % (path, tot[0], tot[1]))


if __name__ == "__main__":
    if len(sys.argv) > 1 and sys.argv[1] == "check":
        main()
    else:
        print(__doc__)
