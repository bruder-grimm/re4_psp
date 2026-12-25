#!/usr/bin/env python3
"""Offline RE4 asset converter: GameCube disc files -> PSP layout (little-endian data, GE sidecars, GE textures).
No part of it runs on the PSP."""
import argparse
import json
import array
import fnmatch
import functools
import os
import bisect
import re
import struct
import sys

import dataver
import gemodel
import texconv

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))


# ------------------------------------------------------------------ disc
class Disc:
    def __init__(self, path):
        if os.environ.get("RE4_NO_GC") == "1":   # PS2-only build check (maintainer 2026-12-17: no GameCube assets)
            raise RuntimeError("RE4_NO_GC=1: GameCube disc image opened: %s" % path)
        self.f = open(path, "rb")
        hdr = self.read(0, 0x440)
        self.id = hdr[:6].decode("latin-1")
        fst_off, fst_size = struct.unpack(">II", hdr[0x424:0x42C])
        fst = self.read(fst_off, fst_size)
        n = struct.unpack(">I", fst[8:12])[0]
        strt = n * 12
        self.files = {}

        def name(o):
            e = fst.index(b"\0", strt + o)
            return fst[strt + o:e].decode("latin-1")

        def walk(i, end, prefix):
            while i < end:
                w0, a, b = struct.unpack(">III", fst[i * 12:i * 12 + 12])
                nm = name(w0 & 0xFFFFFF)
                if w0 >> 24:
                    walk(i + 1, b, prefix + nm + "/")
                    i = b
                else:
                    self.files[(prefix + nm).lower()] = (a, b)
                    i += 1
        walk(1, n, "")

    def read(self, off, size):
        self.f.seek(off)
        return self.f.read(size)

    def file(self, path):
        a, b = self.files[path]
        return bytearray(self.read(a, b))


# ------------------------------------------------------------------ swaps (in place)
def _swap(d, o, n, code):
    if n <= 0:
        return
    a = array.array(code, bytes(d[o:o + n * a_size(code)]))
    a.byteswap()
    d[o:o + len(a) * a.itemsize] = a.tobytes()


def a_size(code):
    return array.array(code).itemsize


E, O = ">", "<"     # source / converted byte order of the entry converters; ps2body.py flips them (PS2 LE -> GC BE)


def sw32(d, o, n=1):
    _swap(d, o, n, "I")


def sw16(d, o, n=1):
    _swap(d, o, n, "H")


def be32(d, o):
    return struct.unpack_from(E + "I", d, o)[0]


def be16(d, o):
    return struct.unpack_from(E + "H", d, o)[0]


# ------------------------------------------------------------------ formats
def ps2_t8(gx0):
    """(palette, T8 texels) of a PS2 256-colour picture (ps2swap.KEEP_T8) by its CMPR bytes, or None"""
    import ps2swap
    return ps2swap.T8.get(bytes(gx0))


def ps2_t4(gx0):
    """--ps2: (palette, T4 texels) registered for a valid CMPR slot, else None."""
    if not (PS2_SWAP[0] or PS2_T4[0]):
        return None
    import ps2swap
    r = ps2swap.T4.get(gx0)
    ps2swap.STATS["t4_used"] = ps2swap.STATS.get("t4_used", 0) + (r is not None)
    return r


def ps2_fx(gx0):
    """--ps2: an effect-pack texture with a T4 entry (ps2swap.T4_FX): T4 on any path. 2026-12-05: etc/core.das is not a
    3D path (cap 512, no T4), so its glows / flames stayed DXT1 with 1-bit alpha: hard discs around the torches."""
    import ps2swap
    return (PS2_SWAP[0] or PS2_T4[0]) and gx0 in ps2swap.T4_FX


def tpl(d, base=0, fit=True):
    """include/tpl.h: TEXPalette {version, count, descriptor offset}, descriptors {texture header, CLUT header}
    (offsets from the palette), TEXHeader (u16 h, w; u32 format, data, wrapS, wrapT, minFilter, magFilter;
    f32 LODBias; u8 x4), CLUTHeader (u16 entries; u8 unpacked, pad; u32 format, data). Texels / CLUT data stay."""

    count, desc = be32(d, base + 4), be32(d, base + 8)
    if count > 4096 or desc >= len(d):
        raise ValueError("not a TPL at %#x (count %d, descriptors %#x)" % (base, count, desc))
    heads, cluts = set(), set()
    for i in range(count):
        th, ch = be32(d, base + desc + 8 * i), be32(d, base + desc + 8 * i + 4)
        if th:
            heads.add(th)
        if ch:
            cluts.add(ch)
    # textures over 512 (the codec backdrop is 640 x 360): the GE samples 512 x 512 at most, so level 0 is resampled
    # to fit, in its own GX format, and the header gets the new size (texconv.fit512). One level only.
    # TEX_CAP (2026-11-12, GE texture fetch is a frame limit on the PSP): mipmapped textures drop their top levels
    # until both sides fit; single-level ones are resampled like the 512 case
    fitted = {}
    cap = TEX_CAP if fit and CUR_PATH.split("/")[0] in ("em", "st1", "st2", "st3", "st4", "st5") else texconv.GE_MAX   # 3D only; menus / HUD keep 512
    if cap == TEX_CAP and CUR_PATH.startswith("em/pl"):
        cap = max(cap, PL_CAP)
    if cap == TEX_CAP and CUR_PATH.startswith("st"):
        cap = max(cap, ROOM_CAP)
    # half size (user 2026-11-20): every enemy texture, and the ground (rooms' colour + mask pairs, both halves)
    def data14(th):
        """the bytes of a CMPR texture's level 0, b"" for other formats"""
        h, w, fmt, data = be16(d, base + th), be16(d, base + th + 2), be32(d, base + th + 4), be32(d, base + th + 8)
        return bytes(d[base + data:base + data + texconv.level_size(w, h, fmt)]) if fmt == 14 and data else b""
    half, top = set(), CUR_PATH.split("/")[0]
    order0 = [be32(d, base + desc + 8 * i) for i in range(count)]
    for i, th in enumerate(order0):
        if not (fit and th):
            continue
        if top == "em":
            # not the player and partner models (plNN): PL_CAP. Until 2026-12-22 they were halved here too, through DXT1:
            # Leon's jacket 128 x 128, blotchy, without the leather grain
            # nor effect and 2D pictures (ps2swap.T4_FX): halving also lost their soft alpha: the rifle scope's mask came out as
            # steps, 2026-12-24
            if not CUR_PATH.split("/")[-1].startswith("pl") and not (data14(th) and ps2_fx(data14(th))):
                half.add(th)
        elif top.startswith("st") and i + 1 < count and order0[i + 1]:
            a, b = base + th, base + order0[i + 1]
            if be32(d, a + 4) == 14 and be32(d, b + 4) in (0, 1) and d[a:a + 4] == d[b:b + 4]:
                half |= {th, order0[i + 1]}
    for th in sorted(heads):
        o = base + th
        h, w, fmt, data = be16(d, o), be16(d, o + 2), be32(d, o + 4), be32(d, o + 8)
        cw, ch = (max(8, w // 2), max(8, h // 2)) if th in half else (cap, cap)
        if not (fit and TEXELS and (w > cw or h > ch) and data and fmt in texconv.TILE):
            continue
        k, lv = 0, d[o + 0x22]
        while k < lv and ((w >> k) > cw or (h >> k) > ch):
            k += 1
        if k and (w >> k) <= texconv.GE_MAX and (h >> k) <= texconv.GE_MAX:   # drop k mip levels: header only
            skip = sum(texconv.level_size(w >> i, h >> i, fmt) for i in range(k))
            struct.pack_into(">HHII", d, o, h >> k, w >> k, fmt, data + skip)
            d[o + 0x21] = max(0, d[o + 0x21] - k)
            d[o + 0x22] = lv - k
            continue
        if data not in fitted:
            size0 = texconv.level_size(w, h, fmt)
            r = texconv.fit512(bytes(d[base + data:base + data + size0]), w, h, fmt, (cw, ch)) if base + data + size0 <= len(d) else None
            if r is None:
                print("conv: texture %dx%d fmt %d over 512 not resampled" % (w, h, fmt))
                continue
            nw, nh, gx = r
            d[base + data:base + data + size0] = gx + bytes(size0 - len(gx))
            fitted[data] = (nw, nh)
            if th not in half: print("conv: texture %dx%d fmt %d resampled to %dx%d" % (w, h, fmt, nw, nh))
        nw, nh = fitted[data]
        struct.pack_into(">HH", d, o, nh, nw)
        d[o + 0x21] = d[o + 0x22] = 0        # min / max LOD: level 0 only
    # colour + mask pairs (a CMPR texture followed by an I4 / I8 one of its size, e.g. the terrain's darkening layers:
    # TEV colour from the first, alpha from the second): the GE samples one texture, so a DXT3 copy of both goes into
    # the sidecar (gemodel.texture_pair). The mask's GX texels are kept before the in-place conversion.
    order = [be32(d, base + desc + 8 * i) for i in range(count)]
    hinfo = {}
    for th in heads:
        o = base + th
        hinfo[th] = (be16(d, o + 2), be16(d, o), be32(d, o + 4), be32(d, o + 8))
    pairs, masks, cols = [], {}, {}
    for i in range(count - 1):
        a, b = order[i], order[i + 1]
        if a in hinfo and b in hinfo:
            wa, ha, fa, da = hinfo[a]
            wb, hb, fb, db = hinfo[b]
            if fa == 14 and fb in (0, 1) and (wa, ha) == (wb, hb) and da and db:
                pairs.append((a, b))
                masks[b] = bytes(d[base + db:base + db + texconv.level_size(wb, hb, fb)])
                cols[a] = bytes(d[base + da:base + da + texconv.level_size(wa, ha, 14)])
    mipcap = cap != texconv.GE_MAX
    # codec portraits (2026-12-22): 256-texel faces drawn ~60 pixels wide as DXT1 without mip levels: black, greenish eyes and
    # lips. The PS2's own 16 colours as T4 with t4_mips; textures without a PS2 palette stay DXT1
    # (and the codec's own screen: DXT1's 5-6 bits a channel drew the dark backdrop as rings)
    face = CUR_PATH.startswith(("ss/cmn/ss_oc", "ss/eng/ss_term"))
    # T4 only for data blocks whose every header is a single-level CMPR of one size and none is a pair colour (a shared
    # block converted under one header would be read as DXT1 / DXT3 source by another)
    pairs_col = {a for a, _b in pairs}
    t4_bad, t4_dim = set(), {}
    for th in heads:
        o = base + th
        h, w, fmt, data = be16(d, o), be16(d, o + 2), be32(d, o + 4), be32(d, o + 8)
        if fmt != 14 or (d[o + 0x22] != 0 and not T4_GCMIP) or th in pairs_col or t4_dim.setdefault(data, (w, h)) != (w, h):
            t4_bad.add(data)
    t4_done = {}                             # data offset -> sidecar key (texels + palette)
    for th in heads:                         # texels -> GE layout (texconv.py), each data block once
        o = base + th
        h, w, fmt, data = be16(d, o), be16(d, o + 2), be32(d, o + 4), be32(d, o + 8)
        if TEXELS and data and base + data < len(d) and once(d, base + data):
            size0 = texconv.level_size(w, h, fmt) if fmt in texconv.TILE else 0
            gx0 = bytes(d[base + data:base + data + size0])
            nconv = texconv.texture(d, base + data, w, h, fmt, min(d[o + 0x22] + 1, 11), len(d))
            if not nconv and size0 and len(gx0) == size0:
                gemodel.texture(gx0, w, h, fmt)   # level 0 stays GX here: a padded GE copy in the sidecar
            elif nconv and fmt == 14 and data not in t4_bad and ps2_t8(gx0):
                t4_done[data] = gemodel.texture_t8(*ps2_t8(gx0), w, h)   # the texels here stay DXT1, for when the sidecar has no room
            elif nconv and fmt == 14 and (d[o + 0x22] == 0 or T4_GCMIP) and (mipcap or ps2_fx(gx0) or face and ps2_t4(gx0)) and len(gx0) == size0 and data not in t4_bad:
                # single-level 3D CMPR -> swizzled T4 in place (same size), its palette in the sidecar; the glue binds
                # T4 when it finds the palette. TEX_MIPS=1: the old DXT1 mip levels.
                r = (ps2_t4(gx0) if TEX_T4 else None) or (texconv.cmpr_t4(gx0, w, h) if TEX_T4 else None)
                if r and len(r[1]) == size0:
                    d[base + data:base + data + size0] = r[1]
                    t4_done[data] = gemodel.texture_clut(r[1], w, h, r[0], *(texconv.t4_mips([tuple(c) for c in r[0]], r[1], w, h) if T4_MIPS else (0, b"")))
                elif TEX_MIPS:
                    nmip, mips = texconv.cmpr_mips(gx0, w, h)
                    if nmip:
                        gemodel.texture_mips(bytes(d[base + data:base + data + size0]), w, h, nmip, mips)
    for th in heads:                         # T4_GCMIP: the GX mip levels stay unused (T4 levels come from t4_mips)
        if be32(d, base + th + 8) in t4_done:
            d[base + th + 0x21] = d[base + th + 0x22] = 0
    for a, b in pairs:
        wa, ha, fa, da = hinfo[a]
        wb, hb, fb, db = hinfo[b]
        col = bytes(d[base + da:base + da + texconv.level_size(wa, ha, 14)])
        msk = bytes(d[base + db:base + db + texconv.level_size(wb, hb, fb)])
        if len(masks[b]) == len(msk) and len(col) == texconv.level_size(wa, ha, 14):
            alpha = texconv.gx_intensity(masks[b], wb, hb, fb)
            r8 = texconv.pair_t8(cols[a], alpha, wa, ha) if PAIR_T8 else None
            if r8:
                gemodel.texture_pair_t8(col, msk, *r8, wa, ha)
            else:
                nmip, mips = texconv.pair_mips(cols[a], alpha, wa, ha)
                gemodel.texture_pair(col, msk, texconv.dxt3(col, alpha, wa, ha), wa, ha, nmip, mips)
    clut_fmt = {}
    for ch in cluts:
        o = base + ch
        n, fmt, data = be16(d, o), be32(d, o + 4), be32(d, o + 8)
        if TEXELS and fmt <= 2 and data and base + data + 2 * n <= len(d):
            if once(d, base + data):
                CLUT_DONE[(id(d), base + data)] = texconv.clut(d, base + data, n, fmt)
            clut_fmt[ch] = CLUT_DONE.get((id(d), base + data), fmt)
    sw32(d, base, 3)
    sw32(d, base + desc, 2 * count)
    for th in heads:
        o = base + th
        sw16(d, o, 2)
        sw32(d, o + 4, 7)                    # format, data, wrapS, wrapT, minFilter, magFilter, LODBias
    for ch in cluts:
        o = base + ch
        sw16(d, o)
        sw32(d, o + 4, 2)                    # format, data
        if ch in clut_fmt:
            struct.pack_into("<I", d, o + 4, clut_fmt[ch])
    tex_stamp(d, base, heads, t4_done)
    return d


TEX_STAMP = 0x58455447                       # 'GTEX' (port/glue/gx/texture_binding.inl TEX_STAMP)
GE_PSM = {0: 4, 1: 5, 2: 5, 3: 2, 4: 0, 5: 2, 6: 3, 8: 4, 9: 5, 14: 8}   # GX format -> GE psm (gx/texture_binding.inl gx_tile)


def tex_stamp(d, base, heads, keys={}):
    """2026-11-26: each image header's minFilter / magFilter / LODBias words (unused on the PSP) carry TEX_STAMP, the FNV-1a of
    the converted level-0 block (the sidecar k1 of its T4 palette, mips, side copy or pair: no texel hashing at run time) and the
    level-0 GE descriptor psm | swizzled << 4 | native << 5 | pw / 4 << 6 | ph / 4 << 18 (the glue's tex_native rule)."""
    for th in heads:
        o = base + th
        h, w = struct.unpack_from("<HH", d, o)
        fmt, data = struct.unpack_from("<II", d, o + 4)
        if fmt not in texconv.TILE or not data or base + data >= len(d):
            continue
        tw, tth, bpp = texconv.TILE[fmt]
        pw, ph = (w + tw - 1) // tw * tw, (h + tth - 1) // tth * tth
        size0 = pw * ph * bpp // 8
        if base + data + size0 > len(d):
            continue
        native = fmt == 14 or pw * bpp // 8 % 16 == 0
        swz = fmt != 14 and ph % 8 == 0
        desc = GE_PSM[fmt] | int(swz) << 4 | int(native) << 5 | (pw // 4) << 6 | (ph // 4) << 18
        struct.pack_into("<III", d, o + 0x14, TEX_STAMP, keys.get(data) or gemodel.fnv(bytes(d[base + data:base + data + size0])), desc)
        gemodel.STATS["tex_stamped"] = gemodel.STATS.get("tex_stamped", 0) + 1


def fnt_split(d, base):
    """The font sheets are 1024 texels wide; the GE takes 512 at most. A sheet whose doubled height still fits
    (h <= 256, single level, C4 / C8) is laid out again as 512 x 2h: the right half goes under the left half, by
    whole GX tiles, and the header says 512 x 2h (game/mes.cpp patches map the glyph cells: prep.py)."""
    count, desc = be32(d, base + 4), be32(d, base + 8)
    for i in range(count):
        th = be32(d, base + desc + 8 * i)
        if not th:
            continue
        o = base + th
        h, w, fmt, data = be16(d, o), be16(d, o + 2), be32(d, o + 4), be32(d, o + 8)
        if w != 1024 or fmt not in (8, 9) or 2 * h > 512 or d[o + 0x22] != 0:
            continue
        tw, tth, bpp = texconv.TILE[fmt]
        if h % tth:
            continue
        tb = tw * tth * bpp // 8                      # bytes per GX tile
        nx, rows = w // tw, h // tth
        src = bytes(d[base + data:base + data + nx * rows * tb])
        out = bytearray()
        for half in (0, 1):
            for r in range(rows):
                a = (r * nx + half * nx // 2) * tb
                out += src[a:a + nx // 2 * tb]
        d[base + data:base + data + len(out)] = out
        struct.pack_into(">HH", d, o, 2 * h, 512)


def fnt(d):
    """Font/*.fnt (game/mes.cpp setupFont): u32 offset of a TPL, u32 offset of the glyph width table (bytes)."""
    t = be32(d, 0)
    sw32(d, 0, 2)
    fnt_split(d, t)
    tpl(d, t, fit=False)                   # glyph cells follow the sheet size (mes.cpp): never resampled
    return d


# ------------------------------------------------------------------ once per file
CUR_FILE = [""]         # the disc path being converted (SLOT_CONV)
CUR_PATH = ""
PL_CAP = 256    # em/pl* (Leon, Ashley): +49 KB for Leon (user, 2026-12-19)
ROOM_CAP = 256  # st?/*: the PS2's size; 128 made near walls blurry. PSP 2026-12-24, r103 r31c r30c: GE +0..0.5 ms, up to 0.18 MB less free
TEX_CAP = int(os.environ.get("TEX_CAP", "128"))   # largest texture side after conversion (see tpl)
T4_MIPS = os.environ.get("T4_MIPS", "1") == "1"   # T4 mip levels (texconv.t4_mips; r103 plank moire, 2026-11-20)
TEX_MIPS = os.environ.get("TEX_MIPS", "0") == "1"   # offline DXT1 mip levels for single-level 3D CMPR textures (sidecar; no gain, 2026-11-13)
TEX_T4 = os.environ.get("TEX_T4", "1") == "1"   # single-level 3D CMPR -> swizzled T4 + sidecar palette (2026-11-13)
T4_GCMIP = os.environ.get("T4_GCMIP", "1") == "1"   # kept (device r100 GE tail 62 -> 37 ms, 2026-11-28): mipmapped 3D CMPR -> T4 too, level 0 + t4_mips (r100: 54 % of textured verts were DXT1, 2026-11-28)
PAIR_T8 = os.environ.get("PAIR_T8", "1") == "1"   # colour + mask pairs as T8 + 8888 CLUT instead of DXT3 (2026-11-28, CLUT everywhere; device r100 -0.6 ms, kept)
TEXELS = True          # texture data -> PSP GE layout (texconv.py; gx.c samples it as is)
CLUT_DONE = {}         # (buffer, offset) -> converted CLUT format (CLUTs shared by several headers)
SKIPPED = []           # entries left as they are (unknown layout), reported per file
DONE = set()             # absolute offsets of the current file already converted (data reached from two places)
# 2026-11-27 --strip: the GC vertex / normal / texcoord arrays and display list bodies of models the PSP draws only from
# the sidecar are cut out of the file (strip_model). The containers' offset and size words are registered while they are
# converted (FIELDS) and fixed after the cut (apply_cuts). Only bins reached through registered containers are cut.
STRIP = [False]
ALLOW_STRIP = [False]    # set around model_bin calls whose every enclosing offset is registered (body BIN entries, SMD)
CUTS = []                # (start, end) byte ranges of the file buffer to remove (multiples of 32)
FIELDS = []              # [field, origin]: a LE u32 at field holding a distance from origin
RAWTAG = []              # room(): (tag offset, data offset, raw size) of the "RAW\t<size>\n" tag
STRIPPED = []            # (base, ndl, bbox 12 bytes): checked after the cut
STRIP_STATS = {"models": 0, "bytes": 0}


def field(f, origin):
    FIELDS.append([f, origin])


def strip_model(d, base, size):
    """A converted (LE) model bin: positions -> 2 vertices (bbox min, max: getBoundingBox reads only these), normals
    and texcoords -> the same stub, nNrm 0, every display list body cut to its first 32 bytes (the GEID stamp)."""
    u32 = lambda o: struct.unpack_from("<I", d, base + o)[0]
    ver = u32(0x3C)
    offs = {o: u32(o) for o in (0x00, 0x0C, 0x10, 0x14, 0x1C, 0x2C, 0x30, 0x34) + ((0x40, 0x44) if ver == MODEL_V_NEW else ())}
    secs = sorted(v for v in offs.values() if v) + [size]
    nxt = lambda o: min(x for x in secs if x > o)
    vtx, nrm, ptex, pparts = offs[0x30], offs[0x34], offs[0x10], offs[0x1C]
    nvtx, nnrm = struct.unpack_from("<HH", d, base + 0x38)
    ndl, shift = struct.unpack_from("<H", d, base + 0x1A)[0], d[base + 0x28]
    if not vtx or nvtx < 2 or vtx + 8 * nvtx > size:
        return
    pos = [struct.unpack_from("<3h", d, base + vtx + 8 * i) for i in range(nvtx)]
    bbox = struct.pack("<3hh3hh", *(min(p[k] for p in pos) for k in range(3)), 0, *(max(p[k] for p in pos) for k in range(3)), 0)
    cuts = []
    def cut(a, e):                               # [a, e) relative to base, rounded down to whole 32-byte runs
        n = (e - a) // 32 * 32
        if n > 0:
            cuts.append((base + a, base + a + n))
    p = pparts
    for _ in range(ndl):
        n = struct.unpack_from("<I", d, base + p + 0x18)[0]
        if n % 32 or p + 0x20 + n > size:
            return                               # not the layout the walk expects: keep the model whole
        if n > 32:
            cut(p + 0x40, p + 0x20 + n)
            struct.pack_into("<I", d, base + p + 0x18, 32)
        p += 0x20 + n
    d[base + vtx:base + vtx + 16] = bbox
    cut(vtx + 16, vtx + 8 * nvtx)
    if nrm and nrm != vtx:
        cut(nrm, nrm + nnrm * (4 if u32(0x20) & 0x20000000 else 8))
    if ptex and ptex != vtx:
        cut(ptex, nxt(ptex))
    struct.pack_into("<I", d, base + 0x10, vtx)
    struct.pack_into("<I", d, base + 0x34, vtx)
    struct.pack_into("<HH", d, base + 0x38, 2, 0)
    for o, v in offs.items():
        if v:
            field(base + o, base)
    CUTS.extend(cuts)
    STRIPPED.append((base, ndl, bbox))
    STRIP_STATS["models"] += 1
    STRIP_STATS["bytes"] += sum(e - a for a, e in cuts)


def apply_cuts(d):
    """Remove CUTS from d, fix FIELDS and RAWTAG, check the stripped models; returns the new buffer."""
    cuts = sorted(set(CUTS))
    for (a0, e0), (a1, e1) in zip(cuts, cuts[1:]):
        assert e0 <= a1, "overlapping cuts %#x-%#x %#x-%#x" % (a0, e0, a1, e1)
    starts = [a for a, _ in cuts]
    acc = [0]
    for a, e in cuts:
        acc.append(acc[-1] + e - a)
    def new(x):
        i = bisect.bisect_right(starts, x) - 1  # the last cut starting at or before x
        if i < 0:
            return x
        a, e = cuts[i]
        if x == a:
            return x - acc[i]
        if x < e:
            raise ValueError("address %#x inside cut %#x-%#x" % (x, a, e))
        return x - acc[i + 1]
    vals = []
    for f, o in FIELDS:
        v = struct.unpack_from("<I", d, f)[0]
        vals.append((new(f), new(o + v) - new(o)))
    tags = [(new(t), new(o + n) - new(o)) for t, o, n in RAWTAG]
    out = bytearray()
    prev = 0
    for a, e in cuts:
        out += d[prev:a]
        prev = e
    out += d[prev:]
    for f, v in vals:
        struct.pack_into("<I", out, f, v)
    for t, n in tags:
        tag = b"RAW\t%x\n" % n
        out[t:t + 0x20] = tag + bytes(0x20 - len(tag))
    for base, ndl, bbox in STRIPPED:            # self-check: the stub box and every stamp where the game finds them
        b = new(base)
        u32 = lambda o: struct.unpack_from("<I", out, b + o)[0]
        assert out[b + u32(0x30):b + u32(0x30) + 16] == bbox and struct.unpack_from("<H", out, b + 0x38)[0] == 2
        p = u32(0x1C)
        for _ in range(ndl):
            assert u32(p + 0x18) == 32 and u32(p + 0x20) == gemodel.STAMP, "stripped model %#x: part %#x" % (base, p)
            p += 0x40
    return out



def once(d, base):
    key = (id(d), base)
    if key in DONE:
        return False
    DONE.add(key)
    return True


# ------------------------------------------------------------------ containers (game/dvd.cpp, tools/drs.py)
TRANS_NONE, TRANS_EOF, TRANS_NEST = 0xFFFFFFFE, 0xFFFFFFFF, 4
ENTRY = {}                                   # entry tag -> converter(d, base, size); filled below
NEUTRAL = set()                              # tags whose data reads the same in either byte order (kept as is)
TAGS = {}                                    # tag -> entries seen (--tags)
KEEP_SND = [False]                           # --snd: nested sound pairs are kept (keep_nests); default: cut
PS2_SWAP = [False]                           # --ps2: ps2swap.hakase rebuilds .das / .drs bodies from the PS2 files
PS2_T4 = [False]                             # image "ps2" (ps2body): the ps2swap T4 registry is live too (2026-12-05: it was
                                             # read only under --ps2, so PS2 textures went T4 from DXT1 with 1-bit alpha)
NEST_HOOK = [None]                           # --snd: fn(buf, nest_ofs, slot) -> bool, sndconv.nest_in_place


def body(d, base, size):
    """Container body: u32 count, rel_offset, 0, 0; u32 ofs[count]; char tag[count][4]. Entries run to the next
    offset (or rel_offset / the body end); each known tag is converted in place."""
    n, rel = be32(d, base), be32(d, base + 4)
    if not 1 <= n <= 0x1000 or be32(d, base + 8) or be32(d, base + 12):
        raise ValueError("not a container body at %#x" % base)
    ofs = [be32(d, base + 16 + 4 * i) for i in range(n)]
    tags = [bytes(d[base + 16 + 4 * n + 4 * i:base + 20 + 4 * n + 4 * i]).rstrip(b"\0").decode("latin-1")
            for i in range(n)]
    end = rel or size
    for i in range(n):
        e = min((o for o in ofs if o > ofs[i]), default=end)
        fn = SLOT_CONV.get((CUR_FILE[0], i)) or ENTRY.get(tags[i])
        TAGS[tags[i]] = TAGS.get(tags[i], 0) + 1
        if ofs[i]:
            field(base + 16 + 4 * i, base)
        if fn and ofs[i] and e > ofs[i] and once(d, base + ofs[i]):   # entries can share data: convert once
            ALLOW_STRIP[0] = fn is model_bin
            try:
                fn(d, base + ofs[i], e - ofs[i])
            except ValueError as ex:             # checked before any byte is swapped: report, blank the tag
                ALLOW_STRIP[0] = False
                SKIPPED.append("%s@%#x (%s)" % (tags[i], base + ofs[i], ex))
                d[base + 16 + 4 * n + 4 * i:base + 20 + 4 * n + 4 * i] = bytes(4)
        elif not fn and tags[i] and tags[i] not in NEUTRAL and (CUR_FILE[0], i) not in SLOT_CONV:
            # no converter yet: blank the tag, GetDataExt then reports the entry missing (the loaders skip it)
            # instead of the game parsing big-endian data. Entries read by slot number are not affected.
            d[base + 16 + 4 * n + 4 * i:base + 20 + 4 * n + 4 * i] = bytes(4)
    ALLOW_STRIP[0] = False
    if rel:
        field(base + 4, base)
    if rel and rel + 0x40 <= size and once(d, base + rel):
        module_header(d, base + rel)
    sw32(d, base, 2)
    sw32(d, base + 16, n)
    return d


def module_header(d, o):
    """The REL module after a container's entries (player, weapon, enemy and room code): the game reads its header
    (bssSize before DLL_Link; port/src/psp/rel.cpp the id). Only the header is swapped: the code is linked natively."""
    ver = be32(d, o + 0x1C)
    sw32(d, o, 12)                           # info (id .. version), bssSize, relOffset, impOffset, impSize
    sw32(d, o + 0x34, 3)                     # prolog, epilog, unresolved (the four u8 section numbers stay)
    if ver >= 2:
        sw32(d, o + 0x40, 2)                 # align, bssAlign
    if ver >= 3:
        sw32(d, o + 0x48)                    # fixSize


def hakase_records(d, keep=None):
    """Swap the 1 KB part header's records (sound parts -> TRANS_NONE); returns [(type, size, ofs)] (pre-swap).
    keep: header slots of nested sound banks that stay (--snd); None = every sound part is cut (default)."""
    o = 0x20
    parts = []
    while True:
        t = be32(d, o)
        if t == TRANS_NEST and keep is not None and (o - 0x20) // 32 in keep:
            pass
        elif t in (TRANS_NEST, 1, 2):        # nested sound bank, sound block, sound PCM: sound is cut
            struct.pack_into(">I", d, o, TRANS_NONE)
            t = TRANS_NONE
        parts.append((t, be32(d, o + 4), be32(d, o + 12)))
        if t not in (TRANS_NONE, TRANS_EOF) and be32(d, o + 12):
            field(o + 12, 0)
            field(o + 4, be32(d, o + 12))
        sw32(d, o, 8)
        o += 32
        if t == TRANS_EOF or o >= 0x400:
            break
    return parts


def keep_nests(d):
    """--snd: NEST_HOOK converts each nest of the header in place (reads before the header swap). Returns the slots kept."""
    keep = set()
    o = 0x20
    while o + 32 <= 0x400 and be32(d, o) != TRANS_EOF:
        if be32(d, o) == TRANS_NEST and NEST_HOOK[0](d, be32(d, o + 12), (o - 0x20) // 32):
            keep.add((o - 0x20) // 32)
        o += 32
    return keep


def append_nests(d, out):
    """--snd, room files: the nests of the source (after the yz2 body) are copied to the end of out; the big-endian
    header offsets of the nest records point there. Inner offsets stay relative to each nest."""
    o = 0x20
    while o + 32 <= 0x400 and be32(out, o) != TRANS_EOF:
        if be32(out, o) == TRANS_NEST:
            src, size = be32(out, o + 12), be32(out, o + 4)
            new = len(out)
            out += d[src:src + size]
            out += bytes(-len(out) & 0x1F)
            struct.pack_into(">I", out, o + 12, new)
        o += 32


def hakase(d):
    """1 KB part header (DvdHeader records of 8 u32 from 0x20 to type -1) + parts. Type 0 parts holding a container
    body are converted; the nested sound bank (TRANS_NEST) becomes TRANS_NONE (sound is cut on the PSP)."""
    if PS2_SWAP[0]:                          # --ps2: models / textures from the PS2 file of the same name (ps2swap.py)
        import ps2swap
        d = ps2swap.hakase(CUR_FILE[0], d)
    parts = hakase_records(d, keep_nests(d) if KEEP_SND[0] else None)
    for t, size, ofs in parts:
        if t == 0 and size >= 0x20 and not d[ofs:ofs + 1].isdigit() and be32(d, ofs + 8) == 0:
            if d[ofs:ofs + 16].split(b"\t")[0].isalnum() and b"\t" in d[ofs:ofs + 16]:
                raise ValueError("yz2-compressed body (rooms: not converted yet)")
            body(d, ofs, size)
    return d


def sizetbl(d):
    """etc/sizetbl.dat (cDvd::FileExistCheck): u32 count, {char name[8]; u32 size; u32 0}[count]."""
    n = be32(d, 0)
    sw32(d, 0)
    for i in range(n):
        sw32(d, 4 + 16 * i + 8, 2)
    return d


def esl(d):
    """etc/*.esl enemy lists (stage.cpp readEmList -> pG->Em_list, global.h EM_LIST): 0x20-byte entries, no header:
    u8 be_flag, id, type, set; u32 flag; u16 hp; u8 x2; s16 pos[3], rot[3]; u16 room; s16 Guard_r; 4 pad."""
    if len(d) % 0x20:
        raise ValueError("ESL size %#x" % len(d))
    for o in range(0, len(d), 0x20):
        sw32(d, o + 4)
        sw16(d, o + 8)
        sw16(d, o + 0xC, 8)
    return d


def sound(d):
    """Sound-only containers (*.snd, bgm/*.dat): the header with every part skipped; the data is dropped. With KEEP_SND
    (the ps2 run: ss/cmn/title.snd = header + the PS2 title banks as a nest at 0x400, 2026-12-17) the nests stay."""
    return hakase(d) if KEEP_SND[0] else hakase(d)[:0x400]


def roominfo(d):
    """debug/roomInfo.dat (room_jmp.h): u32 nstage, u32 ofs[nstage] (0 = none); per stage u32 count +
    CRoomInfo[count] {u16 flag, u16 roomNo (stage << 8 | room); f32 pos[3], angle; u32 name, person, person2}.
    The header's u8 stage / room view of roomNo is reordered for little-endian (prep.py)."""
    n = be32(d, 0)
    ofs = [be32(d, 4 + 4 * i) for i in range(n)]
    sw32(d, 0, 1 + n)
    for o in ofs:
        if not o:
            continue
        cnt = be32(d, o)
        sw32(d, o)
        for k in range(cnt):
            e = o + 4 + 0x20 * k
            sw16(d, e, 2)
            sw32(d, e + 4, 7)
    return d


def room(d):
    """St*/rNNN.das: the yz2-compressed room body decompressed (decomp tools/motion/yz2.py) and converted, stored as
    "RAW\\t<size>\\n" + the body at +0x20 (the patched Yz2DecodeSet / Yz2DecodeExec copy it); sound part skipped."""
    sys.path.insert(0, os.path.join(ROOT, "decomp", "tools", "motion"))
    import yz2
    size = be32(d, 0x24)
    if bytes(d[0x400:0x404]) == b"PS2B":        # ps2body.Ps2Disc: the PS2 room body, already GC-shaped, not packed
        raw = bytes(d[0x420:0x400 + size])      # the sound nest (ps2snd.add_nest) follows the body
    else:
        raw, packed, used = yz2.decode(bytes(d), 0x400)
    b = bytearray(raw) + bytearray(-len(raw) & 0x1F)
    nf, nc, ns = len(FIELDS), len(CUTS), len(STRIPPED)
    body(b, 0, len(raw))
    hdr = bytearray(d[:0x400])
    tag = b"RAW\t%x\n" % len(raw)
    blob = tag + bytes(0x20 - len(tag)) + b
    struct.pack_into(">I", hdr, 0x24, len(blob))
    out = hdr + blob
    sh = len(hdr) + 0x20                         # the body's registered addresses: b -> out
    for f in FIELDS[nf:]:
        f[0] += sh; f[1] += sh
    CUTS[nc:] = [(a + sh, e + sh) for a, e in CUTS[nc:]]
    STRIPPED[ns:] = [(x + sh, n, bb) for x, n, bb in STRIPPED[ns:]]
    RAWTAG.append((len(hdr), sh, len(raw)))
    if KEEP_SND[0]:
        out = bytearray(out)
        append_nests(d, out)
        hakase_records(out, keep_nests(out))
        return out
    hakase_records(out)
    return out


def bare(d):
    """ss/*.dat, st*/rNNN_NN.dat: a container body alone."""
    return body(d, 0, len(d))


def mdt(d, base, size):
    """Message data (mes.cpp MessageData::getAddr): u32 nlang, u32 ofs[nlang] -> per language MesTblBlock
    {u32 x0; u32 count; u32 ofs[count]} then the messages as u16 codes up to the next block."""
    n = be32(d, base)
    if not 1 <= n <= 16:
        raise ValueError("MDT at %#x: %d languages" % (base, n))
    blocks = sorted(set(be32(d, base + 4 + 4 * i) for i in range(n)))
    ends = blocks[1:] + [size]
    eng = be32(d, base + 8) if n > 1 else 0
    for b, e in zip(blocks, ends):
        o = base + b                            # MesTblBlock {u32 x0; u32 count; u32 ofs[count]}
        cnt = be32(d, o + 4)
        if e - b < 8 or cnt > 0x4000 or 8 + 4 * cnt > e - b:
            print("conv: MDT at %#x: block %#x (%#x bytes) skipped" % (base, b, e - b))
            continue
        sw32(d, o, 2 + cnt)
        text = 8 + 4 * cnt
        sw16(d, o + text, (e - b - text) // 2)
    sw32(d, base, 1 + n)
    if O == "<":                                # little-endian now (the PSP's order): the port's text changes
        mes_replace(d, base, size)
        if n == 6:                              # language 1 = English; 29 room tables have one empty block for all six
            k = blocks.index(eng)
            if ends[k] - eng >= 8:
                mes_psp(d, base + eng, ends[k] - eng)


def mes_codes(text):
    """English message codes (core font): a-z = ASCII + 0x60, A-Z = ASCII + 0x66, space 0x80, '.' 0x95, newline 3"""
    sp = {" ": 0x80, ".": 0x95, "\n": 3}
    return [sp[c] if c in sp else ord(c) + (0x60 if c.islower() else 0x66) for c in text]


# PSP port (big boss, 2026-12-21): Screen Adjust's slider sets the picture sharpness; its help line says so. The new
# text is written over the old (it is shorter), ending with the same 8 1.
MES_REPLACE = [("Adjust the brightness of your monitor by \nmoving the left analog stick left or right.",
                "Adjust the sharpness of the picture by \nmoving the left analog stick left or right.")]


def mes_replace(d, base, size):
    """MES_REPLACE in a little-endian MDT (after mdt): each old text found once is overwritten in place"""
    for old, new in MES_REPLACE:
        o, n = mes_codes(old), mes_codes(new)
        assert len(n) <= len(o)
        pat = struct.pack("<%dH" % len(o), *o)
        at = d.find(pat, base, base + size)
        if at >= 0:
            d[at:at + 2 * (len(n) + 2)] = struct.pack("<%dH" % (len(n) + 2), *n, 8, 1)


def mes_psp(d, o, size):
    """The memory card screens' English block (big boss, 2026-12-24): PlayStation 2 and memory card become PSP and Memory
    Stick, the slot's number and the controller go. Messages change length: the block is packed again, same size."""
    def t(text):
        return "".join(map(chr, mes_codes(text)))
    raw = bytes(d[o:o + size])
    if struct.pack("<11H", *mes_codes("PlayStation")) not in raw:
        return
    cnt = struct.unpack_from("<I", raw, 4)[0]
    ofs = struct.unpack_from("<%dI" % cnt, raw, 8)
    cuts = sorted(set(ofs)) + [size]
    sp, nl, comma = "[%s]" % t(" \n"), "\x03", "\x94"
    ms, slot = t("Memory Stick"), re.escape(t("MEMORY CARD slot ")) + "\x84"
    subs = [("\x02[\x32\x33]" + sp + "\x02[\x34\x35]", ms),                   # inserts: 50 / 51 the card, 52 / 53 its maker
            (t("remove") + sp + ms + comma + "\x80?" + nl + t("controller") + comma + t(" or reset") + "\x92"
             + t("switch off the console"), t("remove the Memory Stick\nor turn off the PSP system")),
            (t("turn off the console or remove the") + sp + ms, t("turn off the PSP system\nor remove the Memory Stick")),
            (nl + t("found in ") + slot, t(" found")),
            (t("device in ") + slot, t("device in the Memory Stick slot")),
            (sp + "(?:" + t("inserted ") + ")?" + t("in") + sp + slot, ""),
            (t("memory card") + "|" + t("Memory Card"), ms),
            ("^.*" + t("for PlayStation") + "\u012f\x85\x99", "\0")]
    out, new = bytearray(), {}
    for a, b in zip(cuts, cuts[1:]):
        m = "".join(map(chr, struct.unpack_from("<%dH" % ((b - a) // 2), raw, a)))
        m = m[:m.rindex("\x01") + 1]
        for old, to in subs:
            m = re.sub(old, lambda _, to=to: to, m)
        assert not any(t(x) in m for x in ("MEMORY CARD", "PlayStation", "console", "controller")), m
        new[a] = 8 + 4 * cnt + len(out)
        out += struct.pack("<%dH" % len(m), *map(ord, m))
    assert 8 + 4 * cnt + len(out) <= size
    d[o + 8:o + size] = struct.pack("<%dI" % cnt, *(new[x] for x in ofs)) + out.ljust(size - 8 - 4 * cnt, b"\0")


def smd(d, base, size):
    """Scroll (room model) data, scroll.h cSmd: u8 Version, Flag; u16 nModel; u32 Bin / Tpl / Mot table offsets;
    Flag bit0: u32 nGroup, u32 num[nGroup] first; then cSmdWork[nModel] of 0x48 (f32 x9, u8 x4, u32 x8).
    The tables (u32 offsets from the table) are as long as the highest id a work uses; their TPLs are converted, the
    bins (models) and motions by their own converters."""
    flag, nmodel = d[base + 1], be16(d, base + 2)
    bt, tt, mt = be32(d, base + 4), be32(d, base + 8), be32(d, base + 12)
    sw16(d, base + 2)
    sw32(d, base + 4, 3)
    for k, t in enumerate((bt, tt, mt)):
        if t:
            field(base + 4 + 4 * k, base)
    w = base + 0x10
    n = nmodel
    if flag & 1:
        ng = be32(d, w)
        nums = [be32(d, w + 4 + 4 * i) for i in range(ng)]
        sw32(d, w, 1 + ng)
        w += 4 + 4 * ng                         # the group counts are the block files' works (r100_NN.dat)
    nbin = ntpl = nmot = 0
    snap = None                                  # gemodel bake: which TPL each room model is drawn with (before the swap)
    for k in range(n):
        e = w + 0x48 * k
        bid, tid = d[e + 0x24], d[e + 0x25]
        if bid != 0xFF and tid != 0xFF and bt and tt and base + bt + 4 * bid + 4 <= len(d) and base + tt + 4 * tid + 4 <= len(d):
            bo, to = be32(d, base + bt + 4 * bid), be32(d, base + tt + 4 * tid)
            if bo and to and bo < size - bt and to < size - tt:
                snap = snap or bytes(d[base:base + size])
                gemodel.WORKS.setdefault(base + bt + bo, (snap, tt + to))
    places = []                                  # (model, position, angles, scale) of every work
    bscale = {}                                  # model -> the largest scale it is placed with (GE sidecar splitting)
    for k in range(n):
        e = w + 0x48 * k
        bid, tid, mid, wno = d[e + 0x24], d[e + 0x25], d[e + 0x26], d[e + 0x27]
        sc = max(abs(v) for v in struct.unpack_from(E + "3f", d, e + 0x18))
        if bid != 0xFF and sc == sc and sc < 1e4:
            bscale[bid] = max(bscale.get(bid, 0), sc)
            if wno != 0xFF:
                v = struct.unpack_from(E + "9f", d, e)
                places.append((bid, v[:3], v[3:6], v[6:]))
        fl = be32(d, e + 0x44)
        if wno != 0xFF and not fl & 0x10:
            if bid != 0xFF:
                nbin = max(nbin, bid + 1)
            if tid != 0xFF:
                ntpl = max(ntpl, tid + 1)
            if mid != 0xFF and not fl & 0x40:
                nmot = max(nmot, mid + 1)
        sw32(d, e, 9)
        sw32(d, e + 0x28, 8)
    for tbl, cnt, fn in ((bt, nbin, "BIN"), (tt, ntpl, "TPL"), (mt, nmot, "FCV")):
        if not tbl or tbl >= size:
            continue
        first = be32(d, base + tbl)
        if first and first % 4 == 0:
            cnt = min(cnt, first // 4)          # the table ends where its first entry starts
        offs = [be32(d, base + tbl + 4 * i) for i in range(cnt)]
        offs = [o if o < size - tbl else 0 for o in offs]       # r313 / r314: unused entries hold junk
        sw32(d, base + tbl, cnt)
        for i, o in enumerate(offs):
            if o:
                field(base + tbl + 4 * i, base + tbl)
        conv = ENTRY.get(fn)
        if fn == "BIN":
            for i, o in enumerate(offs):
                if o and i in bscale:
                    k = (id(d), base + tbl + o)
                    gemodel.SCALE[k] = max(gemodel.SCALE.get(k, 0), bscale[i])
            if CUR_PATH.startswith("st"):
                gemodel.layers(d, [(base + tbl + offs[b], *p) for b, *p in places if b < len(offs) and offs[b]])
        for o in sorted(set(offs)):
            if conv and o and once(d, base + tbl + o):
                nxt = min([x for x in offs if x > o] + [size - tbl])
                ALLOW_STRIP[0] = fn == "BIN"
                try:
                    conv(d, base + tbl + o, nxt - o)
                finally:
                    ALLOW_STRIP[0] = False


MODEL_V_NEW, MODEL_V_OLD = 0x20030818, 0x20010801


def model_bin(d, base, size):
    """Model .bin (model.h cModelData; layout in decomp tools/motion/meshbin.py). Little-endian: the header, the
    parts records (ModelDataHead: u32 byte view + Vec), the vertex / normal / texcoord arrays (the CPU skins and
    shapes them; gx.c reads indexed array data natively), extended weights, blend / flip / shape tables and the part
    headers' size words. Big-endian: the display lists (GX command stream: opcode, u16 count, u16 indices)."""
    ver = be32(d, base + 0x3C)
    if ver not in (MODEL_V_NEW, MODEL_V_OLD):
        SKIPPED.append("BIN@%#x" % base)            # "BIN" is a generic tag: not every one is a model
        return
    ph, pclr, ptex, pw = (be32(d, base + o) for o in (0x00, 0x0C, 0x10, 0x14))
    nparts, ndl, pparts, flags = d[base + 0x19], be16(d, base + 0x1A), be32(d, base + 0x1C), be32(d, base + 0x20)
    wext, shape, vtx, nrm = be16(d, base + 0x2A), be32(d, base + 0x2C), be32(d, base + 0x30), be32(d, base + 0x34)
    nvtx, nnrm = be16(d, base + 0x38), be16(d, base + 0x3A)
    if CUR_PATH.startswith("st") and (id(d), base) not in gemodel.LAYERED:
        # doors and other objects (ETM) lie outside the room's scenery table: r118's emblem fought with its door (2026-12-25)
        gemodel.layers(d, [(base, (0.0,) * 3, (0.0,) * 3, (1.0,) * 3)])
    blend = flip = 0
    if ver == MODEL_V_NEW:
        blend, flip = be32(d, base + 0x40), be32(d, base + 0x44)
    sections = sorted(o for o in (ph, pclr, ptex, pw, pparts, shape, vtx, nrm, blend, flip) if o) + [size]
    nxt = lambda o: min(x for x in sections if x > o)
    # header
    sw32(d, base, 6)
    sw16(d, base + 0x1A)
    sw32(d, base + 0x1C, 3)
    sw16(d, base + 0x2A)
    sw32(d, base + 0x2C, 3)
    sw16(d, base + 0x38, 2)
    sw32(d, base + 0x3C, 3 if ver == MODEL_V_NEW else 1)
    if ph:
        sw32(d, base + ph, 4 * nparts)
    if vtx:
        sw16(d, base + vtx, 4 * nvtx)
    if nrm and not flags & 0x20000000:
        sw16(d, base + nrm, 4 * nnrm)
    if ptex:
        sw16(d, base + ptex, (nxt(ptex) - ptex) // 2)
    if pw and wext > 0xFF:
        for k in range(wext):
            sw16(d, base + pw + 12 * k, 4)
    p = pparts
    for _ in range(ndl if pparts else 0):
        n = be32(d, base + p + 0x18)
        sw32(d, base + p + 0x18, 2)
        p += 0x20 + ((n + 31) & ~31)
    if blend:
        cnt = be32(d, base + blend)
        sw32(d, base + blend)
        sw16(d, base + blend + 4, 4 * cnt)
    if flip:
        cnt = be32(d, base + flip)
        sw32(d, base + flip)
        sw16(d, base + flip + 4, cnt)
    if shape:                                   # u32 count; tbl = +4: {u32 ofs from tbl, s32 num}[count]; deltas
        cnt = be32(d, base + shape)
        tbl = base + shape + 4
        ents = [(be32(d, tbl + 8 * i), be32(d, tbl + 4 + 8 * i)) for i in range(cnt)]
        sw32(d, base + shape, 1 + 2 * cnt)
        for o, num in ents:
            sw16(d, tbl + o, 4 * num)
    ok = gemodel.model(d, base, size)            # GE-ready geometry for the sidecar (port/tools/gemodel.py)
    if ok and STRIP[0] and ALLOW_STRIP[0]:
        strip_model(d, base, size)


def tpl_entry(d, base, size):
    gemodel.TPLS.append((base, be32(d, base + 4), bytes(d[base:base + size])))   # gemodel bake: a big-endian copy
    return tpl(d, base)


def lone_model(d):
    """ss/item/*.bin, ss/cmn/itm*.bin: one model, its textures in the .tpl beside it."""
    ALLOW_STRIP[0] = True                        # no enclosing offsets
    try:
        model_bin(d, 0, len(d))
    finally:
        ALLOW_STRIP[0] = False
    return d


ENTRY["TPL"] = tpl_entry
ENTRY["BIN"] = model_bin
ENTRY["SMD"] = smd
ENTRY["MDT"] = mdt


# Fcc key layouts (decomp tools/motion/fcv.py): type -> field sizes (value, in-tangent, out-tangent)
FCC = {0: (4, 4, 4), 1: (4, 2, 2), 2: (4, 1, 1), 4: (2, 4, 4), 5: (2, 2, 2), 6: (2, 1, 1),
       8: (1, 4, 4), 9: (1, 2, 2), 10: (1, 1, 1), 15: (4,)}


def motion(d, base, size):
    """FCV (MotionData, layout in decomp tools/motion/fcv.py): u16 maxFrame, u8 n, u16 kind[n], u8 parts[n], pad,
    u32 size, u32 keyOfs[n]; per joint 3 axes of {u16 k, u16 frame[k], key[k]}. Swapped in place, field by field
    (motion.cpp's byte-wise key readers then read native order). A few motions on the disc have joints whose key
    block runs past the entry: those blocks are left alone (the game reads the same bytes either way)."""
    nj = d[base + 2]
    kinds = struct.unpack_from(E + "%dH" % nj, d, base + 3)
    sw16(d, base)
    sw16(d, base + 3, nj)                    # odd offset: _swap handles any alignment
    o = base + ((3 + 3 * nj + 3) & ~3)
    if not nj:
        sw32(d, base + 4)
        return
    sw32(d, o)
    ofs = struct.unpack_from(E + "%dI" % nj, d, o + 4)
    sw32(d, o + 4, nj)
    end = base + size
    for i in range(nj):
        fields = FCC.get(kinds[i] >> 12)
        p = base + ofs[i]
        if fields is not None and not once(d, p):
            if (id(d), p) in KEY7 and kinds[i] >> 12 == 5:   # a layout-5 block another joint shares, repacked already
                d[base + 3 + 2 * i + 1] = (d[base + 3 + 2 * i + 1] & 0x0F) | 0x70
            continue
        if fields is None:
            continue
        ks = sum(fields)
        p0, axes = p, 0
        for _ in range(3):
            if p + 2 > end:
                break
            k = struct.unpack_from(E + "H", d, p)[0]
            if p + 2 + 2 * k + ks * k > end:
                break
            sw16(d, p, 1 + k)
            p += 2 + 2 * k
            for _ in range(k):
                for fs in fields:
                    if fs == 4:
                        sw32(d, p)
                    elif fs == 2:
                        sw16(d, p)
                    p += fs
            axes += 1
        if O == "<" and kinds[i] >> 12 == 5 and axes == 3 and KEY7_ON:
            key7(d, p0)
            KEY7.add((id(d), p0))
            d[base + 3 + 2 * i + 1] = (d[base + 3 + 2 * i + 1] & 0x0F) | 0x70   # kind (native LE, high byte): layout 7


KEY7 = set()
KEY7_ON = os.environ.get("RE4_KEY7", "0") != "0"   # opt-in until the device A/B (2026-12-06)


def key7(d, p):
    """2026-12-06: key layout 5 (native) -> 7 (motion.cpp HermiteInterpolation7): per axis {u16 n, u16 frame[n],
    {s16 value, in, out}[n]} -> {u16 n, {u16 frame, s16 value, in, out}[n]}, the same size; the frame search and the key
    then share a cache line"""
    for _ in range(3):
        n = struct.unpack_from("<H", d, p)[0]
        fr = bytes(d[p + 2:p + 2 + 2 * n])
        ks = bytes(d[p + 2 + 2 * n:p + 2 + 8 * n])
        d[p + 2:p + 2 + 8 * n] = b"".join(fr[2 * j:2 * j + 2] + ks[6 * j:6 * j + 6] for j in range(n))
        p += 2 + 8 * n


def ope_seq(d, base, size):
    """SEQ in op/opNN.das (the codec call's subtitle timing, ss_main.h OpeMesSeq read by ss_term.cpp OpeMesMove):
    16-byte records {u16 be_flag; s16 No; s32 Frame, NoMes, Timer} up to the one with Timer -1 (the end)."""
    for o in range(base, base + size - 15, 16):
        end = be32(d, o + 12) == 0xFFFFFFFF
        sw16(d, o, 2)
        sw32(d, o + 4, 3)
        if end:
            return
    raise ValueError("codec SEQ at %#x: no end record" % base)


def seq(d, base, size):
    """SEQ (motion sequence table): u16 count, u8 flags, u8 pad, {u16 frame, u8 se, u8 free}[count]. The op/*.das
    archives use the same tag for the codec's subtitle timing (ope_seq), another layout."""
    if fnmatch.fnmatch(CUR_FILE[0], "op/*.das"):
        return ope_seq(d, base, size)
    n = be32(d, base) >> 16
    if 4 + 4 * n > size:
        raise ValueError("SEQ at %#x: %d keys" % (base, n))
    sw16(d, base)
    for i in range(n):
        sw16(d, base + 4 + 4 * i)


def shd(d, base, size):
    """SHD (shadow.h ShdHeader, shadow receiver placements): u8 version, u8, u16 num, u32 tblOfs, pad to 0x10;
    ShdEntry[num] of 0x48 (Vec pos, rot, scale; u8 model, x25, shdCol; pad); at tblOfs u32 offsets (from the table)
    of model bins, as many as the highest model index used (bounded by the first entry)."""
    if d[base] > 0x41:
        raise ValueError("SHD at %#x: version %#x" % (base, d[base]))
    num, tbl = be16(d, base + 2), be32(d, base + 4)
    sw16(d, base + 2)
    sw32(d, base + 4)
    nmod = 0
    for i in range(num):
        e = base + 0x10 + 0x48 * i
        nmod = max(nmod, d[e + 0x24] + 1)
        sw32(d, e, 9)
    if not num or not tbl or tbl >= size:
        return
    first = be32(d, base + tbl)
    if first and first % 4 == 0:
        nmod = min(nmod, first // 4)
    offs = [be32(d, base + tbl + 4 * i) for i in range(nmod)]
    sw32(d, base + tbl, nmod)
    for o in sorted(set(offs)):
        if o and once(d, base + tbl + o):
            nxt = min([x for x in offs if x > o] + [size - tbl])
            model_bin(d, base + tbl + o, nxt - o)


def sat_file(d, o, end):
    """One collision file (atari.h cSatFile): u8 version (0xFF), u8, u16 nVertex, nNormal, nEdge, x8, nPolygon,
    nFloor, nSlope, nWall, nBlock; Vec vtx[nVertex], nrm[nNormal], edge[nEdge]; SAT_POLY[nPolygon] (u16 x8, u32
    status); then the cSatBlock tree: {Vec min, size; u16 nFloor, nSlope, nWall, flag; u32 next (relative, 0 =
    last); flag bit0 ? a child block : u16 idx[nFloor + nSlope + nWall]}."""
    nv, nn, ne, _, npoly = struct.unpack_from(E + "5H", d, o + 2)
    if o + 0x14 + 12 * (nv + nn + ne) + 0x14 * npoly > end:
        raise ValueError("SAT file at %#x: tables run past the entry" % o)
    sw16(d, o + 2, 9)
    v = o + 0x14
    nvec = nv + nn + ne
    sw32(d, v, 3 * nvec)
    p = v + 12 * nvec
    for _ in range(npoly):
        sw16(d, p, 8)
        sw32(d, p + 0x10)
        p += 0x14
    sat_blocks(d,p,end)

def sat_blocks(d,p,end):
    todo = [p]
    while todo:
        b = todo.pop()
        while b + 0x24 <= end and once(d, b):
            nf, ns, nw, fl = struct.unpack_from(E + "4H", d, b + 0x18)
            nxt = be32(d, b + 0x20)
            sw32(d, b, 6)
            sw16(d, b + 0x18, 4)
            sw32(d, b + 0x20)
            if fl & 1:
                todo.append(b + 0x24)
            else:
                if nf+ns+nw>(end-b-0x24)//2:
                    raise ValueError("SAT block indices past the entry")
                sw16(d, b + 0x24, nf + ns + nw)
            if not nxt:
                break
            b += nxt


def sat_file10(d,o,end):
    """Older CPU SAT: 16-byte header, vertices/normals, 12-byte triangles.

    This retains its distinct native CPU layout; it is not a 20-byte cSatFile.
    Core slot 0x0D contains this format. Graphics export must not discard it.
    """
    if end-o<16: raise ValueError("short SAT 0x10 header")
    nv,nn,np,nf,ns,nw,nb=struct.unpack_from(E + '7H',d,o+2)
    p=o+16+12*(nv+nn)
    if nf+ns+nw!=np or p>end or np>(end-p)//12:
        raise ValueError("SAT 0x10 tables past the entry")
    for i in range(np):
        a,b,c,normal=struct.unpack_from(E + '4H',d,p+i*12)
        if max(a,b,c)>=nv or normal>=nn: raise ValueError("SAT 0x10 triangle index")
    sw16(d,o+2,7);sw32(d,o+16,3*(nv+nn))
    for i in range(np):
        sw16(d,p+i*12,4);sw32(d,p+i*12+8)
    if nb:
        p+=np*12
        if end-p<36: raise ValueError("short SAT 0x10 block")
        sat_blocks(d,p,end)


def sat(d, base, size):
    """SAT / EAT (scenario / effect collision): one cSatFile (version 0xFF or 0x20), or a cSatHeader (0x80: u8 x4,
    u32 ofs[] from the header, as many as fit before the first file) of several."""
    end = base + size
    if d[base]==0x10:
        sat_file10(d,base,end)
        return
    if d[base] in (0xFF, 0x20):              # a file (version 0x20 in the newer rooms)
        sat_file(d, base, end)
        return
    if d[base] != 0x80:
        raise ValueError("SAT at %#x: version %#x" % (base, d[base]))
    first = be32(d, base + 4)
    n = (first - 4) // 4 if 4 < first < size else 0
    offs = [be32(d, base + 4 + 4 * i) for i in range(n)]
    offs = [x for x in offs if 0 < x < size]
    sw32(d, base + 4, n)
    for x in sorted(set(offs)):
        if once(d, base + x):
            sat_file(d, base + x, end)


def cns(d, base, size):
    """CNS (cons.cpp ConsRoom, room pool sizes): u32 num, u32 bits[(num >> 5) + 1], u32 values[num]."""
    n = be32(d, base)
    words = 1 + (n >> 5) + 1 + n
    if 4 * words > size:
        raise ValueError("CNS at %#x: %d entries" % (base, n))
    sw32(d, base, words)


def itm(d, base, size):
    """ITM (item_model.cpp ItemModelPack): u32 x0, ofsId, ofsBin, ofsTpl; at ofsId {u32 num; {u16 id, pad; u32}
    [num]}; at ofsBin / ofsTpl {u32 num; u32 ofs[num]} (offsets from that table) of model bins / TPLs."""
    oid, obin, otpl = be32(d, base + 4), be32(d, base + 8), be32(d, base + 12)
    sw32(d, base, 4)
    n = be32(d, base + oid)
    sw32(d, base + oid)
    for i in range(n):
        sw16(d, base + oid + 4 + 8 * i, 2)
        sw32(d, base + oid + 8 + 8 * i)
    for tbl, fn in ((obin, model_bin), (otpl, lambda d, b, sz: tpl(d, b))):
        if not tbl:
            continue                             # no table (r215, r22b: ofsBin / ofsTpl = 0)
        t = base + tbl
        k = be32(d, t)
        offs = [be32(d, t + 4 + 4 * i) for i in range(k)]
        sw32(d, t, 1 + k)
        for o in sorted(set(offs)):
            if o and once(d, t + o):
                nxt = min([x for x in offs if x > o] + [size - tbl])
                fn(d, t + o, nxt - o)


def uwf(d, base, size):
    """UWF (id_sys.h screen id table, IDSystem::set): char version[4] ("1.00" / "2.00"), u8 group, u8 nUnit, u8 x2;
    units of 0x88 (v1) / 0x8C (v2): bytes, Vec pos, vtx[4], f32 sizeX, sizeY (17 words from 0x14), colours, Vec
    rot, bytes, u32 ofs[6] (from the table: path0 = FUNC_PATH_PTR {s8 order, pad, s8 n; Vec[n]}, path1 = a work
    buffer FuncPathParametrize fills, curve[4] = HERMITE_1_PTR {s32 n; {f32 T, Q, dQ[2]}[n]})."""
    v2 = d[base] != ord("1")
    n, es = d[base + 5], 0x8C if v2 else 0x88
    rot, ofs = (0x60, 0x74) if v2 else (0x5C, 0x70)
    for i in range(n):
        u = base + 8 + es * i
        if u + es > base + size:
            raise ValueError("UWF at %#x: %d units" % (base, n))
        sw32(d, u + 0x14, 17)
        sw32(d, u + rot, 3)
        offs = struct.unpack_from(E + "6I", d, u + ofs)
        sw32(d, u + ofs, 6)
        p0 = offs[0]
        if p0 and p0 + 8 <= size and once(d, base + p0):
            sw32(d, base + p0 + 8, 3 * max(0, struct.unpack_from("b", d, base + p0 + 7)[0]))
        for c in offs[2:]:
            if c and c + 4 <= size and once(d, base + c):
                k = be32(d, base + c)
                if 0 <= k and c + 4 + 16 * k <= size:
                    sw32(d, base + c, 1 + 4 * k)


# cLightWork.sub (light.h LIT0X_MOVE_FREE, by the light's Id): (offset, size, count) of the multi-byte fields
LIT_SUB = {2: ((0, 4, 4),), 3: ((0, 4, 3),), 4: ((0, 2, 1), (4, 2, 2), (0xC, 4, 3)), 5: ((0, 4, 2),),
           6: ((0, 4, 3),), 7: ((0, 4, 6),)}


def lit(d, base, size):
    """LIT (light.h cLit): u16 nCut, u8 version, u8 nMaxLight, u32 ofs[nCut] (from the file, 0 = none); each cut a
    cLightEnv (0x104: colours, u32 nLight, 2 FOG {u32 type, f32 start, end, colour}, s32 focusZ, bytes, f32 far
    rate, bytes, f32 lod bias, colours) and nLight cLightWork (0x12C: bytes, Vec pos, f32 radius, colour, f32
    intensity, bytes, u32 parent, u16 x2, u32, a 0x40 spot block of 32-bit words, the 0x80 move block by Id, the
    0x40 path block). cLit::versionUp then upgrades old versions in place."""
    ncut = be16(d, base)
    if 4 + 4 * ncut > size:
        raise ValueError("LIT at %#x: %d cuts" % (base, ncut))
    offs = struct.unpack_from(E + "%dI" % ncut, d, base + 4)
    sw16(d, base)
    sw32(d, base + 4, ncut)
    for o in sorted(set(offs)):
        c = base + o
        if not o or o + 0x104 > size or not once(d, c):
            continue
        nl = be32(d, c + 4)
        if o + 0x104 + 0x12C * nl > size:
            raise ValueError("LIT cut at %#x: %d lights" % (c, nl))
        for f in (0x04, 0x08, 0x0C, 0x10, 0x18, 0x1C, 0x20, 0x28, 0x44, 0xF8):
            sw32(d, c + f)
        for j in range(nl):
            w = c + 0x104 + 0x12C * j
            sw32(d, w + 0x04, 4)                 # pos, radius
            sw32(d, w + 0x18)                    # intensity
            sw32(d, w + 0x20)                    # parent
            sw16(d, w + 0x24, 2)
            sw32(d, w + 0x28, 1 + 16)            # dummy word, the spot block
            for fo, fs, cnt in LIT_SUB.get(d[w + 2], ()):
                (sw32 if fs == 4 else sw16)(d, w + 0x6C + fo, cnt)


def cam(d, base, size):
    """CAM (cam_ctrl.h, CameraControl::calcAddr): char version[4] ("B4xx"; "EMPT" = none), u8 nCdat, nAdat, nLdat,
    pad to 0x10; CUT_INFO[nAdat] (0x10: u8 attr, pad, u32 area ofs, cut ofs); AREA_DATA[nAdat] (0x30: bytes, f32 dir,
    bytes, f32 height, y, s32 nVer, u32 vertex ofs -> Vec[nVer]); CAMERA_DATA[nCdat] (0x34: bytes, Vec offset, u32
    frame ofs -> u16[n], f32 floor ratio, pad, s32 n, u32 ofs -> Vec campos[n], Vec target[n], f32 roll[n], fovy[n]);
    LERP_DATA[nLdat] (0x10: bytes, s32 frames). Offsets are from the file."""
    if bytes(d[base:base + 2]) != b"B4":
        return                                   # "EMPT": no camera data
    nc, na, nl = d[base + 4], d[base + 5], d[base + 6]
    o = base + 0x10
    if 0x10 + 0x10 * na + 0x30 * na + 0x34 * nc + 0x10 * nl > size:
        raise ValueError("CAM at %#x: %d/%d/%d records" % (base, nc, na, nl))
    for i in range(na):
        sw32(d, o + 0x10 * i + 8, 2)
    o += 0x10 * na
    for i in range(na):
        a = o + 0x30 * i
        nv, pv = struct.unpack_from(E + "iI", d, a + 0x28)
        sw32(d, a + 4)
        sw32(d, a + 0x20, 4)
        if pv and once(d, base + pv) and 0 <= nv and pv + 12 * nv <= size:
            sw32(d, base + pv, 3 * nv)
    o += 0x30 * na
    for i in range(nc):
        c = o + 0x34 * i
        n = struct.unpack_from(E + "i", d, c + 0x20)[0]
        pf = be32(d, c + 0x10)
        arrs = struct.unpack_from(E + "4I", d, c + 0x24)
        sw32(d, c + 4, 5)                        # offset, frame ofs, floor ratio
        sw32(d, c + 0x20, 5)                     # n, the four array offsets
        if n <= 0:
            continue
        if pf and once(d, base + pf) and pf + 2 * n <= size:
            sw16(d, base + pf, n)
        for a, words in zip(arrs, (3, 3, 1, 1)):
            if a and once(d, base + a) and a + 4 * words * n <= size:
                sw32(d, base + a, words * n)
    o += 0x34 * nc
    for i in range(nl):
        sw32(d, o + 0x10 * i + 8)


def efm_tables(d, base, size, oid, oobj):
    """EFF effect models (eff_sys.cpp): EffIdTbl at oid ({u32 n; {u16 id, x2; u32}[n]}), EffOfsTbl at oobj
    ({u32 n; u32 ofs[n]} from the table) of EffEfmEnt {u32 x0, ofsModel, ofsTpl, ofsMot, ofsX} (from the entry):
    model .bin, TPL, motion; the extra block stays."""
    if oid and oid + 4 <= size and once(d, base + oid):
        n = be32(d, base + oid)
        sw32(d, base + oid)
        for i in range(n):
            sw16(d, base + oid + 4 + 8 * i, 2)
            sw32(d, base + oid + 8 + 8 * i)
    t = base + oobj
    if not oobj or oobj + 4 > size or not once(d, t):
        return
    k = be32(d, t)
    offs = [be32(d, t + 4 + 4 * i) for i in range(k)]
    sw32(d, t, 1 + k)
    ents = sorted(set(o for o in offs if o))
    # every block's start: a block ends at the next one. The PS2 files' models are appended behind all entries (ps2body.eff_be);
    # "up to the next entry" gave them a negative size, only the last entry's model was converted (2026-12-19: barrel debris)
    starts = sorted({t + o for o in ents} | {t + o + x for o in ents for x in struct.unpack_from(E + "5I", d, t + o)[1:4] if x}
                    | {base + size})
    for o in ents:
        e = t + o
        if not once(d, e):
            continue
        parts = struct.unpack_from(E + "5I", d, e)
        sw32(d, e, 5)
        bound = lambda x: min(y for y in starts if y > e + x)
        om, ot, omot = parts[1], parts[2], parts[3]
        try:
            if om and once(d, e + om):
                model_bin(d, e + om, bound(om) - (e + om))
            if ot and once(d, e + ot):
                tpl(d, e + ot)
            if omot and once(d, e + omot):
                motion(d, e + omot, bound(omot) - (e + omot))
        except (ValueError, struct.error) as ex:
            SKIPPED.append("EFM@%#x (%s)" % (e, ex))


def esp_seq(d, h, size_end):
    """cEspSeqHead (esp.h): 0x30 header + num x 0x12C cEspSeqTbl records. prm (0xCC..0xD4) and xD4 are swapped as
    words: esp.h orders the halfword / byte views of EspGenPrm for that (2026-11-20)."""
    cnt = be16(d, h)
    if h + 0x30 + 0x12C * cnt > size_end:
        raise ValueError("est block at %#x: %d records past the end" % (h, cnt))
    sw16(d, h)                                       # num
    sw16(d, h + 8)                                   # flags (+ parts byte)
    sw32(d, h + 0xC, 6)                              # pos, rot
    sw16(d, h + 0x26)                                # Core_flg
    for r in range(cnt):
        e = h + 0x30 + 0x12C * r
        sw16(d, e + 4)
        sw32(d, e + 8, 1 + 31 + 5)                   # Tool_flg, Vec x10 (0xC..0x88), size / plus (0x88..0x9C)
        sw32(d, e + 0xA0, 4)                         # Col_d_*
        sw16(d, e + 0xB0, 6)                         # counts .. Life_time
        sw16(d, e + 0xBE)                            # Anm_cnt
        sw32(d, e + 0xCC, 3)                         # prm, xD4
        sw32(d, e + 0xD8, 9)                         # Vec0..2
        sw16(d, e + 0x110, 4)                        # Espgen_work16
        sw32(d, e + 0x118, 3)                        # Espgen_vec0


def esp_path(d, h, size_end):
    """Path (path.h): u16 num, pad; num x PATH_UNIT 0x28 (pos, normal, Length: 7 floats; then bytes)."""
    n = be16(d, h)
    if h + 4 + 0x28 * n > size_end:
        raise ValueError("path at %#x: %d points past the end" % (h, n))
    sw16(d, h)
    for i in range(n):
        sw32(d, h + 4 + 0x28 * i, 7)


def eff_scripts(d, base, size):
    """The effect pack's est / sst / path tables (ESP_EFF_HEADER, header already swapped): id lists (SstList: u32 n;
    {u16 no, u16 type, u32 Flg}[n]) and offset tables (SstData: u32 n; u32 ofs[n] from the table) of cEspSeqHead
    blocks (est, sst) and Path blocks (2026-11-20: effects back; was core laser est only)."""
    hd = struct.unpack_from(O + "11I", d, base + 4)
    for oid, oofs, fn in ((hd[1], hd[7], esp_seq), (hd[2], hd[8], esp_seq), (hd[3], hd[9], esp_path)):
        if oid and oid + 4 <= size and once(d, base + oid):
            n = be32(d, base + oid)
            sw32(d, base + oid)
            for i in range(n):
                sw16(d, base + oid + 4 + 8 * i, 2)
                sw32(d, base + oid + 8 + 8 * i)
        if not oofs or oofs + 4 > size or not once(d, base + oofs):
            continue
        t = base + oofs
        n = be32(d, t)
        offs = [be32(d, t + 4 + 4 * i) for i in range(n)]
        sw32(d, t, 1 + n)
        for o in sorted(set(offs)):
            if o and t + o < base + size and once(d, t + o):
                fn(d, t + o, base + size)


def ear(d, base, size):
    """EAR room effect areas (espgen.h SstArea): u32 num, ver_no; 8 pad; num x 0x98 SstAreaEnt (4 bytes, AREA_HIT_DATA,
    u32 flag at 0x34; the rest pad)."""
    n = be32(d, base)
    sw32(d, base, 2)
    for i in range(n):
        e = base + 0x10 + 0x98 * i
        if e + 0x98 > base + size:
            raise ValueError("EAR entry %d past the end" % i)
        area_hit(d, e + 4)
        sw32(d, e + 0x34)


def tex_pack(d, base, size):
    """TEX (texture.h TexData, version 3: ofsId, ofsTpl, ofsAnm at 4/8/0xC) and EFF (version 0xB, id_tex.cpp
    IdTexData: ofsId at 4, ofsTpl / ofsAnm at 0x18 / 0x1C; the effect tables between stay as they are: effects are
    cut, EspDataLoad refuses every pack). TexIdTbl {u32 n; {u16 id, x2; u32}[n]}, TexOfsTbl {u32 n; u32 ofs[n]}
    (from the table) of TPLs / TexAnms (u32 x2, u16 numTex)."""
    ver = be32(d, base)
    if ver == 3:
        oid, otpl, oanm = struct.unpack_from(E + "3I", d, base + 4)
        sw32(d, base, 4)
    elif ver == 0xB:
        oid = be32(d, base + 4)
        otpl, oanm = struct.unpack_from(E + "2I", d, base + 0x18)
        oobjid, oobj = be32(d, base + 0x14), be32(d, base + 0x2C)
        sw32(d, base, 12)
        eff_scripts(d, base, size)
        efm_tables(d, base, size, oobjid, oobj)
    else:
        raise ValueError("texture pack at %#x: version %#x" % (base, ver))
    if oid and oid + 4 <= size and once(d, base + oid):
        n = be32(d, base + oid)
        sw32(d, base + oid)
        for i in range(n):
            sw16(d, base + oid + 4 + 8 * i, 2)
            sw32(d, base + oid + 8 + 8 * i)
    for tbl, fn in ((otpl, lambda d, b, sz: tpl(d, b)), (oanm, None)):
        t = base + tbl
        if not tbl or tbl + 4 > size or not once(d, t):
            continue
        k = be32(d, t)
        offs = [be32(d, t + 4 + 4 * i) for i in range(k)]
        sw32(d, t, 1 + k)
        for o in sorted(set(offs)):
            if not o or not once(d, t + o):
                continue
            if fn:
                fn(d, t + o, 0)
            else:
                sw32(d, t + o, 2)
                sw16(d, t + o + 8)


def area_hit(d, o):
    """AREA_HIT_DATA (area.h, 0x30): u8 be_flag, type; u16 pad; f32 x 11 (xz4 / cylinder / eye trigger)."""
    sw16(d, o + 2)
    sw32(d, o + 4, 11)


def blk(d, base, size):
    """BLK (block.h): "BLK", u16 version 0x100, u8, u8 nBlock, u16 nArea, u16 nConnect, u32 ofsLink / ofsArea /
    ofsConnect; BlockLink[nBlock] (0xC, bytes); BlockArea[nArea] (0x38: u32 OT tag, AREA_HIT_DATA, bytes);
    BlockConnect[nConnect] (0x14, bytes)."""
    if bytes(d[base:base + 4]) != b"BLK\0" or be16(d, base + 4) != 0x100:
        raise ValueError("BLK header")
    narea, oarea = be16(d, base + 8), be32(d, base + 0x10)
    if oarea + 0x38 * narea > size:
        raise ValueError("BLK areas past the end")
    sw16(d, base + 4)
    sw16(d, base + 8, 2)
    sw32(d, base + 0xC, 3)
    for i in range(narea):
        o = base + oarea + 0x38 * i
        sw32(d, o)
        area_hit(d, o + 4)


def smx(d, base, size):
    """SMX (scroll.h cSmxData): 0x10 header (u8 version, nData, 2 pad; u32 x 3), cSmxWork[nData] (0x90): u8 ModelNo,
    Id, OtType, CullMode; u32 LitSelectMask, Flag; u32 MaterialColor (a GXColor: bytes stay); Free[0x74] (the type's
    mover work: f32 words, type 1 = Vec + u8 flag); u32 SpecularColor (GXColor, stays); f32 TexU, TexV."""
    n = d[base + 1]
    if 0x10 + 0x90 * n > size:
        raise ValueError("SMX entries past the end")
    sw32(d, base + 4, 3)
    for i in range(n):
        o = base + 0x10 + 0x90 * i
        sw32(d, o + 4, 2)
        sw32(d, o + 0x10, 3 if d[o + 1] == 1 else 0x74 // 4)
        sw32(d, o + 0x88, 2)


# SCE_AT payloads (sce_at.h, at +0x5C, 0x40 bytes) by area type: (offset, size, count) runs to swap
AT_PAYLOAD = {
    0: ((0, 4, 16),),                                   # normal: model pointers
    1: ((0, 4, 4), (0x14, 4, 1), (0x1C, 4, 1)),         # door: pos, ang, exit func / param
    3: ((0, 4, 7), (0x1C, 2, 4), (0x2A, 2, 1), (0x2C, 4, 4)),   # item
    4: ((2, 2, 1),),                                    # flag
    5: ((0, 2, 2), (6, 2, 1)),                          # message
    8: ((0, 4, 1),),                                    # save
    9: ((0, 2, 1),),                                    # shadow display
    10: ((0, 4, 1), (8, 4, 2)),                         # damage
    11: ((0, 4, 2), (0xC, 4, 4)),                       # scenario collision
    12: ((0, 4, 4), (0x14, 4, 2)),                      # camera control
    13: ((0, 4, 12),),                                  # field info
    15: ((0, 4, 2),),                                   # special key
    16: ((0, 4, 4),),                                   # ladder
    17: ((0, 2, 2),),                                   # item use
    18: ((4, 4, 12),),                                  # hide
    19: ((0, 4, 4),),                                   # position jump
}


def aev(d, base, size):
    """AEV / ITA (sce_at.h): "AEV"/"ITA", u16 version, u16 num, 8 pad; SCE_AT_DATA / SCE_AT_ITEM[num] (0x9C): u32 OT
    tag, AREA_HIT_DATA, bytes 0x34-0x3B, u32 pParam / pFunc, bytes 0x44-0x4B, u32 pParent, s16 parts_no, bytes;
    the payload at 0x5C by area type (ITA: always the item payload)."""
    magic = bytes(d[base:base + 4])
    n = be16(d, base + 6)
    if magic not in (b"AEV\0", b"ITA\0") or 0x10 + 0x9C * n > size:
        raise ValueError("AEV/ITA header")
    sw16(d, base + 4, 2)
    for i in range(n):
        o = base + 0x10 + 0x9C * i
        typ = 3 if magic == b"ITA\0" else d[o + 0x35]
        sw32(d, o)
        area_hit(d, o + 4)
        sw32(d, o + 0x3C, 2)
        sw32(d, o + 0x4C)
        sw16(d, o + 0x50)
        for off, sz, cnt in AT_PAYLOAD.get(typ, ((0, 4, 16),)):
            (sw32 if sz == 4 else sw16)(d, o + 0x5C + off, cnt)


ENTRY["AEV"] = aev
ENTRY["ITA"] = aev
ETM_EXT = {"bin": model_bin, "tpl": lambda d, b, sz: tpl(d, b), "fcv": motion, "seq": seq, "eff": tex_pack}


def etm(d, base, size):
    """ETM (EtcModel.cpp EtcArc): u32 num, pad to 0x20; files {u32 size, u32 kind, pad, char name[0x20] at 0x20, data at
    0x40}, each `size` bytes; the data converted by the name's extension (model, TPL, motion, sequence, effect pack)."""
    n = be32(d, base)
    o = base + 0x20
    files = []
    for _ in range(n):
        sz = be32(d, o)
        if sz < 0x40 or o + sz > base + size:
            raise ValueError("ETM file past the end")
        files.append((o, sz, bytes(d[o + 0x20:o + 0x40]).split(b"\0")[0].decode("latin-1")))
        o += sz
    sw32(d, base)
    for o, sz, name in files:
        sw32(d, o, 2)
        fn = ETM_EXT.get(name.rsplit(".", 1)[-1].lower())
        if fn and once(d, o + 0x40):
            try:
                fn(d, o + 0x40, sz - 0x40)
            except ValueError as ex:
                SKIPPED.append("ETM:%s (%s)" % (name, ex))
        elif not fn:
            SKIPPED.append("ETM:%s" % name)


def ets(d, base, size):
    """ETS (etc_model.h EtcList): u16 num, pad to 0x10; ETS_DATA[num] (0x28): u16 id, u16 no, Vec scale, Vec ang,
    Vec pos."""
    n = be16(d, base)
    if 0x10 + 0x28 * n > size:
        raise ValueError("ETS past the end")
    sw16(d, base)
    for i in range(n):
        o = base + 0x10 + 0x28 * i
        sw16(d, o, 2)
        sw32(d, o + 4, 9)


ENTRY["ETM"] = etm
ENTRY["ETS"] = ets
def rtp(d, base, size):
    """RTP (route_ck.h): u32 "2RTP", u16 mapped, nPoint, nLine, nNext; u32 point / line / next offsets;
    RTP_POINT[nPoint] (PS2, 32 bytes: Vec4, u16 offLine, nLine, 12 pad); RTP_LINE[nLine] (s16, u16); next table (s8, stays)."""
    if be32(d, base) != 0x32525450:
        raise ValueError("RTP id")
    npt, nln, opt, oln = be16(d, base + 6), be16(d, base + 8), be32(d, base + 0xC), be32(d, base + 0x10)
    if opt + 32 * npt > size or oln + 4 * nln > size:
        raise ValueError("RTP tables past the end")
    sw32(d, base)
    sw16(d, base + 4, 4)
    sw32(d, base + 0xC, 3)
    for i in range(npt):
        sw32(d, base + opt + 32 * i, 4)
        sw16(d, base + opt + 32 * i + 16, 2)
    sw16(d, base + oln, 2 * nln)


def sar(d, base, size):
    """SAR (light_area.cpp LightAreaHed): u32 num, pad to 0x10; LightAreaData[num] (0xD8): 4 bytes, AREA_HIT_DATA,
    u32 flag, bytes."""
    n = be32(d, base)
    if 0x10 + 0xD8 * n > size:
        raise ValueError("SAR past the end")
    sw32(d, base)
    for i in range(n):
        o = base + 0x10 + 0xD8 * i
        area_hit(d, o + 4)
        sw32(d, o + 0x34)


def emi(d, base, size):
    """EMI (embarrel.h EmiData): int n, pad; EmiEntry[n] (0x40) from 8: 4 bytes, Vec pos, f32 rotY."""
    n = be32(d, base)
    if 8 + 0x40 * n > size:
        raise ValueError("EMI past the end")
    sw32(d, base)
    for i in range(n):
        sw32(d, base + 8 + 0x40 * i + 4, 4)


def fse(d, base, size):
    """FSE (flr_at.h): "FSE", u16 version 0x103, u16 num, u8, u8, u16, u32; FLR_AT_DATA[num] (0x84) from 0x10:
    bytes, AREA_HIT_DATA at 0x14, the sound payload at 0x44 (sound is cut: stays)."""
    n = be16(d, base + 6)
    if bytes(d[base:base + 4]) != b"FSE\0" or 0x10 + 0x84 * n > size:
        raise ValueError("FSE header")
    sw16(d, base + 4, 2)
    sw16(d, base + 0xA)
    sw32(d, base + 0xC)
    for i in range(n):
        area_hit(d, base + 0x10 + 0x84 * i + 0x14)


ENTRY["RTP"] = rtp
ENTRY["SAR"] = sar
ENTRY["EMI"] = emi
ENTRY["FSE"] = fse
NEUTRAL.add("OSD")      # only stored (pG->pOsd), never read
NEUTRAL |= {"STB", "DSE", "ESE"}      # sound tables of the rooms: little-endian from the PS2 disc (ps2body.py)
def vib(d, base, size):
    """VIB (pad.h VibDataTbl): u32 num, u32 ofs[num] (from the table) -> VIB_INFO {u32 num; VIB_DATA[num]
    (u16 flag, delay, time; u8 start, end level)}."""
    n = be32(d, base)
    if 4 + 4 * n > size:
        raise ValueError("VIB table past the end")
    offs = [be32(d, base + 4 + 4 * i) for i in range(n)]
    sw32(d, base, 1 + n)
    for o in sorted(set(x for x in offs if x)):
        if o + 4 > size or not once(d, base + o):
            continue
        k = be32(d, base + o)
        sw32(d, base + o)
        for j in range(min(k, (size - o - 4) // 8)):
            sw16(d, base + o + 4 + 8 * j, 3)


ENTRY["VIB"] = vib
def light_path(d, base, size):
    """lightPath.h cLightPathHeader: u8 nPath, pad; u32 ofs[nPath] (from the header); the paths are bytes."""
    n = d[base]
    if 4 + 4 * n > size:
        raise ValueError("light path header past the end")
    sw32(d, base + 4, n)


# entries read by slot number whose tag says something else: (file, entry index) -> converter
SLOT_CONV = {("etc/core.das", 11): light_path}     # CORE_LIGHT_PATH (slot 0x0F), tagged "BIN"
ENTRY["BLK"] = blk
ENTRY["SMX"] = smx
ENTRY["TEX"] = tex_pack
ENTRY["EFF"] = tex_pack
ENTRY["PTH"] = lambda d, base, size: esp_path(d, base, base + size)     # r333: the course of the jet-ski
ENTRY["EAR"] = ear
ENTRY["CAM"] = cam
ENTRY["LIT"] = lit
ENTRY["UWF"] = uwf
ENTRY["CNS"] = cns
ENTRY["ITM"] = itm
ENTRY["SHD"] = shd
ENTRY["SAT"] = sat
ENTRY["EAT"] = sat
ENTRY["MHT"] = sat                           # map_obj*.dat: the map screen's floor tables (cSatHeader)
ENTRY["MAP"] = lambda d, base, size: body(d, base, size)   # map_obj*.dat: one room of the map, a body of its own
ENTRY["FCV"] = motion
ENTRY["SEQ"] = seq


CONVERTERS = [
    ("*.tpl", tpl),
    ("*.bin", lone_model),
    ("font/*.fnt", fnt),
    ("etc/sizetbl.dat", sizetbl),
    ("etc/*.esl", esl),
    ("debug/roominfo.dat", roominfo),
    ("*.snd", sound),
    ("bgm/bio4midi.dat", sound),
    ("bgm/doorse.dat", sound),
    ("st*/r*.das", room),
    ("*.das", hakase),
    ("*.drs", hakase),
    ("ss/*/*.dat", bare),
    ("st*/r*_*.dat", bare),
]


def convert_path(disc, path, out):
    """Convert one file; outputs are written only when the whole file converted."""
    for pat, fn in CONVERTERS:
        if not fnmatch.fnmatch(path, pat):
            continue
        DONE.clear(); KEY7.clear(); gemodel.begin_file(); gemodel.SCALE.clear(); gemodel.LAYERED.clear(); SKIPPED.clear()
        CUTS.clear(); FIELDS.clear(); RAWTAG.clear(); STRIPPED.clear()
        CUR_FILE[0] = path; gemodel.FILE = path
        try:
            raw = disc.file(path)
            data = fn(raw)
            ge = gemodel.sidecar()
            if CUTS:
                data = apply_cuts(data)
        except ImportError:
            # A missing converter dependency invalidates the entire staged disc.
            raise
        except Exception as e:
            print("conv: %s: %s" % (path, e)); return 0
        if SKIPPED:
            print("conv: %s: left as is: %s" % (path, " ".join(SKIPPED[:8]) + (" ..." if len(SKIPPED) > 8 else "")))
        dst = os.path.join(out, path)
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        outputs = [(dst, data)]
        if ge: outputs.append((dst + ".ge", ge))
        for name, blob in outputs:
            with open(name + ".tmp", "wb") as f: f.write(blob)
        for name, _blob in outputs: os.replace(name + ".tmp", name)
        if not ge and os.path.exists(dst + ".ge"): os.remove(dst + ".ge")
        return 1
    return 0


def snd_run(discs, out):
    """--snd: sound banks -> snd/ (sndconv.convert), alias.tsv, then every .das/.drs with a kept nest is rewritten with
    the nests kept (KEEP_SND, NEST_HOOK), then the self-test. Default conv.py runs never reach this."""
    import sndconv
    MAP = {}
    sndconv.convert(discs, out, MAP)
    sndconv.write_alias(out, MAP)
    for dk in discs:
        for path in sorted({p for p, _, _ in MAP if p in dk.files}):
            KEEP_SND[0] = True
            NEST_HOOK[0] = lambda buf, nofs, n, path=path: sndconv.nest_in_place(buf, nofs, n, path, MAP)
            try:
                convert_path(dk, path, out)
            finally:
                KEEP_SND[0] = False
                NEST_HOOK[0] = None
    sndconv.check(out, MAP)


def ps2_run(disc, out, only):
    """--ps2: every .das / .drs that has a PS2 file of the same name, models and textures from the PS2 data
    (ps2swap.py), sound nests kept as the --snd run left them in build/disc_act (sndconv.load_map). Output to out
    (default build/disc_ps2: a staging copy)."""
    import ps2swap, sndconv
    global CUR_PATH
    PS2_SWAP[0] = True
    MAP = {}
    sndconv.load_map([disc], os.path.join(ROOT, "build", "disc_act"), MAP)
    done = 0
    for path in sorted(disc.files):
        if not path.endswith((".das", ".drs")) or (only and not fnmatch.fnmatch(path, only)):
            continue
        if ps2swap.afs().get(os.path.splitext(os.path.basename(path))[0] + ".dat") is None:
            continue
        CUR_PATH = path
        keep = any(p == path for p, _, _ in MAP)
        KEEP_SND[0] = keep
        NEST_HOOK[0] = (lambda buf, nofs, n, path=path: sndconv.nest_in_place(buf, nofs, n, path, MAP)) if keep else None
        try:
            done += convert_path(disc, path, out)
        finally:
            KEEP_SND[0] = False
            NEST_HOOK[0] = None
    print("conv: --ps2: %d files written -> %s; ps2swap %s" % (done, out, ps2swap.STATS))


_STAT_DICTS = ("STATS", "STATS_GATE", "BAKE_STATS")   # gemodel counters a worker hands back per file


def open_disc(image):
    if image == "ps2":                           # the PS2 disc alone (ps2body.Ps2Disc; maintainer 2026-12-04)
        import ps2body
        PS2_T4[0] = True
        return ps2body.Ps2Disc()
    return Disc(image)


def convert_one(disc, path, out, image, MAP):
    """One file as main() converts it (sound nest hooks per file); returns the files written."""
    global CUR_PATH
    CUR_PATH = path
    keep = any(p == path for p, _, _ in MAP)
    KEEP_SND[0] = keep
    if keep:
        import sndconv
        NEST_HOOK[0] = lambda buf, nofs, n, path=path: sndconv.nest_in_place(buf, nofs, n, path, MAP)
    else:
        NEST_HOOK[0] = None
    if image == "ps2":                           # PS2 sound banks come as final nests (ps2snd.py): header to LE only
        import ps2snd
        KEEP_SND[0], NEST_HOOK[0] = True, lambda buf, nofs, n: ps2snd.nest_hook(buf, nofs, n)
    try:
        return convert_path(disc, path, out)
    finally:
        KEEP_SND[0] = False
        NEST_HOOK[0] = None


_W = {}


def _job_init(image, out, strip, MAP):
    _W.update(disc=open_disc(image), out=out, image=image, MAP=MAP)
    STRIP[0] = strip


def _job(path):
    """worker: one file; its log lines and the gemodel counters it added go back to the parent"""
    import contextlib, io
    before = {n: dict(getattr(gemodel, n)) for n in _STAT_DICTS}
    strip0, zones0 = dict(STRIP_STATS), set(gemodel.ZONES)
    buf = io.StringIO()
    with contextlib.redirect_stdout(buf):
        try:
            done = convert_one(_W["disc"], path, _W["out"], _W["image"], _W["MAP"])
        except Exception as e:                   # one bad file must not take the pool down; the parent fails the run
            print("conv: %s: FAILED %r" % (path, e))
            done = -1
    delta = {n: {k: v - before[n].get(k, 0) for k, v in getattr(gemodel, n).items()} for n in _STAT_DICTS}
    delta["STRIP_STATS"] = {k: v - strip0[k] for k, v in STRIP_STATS.items()}
    return path, done, buf.getvalue(), delta, {z: gemodel.ZONES[z] for z in set(gemodel.ZONES) - zones0}


NOT_CONVERTED = {"st5/r531.das"}   # the disc's own file has an unknown light version (0x2c)


def run_jobs(disc, a, MAP):
    """-j N: every selected file is one task in a pool of N worker processes, largest first, each worker taking the next
    file when it is free (2026-12-21, big boss: faster conversion; the fixed per-process lists of 2026-12-04 left cores
    idle while the last list ran). Files are independent (sidecars per file, gedup.py merges). Returns the files written."""
    from concurrent.futures import ProcessPoolExecutor, wait
    paths = [p for p in disc.files if (not a.only or any(fnmatch.fnmatch(p, o) for o in a.only.split(",")))
             and (not a.ge_only or os.path.exists(os.path.join(a.out, p) + ".ge"))]
    if a.update:
        paths = dataver.outdated(a.out, paths)
    if not paths:
        return 0
    n = max(1, min(a.jobs, len(paths)))
    done, failed = 0, []
    weight = lambda p: disc.files[p][1] + (1 << 22 if p.endswith((".das", ".drs")) else 0)   # rooms cost more than their bytes
    total, finished = sum(map(weight, paths)) or 1, []
    paths.sort(key=lambda p: -weight(p))
    print("conv: %d files over %d workers" % (len(paths), n), flush=True)
    with ProcessPoolExecutor(n, initializer=_job_init, initargs=(a.image, a.out, a.strip, MAP)) as pool:
        jobs = [pool.submit(_job, p) for p in paths]
        def ended(p, j):
            finished.append(weight(p))
            if a.update and not j.cancelled() and not j.exception() and (j.result()[1] > 0 or p in NOT_CONVERTED):
                dataver.record(a.out, [p])       # at once: a build that is stopped goes on from here
        for p, j in zip(paths, jobs):
            j.add_done_callback(functools.partial(ended, p))
        waiting = set(jobs)
        while waiting:                           # progress line every 5 s (buildbar.py reads it)
            waiting = wait(waiting, 5).not_done
            print("conv: %d%% (%d of %d files)" % (100 * sum(finished) // total, len(finished), len(paths)), flush=True)
        for path, d, log, delta, zones in (j.result() for j in jobs):
            sys.stdout.write(log)
            if d < 0 or d == 0 and path not in NOT_CONVERTED:   # a missing file would only show in the game
                failed.append(path)
                continue
            done += d
            for name, dd in delta.items():
                tgt = STRIP_STATS if name == "STRIP_STATS" else getattr(gemodel, name)
                for key, v in dd.items():
                    tgt[key] = tgt.get(key, 0) + v
            gemodel.ZONES.update(zones)
    if failed:
        raise SystemExit("conv: %d files failed: %s" % (len(failed), " ".join(failed)))
    return done


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("image")
    ap.add_argument("extra", nargs="*", help="--snd only: more disc images (dedupe across all of them)")
    ap.add_argument("--out", default=os.path.join(ROOT, "build", "disc_act"))
    ap.add_argument("--only")
    ap.add_argument("-j", "--jobs", type=int, default=(os.cpu_count() or 1) if __name__ == "__main__" else 1, help="plain conversion: files split over this many conv.py processes (largest first; default: every CPU from the command line, 1 when lod_export / viewpaths call main() with their hooks)")
    ap.add_argument("--strip", action="store_true", help="cut the GC geometry of models drawn only from the sidecar (strip_model)")
    ap.add_argument("--ge-only", action="store_true", help="only the files that have a .ge sidecar in --out (reconvert models after a sidecar format change)")
    ap.add_argument("--update", action="store_true", help="only the files --out does not have in the current version (dataver.py)")
    ap.add_argument("--tags", action="store_true", help="list the container entry tags seen and their converters")
    ap.add_argument("--keep-snd", action="store_true", help="keep sound nests as --out has them (convert a subset straight into it)")
    ap.add_argument("--snd-map", help="--keep-snd: comma-separated disc images in the --snd run's order (dedupe naming), default the image")
    ap.add_argument("--snd", action="store_true", help="sound banks: nested TRANS_NEST pairs -> snd/NAME.nN.pJ.{vag,idx} + alias.tsv; .das/.drs with kept nests rewritten (LE tables, VAG offsets; sndconv.py; needs cc)")
    ap.add_argument("--ps2", action="store_true", help="models and textures of every .das / .drs from the PS2 BIO4DAT.AFS (ps2swap.py); default --out build/disc_ps2")
    ap.add_argument("--bgm", action="store_true", help="only the music streams: bgm/bio4bgm.sbb + bio4evt.sbb -> bgm/NAME_sNNN.at3 + bgm/index.tsv (sndconv.py; needs cc, ffmpeg, atracdenc)")
    a = ap.parse_args()
    disc = open_disc(a.image)
    STRIP[0] = a.strip
    if a.bgm:
        import sndconv
        sndconv.convert_bgm([disc], a.out)
        return
    if a.ps2:
        ps2_run(disc, a.out if a.out != os.path.join(ROOT, "build", "disc_act") else os.path.join(ROOT, "build", "disc_ps2"), a.only)
        return
    if a.snd:
        snd_run([disc] + [Disc(x) for x in a.extra], a.out)
        return
    MAP = {}
    if a.keep_snd:                               # sound nests as the --snd run left them in --out (like ps2_run)
        import sndconv
        sndconv.load_map([Disc(x) for x in a.snd_map.split(",")] if a.snd_map else [disc], a.out, MAP)   # the nests as --out has them
    if (a.jobs > 1 or a.update) and not a.tags:
        done = run_jobs(disc, a, MAP)
    else:
        done = 0
        for path in sorted(disc.files):
            if a.only and not any(fnmatch.fnmatch(path, o) for o in a.only.split(",")):   # comma-separated globs
                continue
            if a.ge_only and not os.path.exists(os.path.join(a.out, path) + ".ge"):
                continue
            done += convert_one(disc, path, a.out, a.image, MAP)
    print("conv: %s, %d files converted -> %s" % (disc.id, done, a.out))
    if STRIP[0]:
        print("conv: strip: %(models)d models, %(bytes)d bytes cut; models by reason kept:" % STRIP_STATS, gemodel.STRIP_WHY)
    print("conv: GE sidecars: %(lists)d display lists (%(lod)d with a far-view list), %(skipped)d not plain indexed lists; %(tex)d padded textures, %(tex_left)d left to the runtime decode; %(split_verts)d vertices added by splitting, %(tex_pairs)d colour + mask pairs; enemy meshes %(em_tris)d -> %(em_tris_left)d triangles; GE skin data: %(skin_lists)d lists, %(skin_models)d models flagged" % gemodel.STATS)
    print("conv: far-list gate (%.0f px): far %%(far_retry)d retried, %%(far_fail)d kept the near list; far2 %%(far2_retry)d retried, %%(far2_fail)d use the far list" % gemodel.LOD_ERR_PX % gemodel.STATS_GATE)
    if gemodel.BAKE_STATS["models"]:
        print("conv: baked scenery: %(models)d models, %(parts)d parts, %(tris)d -> %(near)d near / %(far)d far triangles, textures %(tex_bytes)d bytes, %(failed)d not baked" % gemodel.BAKE_STATS)
    if gemodel.COUNT:                           # the rooms' triangle counts for the budget (gemodel.ZONE_TRIS)
        json.dump(gemodel.ZONES, open(gemodel.ZONE_JSON, "w"), indent=0, sort_keys=True); print("conv: room triangles ->", gemodel.ZONE_JSON)
    if a.tags:
        for t in sorted(TAGS, key=lambda t: -TAGS[t]):
            print("  %-4s %5d  %s" % (t or "''", TAGS[t], "converted" if t in ENTRY else "kept" if t in NEUTRAL or not t else "BLANKED"))


if __name__ == "__main__":
    sys.exit(main())
