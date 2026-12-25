"""GameCube texture data -> PSP GE native layout, in place (same size), for conv.py's TPL converter.

The GE then samples the game's own copy: no decode, no cache (port/glue/gx.c). The rules below are shared with gx.c
(tex_native): which formats convert, the PSP pixel format, the row pitch and whether the data is swizzled.

  GX format          -> GE format      notes
  0  I4              -> T4             fixed grey CLUT in gx.c
  1  I8              -> T8             fixed grey CLUT
  2  IA4             -> T8             fixed IA4 CLUT (index = a << 4 | i)
  3  IA8             -> 4444
  4  RGB565          -> 5650
  5  RGB5A3          -> 4444
  6  RGBA8           -> 8888
  8  CI4             -> T4             the TPL's CLUT, converted below
  9  CI8             -> T8
  14 CMPR            -> DXT1           GC 2x2 sub-block order -> row-major blocks, LSB-first indices
  (10 C14X2 stays: gx.c decodes it)

Pitch: the GX data is padded to whole tiles (TILE), so a level is pw x ph texels with pw / ph rounded up to the tile;
linear rows of pw texels. A non-DXT level converts only when a row is a multiple of 16 bytes (the GE's texture buffer
granularity); it is swizzled (16-byte x 8-row blocks) when ph is a multiple of 8. Levels convert from 0 while the rule
holds; the rest stay GX.

CLUT (TLUT) data: 16-bit entries -> GE 5650 / 5551 / 4444; the CLUT header's format becomes 0x10 + the GE format
(GX TLUT formats are 0..2, so gx.c can tell)."""
import struct


TILE = {0: (8, 8, 4), 1: (8, 4, 8), 2: (8, 4, 8), 3: (4, 4, 16), 4: (4, 4, 16), 5: (4, 4, 16), 6: (4, 4, 32),
        8: (8, 8, 4), 9: (8, 4, 8), 14: (8, 8, 4)}

REV2 = bytes(((b & 3) << 6) | ((b >> 2 & 3) << 4) | ((b >> 4 & 3) << 2) | (b >> 6) for b in range(256))
NIB = bytes(((b & 15) << 4) | (b >> 4) for b in range(256))


def level_dims(w, h, fmt):
    tw, th, bpp = TILE[fmt]
    pw, ph = (w + tw - 1) // tw * tw, (h + th - 1) // th * th
    return pw, ph, bpp


def native_ok(w, h, fmt):
    """the shared rule: does this level convert (and how): None or (pw, ph, bpp, swizzled)"""
    if fmt not in TILE:
        return None
    pw, ph, bpp = level_dims(w, h, fmt)
    if fmt == 14:
        return pw, ph, bpp, False
    if pw * bpp // 8 % 16:
        return None
    return pw, ph, bpp, ph % 8 == 0


def _untile(src, pw, ph, tw, th, bpp):
    """GX tiles (tw x th texels, row-major tiles) -> linear rows"""
    tb = tw * bpp // 8                       # bytes per tile row
    tsize = tb * th
    row = pw * bpp // 8
    out = bytearray(len(src))
    ntx = pw // tw
    for ty in range(ph // th):
        for tx in range(ntx):
            t = (ty * ntx + tx) * tsize
            for r in range(th):
                o = (ty * th + r) * row + tx * tb
                out[o:o + tb] = src[t + r * tb:t + r * tb + tb]
    return out


def _swizzle(lin, row, ph):
    out = bytearray(len(lin))
    o = 0
    for by in range(ph // 8):
        for bx in range(row // 16):
            for r in range(8):
                i = (by * 8 + r) * row + bx * 16
                out[o:o + 16] = lin[i:i + 16]
                o += 16
    return out


def _px16(lin, fn):
    """map every big-endian 16-bit texel to a little-endian GE value"""
    out = bytearray(len(lin))
    for i in range(0, len(lin), 2):
        v = fn(lin[i] << 8 | lin[i + 1])
        out[i] = v & 255
        out[i + 1] = v >> 8
    return out


def c565(v):
    return (v >> 11) | (v >> 5 & 63) << 5 | (v & 31) << 11


def c5a3_4444(v):
    if v & 0x8000:
        r, g, b, a = v >> 10 & 31, v >> 5 & 31, v & 31, 15      # 555 -> 444 (top bits)
        r, g, b = r >> 1, g >> 1, b >> 1
    else:
        a3 = v >> 12 & 7
        r, g, b, a = v >> 8 & 15, v >> 4 & 15, v & 15, a3 << 1 | a3 >> 2
    return r | g << 4 | b << 8 | a << 12


def c5a3_5551(v):
    return (v >> 10 & 31) | (v >> 5 & 31) << 5 | (v & 31) << 10 | 0x8000


def ia8_4444(v):
    a, i = v >> 8, v & 255
    i >>= 4
    return i | i << 4 | i << 8 | (a >> 4) << 12


C16 = {3: ia8_4444, 4: c565, 5: c5a3_4444}


def level(src, w, h, fmt):
    """one level's GX bytes -> GE bytes (same length), or None when it stays GX"""
    rule = native_ok(w, h, fmt)
    if rule is None:
        return None
    pw, ph, bpp, swz = rule
    if fmt == 14:                                # CMPR -> DXT1
        nbx, nby = pw // 4, ph // 4
        blocks = bytearray(len(src))
        k = 0
        for my in range(ph // 8):
            for mx in range(pw // 8):
                for sb in range(4):
                    bx, by = mx * 2 + (sb & 1), my * 2 + (sb >> 1)
                    o = (by * nbx + bx) * 8
                    blocks[o:o + 8] = src[k:k + 8]
                    k += 8
        out = bytearray(len(blocks))
        out[0::8] = bytes(blocks[4::8]).translate(REV2)      # index rows first, leftmost texel in the low bits
        out[1::8] = bytes(blocks[5::8]).translate(REV2)
        out[2::8] = bytes(blocks[6::8]).translate(REV2)
        out[3::8] = bytes(blocks[7::8]).translate(REV2)
        out[4::8] = blocks[1::8]                             # colour 0, little-endian (RGB565, red high in both)
        out[5::8] = blocks[0::8]
        out[6::8] = blocks[3::8]
        out[7::8] = blocks[2::8]
        return out
    lin = _linear(src, pw, ph, bpp, fmt)
    return _swizzle(lin, pw * bpp // 8, ph) if swz else lin


def _linear(src, pw, ph, bpp, fmt):
    """non-CMPR level: GX tiles -> linear GE rows of pw texels (GE texel order and pixel formats)"""
    tw, th, _ = TILE[fmt]
    if fmt == 6:                                 # RGBA8: per 4x4 tile 32 bytes AR, 32 bytes GB -> RGBA bytes
        lin = bytearray(len(src))
        for ty in range(ph // 4):
            for tx in range(pw // 4):
                t = (ty * (pw // 4) + tx) * 64
                for i in range(16):
                    o = ((ty * 4 + (i >> 2)) * pw + tx * 4 + (i & 3)) * 4
                    lin[o] = src[t + 2 * i + 1]
                    lin[o + 1] = src[t + 32 + 2 * i]
                    lin[o + 2] = src[t + 32 + 2 * i + 1]
                    lin[o + 3] = src[t + 2 * i]
    else:
        lin = _untile(src, pw, ph, tw, th, bpp)
        if bpp == 4:
            lin = bytearray(bytes(lin).translate(NIB))       # GE T4: left texel in the low nibble
        elif bpp == 16:
            lin = _px16(lin, C16[fmt])
    return lin


GE_PSM = {0: 4, 1: 5, 2: 5, 3: 2, 4: 0, 5: 2, 6: 3, 8: 4, 9: 5}   # GE pixel formats (T4 4, T8 5, 4444 2, 5650 0, 8888 3)


def padded(src, w, h, fmt):
    """level 0 of a texture the in-place rule leaves as GX (rows not a multiple of 16 bytes): the GE layout with each
    row padded to 16 bytes, swizzled when the height allows. Returns (psm, pitch in texels, height, swizzled, bytes) or
    None. For the GE sidecars (gemodel.py): the glue binds it instead of decoding at runtime."""
    if fmt not in GE_PSM:
        return None
    pw, ph, bpp = level_dims(w, h, fmt)
    lin = _linear(bytes(src[:pw * ph * bpp // 8]), pw, ph, bpp, fmt)
    row = pw * bpp // 8
    pitch = (row + 15) // 16 * 16
    out = bytearray()
    for y in range(ph):
        out += lin[y * row:(y + 1) * row] + bytes(pitch - row)
    swz = ph % 8 == 0
    return GE_PSM[fmt], pitch * 8 // bpp, ph, swz, bytes(_swizzle(out, pitch, ph) if swz else out)


def level_size(w, h, fmt):
    pw, ph, bpp = level_dims(w, h, fmt)
    return pw * ph * bpp // 8


def texture(d, off, w, h, fmt, levels, end):
    """convert levels [0, levels) in place while the rule holds; returns how many converted"""
    n = 0
    for lv in range(levels):
        lw, lh = max(1, w >> lv), max(1, h >> lv)
        if fmt not in TILE:
            break
        size = level_size(lw, lh, fmt)
        if off + size > end:
            break
        out = level(bytes(d[off:off + size]), lw, lh, fmt)
        if out is None:
            break
        d[off:off + size] = out
        off += size
        n += 1
    return n


def clut(d, off, n, fmt):
    """TLUT entries (big-endian 16-bit) -> GE CLUT in place; returns the new header format (0x10 + GE format)"""
    vals = [d[off + 2 * i] << 8 | d[off + 2 * i + 1] for i in range(n)]
    if fmt == 1:
        fn, ge = c565, 0
    elif fmt == 2 and all(v & 0x8000 for v in vals):
        fn, ge = c5a3_5551, 1
    elif fmt == 2:
        fn, ge = c5a3_4444, 2
    else:
        fn, ge = ia8_4444, 2
    for i, v in enumerate(vals):
        x = fn(v)
        d[off + 2 * i] = x & 255
        d[off + 2 * i + 1] = x >> 8
    return 0x10 + ge


def gx_intensity(src, w, h, fmt):
    """GX I4 / I8 level 0 (tiled, big-endian nibble order) -> w*h intensities 0..255"""
    tw, th, bpp = TILE[fmt]
    pw, ph, _ = level_dims(w, h, fmt)
    out = bytearray(w * h)
    tile = tw * th * bpp // 8
    ntx = pw // tw
    for y in range(h):
        for x in range(w):
            t = (y // th * ntx + x // tw) * tile
            i = (y % th) * tw + x % tw
            if bpp == 4:
                b = src[t + i // 2]
                v = (b >> 4) if i % 2 == 0 else (b & 15)
                out[y * w + x] = v * 17
            else:
                out[y * w + x] = src[t + i]
    return out


def dxt3(dxt1_ge, alpha, w, h):
    """GE DXT1 level (row-major 4x4 blocks: u32 indices, u16 c0, c1) + w*h alpha (0..255) -> GE DXT3: per block the
    DXT1 colour block, then four u16 alpha rows (4 bits per texel, leftmost texel in the low nibble). Colour first:
    alpha first gave rainbow noise on Leon's face and rings on the village cobbles (checked 2026-11-06)."""
    pw, ph = (w + 3) // 4 * 4, (h + 3) // 4 * 4
    nbx = pw // 4
    out = bytearray()
    for by in range(ph // 4):
        for bx in range(nbx):
            k = by * nbx + bx
            out += dxt1_ge[k * 8:k * 8 + 8]
            for r in range(4):
                v = 0
                for c in range(4):
                    x, y = bx * 4 + c, by * 4 + r
                    a = alpha[y * w + x] if x < w and y < h else 255
                    q = (a * 15 + 127) // 255      # round (I4 masks are 17 * n: exact); a > 0 stays > 0 (GX alpha test: GREATER 0)
                    v |= (q or (a > 0)) << (4 * c)
                out += struct.pack("<H", v)
    return bytes(out)



def _cmpr_encode(img, w, h):
    """w*h [r, g, b, a] -> GX CMPR level (tiles of four 4x4 sub-blocks, edge texels repeated into the padding)"""
    import numpy as np
    pw, ph, _ = level_dims(w, h, 14)
    px = np.array(img, dtype=np.int64).reshape(h, w, 4)
    px = px[np.minimum(np.arange(ph), h - 1)][:, np.minimum(np.arange(pw), w - 1)]
    # 8x8 tiles, in each the 4x4 blocks left to right, then down
    return _cmpr_blocks(px.reshape(ph // 8, 2, 4, pw // 8, 2, 4, 4).transpose(0, 3, 1, 4, 2, 5, 6).reshape(-1, 16, 4))


def _cmpr_blocks(px):
    """_cmpr_block for (n, 16, 4) integer texels at once: the same bytes (self_check)"""
    import numpy as np
    big = 1 << 40
    n, rgb = np.arange(len(px)), px[..., :3]
    clear = px[..., 3] < 128
    trans, none = clear.any(1), clear.all(1)
    ax = np.where(clear[..., None], -1, rgb).max(1) - np.where(clear[..., None], big, rgb).min(1)
    proj = (rgb * np.where(none[:, None], 0, ax)[:, None]).sum(-1)
    e0 = rgb[n, np.where(clear, -1, proj).argmax(1)]
    e1 = rgb[n, np.where(clear, big, proj).argmin(1)]
    def c565(e):
        e = np.minimum(np.where(none[:, None], 0, e), 255)
        return (e[:, 0] >> 3) << 11 | (e[:, 1] >> 2) << 5 | e[:, 2] >> 3
    def rgb8(v):
        r, g, b = v >> 11, v >> 5 & 63, v & 31
        return np.stack([r << 3 | r >> 2, g << 2 | g >> 4, b << 3 | b >> 2], -1)
    a, b = c565(e0), c565(e1)
    lo, hi = np.minimum(a, b), np.maximum(a, b)
    same = ~trans & (lo == hi)
    c0 = np.where(trans, lo, hi) + (same & (lo == 0))
    c1 = np.where(trans, hi, lo) - (same & (lo > 0))
    a, b, four = rgb8(c0), rgb8(c1), c0 > c1
    pal = np.stack([a, b, np.where(four[:, None], (2 * a + b) // 3, (a + b) // 2), (a + 2 * b) // 3], 1)
    d = ((rgb[:, :, None] - pal[:, None]) ** 2).sum(-1)
    d[~four, :, 3] = big
    idx = np.where(clear, 3, d.argmin(-1)).reshape(-1, 4, 4)
    out = np.empty((len(px), 8), np.uint8)
    out[:, 0], out[:, 1], out[:, 2], out[:, 3] = c0 >> 8, c0 & 255, c1 >> 8, c1 & 255
    out[:, 4:] = (idx << np.array([6, 4, 2, 0])).sum(-1)
    return out.tobytes()


def pair_mips(colgx, alpha, w, h, nmax=5):
    """colour + mask pair: GX CMPR level 0 + w*h alpha -> (n, GE DXT3 levels 1..n): halved each time while both sides
    stay >= 8. Distant terrain sampled level 0 only thrashed the GE texture cache (2026-11-12)."""
    pw, ph, _ = level_dims(w, h, 14)
    full = _cmpr_rgba(colgx, pw, ph)
    img = [full[y * pw + x][:3] + [alpha[y * w + x]] for y in range(h) for x in range(w)]
    opaque = [p[:3] + [255] for p in img]
    out, n, lw, lh = bytearray(), 0, w, h
    while n < nmax and lw >= 16 and lh >= 16:
        lw, lh = lw // 2, lh // 2
        col = _resize_rgba(opaque, w, h, lw, lh)
        d1 = level(_cmpr_encode(col, lw, lh), lw, lh, 14)
        if d1 is None:
            break
        out += dxt3(d1, [p[0] for p in _resize_rgba([[q[3], q[3], q[3], 255] for q in img], w, h, lw, lh)], lw, lh)
        n += 1
    return n, bytes(out)

def quant_rgba(px, k=256, rounds=8):
    """numpy palette for (n, 4) uint8 RGBA -> (pal (k, 4) uint8, idx (n,) uint8). Exact when there are <= k colours.
    Alpha-0 texels and the others never share an entry (GX alpha test GREATER 0: a > 0 must stay > 0, a = 0 stay 0)."""
    import numpy as np
    px = np.asarray(px, dtype=np.uint8).reshape(-1, 4)
    uniq, inv = np.unique(px, axis=0, return_inverse=True)
    inv = inv.reshape(-1)
    if len(uniq) <= k:
        pal = np.zeros((k, 4), np.uint8); pal[:len(uniq)] = uniq
        return pal, inv.astype(np.uint8)
    zero = uniq[:, 3] == 0
    cnt = np.bincount(inv, minlength=len(uniq)).astype(np.float64)
    pal, idx_u = [], np.zeros(len(uniq), np.int64)
    groups = [g for g in (np.nonzero(zero)[0], np.nonzero(~zero)[0]) if len(g)]
    budget = [max(1, min(len(g), round(k * cnt[g].sum() / cnt.sum()))) for g in groups]
    while sum(budget) > k: budget[int(np.argmax(budget))] -= 1
    for g, kb in zip(groups, budget):
        c, wgt = uniq[g].astype(np.float64), cnt[g]
        scale = np.array([1.0, 1.0, 1.0, 2.0])   # alpha errors weigh double (mask edges)
        x = c * scale
        boxes = [np.arange(len(g))]              # median cut, then weighted k-means
        while len(boxes) < kb:
            j = max(range(len(boxes)), key=lambda b: (np.ptp(x[boxes[b]], axis=0).max() if len(boxes[b]) > 1 else -1) * wgt[boxes[b]].sum())
            b = boxes[j]
            if len(b) < 2: break
            ax = int(np.argmax(np.ptp(x[b], axis=0)))
            o = b[np.argsort(x[b, ax])]
            cw = np.cumsum(wgt[o]); m = int(np.searchsorted(cw, cw[-1] / 2)); m = min(max(m, 1), len(o) - 1)
            boxes[j:j + 1] = [o[:m], o[m:]]
        cen = np.array([(x[b] * wgt[b, None]).sum(0) / wgt[b].sum() for b in boxes])
        for _ in range(rounds):
            a = np.argmin(((x[:, None, :] - cen[None]) ** 2).sum(-1), axis=1)
            for q in range(len(cen)):
                s = a == q
                if s.any(): cen[q] = (x[s] * wgt[s, None]).sum(0) / wgt[s].sum()
        a = np.argmin(((x[:, None, :] - cen[None]) ** 2).sum(-1), axis=1)
        p = np.clip(np.rint(cen / scale), 0, 255).astype(np.uint8)
        if not zero[g[0]]: p[:, 3] = np.maximum(p[:, 3], 1)
        else: p[:, 3] = 0
        idx_u[g] = a + len(pal)
        pal.extend(p)
    out = np.zeros((k, 4), np.uint8); out[:len(pal)] = np.array(pal)
    return out, idx_u[inv].astype(np.uint8)


def pair_t8(colgx, alpha, w, h, nmax=5):
    """colour + mask pair -> (CLUT 256 x 8888 bytes, levels, swizzled GE T8 level 0 + levels 1..) or None. One palette for
    every level (levels nearest-mapped). Same size as the DXT3 copy, no DXT decode in the GE (2026-11-28 order: CLUT
    everywhere). Levels halve while the T8 swizzle holds (w >= 16 bytes, h >= 8)."""
    import numpy as np
    if w & (w - 1) or h & (h - 1) or w < 16 or h < 8:
        return None
    pw, ph, _ = level_dims(w, h, 14)
    full = _cmpr_rgba(colgx, pw, ph)
    img = np.array([full[y * pw + x][:3] + [alpha[y * w + x]] for y in range(h) for x in range(w)], np.uint8)
    pal, idx = quant_rgba(img)
    pf = pal.astype(np.float64)
    out, n, lw, lh = bytearray(_swizzle(idx.tobytes(), w, h)), 1, w, h
    cur = img.astype(np.float64).reshape(h, w, 4)
    while n <= nmax and lw // 2 >= 16 and lh // 2 >= 8:
        lw, lh = lw // 2, lh // 2
        c = cur.reshape(lh, 2, lw, 2, 4)
        a = c[..., 3]
        aw = a.sum((1, 3))
        rgb = np.where(aw[..., None] > 0, (c[..., :3] * a[..., None]).sum((1, 3)) / np.maximum(aw, 1)[..., None], c[..., :3].mean((1, 3)))
        cur = np.concatenate([rgb, (aw / 4)[..., None]], -1)
        q = cur.reshape(-1, 4)
        d = ((q[:, None, :] - pf[None]) ** 2 * np.array([1, 1, 1, 2.0])).sum(-1)
        d[:, pal[:, 3] == 0] += np.where(q[:, 3] > 0, 1e12, 0)[:, None]                 # a > 0 never to a clear entry
        d[:, pal[:, 3] > 0] += np.where(q[:, 3] == 0, 1e12, 0)[:, None]
        out += _swizzle(np.argmin(d, 1).astype(np.uint8).tobytes(), lw, lh)
        n += 1
    return pal.tobytes(), n, bytes(out)


def cmpr_mips(gx0, w, h, nmax=5):
    """single-level CMPR texture (power-of-two sides): GX level 0 -> (n, GE DXT1 levels 1..n), halved while both sides
    stay >= 16 before halving. Without levels the GE samples level 0 for far surfaces and its texture cache thrashes:
    village static textures bound as 8x8 cut the GE time by ~21 ms a frame (device, 2026-11-13)."""
    if w & (w - 1) or h & (h - 1):
        return 0, b""
    pw, ph, _ = level_dims(w, h, 14)
    full = _cmpr_rgba(gx0, pw, ph)
    img = [full[y * pw + x] for y in range(h) for x in range(w)]
    out, n, lw, lh = bytearray(), 0, w, h
    while n < nmax and lw >= 16 and lh >= 16:
        lw, lh = lw // 2, lh // 2
        d1 = level(_cmpr_encode(_resize_rgba(img, w, h, lw, lh), lw, lh), lw, lh, 14)
        if d1 is None or len(d1) != lw * lh // 2:
            break
        out += d1
        n += 1
    return n, bytes(out)


def cmpr_t4(gx0, w, h):
    """single-level CMPR texture -> (palette [[r, g, b, a]] x 16, GE T4 texels swizzled, same size as the DXT1 level) or
    None (sides not powers of two, narrower than 32 or lower than 8). The GE decodes DXT1 slowly: DXT1 sampled as T4
    cut the village GE wait 25 -> 7 ms (device, 2026-11-13). Entry 0 is transparent when the texture has alpha."""
    if w & (w - 1) or h & (h - 1) or w < 32 or h < 8:
        return None
    from quant import quantize
    pw, ph, _ = level_dims(w, h, 14)
    full = _cmpr_rgba(gx0, pw, ph)
    pal, idx = quantize([list(full[y * pw + x]) for y in range(h) for x in range(w)], 16)
    lin = bytes(idx[i] | idx[i + 1] << 4 for i in range(0, w * h, 2))   # low nibble = left texel
    return pal, _swizzle(lin, w // 2, h)


def t4_mips(pal, t4, w, h, nmax=4):
    """swizzled T4 level 0 + its 16-colour palette -> (n, swizzled T4 levels 1..n, the same palette): box-filtered,
    each texel the nearest palette colour. Levels stop where the swizzle no longer fits (w < 32, h < 8): the GE's swizzle
    flag holds for every level. Without them plank walls minified to moire and block noise at 480 x 272 (r103, 2026-11-20)."""
    import numpy as np
    from quant import dither
    pal = np.array(pal, dtype=np.int64)
    b = np.frombuffer(bytes(t4), np.uint8)[:w * h // 2].reshape(h // 8, w // 32, 8, 16).transpose(0, 2, 1, 3).reshape(h, w // 2)   # unswizzled
    img = pal[np.stack([b & 15, b >> 4], -1).reshape(h, w)]
    out, n = bytearray(), 0
    while n < nmax and w // 2 >= 32 and h // 2 >= 8:
        w, h = w // 2, h // 2
        img = (img.reshape(h, 2, w, 2, 4).sum((1, 3)) + 2) >> 2
        idx = ((img[:, :, None] - pal) ** 2).sum(-1).argmin(-1)   # the first of the nearest
        if (pal[:, 3] % 255 == 0).all():                          # not for soft alpha
            idx = np.array(dither(img.reshape(-1, 4).tolist(), pal.tolist(), idx.reshape(-1).tolist(), w)).reshape(h, w)
        idx = idx.astype(np.uint8)
        out += _swizzle((idx[:, 0::2] | idx[:, 1::2] << 4).tobytes(), w // 2, h)
        n += 1
    return n, bytes(out)


# ------------------------------------------------------------------ textures over 512 (the GE samples 512 x 512 at most)
GE_MAX = 512


def _gx_texels(src, pw, ph, fmt):
    """GX level (tiled) -> pw*ph raw texel values (4 / 8 / 16 / 32 bits, RGBA8 as one ARGB value)"""
    tw, th, bpp = TILE[fmt]
    out = [0] * (pw * ph)
    ntx = pw // tw
    tsize = tw * th * bpp // 8
    for y in range(ph):
        for x in range(pw):
            t = (y // th * ntx + x // tw) * tsize
            i = (y % th) * tw + x % tw
            if fmt == 6:                         # AR plane then GB plane per 4x4 tile
                out[y * pw + x] = src[t + 2 * i] << 24 | src[t + 2 * i + 1] << 16 | src[t + 32 + 2 * i] << 8 | src[t + 33 + 2 * i]
            elif bpp == 4:
                b = src[t + i // 2]
                out[y * pw + x] = b >> 4 if i % 2 == 0 else b & 15
            elif bpp == 8:
                out[y * pw + x] = src[t + i]
            else:
                out[y * pw + x] = src[t + 2 * i] << 8 | src[t + 2 * i + 1]
    return out


def _gx_tile(tex, pw, ph, fmt):
    """inverse of _gx_texels"""
    tw, th, bpp = TILE[fmt]
    out = bytearray(pw * ph * bpp // 8)
    ntx = pw // tw
    tsize = tw * th * bpp // 8
    for y in range(ph):
        for x in range(pw):
            t = (y // th * ntx + x // tw) * tsize
            i = (y % th) * tw + x % tw
            v = tex[y * pw + x]
            if fmt == 6:
                out[t + 2 * i], out[t + 2 * i + 1] = v >> 24, v >> 16 & 255
                out[t + 32 + 2 * i], out[t + 33 + 2 * i] = v >> 8 & 255, v & 255
            elif bpp == 4:
                out[t + i // 2] |= v << 4 if i % 2 == 0 else v
            elif bpp == 8:
                out[t + i] = v
            else:
                out[t + 2 * i], out[t + 2 * i + 1] = v >> 8, v & 255
    return out


def _rgb565(v):
    r, g, b = v >> 11, v >> 5 & 63, v & 31
    return (r << 3 | r >> 2, g << 2 | g >> 4, b << 3 | b >> 2)


def _cmpr_rgba(src, pw, ph):
    """GX CMPR level -> pw*ph [r, g, b, a] (8x8 tiles of four 4x4 sub-blocks: c0, c1 big-endian, then four rows of
    2-bit indices, leftmost texel in the top bits)"""
    out = [None] * (pw * ph)
    k = 0
    for ty in range(ph // 8):
        for tx in range(pw // 8):
            for sb in range(4):
                c0, c1 = src[k] << 8 | src[k + 1], src[k + 2] << 8 | src[k + 3]
                a, b = _rgb565(c0), _rgb565(c1)
                if c0 > c1:
                    pal = [a + (255,), b + (255,), tuple((2 * p + q) // 3 for p, q in zip(a, b)) + (255,),
                           tuple((p + 2 * q) // 3 for p, q in zip(a, b)) + (255,)]
                else:
                    pal = [a + (255,), b + (255,), tuple((p + q) // 2 for p, q in zip(a, b)) + (255,), (0, 0, 0, 0)]
                x0, y0 = tx * 8 + (sb & 1) * 4, ty * 8 + (sb >> 1) * 4
                for r in range(4):
                    row = src[k + 4 + r]
                    for c in range(4):
                        out[(y0 + r) * pw + x0 + c] = list(pal[row >> (6 - 2 * c) & 3])
                k += 8
    return out


def _c565(p):
    return (min(255, p[0]) >> 3) << 11 | (min(255, p[1]) >> 2) << 5 | min(255, p[2]) >> 3


def _cmpr_block(px):
    """16 [r, g, b, a] -> one GX CMPR sub-block (8 bytes). Endpoints: the extremes of the colours' projection on their
    widest channel range; three-colour mode with a transparent index when any texel has alpha < 128."""
    trans = any(p[3] < 128 for p in px)
    op = [p for p in px if p[3] >= 128] or [[0, 0, 0, 255]]
    lo = [min(p[i] for p in op) for i in range(3)]
    hi = [max(p[i] for p in op) for i in range(3)]
    ax = [h - l for h, l in zip(hi, lo)]
    proj = [sum(p[i] * ax[i] for i in range(3)) for p in op]
    e0, e1 = op[proj.index(max(proj))], op[proj.index(min(proj))]
    c0, c1 = _c565(e0), _c565(e1)
    if trans:
        if c0 > c1:
            c0, c1 = c1, c0
    else:
        if c0 < c1:
            c0, c1 = c1, c0
        if c0 == c1:                             # one colour: c1 below c0 keeps four-colour mode
            if c1 > 0:
                c1 -= 1
            else:
                c0 += 1
    a, b = _rgb565(c0), _rgb565(c1)
    if c0 > c1:
        pal = [a, b, tuple((2 * p + q) // 3 for p, q in zip(a, b)), tuple((p + 2 * q) // 3 for p, q in zip(a, b))]
    else:
        pal = [a, b, tuple((p + q) // 2 for p, q in zip(a, b))]
    out = bytearray([c0 >> 8, c0 & 255, c1 >> 8, c1 & 255, 0, 0, 0, 0])
    for r in range(4):
        v = 0
        for c in range(4):
            p = px[r * 4 + c]
            if trans and p[3] < 128:
                idx = 3
            else:
                d = [sum((p[i] - q[i]) ** 2 for i in range(3)) for q in pal]
                idx = d.index(min(d))
            v |= idx << (6 - 2 * c)
        out[4 + r] = v
    return out


def _resize_rgba(img, w, h, nw, nh):
    """area average (separable), colour weighted by alpha"""
    if w % nw == 0 and h % nh == 0:              # whole texels only: all sums are exact integers, numpy gives the same result
        import numpy as np
        def shrink(a, k):                        # (rows, n * k, 4) -> (rows, n, 4)
            a = a.reshape(len(a), -1, k, 4)
            ta = a[..., 3].sum(2)
            c = (a[..., :3] * a[..., 3:]).sum(2) / np.maximum(ta, 1)[..., None]
            return (np.concatenate([c, (ta / k)[..., None]], -1) + 0.5).astype(np.int64) * (ta > 0)[..., None]
        mid = shrink(np.array(img, dtype=np.int64).reshape(h, w, 4), w // nw)
        return shrink(mid.transpose(1, 0, 2), h // nh).transpose(1, 0, 2).reshape(-1, 4).tolist()
    def axis(n, nn):
        spans = []
        for j in range(nn):
            a, b = j * n / nn, (j + 1) * n / nn
            ws = []
            i = int(a)
            while i < b and i < n:
                ws.append((i, min(b, i + 1) - max(a, i)))
                i += 1
            spans.append(ws)
        return spans
    def avg(samples):
        tw = sum(wt for _, wt in samples)
        ta = sum(p[3] * wt for p, wt in samples)
        if ta <= 0:
            return [0, 0, 0, 0]
        return [int(sum(p[i] * p[3] * wt for p, wt in samples) / ta + 0.5) for i in range(3)] + [int(ta / tw + 0.5)]
    xs, ys = axis(w, nw), axis(h, nh)
    mid = [avg([(img[y * w + i], wt) for i, wt in xs[x]]) for y in range(h) for x in range(nw)]
    return [avg([(mid[i * nw + x], wt) for i, wt in ys[y]]) for y in range(nh) for x in range(nw)]


def fit512(src, w, h, fmt, cap=None):
    """a GX level 0 wider or taller than 512 -> (nw, nh, GX bytes of nw x nh, same format), or None (format not
    handled). The game's texture coordinates are 0..1 across the texture, so a smaller texture with its header changed
    shows the same picture. CMPR is filtered (decode, area average, DXT1 encode); other formats (palette indices among
    them) take the nearest texel."""
    if fmt not in TILE:
        return None
    cw, ch = cap if isinstance(cap, tuple) else (cap or GE_MAX, cap or GE_MAX)   # (w, h) caps: conv.py half-size textures
    nw, nh = min(w, cw), min(h, ch)
    pow2 = lambda v: v & (v - 1) == 0
    if pow2(nw) and pow2(nh) and not (pow2(w) and pow2(h)):
        # game/texture.cpp wraps (repeat) when both sides are powers of two, else clamps: keep the clamp by staying one
        # tile short of 512 on a side that was resampled
        tw, th, _ = TILE[fmt]
        if w > cw:
            nw -= tw
        else:
            nh -= th
    pw, ph, _ = level_dims(w, h, fmt)
    npw, nph, _ = level_dims(nw, nh, fmt)        # the new level padded to whole tiles: the edge texels repeat
    if fmt == 14:
        full = _cmpr_rgba(src, pw, ph)
        img = [full[y * pw + x] for y in range(h) for x in range(w)]
        return nw, nh, _cmpr_encode(_resize_rgba(img, w, h, nw, nh), nw, nh)
    tex = _gx_texels(src, pw, ph, fmt)
    small = [tex[(min(y, nh - 1) * h // nh) * pw + min(x, nw - 1) * w // nw] for y in range(nph) for x in range(npw)]
    return nw, nh, bytes(_gx_tile(small, npw, nph, fmt))


def self_check():
    """_cmpr_blocks == _cmpr_block on random, one-colour and part-clear blocks"""
    import random
    rnd = random.Random(1)
    blocks = []
    for k in range(4000):
        top = rnd.choice((1, 8, 256))            # narrow ranges: ties, one colour, black
        base = rnd.randrange(257 - top)
        alpha = rnd.choice(((255,), (0,), (0, 127, 128, 255)))
        blocks.append([[base + rnd.randrange(top) for _ in range(3)] + [rnd.choice(alpha)] for _ in range(16)])
    import numpy as np
    assert _cmpr_blocks(np.array(blocks)) == b"".join(bytes(_cmpr_block(b)) for b in blocks)


if __name__ == "__main__":
    self_check()
    print("texconv: ok")
