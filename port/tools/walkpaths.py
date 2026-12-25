#!/usr/bin/env python3
"""Where the room sweep (device/sweep.py) walks: per room the longest straight stretch of the route from the player's spawn point to
the farthest floor he can reach, from the PS2 collision (viewpaths.floor_graph). 2026-12-19: viewpaths.py's own paths know doors in
stage 1 only; elsewhere the sweep put Leon on floors nobody can reach (r201).
usage: RE4_PS2_ISO=DISC.iso walkpaths.py  ->  build/walkpaths.json {"r201": [x, y, z, yaw]} (no entry: walk on from the spawn)"""
import json, math, os, struct, sys
import numpy as np
from multiprocessing import Pool
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import ps2swap, tour, viewpaths    # noqa: E401, E402
LEN, MIN, PL_NOHIT = 9000.0, 2000.0, 0x400000
BODY = 300.0            # mm kept free on both sides of the way
HEIGHTS = (400.0, 900.0)
GRID = 1000.0


def sats(room):
    raw = bytes(ps2swap.afs().get(room + ".dat"))
    _n, rel, ents = ps2swap.parse_body(raw, False)
    out = []
    for k, (tag, _o) in enumerate(ents):
        if tag != "SAT":
            continue
        e = bytes(ps2swap.entry_bytes(raw, ents, rel, k))
        ofs = [0] if e[0] != 0x80 else [x for x in struct.unpack_from("<%dI" % ((struct.unpack_from("<I", e, 4)[0] - 4) // 4), e, 4) if 0 < x < len(e)]
        for o in ofs:
            if e[o] not in (0xFF, 0x20):
                continue
            nv, nn, ne, _, npoly = struct.unpack_from("<5H", e, o + 2)
            v, p = o + 0x14, o + 0x14 + 12 * (nv + nn + ne)
            V = [struct.unpack_from("<3f", e, v + 12 * i) for i in range(nv + nn)]
            P = [(*struct.unpack_from("<4H", e, p + 20 * i), struct.unpack_from("<I", e, p + 20 * i + 16)[0]) for i in range(npoly)]
            out.append((V, [(a, b, c, V[nv + n]) for a, b, c, n, st in P if not st & PL_NOHIT]))
    return out


class Walls:
    def __init__(self, sats):
        # the ground too: under a hill many rooms have a flat floor nobody can get to (r101)
        flat = [((v[a], v[b], v[c]), n) for v, polys in sats for a, b, c, n in polys]
        self.tri, self.normal = np.array([t for t, _ in flat]), np.array([n for _, n in flat])
        self.lo, self.hi = self.tri.min(1), self.tri.max(1)
        self.grid = {}      # (x, z) in GRID squares -> the triangles there
        for n, (lo, hi) in enumerate(zip(self.lo // GRID, self.hi // GRID)):
            if max(hi[0] - lo[0], hi[2] - lo[2]) > 400:     # km-wide catch planes (r333)
                continue
            for x in range(int(lo[0]), int(hi[0]) + 1):
                for z in range(int(lo[2]), int(hi[2]) + 1):
                    self.grid.setdefault((x, z), []).append(n)

    def between(self, p, q, side=0.0):
        """does a wall stand between two places on the floor (side: the line moved to the right by so much)"""
        dx, dz = q[0] - p[0], q[2] - p[2]
        n = math.hypot(dx, dz) or 1.0
        off = np.array((dz / n * side, 0.0, -dx / n * side))
        for h in HEIGHTS:
            a, b = np.array(p) + off + (0, h, 0), np.array(q) + off + (0, h, 0)
            lo, hi = np.minimum(a, b), np.maximum(a, b)
            i = np.array(sorted({n for x in range(int(lo[0] // GRID), int(hi[0] // GRID) + 1)
                                 for z in range(int(lo[2] // GRID), int(hi[2] // GRID) + 1) for n in self.grid.get((x, z), ())}), int)
            i = i[(self.lo[i] <= hi).all(1) & (self.hi[i] >= lo).all(1)]
            if not len(i):
                continue
            t, nrm = self.tri[i], self.normal[i]
            da, db = ((a - t[:, 0]) * nrm).sum(1), ((b - t[:, 0]) * nrm).sum(1)
            k = (da > 0) != (db > 0)
            t, nrm, da, db = t[k], nrm[k], da[k], db[k]
            at = a + (b - a) * (da / (da - db))[:, None]
            e = np.array([(np.cross(t[:, (c + 1) % 3] - t[:, c], at - t[:, c]) * nrm).sum(1) for c in range(3)])
            if ((e.min(0) >= 0) | (e.max(0) <= 0)).any():
                return True
        return False

    def corridor(self, p, q):
        return not any(self.between(p, q, s) for s in (0.0, BODY, -BODY))


def walkable(sats):
    """viewpaths.floor_graph without the steps through a wall or the ground, (node positions, adjacency, Walls)"""
    walls = Walls(sats)
    cen, adj, _ = viewpaths.floor_graph(sats)
    shut = {(n, m) for n, es in adj.items() for m, _w in es if n < m and walls.between(cen[n], cen[m])}
    return cen, {n: [(m, w) for m, w in es if (min(n, m), max(n, m)) not in shut] for n, es in adj.items()}, walls


def stretch(p):
    """(length, x, y, z, yaw) of the longest straight stretch (up to LEN) of a route"""
    best = (0.0,)
    for i in range(len(p)):
        for j in range(i + 1, len(p)):
            dx, dz = p[j][0] - p[i][0], p[j][2] - p[i][2]
            n = math.hypot(dx, dz)
            if n > LEN * 1.05 or any(abs((q[0] - p[i][0]) * dz - (q[2] - p[i][2]) * dx) > 300.0 * n for q in p[i:j]):
                break
            if n > best[0]:
                best = (n, *p[i], math.atan2(dx, dz))
    return best


def one(sp):
    code, x, y, z, _a = sp
    try:
        cen, adj, _ = walkable(sats("r%03x" % code))
        ok = [n for n in range(len(cen)) if len(adj[n]) >= 6]   # open floor
        a = min(ok, key=lambda t: (cen[t][0] - x) ** 2 + 4 * (cen[t][1] - y) ** 2 + (cen[t][2] - z) ** 2)
        b = stretch(viewpaths.smooth([cen[n] for n in viewpaths.farthest(adj, a)]))
        return code, math.dist(cen[a], (x, y, z)), b
    except Exception as ex:
        return code, str(ex), (0.0,)


if __name__ == "__main__":
    res = {}
    with Pool(4) as pool:
        for code, off, b in pool.imap_unordered(one, tour.select()):
            if b[0] >= MIN:
                res["r%03x" % code] = [round(v, 3) for v in b[1:]]
            else:
                print("r%03x: no straight walk (%s, %.0f mm): from the spawn" % (code, off if isinstance(off, str) else "%.0f mm off" % off, b[0]))
    json.dump(res, open(os.path.join(viewpaths.ROOT, "build", "walkpaths.json"), "w"), indent=0, sort_keys=True)
    assert len(res) > 100, "walkpaths: only %d rooms" % len(res)
    print("walkpaths: %d rooms" % len(res))
