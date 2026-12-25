#!/usr/bin/env python3
"""Join-free strips (2026-12-19): the GE has no vertex cache, so every index or vertex of a list is one fetch + transform, and that load
also slows the CPU (docs/performance.md, r208). Our strips are 2-3 triangles long; joining them with repeated indices cost 2 fetches
a triangle pair. The GE goes on reading behind a PRIM command, so separate strips need one command word each and no joins.
cliptab.py calls convert() for every entry of the pak (one offline pass, after gedup.py).

Scenery (PS2 baked colours, GeHead col 2): also no indices. An indexed vertex costs the GE ~190 ns from main RAM, a sequential one ~40
(gebench); r208 went from 43.9 to 33.6 ms a frame on the PSP. Layout: scenery().
Skinned entries (flags 0x10): each batch's vertices in that order, idx_off -> GE words (one PRIM per strip, one for the singles, RET);
SkHead.pad = 1, nvert = vertices, nidx = 3 x triangles."""
import struct
al16 = lambda n: (n + 15) & ~15


def strips(idx):
    """triangle list -> (strips, singles): index lists; every strip starts with the winding of its first triangle"""
    tris = [tuple(idx[t:t + 3]) for t in range(0, len(idx) - 2, 3) if len(set(idx[t:t + 3])) == 3]
    edge, used = {}, [False] * len(tris)
    for t, (a, b, c) in enumerate(tris):
        for e in ((a, b), (b, c), (c, a)):
            edge.setdefault(e, []).append(t)

    def free(t, but=()):
        a, b, c = tris[t]
        return sum(1 for e in ((b, a), (c, b), (a, c)) for u in edge.get(e, ()) if not used[u] and u not in but)

    def walk(st, seen):
        got = []
        while True:
            e = (st[-1], st[-2]) if len(st) & 1 else (st[-2], st[-1])
            best = None
            for t in edge.get(e, ()):
                if not used[t] and t not in seen:
                    f = free(t, seen)
                    if best is None or f < best[0]:
                        best = (f, t)
            if best is None:
                return st, got
            t = best[1]
            seen.add(t); got.append(t)
            st.append(next(v for v in tris[t] if v not in e))
    out, single = [], []
    import heapq
    heap = [(free(t), t) for t in range(len(tris))]
    heapq.heapify(heap)
    while heap:
        d, t0 = heapq.heappop(heap)
        if used[t0]:
            continue
        cur = free(t0)
        if cur > d:
            heapq.heappush(heap, (cur, t0)); continue
        a, b, c = tris[t0]
        st, got = max((walk(list(r), {t0}) for r in ((a, b, c), (b, c, a), (c, a, b))), key=lambda w: len(w[1]))
        for t in got + [t0]:
            used[t] = True
        for t in got + [t0]:
            x, y, z = tris[t]
            for e in ((y, x), (z, y), (x, z)):
                for u in edge.get(e, ()):
                    if not used[u]:
                        heapq.heappush(heap, (free(u), u))
        out.append(st) if got else single.extend(tris[t0])
    return out, single


def strips_in_order(idx):
    """as strips(), but the triangles are drawn in list order (all in strips, no singles)"""
    out = []
    for t in range(0, len(idx) - 2, 3):
        tr = tuple(idx[t:t + 3])
        if len(set(tr)) < 3:
            continue
        turns = (tr, tr[1:] + tr[:1], tr[2:] + tr[:2])
        if out:
            st = out[-1]
            for q in ((st, st[1:] + st[:1], st[2:] + st[:2]) if len(st) == 3 else (st,)):   # a lone triangle may still turn
                e = (q[-1], q[-2]) if len(q) & 1 else (q[-2], q[-1])
                hit = next((x[2] for x in turns if x[:2] == e), None)
                if hit is not None:
                    out[-1] = q + [hit]
                    break
            else:
                out.append(list(tr))
        else:
            out.append(list(tr))
    return out, []


def triangles(sts, single):
    """the triangles drawn, smallest index first (the check)"""
    rot = lambda t: min(t, t[1:] + t[:1], t[2:] + t[:2])
    r = [rot(tuple(single[k:k + 3])) for k in range(0, len(single), 3)]
    for s in sts:
        r += [rot((s[k], s[k + 1], s[k + 2]) if not k & 1 else (s[k + 1], s[k], s[k + 2])) for k in range(len(s) - 2)]
    return sorted(r)


def stream(b, idx, vb, vs, stat):
    """(vertices in draw order, idx into them, strip counts, single vertices) for one level's triangle list"""
    s, one = strips(idx)
    good = [v for t in range(0, len(idx), 3) if len(set(idx[t:t + 3])) == 3 for v in idx[t:t + 3]]
    assert triangles(s, one) == triangles([], good), "strip check"
    order, at, o = [v for x in s for v in x] + one, {}, 0
    for x in s + [one[k:k + 3] for k in range(0, len(one), 3)]:
        for k in range(len(x) - 2):
            at.setdefault(tuple(sorted(x[k:k + 3])), o + k)
        o += len(x)
    new = []
    for t in range(0, len(idx), 3):              # the clip list: the same triangles (and winding) on the copies the strips draw
        tr = idx[t:t + 3]
        if len(set(tr)) == 3:
            p = at[tuple(sorted(tr))]
            new += [p + order[p:p + 3].index(v) for v in tr]
        else:
            new += [0, 0, 0]
    stat["tri"] += len(idx) // 3; stat["new"] += len(order); stat["prim"] += len(s) + bool(one)
    return b"".join(vb[v * vs:v * vs + vs] for v in order), new, [len(x) for x in s], len(one)


def scenery(b, stat):
    """PS2 baked-colour entry -> the stream form (GeHead small bit 2, nv = near vertices):
    head; u32 far vertices, strips | singles << 16 near, far, 0; u16 strip counts near, far; near vertices, idx; far vertices, idx_lod;
    the cell table of cliptab.py. Gone: the colourless copy, position / colour index tables, parents, joined strips."""
    nv, ni, nl, col, _f, small, fl = struct.unpack_from("<IIIBBBB", b, 0)
    nv0 = struct.unpack_from("<I", b, 28)[0]
    vs = 20 if fl & 1 else 16
    oi = 32 + al16(nv * vs) + al16(nv * 2)
    ol = oi + al16(ni * 2)
    o = ol + al16(nl * 2) + (al16((nv - nv0) * 4) if nv > nv0 else 0) + al16(nv * (14 if fl & 1 else 10)) + al16(nv * 2) + (al16(nv * 2) if fl & 1 else 0)
    if fl & 0x94 or not fl & 0x40:
        return None
    assert o + 16 <= len(b), "entry without its strip section: gemodel.py wrote a broken sidecar (2026-12-19)"
    tab = b""
    if small & 2:
        n, magic = struct.unpack_from("<2I", b, len(b) - 8)
        if magic != 0x4B4E4843 or n * 20 + 8 > len(b):
            return None
        tab = b[-(n * 20 + 8):]
    vb = b[32:32 + nv * vs]
    near = stream(b, list(struct.unpack_from("<%dH" % ni, b, oi)), vb, vs, stat)
    far = stream(b, list(struct.unpack_from("<%dH" % nl, b, ol)), vb, vs, stat) if nl else (b"", [], [], 0)
    stat["old"] += sum(min(x, y) for x, y in zip(struct.unpack_from("<2I", b, o), (ni, nl)))
    if any(len(q[0]) // vs > 65535 or len(q[2]) > 4000 or q[3] > 65535 for q in (near, far)):
        stat["kept"] += 1
        return None
    pad = lambda x: x + bytes(-len(x) % 16)
    u16 = lambda x: pad(struct.pack("<%dH" % len(x), *x))
    h = bytearray(b[:32])
    struct.pack_into("<I", h, 0, len(near[0]) // vs); struct.pack_into("<I", h, 28, len(near[0]) // vs)
    h[14] = small | 4; h[15] = fl & ~0x40
    out = bytes(h) + struct.pack("<4I", len(far[0]) // vs, len(near[2]) | near[3] << 16, len(far[2]) | far[3] << 16, 0) + u16(near[2] + far[2]) \
        + pad(near[0]) + u16(near[1]) + pad(far[0]) + u16(far[1]) + tab
    stat["bytes"] += len(out) - len(b)
    return out


def skinned(b, stat):
    """the last section of the entry is the skin section; its place is found from the first batch's offsets"""
    nv, ni, nl, col, _f, _s, fl = struct.unpack_from("<IIIBBBB", b, 0)
    nv0 = struct.unpack_from("<I", b, 28)[0]
    if nv != nv0 or fl & 0x80:
        return None
    nrm = fl & 1
    pv = 14 if nrm else 10
    o = 32 + al16(nv * ((20 if nrm else 16) if col else pv)) + al16(nv * 2) + al16(ni * 2) + al16(nl * 2) + (al16(nv * pv) + al16(nv * 2) if col else 0) + (al16(nv * 2) if nrm else 0)
    if o + 16 > len(b):
        return None
    nf, nlod, un, pad = struct.unpack_from("<4I", b, o)
    nb = nf + nlod
    if not nb or nb > 4096 or un != 1 or pad not in (0, 2) or o + 16 + 40 * nb > len(b):
        return None
    recs, blobs, off = [], [], o + al16(16 + 40 * nb)
    for i in range(nb):
        nw, nvert, nidx, vo, _io, po, *mats = struct.unpack_from("<6I8H", b, o + 16 + 40 * i)
        st = ((nw + 1) & ~1) + (14 if nrm else 10)
        if not 1 <= nw <= 8 or nvert != nidx or nidx % 3 or vo + nvert * st > len(b) or po + nvert * 2 > len(b):
            return None
        pi = struct.unpack_from("<%dH" % nvert, b, po)
        ids, idx = {}, []                        # equal vertices are one corner
        for v in range(nvert):
            idx.append(ids.setdefault((b[vo + v * st:vo + v * st + st], pi[v]), len(ids)))
        s, one = (strips_in_order if pad == 2 else strips)(idx)   # 2: half-transparent layers (hair): another order left holes (2026-12-24)
        lost = [v for t in range(0, nidx, 3) if len(set(idx[t:t + 3])) == 3 for v in idx[t:t + 3]]
        assert triangles(s, one) == triangles([], lost), "skin strip check"
        order, keys = [v for x in s for v in x] + one, list(ids)
        gw = [0x04040000 | len(x) for x in s] + ([0x04030000 | len(one)] if one or not s else []) + [0x0B000000]
        vb = b"".join(keys[v][0] for v in order)
        w = struct.pack("<%dI" % len(gw), *gw)
        p = struct.pack("<%dH" % len(order), *[keys[v][1] for v in order])
        io = off + al16(len(vb)); pp = io + al16(len(w))
        recs.append(struct.pack("<6I8H", nw, len(order), nidx, off, io, pp, *mats))
        for x in (vb, w, p):
            blobs.append(x + bytes(-len(x) % 16))
        off = pp + al16(len(p))
        stat["tri"] += nidx // 3; stat["old"] += nidx; stat["new"] += len(order); stat["prim"] += len(gw) - 1
    h = struct.pack("<4I", nf, nlod, 1, 1) + b"".join(recs)
    out = b[:o] + h + bytes(-len(h) % 16) + b"".join(blobs)
    stat["bytes"] += len(out) - len(b)
    return out


def new_stat():
    return {k: {"ent": 0, "kept": 0, "tri": 0, "old": 0, "new": 0, "prim": 0, "bytes": 0} for k in ("scenery", "skinned")}


def convert(b, stats):
    """a model entry with join-free strips, or b itself (no model list, or already done)"""
    if len(b) < 48:
        return b
    nv, ni, nl, col, frac, small, fl = struct.unpack_from("<IIIBBBB", b, 0)
    lo, hi, nv0 = struct.unpack_from("<3h", b, 16), struct.unpack_from("<3h", b, 22), struct.unpack_from("<I", b, 28)[0]
    if not (3 <= nv <= 65535 and 3 <= ni < 1 << 20 and ni % 3 == 0 and nl % 3 == 0 and nl <= ni and col <= 2 and small <= 3 and nv0 <= nv
            and frac <= 15 and all(x <= y for x, y in zip(lo, hi))):
        return b
    oi = 32 + al16(nv * ((20 if fl & 1 else 16) if col else (14 if fl & 1 else 10))) + al16(nv * 2)
    if oi + ni * 2 > len(b) or max(struct.unpack_from("<%dH" % ni, b, oi)) >= nv:
        return b
    kind = "skinned" if fl & 0x10 else "scenery" if col == 2 else None
    r = kind and (skinned if fl & 0x10 else scenery)(b, stats[kind])
    if not r:
        return b
    stats[kind]["ent"] += 1
    return r


def report(stats):
    return "; ".join("%s %d entries, %d triangles, vertices %d -> %d (%.2f -> %.2f a triangle), %d prims, %+d KB, %d kept" % (
        k, s["ent"], s["tri"], s["old"], s["new"], s["old"] / max(1, s["tri"]), s["new"] / max(1, s["tri"]), s["prim"], s["bytes"] >> 10, s["kept"]) for k, s in stats.items())


if __name__ == "__main__":                      # the check: a 2 x 1 quad strip and a lone triangle
    s, one = strips([0, 1, 2, 2, 1, 3, 2, 3, 4, 4, 3, 5, 6, 7, 8])
    assert len(s) == 1 and len(s[0]) == 6 and len(one) == 3 and triangles(s, one) == [(0, 1, 2), (1, 3, 2), (2, 3, 4), (3, 5, 4), (6, 7, 8)], (s, one)
    q = [6, 7, 8, 0, 1, 2, 2, 1, 3, 2, 3, 4, 9, 8, 7]
    s, one = strips_in_order(q)
    assert not one and [len(x) for x in s] == [3, 5, 3] and triangles(s, one) == triangles([], q), s
    assert [min(x) for x in s] == [6, 0, 7], s
    print("strips: ok")
