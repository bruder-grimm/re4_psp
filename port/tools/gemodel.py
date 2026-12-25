"""Model display lists -> GE-ready geometry, offline (conv.py model_bin), written as sidecar files next to the converted
disc files: <file>.ge. The glue (port/glue/gx.c dl_draw) looks a part up there the first time it is drawn and builds
nothing at runtime.

The vertex setup is the one trans.cpp commonModelTrans gives every model part: all attributes indexed (u16), in
GX attribute order position (9), normal (10), colour (11, only with model flag bit 31), texcoord 0 (13); positions s16
at fraction `shift`; texcoords u16 frac 15, or s16 frac 8 with flag bit 31; colours RGBA8. Each list becomes one
indexed triangle list over its distinct (position, colour, texcoord) triples, in the same order gx.c used to build it.

The PSP GE drops a whole triangle when a vertex lands outside its 4096-pixel window (it clips only at the near
plane), so near the camera big triangles vanish (the ground of r101). Triangles with an edge over SPLIT world units
are split at edge midpoints here; the added vertices (nv0..nv) record their two parents so the glue can average the
per-frame data (skinned positions, the game's lit colours). The far-view list keeps the original triangles.

Per entry (little-endian, sections 16-aligned):
  u32 nv, ni, ni_lod; u8 col, frac, small, flags; s16 bmin[3], bmax[3]; u32 nv0
               col: 1 = vertex colours, 2 = PS2 baked colours (128 = 1.0: gx/model_renderer.inl draws them unlit, doubled)
               flags: 0x20 = the part is too big to split (stays whole: gx.c's guard-band clipper handles it in every view), 1 = normals (and nidx), 2 = texcoords s16 frac 8 stored as u16 + 32768 (else u16 frac 15 as is)
  vb[nv]       GE vertices: u16 u, v; [u32 abgr]; [s8 nx, ny, nz, 0]; s16 x, y, z; [0 with colour]   (the static
               positions; the normal is the model's, scaled to length 127, for PSP GE lighting; 14/10 bytes, 20/16 coloured)
  pidx[nv]     u16 position index per vertex (skinned parts gather their per-frame positions with it)
  idx[ni]      u16 triangle indices
  idx_lod[ni_lod]  RE4 Lite: a coarser list for far views (vertex clustering on a grid), 0 when not worth it
  vb_plain[nv] coloured models only (col): the same vertices without the colour (u16 u, v; [s8 n[3], 0]; s16 x, y, z), for
               draws whose colour combiner does not use the vertex colour
  par[nv-nv0]  u16 parent pair per added vertex (when nv > nv0)
  cidx[nv]     coloured models only: u16 colour index per vertex. The game lights the colour array at runtime (the file
               holds unlit colours), so the glue copies the live colours in (game data, not a format conversion)
  nidx[nv]     with normals only: u16 normal index per vertex (skinned parts gather the game's skinned normals)
  skin section (flags bit 0x10, GE skinned parts only: skinned models without shape data, not split; the plain layout: no colours):
               u32 nb_full, nb_lod, 0, 0; {u32 nw, nvert, nidx, vb_off, idx_off, pidx_off; u16 mats[8] (0xFFFF = slot unused)}[nb_full + nb_lod]
               (40 bytes each, offsets from the entry start; the full list's batches first, then idx_lod's); per batch:
               vb (nvert x [u8 weight[nw] (128 = 1.0), padded to even; u16 u, v; s8 n[3], 0; s16 x, y, z]: one-hot weights, local to the
               batch's nw <= 8 palette matrices mats[]), idx (u16 local), pidx (u16: the model's position index per batch
               vertex, for the self check). The model's flag bit 0x10000000 is set when every list of it has this section.
Sidecar: "GESC", u32 version, u32 count, u32 0; {u32 k1, k2, offset, size}[count] sorted; the entries.
k1: FNV-1a of the display list bytes; k2: FNV-1a of the first min(4, nVtx) vertices (8 bytes each) and the first
texcoord (4 bytes) of the model, as the glue sees them in memory (converted, little-endian)."""
import heapq
import os
import struct

VERSION = 3                     # 2: normals in the vertices, nidx; 3: u16 texcoords, normals + nidx only where lit (2026-11-07)
LOD_GRID = 24                   # 2026-11-07: was 10 (a 1284-triangle r101 hill became 22 triangles, its texture smeared at 14000+ units)
LOD_MIN_TRIS = 50              # 2026-11-20: was 300 (grid clustering wrecked small parts; the seam-safe quadric does not)
LOD_KEEP = float(os.environ.get("GEMODEL_LOD_KEEP", "0.35"))   # far list: share of the triangles kept (user: 25-50 %, 2026-11-20)
BASE_KEEP = float(os.environ.get("GEMODEL_BASE_KEEP", "0.7"))   # near list: share of the original triangles (user 2026-11-20); LOD_KEEP / LOD2_KEEP stay shares of the original
LOD2_KEEP = float(os.environ.get("GEMODEL_LOD2_KEEP", "0.03"))   # super-low far2 list past gx.c dl_lod2_dist (user 2026-11-20: no distance cull)
NEAR_DIST, LOD_DIST, LOD2_DIST = 3000.0, 8000.0, 20000.0   # near: the usual camera distance; gx.c dl_lod_dist / dl_lod2_dist: where far / far2 start (_decimate's hmax and the gate)
SMALL = 12000.0
NOSPLIT_GROW = float(__import__("os").environ.get("GEMODEL_NOSPLIT_GROW", "2"))   # 2026-11-12: 8 removed the CPU clipper (7 % of a village frame) but the extra vertices cost the GE more (device 18.8 -> 14.5 fps)
# 2026-12-16 (untested, off by default): a part that stays whole (nosplit) is split again with this coarser edge limit
# (world units, e.g. 6000) instead of not at all. 0 = off, same output as before.
NOSPLIT_SPLIT = float(__import__("os").environ.get("GEMODEL_NOSPLIT_SPLIT", "0"))
SEAL_MM = float(__import__("os").environ.get("GEMODEL_SEAL", "3"))   # _seal; 0.25 pixel at 5 m
SPLIT = float(__import__("os").environ.get("GEMODEL_SPLIT", "1800"))   # world units (~mm): the longest edge kept. 2026-11-07: 2500 (was off): the GE drops a triangle with a vertex outside its 4096-pixel window; on r101's path that left hill / ground holes (gxdbg 400000 1 pop detector; README 2026-11-07)
SCALE = {}              # (id(data), model offset) -> the scale the room places it with (conv.py smd)

ENTRIES = {}            # (k1, k2) -> entry bytes, for the file being converted
# Baked scenery (2026-11-13, user: near 50 mm / far 200 mm; under 2000 triangles 100 / 400): st*/ models that are not
# skinned are reduced per part without regard to texture seams (one vertex per position) and each part gets its own
# texture with the light painted in (bake.py; needs numpy: run conv.py with "uv run --with numpy python").
# GEMODEL_BAKE=1 turns the bake on. Off by default since 2026-11-13: it read zero vertex colours and black textures for
# most r101 models (scenery drawn black; README). Off: the old path (budgets, game textures).
BAKE = _env_bake = __import__("os").environ.get("GEMODEL_BAKE", "0") != "0"
_benv = __import__("os").environ.get
BAKE_NEAR, BAKE_FAR, BAKE_SMALL, BAKE_SMALL_NEAR, BAKE_SMALL_FAR = float(_benv("GEMODEL_BAKE_NEAR", "150")), float(_benv("GEMODEL_BAKE_FAR", "600")), 2000, 100, 400
BAKE_TEXEL, BAKE_MAX = 60.0, 128   # model units (~mm) per baked texel, atlas side 16..BAKE_MAX per part (25 / 256: 10 MB for r100 + r101)
BAKE_ROUND = float(_benv("GEMODEL_BAKE_ROUND", "0.08"))      # a part's tolerance is at most 8 % of its diagonal (2026-11-13: was 4 %) (small round things keep their shape)
BAKE_LEAF_FAR = float(_benv("GEMODEL_BAKE_LEAF_FAR", "0.3"))   # card parts: far list keeps the biggest pieces, this share of the triangles
BAKE_FOLIAGE = 400      # parts of tiny separate cards, or with a mostly cut-out texture: near 400 mm
WORKS = {}              # model offset -> (big-endian copy of its room file, its TPL offset in it) (conv.py smd)
TPLS = []               # (offset, texture count, big-endian copy) of every TPL of the file (conv.py tpl_entry)
PENDING = []            # scenery models waiting for sidecar(): their TPL may come after them
BAKE_STATS = {"models": 0, "parts": 0, "tris": 0, "near": 0, "far": 0, "tex_bytes": 0, "failed": 0}


def begin_file():
    ENTRIES.clear(); WORKS.clear(); TPLS.clear(); PENDING.clear()
FILE = ""               # the disc path being converted (conv.py)
# 2026-11-19 (user): full source meshes by default; the 50k on-screen triangle budget is kept at run time (gx/render_options.inl nr_budget_frame).
# The zone / per-model decimation (r100 kept 15 %, r101 17 %: broken ground, missing trees, spikes, square wheels) only with GEMODEL_REDUCE=1.
REDUCE = __import__("os").environ.get("GEMODEL_REDUCE", "0") == "1"
EM_KEEP = float(__import__("os").environ.get("GEMODEL_EM_KEEP", "0.6" if REDUCE else "1"))   # RE4 Lite: enemy meshes (em/em*, skinned, no face morph) keep 60 % of their triangles; GEMODEL_EM_KEEP=1 turns it off
UV_TOL = float(__import__("os").environ.get("GEMODEL_UV_TOL", "0.03"))   # _decimate: texcoord error a collapse may cause (share of the texture)
ST_KEEP = float(__import__("os").environ.get("GEMODEL_ST_KEEP", "0.5"))   # 2026-11-12: static scenery (st*/, not skinned) keeps 50 %: GE triangle rate is the PSP frame limit
# Triangle budgets (user, 2026-11-13): Leon ~4500 per model, enemies / NPCs ~2500 per model, a room (all st*/rNNN*
# files together) ~15000. Rooms are sized by a count pass first: GEMODEL_COUNT=1 conv.py ... --only "st*" --out SCRATCH
# writes build/zone_tris.json; the real conversion reads it (no file: ST_KEEP).
_env = __import__("os").environ
HERO_TRIS, NPC_TRIS, ZONE_TRIS = int(_env.get("GEMODEL_HERO", "4500")), int(_env.get("GEMODEL_NPC", "2500")), int(_env.get("GEMODEL_ZONE", "15000"))
COUNT = bool(_env.get("GEMODEL_COUNT"))
ZONE_JSON = __import__("os").path.join(__import__("os").path.dirname(__file__), "..", "..", "build", "zone_tris.json")
ZONES = {}              # room -> [triangles in parts too small to decimate (< 50), the rest]
DEC_MIN = 50            # _decimate leaves smaller parts alone
COMP_KEEP = 24          # connected pieces of up to this many triangles are never reduced (planks, foliage cards)
FIXED = set()           # positions (model coordinates) used by two or more parts of the model being converted: _decimate keeps
                        # them, so neighbouring parts still meet (sliding them along open edges cracked r100 / r101 ground, 2026-11-13)
_env = __import__("os").environ
LAYERED = {}            # (id(data), model offset) -> {position: gap to the next surface of the room, in the model's units} (layers())
LAYER = {}              # that of the model being converted: _decimate keeps the positions whose gap is smaller than two surfaces may move
LAYER_MM = 400.0        # gaps looked for: a far2 list may move a surface by 170 mm (LOD_ERR_PX at LOD2_DIST). The wall came through the dirt glued
                        # onto it (r106, 2026-12-23)



def zone(path):
    import re
    m = re.match(r"(st\w*/r[0-9a-z]{3})", path)
    return m.group(1) if m else None


def _zone_keep(path):
    if not hasattr(_zone_keep, "tab"):
        import json, os
        _zone_keep.tab = json.load(open(ZONE_JSON)) if os.path.exists(ZONE_JSON) else {}
    small, big = _zone_keep.tab.get(zone(path), (0, 0))
    if not big:
        return ST_KEEP
    return max(0.1, min(1.0, (ZONE_TRIS - small) / big))


EM_LOD_GRID, EM_LOD_MIN, EM_LOD_KEEP = 8, 60, 0.3  # RE4 Lite: enemy parts' far-view list (gx.c dl_lod_dist), coarser than scenery
STATS = {"lists": 0, "skipped": 0, "lod": 0, "tex": 0, "tex_left": 0, "split_verts": 0, "tex_pairs": 0, "em_tris": 0, "em_tris_left": 0, "skin_lists": 0, "skin_models": 0, "strip_idx": 0, "list_idx": 0}


def fnv(data, h=0x811C9DC5):
    """FNV-1a, 32 bit"""
    data = bytes(data)
    return _decim_lib().fnv(data, len(data), h)


def _pad(b):
    return b + bytes(-len(b) % 16)


def _lod(nv, idx, pos, bmin, bmax, grid=LOD_GRID, min_tris=LOD_MIN_TRIS):
    """gx.c's old dl_lod: grid clustering, the vertex nearest each cell's centre of mass represents it"""
    if len(idx) // 3 < min_tris:
        return []
    ext = max(1, max(bmax[k] - bmin[k] for k in range(3)))
    cell = ext // grid + 1
    keys, cl, acc = {}, [0] * nv, []
    for i in range(nv):
        x, y, z = pos[i]
        key = ((x - bmin[0]) // cell, (y - bmin[1]) // cell, (z - bmin[2]) // cell)
        c = keys.get(key)
        if c is None:
            c = keys[key] = len(acc)
            acc.append([0.0, 0.0, 0.0, 0])
        cl[i] = c
        a = acc[c]
        a[0] += x; a[1] += y; a[2] += z; a[3] += 1
    best, bd = [0] * len(acc), [3.4e38] * len(acc)
    for i in range(nv):
        c = cl[i]
        a = acc[c]
        n = a[3]
        x, y, z = pos[i]
        dx, dy, dz = x - a[0] / n, y - a[1] / n, z - a[2] / n
        d = dx * dx + dy * dy + dz * dz
        if d < bd[c]:
            bd[c], best[c] = d, i
    out = []
    for t in range(0, len(idx) - 2, 3):
        a, b, c = cl[idx[t]], cl[idx[t + 1]], cl[idx[t + 2]]
        if a == b or b == c or a == c:
            continue
        out += (best[a], best[b], best[c])
    return out if out and len(out) < len(idx) * 7 // 10 else []


def _surf_err(ia, ib, pos, step):
    """largest two-sided distance between two triangle lists over the same positions (both surfaces sampled every `step`
    units, nearest sample in the other one; error up to ~step): catches lost branches, detached chunks, collapsed parts"""
    import numpy as np
    from scipy.spatial import cKDTree
    P = np.asarray(pos, dtype=np.float64)
    def samples(ix):
        T = P[np.asarray(ix, dtype=np.int64).reshape(-1, 3)]
        a, b, c = T[:, 0], T[:, 1], T[:, 2]
        L = np.maximum(np.linalg.norm(b - a, axis=1), np.maximum(np.linalg.norm(c - b, axis=1), np.linalg.norm(a - c, axis=1)))
        n = np.clip(np.ceil(L / step), 1, 24).astype(np.int64)
        out = [P[np.unique(ix)]]
        for k in np.unique(n):
            sel = n == k
            w = np.array([(i, j, k - i - j) for i in range(k + 1) for j in range(k + 1 - i)], dtype=np.float64) / k
            out.append((w[:, 0, None, None] * a[sel] + w[:, 1, None, None] * b[sel] + w[:, 2, None, None] * c[sel]).reshape(-1, 3))
        return np.concatenate(out)
    sa, sb = samples(ia), samples(ib)
    return max(cKDTree(sb).query(sa)[0].max(), cKDTree(sa).query(sb)[0].max())


def _surf_ok(ia, ib, pos, step, limit):
    """_surf_err(ia, ib, pos, step) <= limit; in C (decim.c surf_ok) for integer positions"""
    if os.environ.get("RE4_DECIM_PY") or not isinstance(pos[0][0], int):
        return _surf_err(ia, ib, pos, step) <= limit
    import numpy as np
    A = np.ascontiguousarray(ia, dtype=np.int32); B = np.ascontiguousarray(ib, dtype=np.int32)
    Pn = np.ascontiguousarray(pos, dtype=np.int32).reshape(-1)
    return bool(_decim_lib().surf_ok(A.ctypes.data, len(A), B.ctypes.data, len(B), Pn.ctypes.data, float(step), float(limit)))


LOD_ERR_PX = 2.0                 # 2026-11-21 (user: broken far2 tree, "no test?"): a far list may move the surface by at most this many pixels at its switch distance
LOD_PX_PER_UNIT = 235.0          # screen px of 1 unit at depth 1 (480 px wide, the game's fov): px = size * 235 / depth
STATS_GATE = {"far_retry": 0, "far_fail": 0, "far2_retry": 0, "far2_fail": 0}


def _far_gated(idx, pos, vtx, triples, keep, min_tris, unit, dist, small=False, cap=1.0, uv=None, uvtol=0.0, attr=None):
    """_far with a quality gate: the reduced list must stay within LOD_ERR_PX of the near list at view depth `dist`
    (units: `unit` per game unit). On failure the share doubles up to `cap`; past that: [] (caller falls back)."""
    tol = LOD_ERR_PX * dist / LOD_PX_PER_UNIT * unit   # _decimate's hmax; the gate allows its sampling slack (1.4x)
    k = "far2" if small else "far"
    while True:
        out = _far(idx, pos, vtx, triples, keep, min_tris, small, hmax=tol, uv=uv, uvtol=uvtol, attr=attr)
        if not out or _surf_ok(idx, out, pos, tol / 3, tol * 1.4):
            return out
        if keep >= cap:
            STATS_GATE[k + "_fail"] += 1
            return []
        STATS_GATE[k + "_retry"] += 1
        keep = min(cap, keep * 2)
        while keep < cap and int(len(idx) // 3 * keep) < len(out) // 3:   # the reduction stopped by itself above this share: same list again
            keep = min(cap, keep * 2)


def _far(idx, pos, vtx, triples, keep, min_tris, small=False, hmax=None, uv=None, uvtol=0.0, attr=None):
    """Far list (2026-11-20): seam-safe quadric collapse (_decimate) to `keep` of the triangles. The old grid clustering
    (_lod) merged seam vertices that share a position but not a UV, so far walls showed smeared / wrong texels (r103 house)."""
    if len(idx) // 3 < min_tris:
        return []
    bone = [struct.unpack_from("<h", vtx, t[0] * 8 + 6)[0] for t in triples]
    weld = {}
    pid = [weld.setdefault((pos[v], bone[v]), len(weld)) for v in range(len(pos))]
    dec = lambda h: _decimate(list(idx), pos, pid, bone, keep, dmin=8 if small else None, hmax=h, uv=uv, uvtol=uvtol * (3 if small else 2) if attr else uvtol, attr=attr, comp=0 if attr else COMP_KEEP)
    out = dec(hmax) if small or attr or not hmax else _keep_thin(idx, [lambda: dec(hmax), lambda: dec(hmax / 4)], pos, pid, bone, THIN_FAR, hmax * hmax / 4)
    # attr = scenery (2026-12-19): small pieces shrink too (hmax keeps them in place; r219's fences and chandeliers are only such
    # pieces), the texture may slide 2-3 x UV_TOL, and a far list pays off from 15 % fewer triangles
    return out if out and len(out) < len(idx) * (1 if small else 85 / 100 if attr else 7 / 10) else []


def _quadric(a, b, c, area=True):
    """the plane quadric of triangle a, b, c (area weighted, or 1 per plane), as the 10 upper entries of a 4x4"""
    ux, uy, uz = b[0] - a[0], b[1] - a[1], b[2] - a[2]
    vx, vy, vz = c[0] - a[0], c[1] - a[1], c[2] - a[2]
    nx, ny, nz = uy * vz - uz * vy, uz * vx - ux * vz, ux * vy - uy * vx
    ln = (nx * nx + ny * ny + nz * nz) ** .5
    if ln < 1e-9:
        return None
    w = ln * .5 if area else 1.0
    nx, ny, nz = nx / ln, ny / ln, nz / ln
    d = -(nx * a[0] + ny * a[1] + nz * a[2])
    return [w * q for q in (nx * nx, nx * ny, nx * nz, nx * d, ny * ny, ny * nz, ny * d, nz * nz, nz * d, d * d)]


def _strips(idx):
    """triangle list -> one indexed GE triangle strip. Strips start at the unused triangle with the fewest unused
    neighbours, take the longest of its three rotations, and are joined by two repeated indices (degenerate triangles).
    A strip that starts at an odd position starts with its first two vertices swapped instead of a pad index (GE strips
    flip every second triangle, so the winding is kept). The GE has no vertex cache: indices = vertex fetches.
    2026-11-13: r101 252k list indices -> 207k (the old forward walk from input order: 244k)."""
    tris = [tuple(idx[t:t + 3]) for t in range(0, len(idx) - 2, 3) if len(set(idx[t:t + 3])) == 3]
    n = len(tris)
    edge = {}
    for t, (a, b, c) in enumerate(tris):
        for e in ((a, b), (b, c), (c, a)):
            edge.setdefault(e, []).append(t)
    used = [False] * n
    def nb(t):                                   # unused triangles across t's edges (either direction: any later walk)
        a, b, c = tris[t]
        return sum(1 for e in ((b, a), (c, b), (a, c)) for u in edge.get(e, ()) if not used[u])
    heap = [(nb(t), t) for t in range(n)]
    heapq.heapify(heap)
    def walk(first, par):
        st, got, tmp = list(first), [], set()
        while True:
            m = len(st) - 2 + par                    # the global parity of the next triangle
            e = (st[-2], st[-1]) if m % 2 == 0 else (st[-1], st[-2])
            best = None
            for t in edge.get(e, ()):
                if not used[t] and t not in tmp and (best is None or nb(t) < nb(best)):
                    best = t
            if best is None:
                return st, got
            tmp.add(best); got.append(best)
            a, b, c = tris[best]
            st.append(c if (a, b) == e else a if (b, c) == e else b)
    out = []
    while heap:
        d, t0 = heapq.heappop(heap)
        if used[t0]:
            continue
        cur = nb(t0)
        if cur > d:                              # stale entry (lazy heap: degrees only fall)
            heapq.heappush(heap, (cur, t0)); continue
        used[t0] = True
        pos = len(out) + (2 if out else 0)       # where this strip's first vertex lands
        par = pos % 2
        a, b, c = tris[t0]
        best = None
        for r in ((a, b, c), (b, c, a), (c, a, b)):
            first = (r[1], r[0], r[2]) if par else r
            st, got = walk(first, par)
            if best is None or len(got) > len(best[1]):
                best = (st, got)
        st, got = best
        for t in got:
            used[t] = True
        for t in got + [t0]:                     # neighbours' degrees fell: refresh their heap keys
            x, y, z = tris[t]
            for e in ((y, x), (z, y), (x, z)):
                for u in edge.get(e, ()):
                    if not used[u]:
                        heapq.heappush(heap, (nb(u), u))
        if out:
            out += [out[-1], st[0]]
        out += st
    return out


def _strip_tris(st):
    """the triangles of a strip (degenerates dropped), rotated to the smallest first index: for the check"""
    r = []
    for i in range(len(st) - 2):
        t = (st[i], st[i + 1], st[i + 2]) if i % 2 == 0 else (st[i + 1], st[i], st[i + 2])
        if len(set(t)) == 3:
            k = t.index(min(t))
            r.append(t[k:] + t[:k])
    return sorted(r)


def _list_tris(idx):
    r = []
    for t in range(0, len(idx) - 2, 3):
        x = tuple(idx[t:t + 3])
        if len(set(x)) == 3:
            k = x.index(min(x))
            r.append(x[k:] + x[:k])
    return sorted(r)


_DECIM = [None]


def _decim_lib():
    """decim.c built once into build/bin (same compiler flags every time: no FMA, so the float math matches Python's)"""
    if _DECIM[0] is None:
        import ctypes, subprocess, sys
        src = os.path.join(os.path.dirname(os.path.abspath(__file__)), "decim.c")
        lib = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "build", "bin",
                           "libdecim" + (".dylib" if sys.platform == "darwin" else ".so"))
        if not os.path.exists(lib) or os.path.getmtime(lib) < os.path.getmtime(src):
            os.makedirs(os.path.dirname(lib), exist_ok=True)
            tmp = "%s.%d" % (lib, os.getpid())         # workers may build at the same time: build apart, then rename
            subprocess.run(["cc", "-O2", "-ffp-contract=off", "-shared", "-fPIC", "-o", tmp, src, "-lm"], check=True)
            os.replace(tmp, lib)
        L = ctypes.CDLL(lib)
        p = ctypes.c_void_p
        L.decimate.restype = ctypes.c_int
        L.decimate.argtypes = [ctypes.c_int, p, ctypes.c_int, p, p, ctypes.c_int, p, p, ctypes.c_double, p, ctypes.c_long,
                               ctypes.c_int, ctypes.c_double, p]
        L.fnv.restype = ctypes.c_uint32
        L.fnv.argtypes = [ctypes.c_char_p, ctypes.c_long, ctypes.c_uint32]
        L.split.restype = ctypes.POINTER(ctypes.c_int)
        L.split.argtypes = [p, ctypes.c_int, p, p, ctypes.c_int, ctypes.c_double, p]
        L.split_free.argtypes = [p]
        L.pieces.restype = None
        L.pieces.argtypes = [p, ctypes.c_int, p, ctypes.c_int, ctypes.c_int, p]
        L.layers.restype = ctypes.c_int
        L.layers.argtypes = [ctypes.c_int, p, ctypes.c_double, p, p]
        L.surf_ok.restype = ctypes.c_int
        L.surf_ok.argtypes = [p, ctypes.c_int, p, ctypes.c_int, p, ctypes.c_double, ctypes.c_double]
        _DECIM[0] = L
    return _DECIM[0]


def _fixed(q, hmax):
    """position q must stay in a list whose surfaces may move by hmax"""
    return q in FIXED or hmax is not None and LAYER.get(q, 1e9) < 2 * hmax


def _decimate_c(idx, pos, pid, bone, target, comp, hmax, uv, uvtol):
    """_decimate's collapse loop in C (decim.c). idx: the (merged) list; returns the triangles with None for removed ones"""
    import numpy as np
    nt = len(idx) // 3
    I = np.ascontiguousarray(idx[:nt * 3], dtype=np.int32)
    Pn = np.ascontiguousarray(pos, dtype=np.int32).reshape(-1)
    assert len(Pn) == 3 * len(pos) and all(isinstance(c, int) for c in pos[0]), "decim.c needs integer positions"
    PI = np.ascontiguousarray(pid, dtype=np.int32)
    B = np.ascontiguousarray(bone, dtype=np.int32)
    U = np.ascontiguousarray(uv, dtype=np.float64).reshape(-1) if uv is not None else None
    Fx = np.ascontiguousarray([_fixed(q, hmax) for q in pos], dtype=np.uint8)
    out = np.empty(nt * 3, dtype=np.int32)
    _decim_lib().decimate(nt, I.ctypes.data, len(pos), Pn.ctypes.data, PI.ctypes.data, int(PI.max()) + 1 if len(PI) else 0,
                          B.ctypes.data, U.ctypes.data if U is not None else None, float(uvtol), Fx.ctypes.data, int(target),
                          int(comp), float(hmax) if hmax is not None else -1.0, out.ctypes.data)
    o = out.reshape(-1, 3).tolist()
    return [t if t[0] >= 0 else None for t in o]


THIN_NEAR, THIN_FAR = 0.9, 0.8   # share of its surface a limb or a slim piece must keep (near list / far list of characters and weapons)


def _keep_thin(idx, reduced, pos, pid, bone, share, tiny):
    """2026-12-22 (user: models look weirdly thin): _decimate's hmax lets a surface move 25 mm (near list), 68 mm (far), so a
    slimmer tube (pitchfork handle, gun barrel, chain, fence rail) could collapse into a flat sliver. idx: the full list;
    reduced: functions that return reduced lists, the coarsest first. Every connected piece takes the first one in which each
    of its bones keeps `share` of its surface, else its full triangles. tiny: a smaller loss (area) does not count."""
    import numpy as np
    I, PI, B = (np.ascontiguousarray(a, dtype=np.int32) for a in (idx, pid, bone))
    lab = np.empty(len(pos), dtype=np.int32)
    _decim_lib().pieces(I.ctypes.data, len(I), PI.ctypes.data, len(pos), int(PI.max()) + 1, lab.ctypes.data)
    P = np.asarray(pos, dtype=np.float64)
    region = np.unique(lab.astype(np.int64) << 16 | (B & 0xFFFF), return_inverse=True)[1]   # (piece, bone) of each vertex

    def surface(T):
        p = P[T]
        a = np.linalg.norm(np.cross(p[:, 1] - p[:, 0], p[:, 2] - p[:, 0]), axis=1) / 6   # a third per corner
        return np.bincount(region[T].ravel(), np.repeat(a, 3), len(pos))
    full = I.reshape(-1, 3)
    want, todo, out = surface(full), np.unique(lab[I]), []
    for f in reduced:
        T = np.asarray(f(), dtype=np.int32).reshape(-1, 3)
        have = surface(T)
        thin = np.unique(lab[(have < want * share)[region] & (want - have > tiny)[region]])
        out.append(T[np.isin(lab[T[:, 0]], np.setdiff1d(todo, thin))])
        todo = np.intersect1d(todo, thin)
        if not len(todo):
            break
    out.append(full[np.isin(lab[full[:, 0]], todo)])
    return np.concatenate(out).ravel().tolist()


def _decimate(idx, pos, pid, bone, keep, loose=False, tol=None, free=False, sym=False, turn=None, dmin=None, hmax=None, uv=None, uvtol=0.0, attr=None, comp=COMP_KEEP):
    """RE4 Lite: half-edge collapses to existing vertices, cheapest quadric error first, until `keep` of the
    triangles are left. Works on positions: a position on a texture / colour / normal seam (several vertices) moves
    with all its twins, each onto the twin of the target position next to it, so the seam stretches and never tears
    (a seam position can only slide along the seam). Skinning stays valid (each vertex moves onto one with the same
    bone); loose: open-edge positions collapse anywhere and small parts are reduced too (meshview.py study); otherwise a
    position on an open edge only slides along that edge (scenery is built from open sheets: locking them
    stopped the reduction at ~80 %); no collapse flips a triangle. tol (position units): no triangle budget, collapse
    while the largest distance to the original faces' planes stays under tol (shallow ridges such as corrugated roofs
    flatten, real curves stay; the mean diluted wide curves, the sum stopped early) (flat areas fold away, round ones keep
    their triangles; user, 2026-11-13). hmax (position units, 2026-11-21): a collapse is refused when one of the original
    points the merged positions stand for ends up farther than hmax from the new faces around them (true point-to-triangle
    distance: the plane quadrics let thin pointed branch tips go for free, a 7 m tree lost 68 cm of twigs at 70 %). sym: a collapse is repeated on the mirror side (the axis most positions mirror
    on), so symmetric models stay symmetric. turn (cosine): no face turns further than that from its original direction
    (wide gentle curves such as a truck's hood arch keep their shape; flat areas are not affected). Returns the new index list (unused
    vertices are dropped by the caller). uv (texcoord per vertex, 2026-12-18): a collapse is refused when a moved triangle's
    texcoords leave its original texture mapping by more than uvtol (r214: a flat door with mirrored texcoords lost its
    centre column and drew as streaks: plane quadrics see no error there). attr ((colour, normal) per vertex, 2026-12-19): PS2 models repeat a corner once per
    strip with another colour / normal, and every repeat counted as a seam (r219: 42148 -> 42082 far triangles). Corners with
    the same position, bone and texcoord collapse as one; each surviving triangle corner then takes the repeat whose colour
    and normal are nearest to what it had, so hard light edges stay."""
    import heapq
    idx0, twins = idx, {}
    if attr is not None and uv is not None:
        m_ = {}
        for v in sorted(set(idx)):
            twins.setdefault(m_.setdefault((pos[v], bone[v], uv[v]), v), []).append(v)
        idx = [m_[pos[v], bone[v], uv[v]] for v in idx]
    tris = [list(idx[t:t + 3]) for t in range(0, len(idx) - 2, 3)]
    otris = [tuple(t) for t in tris]
    def uv_ok(t, v):                             # original face t's texture mapping at v's position vs v's texcoord
        a, b, c = otris[t]                       # also for a corner that moved before (2026-12-19: skipping those let textures slide without limit, r202)
        A, P = pos[a], pos[v]
        e1 = [pos[b][k] - A[k] for k in range(3)]; e2 = [pos[c][k] - A[k] for k in range(3)]; d = [P[k] - A[k] for k in range(3)]
        g11 = sum(x * x for x in e1); g12 = sum(x * y for x, y in zip(e1, e2)); g22 = sum(x * x for x in e2)
        det = g11 * g22 - g12 * g12
        if det <= 1e-9 * max(g11 * g22, 1e-30):
            return True
        r1 = sum(x * y for x, y in zip(d, e1)); r2 = sum(x * y for x, y in zip(d, e2))
        s_, t_ = (g22 * r1 - g12 * r2) / det, (g11 * r2 - g12 * r1) / det
        return all(abs(uv[a][k] + s_ * (uv[b][k] - uv[a][k]) + t_ * (uv[c][k] - uv[a][k]) - uv[v][k]) <= uvtol for k in (0, 1))
    target = 0 if tol is not None else int(len(tris) * keep)
    if len(tris) < (dmin if dmin is not None else 8 if loose else DEC_MIN):
        return idx0
    if not (loose or free or sym) and tol is None and turn is None and not os.environ.get("RE4_DECIM_PY") and (hmax is None or hmax > 0):
        tris = _decimate_c(idx, pos, pid, bone, target, comp, hmax, uv, uvtol)   # 2026-12-22: 20-50x faster, same collapses
    else:
        tris = _decimate_py(idx, tris, otris, pos, pid, bone, target, loose, tol, free, sym, turn, hmax, uv, uvtol, comp, uv_ok)
    if not twins:
        return [w for tr in tris if tr for w in tr]
    out, best = [], {}                           # best: (corner, colour + normal it had) -> its nearest repeat
    for t, tr in enumerate(tris):
        for k, w in enumerate(tr or ()):
            c, n = had = attr[idx0[3 * t + k]]
            if len(twins[w]) == 1:
                out.append(twins[w][0])
                continue
            v = best.get((w, had))
            if v is None:
                v = best[w, had] = min(twins[w], key=lambda v: sum(abs(a - b) for a, b in zip(c, attr[v][0])) + sum(abs(a - b) for a, b in zip(n, attr[v][1])))
            out.append(v)
    return out


def _decimate_py(idx, tris, otris, pos, pid, bone, target, loose, tol, free, sym, turn, hmax, uv, uvtol, comp, uv_ok):
    """the collapse loop of _decimate in Python (the C version: decim.c); returns tris with None for removed triangles"""
    import heapq
    vt, grp = {}, {}                             # vertex -> its live triangles; position -> its vertices
    for t, (a, b, c) in enumerate(tris):
        for v in (a, b, c):
            vt.setdefault(v, set()).add(t)
    for v in vt:
        grp.setdefault(pid[v], set()).add(v)
    ppos = {pid[v]: pos[v] for v in vt}
    rep = {}                                     # hmax: the original surface points (vertices and samples every hmax over each face) each position stands for
    if hmax is not None:
        import numpy as np
        pts, ids = [], {}
        for a, b, c in tris:
            A, B, C = pos[a], pos[b], pos[c]
            k = max(1, min(12, int(max(sum((x - y) ** 2 for x, y in zip(*e)) for e in ((A, B), (B, C), (C, A))) ** .5 / hmax) + 1))
            for i in range(k + 1):
                for j in range(k + 1 - i):
                    q = tuple((i * A[d] + j * B[d] + (k - i - j) * C[d]) / k for d in range(3))
                    n_ = ids.setdefault(q, len(pts))
                    if n_ == len(pts):
                        pts.append(q)
                    for v in {pid[a], pid[b], pid[c]}:
                        rep.setdefault(v, set()).add(n_)
        PTS = np.array(pts, dtype=np.float64)
        from scipy.spatial import cKDTree
        dense = []                               # the original surface every hmax / 2: new faces must stay on it (no bridges across the air)
        for a, b, c in tris:
            A, B, C = (np.array(pos[w], dtype=np.float64) for w in (a, b, c))
            k = max(1, min(64, int(max(np.linalg.norm(A - B), np.linalg.norm(B - C), np.linalg.norm(C - A)) * 2 / hmax) + 1))
            w_ = np.array([(i, j, k - i - j) for i in range(k + 1) for j in range(k + 1 - i)], dtype=np.float64) / k
            dense.append(w_[:, :1] * A + w_[:, 1:2] * B + w_[:, 2:] * C)
        ORIG = cKDTree(np.concatenate(dense))
        def fsamp(fs):                           # faces sampled every hmax / 2: a nearest sample is at most ~hmax / 3 farther than the face
            F_ = np.array(fs, dtype=np.float64)
            L = max(np.linalg.norm(F_[:, 0] - F_[:, 1], axis=1).max(), np.linalg.norm(F_[:, 1] - F_[:, 2], axis=1).max(), np.linalg.norm(F_[:, 2] - F_[:, 0], axis=1).max())
            k = max(1, min(64, int(L * 2 / hmax) + 1))
            w_ = np.array([(i, j, k - i - j) for i in range(k + 1) for j in range(k + 1 - i)], dtype=np.float64) / k
            return np.einsum('wk,fkd->fwd', w_, F_).reshape(-1, 3)
        def near_ok(q, fs):                      # every point of q within hmax of a triangle of fs (exact distance)
            F_ = np.array(fs, dtype=np.float64)
            A, e0, e1 = F_[:, 0], F_[:, 1] - F_[:, 0], F_[:, 2] - F_[:, 0]
            n_ = np.cross(e0, e1); nn = np.maximum((n_ * n_).sum(1), 1e-30)
            for at in range(0, len(q), 2048):
                d = q[at:at + 2048, None] - A[None]
                h = (d * n_).sum(2)
                v_ = (np.cross(d, e1[None]) * n_).sum(2) / nn; w_ = (np.cross(e0[None], d) * n_).sum(2) / nn
                D = np.where((v_ >= 0) & (w_ >= 0) & (v_ + w_ <= 1), h * h / nn, np.inf)
                for P, e in ((A, e0), (A, e1), (F_[:, 1], F_[:, 2] - F_[:, 1])):
                    g = q[at:at + 2048, None] - P[None]
                    t_ = np.clip((g * e).sum(2) / np.maximum((e * e).sum(1), 1e-30), 0, 1)
                    g = g - t_[..., None] * e
                    D = np.minimum(D, (g * g).sum(2))
                if D.min(1).max() > hmax * hmax:
                    return False
            return True
        def faces_ok(fs):
            c = np.array(fs, dtype=np.float64)   # cheap first: centres and edge middles
            if ORIG.query(np.concatenate([c.mean(1), (c[:, 0] + c[:, 1]) / 2, (c[:, 1] + c[:, 2]) / 2, (c[:, 2] + c[:, 0]) / 2]), distance_upper_bound=hmax)[0].max() > hmax:
                return False
            return ORIG.query(fsamp(fs), distance_upper_bound=hmax)[0].max() <= hmax
    ecount = {}
    for a, b, c in tris:
        for e in ((pid[a], pid[b]), (pid[b], pid[c]), (pid[c], pid[a])):
            k = (min(e), max(e)); ecount[k] = ecount.get(k, 0) + 1
    locked, bn = {pid[v] for v in vt if _fixed(pos[v], hmax)}, {}   # bn: position -> its neighbours along an open edge; FIXED: shared with another part
    for (a, b), n in ecount.items():
        if n == 1:
            bn.setdefault(a, set()).add(b); bn.setdefault(b, set()).add(a)
        elif n > 2:
            locked.add(a); locked.add(b)
    if not loose:                                # 2026-11-20 (user: fence planks vanished, trees mangled at the swap): a small connected
        up = {p: p for p in grp}                 # piece (a plank, a foliage card) stays whole; only big pieces lose triangles
        def root(p):
            while up[p] != p:
                up[p] = up[up[p]]; p = up[p]
            return p
        for a, b, c in tris:
            ra, rb, rc = root(pid[a]), root(pid[b]), root(pid[c]); up[rb] = ra; up[root(rc)] = ra
        size = {}
        for a, b, c in tris:
            r = root(pid[a]); size[r] = size.get(r, 0) + 1
        locked |= {p for p in grp if size.get(root(p), 0) <= comp}
    def normal(a, b, c):
        ux, uy, uz = b[0] - a[0], b[1] - a[1], b[2] - a[2]
        vx, vy, vz = c[0] - a[0], c[1] - a[1], c[2] - a[2]
        return (uy * vz - uz * vy, uz * vx - ux * vz, ux * vy - uy * vx)
    Q = {p: [0.0] * 10 for p in grp}
    F = {p: set() for p in grp}                  # tol: the original faces each position stands for (error: the largest distance to their planes)
    planes = []
    B = {p: [0.0] * 10 for p in grp}             # tol: the open-edge planes, kept apart (not averaged: a border must not shrink)                    # tol: face planes per position (the error is their mean, an RMS distance)
    for a, b, c in tris:
        q = _quadric(pos[a], pos[b], pos[c], tol is None)
        if q:
            for v in (a, b, c):
                Q[pid[v]] = [x + y for x, y in zip(Q[pid[v]], q)]
    if tol is not None:
        for f, (a, b, c) in enumerate(tris):
            nx, ny, nz = normal(pos[a], pos[b], pos[c])
            ln = (nx * nx + ny * ny + nz * nz) ** .5
            if ln < 1e-12:
                planes.append(None)
                continue
            nx, ny, nz = nx / ln, ny / ln, nz / ln
            planes.append((nx, ny, nz, -(nx * pos[a][0] + ny * pos[a][1] + nz * pos[a][2])))
            for v in (a, b, c):
                F[pid[v]].add(f)
    for a, b, c in tris:                         # open edges: a steep plane through the edge, so a border only slides along itself
        nx, ny, nz = normal(pos[a], pos[b], pos[c])
        for x, y in ((a, b), (b, c), (c, a)):
            if pid[y] not in bn.get(pid[x], ()):
                continue
            ex, ey, ez = pos[y][0] - pos[x][0], pos[y][1] - pos[x][1], pos[y][2] - pos[x][2]
            mx, my, mz = ey * nz - ez * ny, ez * nx - ex * nz, ex * ny - ey * nx
            lm = (mx * mx + my * my + mz * mz) ** .5
            if lm < 1e-9:
                continue
            mx, my, mz = mx / lm, my / lm, mz / lm
            dd = -(mx * pos[x][0] + my * pos[x][1] + mz * pos[x][2])
            w = 4.0 if tol is not None else 4 * (ex * ex + ey * ey + ez * ez)
            q = [w * t for t in (mx * mx, mx * my, mx * mz, mx * dd, my * my, my * mz, my * dd, mz * mz, mz * dd, dd * dd)]
            for v in (x, y):
                if tol is not None:                  # tol: the edge's plane joins the max-distance set, like a face
                    F[pid[v]].add(len(planes)); planes.append((mx, my, mz, dd))
                else: Q[pid[v]] = [s + t for s, t in zip(Q[pid[v]], q)]
    def cost(pu, pv):
        if tol is None:
            return qcost(Q[pu], pv)
        x, y, z = ppos[pv]
        d = max((abs(pl[0] * x + pl[1] * y + pl[2] * z + pl[3]) for pl in (planes[f] for f in F[pu]) if pl), default=0.0)
        return d * d
    def qcost(q, pv):
        x, y, z = ppos[pv]
        return (q[0] * x * x + 2 * q[1] * x * y + 2 * q[2] * x * z + 2 * q[3] * x + q[4] * y * y + 2 * q[5] * y * z +
                2 * q[6] * y + q[7] * z * z + 2 * q[8] * z + q[9])
    def pnbrs(p):
        return {pid[w] for u in grp[p] for t in vt[u] for w in tris[t]} - {p}
    def plan(pu, pv):                            # each vertex of pu -> the one vertex of pv it shares a triangle with
        m = {}
        for u in grp[pu]:
            c = {w for t in vt[u] for w in tris[t] if pid[w] == pv}
            if len(c) != 1 and free:             # free: texture seams may move too (the texture smears there)
                c = {min(c)} if c else {min(w for w in grp[pv] if bone[w] == bone[u])} if any(bone[w] == bone[u] for w in grp[pv]) else c
            if len(c) != 1:
                return None
            w = c.pop()
            if bone[w] != bone[u]:
                return None
            m[u] = w
        return m
    heap = []
    def push(p):
        if p in locked:
            return
        for q in pnbrs(p):
            if loose or p not in bn or q in bn[p]:
                heapq.heappush(heap, (cost(p, q), p, q))
    for p in grp:
        push(p)
    live, dead = len(tris), set()
    n_orig = []                                  # turn: each face's original direction (unit), for the curve rule
    for tr in tris:
        nx, ny, nz = normal(*(pos[w] for w in tr))
        ln = (nx * nx + ny * ny + nz * nz) ** .5
        n_orig.append((nx / ln, ny / ln, nz / ln) if ln > 1e-12 else None)
    mir = {}                                     # sym: position -> its mirror image (the axis most positions match on)
    if sym and len(grp) > 8:
        best = None
        for ax in range(3):
            lo_, hi_ = min(q[ax] for q in ppos.values()), max(q[ax] for q in ppos.values())
            at = {q: p for p, q in ppos.items()}
            m_ = {}
            for p, q in ppos.items():
                r = list(q); r[ax] = lo_ + hi_ - q[ax]
                o = at.get(tuple(r))
                if o is not None:
                    m_[p] = o
            if len(m_) >= 0.7 * len(ppos) and (best is None or len(m_) > len(best)):
                best = m_
        mir = best or {}
    def collapse(pu, pv):
        nonlocal live
        if pu in dead or pv in dead or pu == pv or pv not in pnbrs(pu):
            return False
        m = plan(pu, pv)
        if not m:
            return False
        for u, v in m.items():
            for t in vt[u]:
                tr = tris[t]
                if v in tr:
                    continue
                n0 = normal(*(pos[w] for w in tr))
                n1 = normal(*(pos[v if w == u else w] for w in tr))
                if n0[0] * n1[0] + n0[1] * n1[1] + n0[2] * n1[2] <= 0:
                    return False
                if uv is not None and not uv_ok(t, v):
                    return False
                if turn is not None and n_orig[t]:   # no face turns more than the limit from where it started
                    ln = (n1[0] * n1[0] + n1[1] * n1[1] + n1[2] * n1[2]) ** .5
                    if ln > 1e-12 and (n1[0] * n_orig[t][0] + n1[1] * n_orig[t][1] + n1[2] * n_orig[t][2]) / ln < turn:
                        return False
        if hmax is not None:                     # the faces around pv after the collapse must stay within hmax of every point pu and pv stand for
            ring = pnbrs(pu) | {pu, pv}          # every position whose faces change: their points must keep a face nearby
            ts = {t for r in ring for u in grp[r] for t in vt[u]}
            near = [[pos[m.get(w, w)] for w in tris[t]] for t in ts if not any(m.get(w) in tris[t] for w in tris[t] if w in m)]
            near = [f for f in near if f[0] != f[1] and f[1] != f[2] and f[0] != f[2]]
            qs = set().union(*(rep.get(r, ()) for r in ring))
            if qs and (not near or not near_ok(np.array([ppos[pu]], dtype=np.float64), near)):   # cheap first: the corner itself
                return False
            moved = [[pos[m.get(w, w)] for w in tris[t]] for u in grp[pu] for t in vt[u] if m[u] not in tris[t]]
            if moved and not faces_ok(moved):
                return False
            if qs and not near_ok(PTS[list(qs)], near):
                return False
        for u, v in m.items():
            for t in list(vt[u]):
                tr = tris[t]
                if tr is None:
                    continue
                if v in tr:                      # the triangles on the edge go
                    for w in tr:
                        vt[w].discard(t)
                    tris[t] = None
                    live -= 1
                else:
                    tr[tr.index(u)] = v
                    vt[v].add(t)
            vt[u] = set()
        dead.add(pu)
        for w in bn.pop(pu, ()):                 # pu's open edges now end at pv
            bn[w].discard(pu)
            if w != pv:
                bn[w].add(pv); bn.setdefault(pv, set()).add(w)
        Q[pv] = [x + y for x, y in zip(Q[pv], Q[pu])]
        if hmax is not None:
            rep[pv] = rep.get(pv, set()) | rep.pop(pu, set())
        if tol is not None:
            F[pv] |= F[pu]
        B[pv] = [x + y for x, y in zip(B[pv], B[pu])]
        push(pv)
        for q in pnbrs(pv):
            push(q)
        return True
    while heap and live > target:
        cst, pu, pv = heapq.heappop(heap)
        if tol is not None and cst > tol * tol:
            break
        if pu in dead or pv in dead or abs(cst - cost(pu, pv)) > 1e-6 * (1 + abs(cst)):
            continue
        if collapse(pu, pv) and pu in mir and pv in mir and mir[pu] != pu:
            collapse(mir[pu], mir[pv])           # the same collapse on the other side: symmetric models stay symmetric
    return tris


def _split(idx, verts, limit):
    """split triangles until no edge is longer than limit (raw s16 units); verts: list of [x, y, z, u, v, c, pa, pb, n]
    (appended to). Returns the new index list."""
    import ctypes
    import numpy as np
    n, nc, most = len(verts), len(verts[0][5]) if verts else 0, 65000
    rows = np.array([(*w[:5], w[6], w[7], *w[8], *w[5], *(0,) * (4 - nc)) for w in verts]).reshape(n, 14)
    assert rows.dtype.kind == "i", "decim.c needs integer vertices"
    vb = np.zeros((max(n, most), 14), np.int32)
    vb[:n] = rows
    ix = np.ascontiguousarray(idx, dtype=np.int32)
    nv, nout, L = ctypes.c_int(n), ctypes.c_long(), _decim_lib()
    p = L.split(ix.ctypes.data, len(idx) // 3, vb.ctypes.data, ctypes.byref(nv), most, float(limit * limit), ctypes.byref(nout))
    out = p[:nout.value] if nout.value else []
    L.split_free(p)
    for r in vb[n:nv.value].tolist():
        verts.append([*r[:5], tuple(r[10:10 + nc]), r[5], r[6], tuple(r[7:10])])
    return out


def _seal(idx, verts, nv0, by):
    """The split's new corners on a part's outer edge move `by` raw units outwards. The neighbour part may be whole, or split otherwise: the
    corner, rounded to the grid, lay a hair beside its edge, and the background showed through as single flickering pixels (r308's ceiling,
    2026-12-25; the PS2 splits nothing)"""
    if len(verts) == nv0:
        return
    import math
    edges = {}
    for t in range(0, len(idx), 3):
        for a in range(3):
            i, j = idx[t + a], idx[t + (a + 1) % 3]
            p, q = tuple(verts[i][:3]), tuple(verts[j][:3])
            edges.setdefault((p, q) if p < q else (q, p), []).append((i, j, idx[t + (a + 2) % 3]))
    out = {}                                     # place -> outward direction, summed over its outer edges
    fresh = {tuple(w[:3]) for w in verts[nv0:]} - {tuple(w[:3]) for w in verts[:nv0]}
    for (p, q), us in edges.items():
        if len(us) != 1 or p == q or not (p in fresh or q in fresh):
            continue
        e, o = [q[k] - p[k] for k in range(3)], [verts[us[0][2]][k] - p[k] for k in range(3)]
        f = sum(e[k] * o[k] for k in range(3)) / sum(c * c for c in e)
        d = [f * e[k] - o[k] for k in range(3)]
        n = math.sqrt(sum(c * c for c in d))
        if n > 0:
            for v in (p, q):
                if v in fresh:
                    out[v] = [x + y / n for x, y in zip(out.get(v, (0, 0, 0)), d)]
    for w in verts[nv0:]:
        d = out.get(tuple(w[:3]))
        n = d and math.sqrt(sum(c * c for c in d))
        if n:
            w[:3] = [min(32767, max(-32768, round(x + c / n * by))) for x, c in zip(w[:3], d)]
            STATS["sealed"] = STATS.get("sealed", 0) + 1


def _n8(nrm, i, s8):
    """normal i of the model's array, as s8 scaled to length 127 (the GE divides by |N| itself)"""
    if (i + 1) * (4 if s8 else 8) > len(nrm):
        return (0, 127, 0)
    x, y, z = struct.unpack_from("<bbb" if s8 else "<hhh", nrm, i * (4 if s8 else 8))
    ln = (x * x + y * y + z * z) ** .5
    if ln < 1e-6:
        return (0, 127, 0)
    return tuple(max(-127, min(127, int(round(q / ln * 127)))) for q in (x, y, z))


SK_MAXW = 8                     # GE bone matrices per draw (sceGuBoneMatrix 0..7)
SKIN_BATCH_MODE = __import__("os").environ.get("GEMODEL_SKIN_BATCH_MODE", "bone_set")
UNINDEX_RIGID = __import__("os").environ.get("GEMODEL_UNINDEXED", "1") != "0"
# skin batches without indices (2026-11-19): the vertices in draw order. The GE fetches an indexed vertex from main RAM in ~190 ns,
# a sequential one in ~40 ns + ~25-50 ns per weight (port/devtest/gebench on a PSP-2000); header word 2 = 1 marks it
UNINDEX_SKIN = __import__("os").environ.get("GEMODEL_SKIN_UNINDEXED", "1") != "0"


def _skin_batches(idx, pal, nvtx, mode=SKIN_BATCH_MODE):
    """GE skinning (2026-11-12): split the triangle list into batches of at most SK_MAXW distinct palette matrices.
    Returns [(mats (sorted palette indices), [triangles as global vertex index triples])]. A part with few matrices
    stays one batch in its original triangle order; otherwise the triangles are sorted by their matrix set and
    clustered greedily. GEMODEL_SKIN_BATCH_MODE=bone_set instead groups triangles by their exact bone set, with
    smaller sets first; triangle winding and multiplicity are preserved."""
    tris = [tuple(idx[t:t + 3]) for t in range(0, len(idx) - 2, 3)]
    if mode in ("bone_set", "bone_set_merge"):
        groups = {}
        for tr in tris:
            mats = tuple(sorted({pal[v] for v in tr}))
            groups.setdefault(mats, []).append(tr)
        batches = [(list(mats), groups[mats]) for mats in sorted(groups, key=lambda m: (len(m), m))]
        if mode == "bone_set":
            return batches
        merged = []
        width = lambda bones: (len(bones) + 1) & ~1
        for mats, group in batches:
            if merged:
                prev, triangles = merged[-1]
                union = sorted(set(prev).union(mats))
                # Keep the existing vertex stride for both batches.
                if (width(prev) == width(mats) == width(union) and len(union) <= SK_MAXW
                        and 3 * (len(triangles) + len(group)) <= 0xFFFF):
                    triangles.extend(group)
                    merged[-1] = (union, triangles)
                    continue
            merged.append((mats, group))
        return merged
    if mode != "greedy":
        raise ValueError("GEMODEL_SKIN_BATCH_MODE must be 'greedy', 'bone_set' or 'bone_set_merge'")
    allm = {pal[v] for tr in tris for v in tr}
    if len(allm) <= SK_MAXW:
        return [(sorted(allm), tris)]
    tris.sort(key=lambda tr: tuple(sorted({pal[v] for v in tr})))
    out, cur, ct = [], set(), []
    for tr in tris:
        m = {pal[v] for v in tr}
        if len(cur | m) > SK_MAXW:
            out.append((sorted(cur), ct))
            cur, ct = set(), []
        cur |= m
        ct.append(tr)
    if ct:
        out.append((sorted(cur), ct))
    return out


def _skin_section(idx, lod, pal, verts, triples, nrm, base_off, layered=False):
    """the skin section of an entry (see the module doc): header + records + the per-batch data. base_off: the entry offset
    the section starts at (record offsets are from the entry start). Returns bytes."""
    lists = [_skin_batches(idx, pal, len(verts))] + ([_skin_batches(lod, pal, len(verts))] if lod else [])
    recs, blobs = [], []
    nb_full, nb_lod = len(lists[0]), len(lists[1]) if lod else 0
    hdr_size = 16 + 40 * (nb_full + nb_lod)
    hdr_size = (hdr_size + 15) & ~15
    off = base_off + hdr_size
    for lst in lists:
        for mats, tris in lst:
            # compact slots (2026-11-12, again): a bone upload is a 2-3 word CALL of the game's bone words now, so the
            # stable "m % 8" slots no longer save anything; compact slots cut the weight bytes per vertex (GE traffic)
            slot = {m: k for k, m in enumerate(mats)}
            nw = max(slot.values()) + 1
            loc, order = {}, []
            lidx = []
            for tr in tris:
                for v in tr:
                    if UNINDEX_SKIN:
                        order.append(v)
                        continue
                    l = loc.get(v)
                    if l is None:
                        l = loc[v] = len(order)
                        order.append(v)
                    lidx.append(l)
            nidx = len(order) if UNINDEX_SKIN else len(lidx)
            wb = (nw + 1) & ~1                   # u8 weights (128 = 1.0), the u16 texcoords after them aligned to 2
            stride = wb + (14 if nrm else 10)
            vb = bytearray()
            for v in order:
                x, y, z, u, vv, c, pa, pb, nn = verts[v]
                w = [0] * wb
                w[slot[pal[v]]] = 128
                vb += bytes(w) + struct.pack("<HH", u, vv)
                if nrm:
                    vb += struct.pack("<bbbb", nn[0], nn[1], nn[2], 0)
                vb += struct.pack("<hhh", x, y, z)
                vb += bytes(stride - (len(vb) % stride)) if len(vb) % stride else b""
            assert len(vb) == stride * len(order)
            ib = struct.pack("<%dH" % len(lidx), *lidx) if lidx else b""
            pb_ = struct.pack("<%dH" % len(order), *[triples[v][0] for v in order])
            ms = [0xFFFF] * SK_MAXW
            for m, i in slot.items():
                ms[i] = m
            recs.append(struct.pack("<6I8H", nw, len(order), nidx, off, off + len(_pad(bytes(vb))), off + len(_pad(bytes(vb))) + len(_pad(ib)), *ms))
            blobs += [_pad(bytes(vb)), _pad(ib), _pad(pb_)]
            off += len(blobs[-3]) + len(blobs[-2]) + len(blobs[-1])
    head = struct.pack("<IIII", nb_full, nb_lod, 1 if UNINDEX_SKIN else 0, 2 if layered else 0) + b"".join(recs)   # word 3 = 2: strips.py keeps the draw order
    return head + bytes(hdr_size - len(head)) + b"".join(blobs)


def build(dl, col, frac, vtx, tex, clr, tex_s16, limit, nrm=b"", nrm_s8=False, enemy=False, skin=0, keep=1.0, rigid=None, layered=False):
    """one display list (big-endian GX stream) -> entry bytes, or None when it is not a plain indexed list"""
    stride = 8 if col else 6                     # position, normal, [colour], texcoord: u16 indices
    p, end = 0, len(dl)
    triples, tmap, idx = [], {}, []
    while p < end:
        op = dl[p]
        p += 1
        if op in (0x00, 0x48):
            continue
        if op & 7 or (op & 0xF8) not in (0x80, 0x90, 0x98, 0xA0):
            return None
        n = dl[p] << 8 | dl[p + 1]
        p += 2
        if p + n * stride > end:
            return None
        tri = []
        for i in range(n):
            q = p + i * stride
            ip = dl[q] << 8 | dl[q + 1]
            inn = dl[q + 2] << 8 | dl[q + 3]
            ic = (dl[q + 4] << 8 | dl[q + 5]) if col else 0
            it = dl[q + stride - 2] << 8 | dl[q + stride - 1]
            k = (ip, ic, it, inn if nrm else 0)
            v = tmap.get(k)
            if v is None:
                v = tmap[k] = len(triples)
                triples.append(k)
            tri.append(v)
        p += n * stride
        kind = op & 0xF8
        if kind == 0x90:
            for i in range(0, n - 2, 3):
                idx += tri[i:i + 3]
        elif kind == 0x98:
            for i in range(n - 2):
                idx += (tri[i + 1], tri[i]) if i & 1 else (tri[i], tri[i + 1])
                idx.append(tri[i + 2])
        elif kind == 0xA0:
            for i in range(1, n - 1):
                idx += (tri[0], tri[i], tri[i + 1])
        else:
            for i in range(0, n - 3, 4):
                idx += (tri[i], tri[i + 1], tri[i + 2], tri[i], tri[i + 2], tri[i + 3])
    nv = len(triples)
    if not idx or nv > 60000 or len(idx) > 0x7FFFFFFF:
        return None
    if keep == -2:                               # the decoded part (meshview.py)
        return triples, idx
    if keep < 0:                                 # count only (model's budget pass)
        return len(idx) // 3
    tfmt = "<hh" if tex_s16 else "<HH"
    tofs = 32768 if tex_s16 else 0              # s16 frac 8 texcoords as u16 + 32768 (gx.c undoes it with the texture scale / offset)
    verts, pos = [], []
    for ip, ic, it, inn in triples:
        if ip * 8 + 6 > len(vtx) or it * 4 + 4 > len(tex) or (col and ic * 4 + 4 > len(clr)):
            return None
        x, y, z = struct.unpack_from("<hhh", vtx, ip * 8)
        pos.append((x, y, z))
        u, v = struct.unpack_from(tfmt, tex, it * 4)
        verts.append([x, y, z, u + tofs, v + tofs, tuple(clr[ic * 4:ic * 4 + 4]) if col else (), -1, -1, _n8(nrm, inn, nrm_s8)])
    unit = limit / SPLIT                         # raw position units per world unit: the room's scale counts (2026-12-19: 1 << frac let scaled-up scenery lose its shape, r202)
    hyb = None
    if HYB and not enemy and not skin:          # hybrid far level (hybrid.py, 2026-11-21): the model has a crown billboard of its thin triangles;
        import numpy as np                      # far / far2 are the thick ones only, decimated within 2 px at 8 m / 20 m
        import hybrid
        thin = hybrid.thin_mask(np.asarray(pos, dtype=np.float64) / unit, idx, LOD_DIST)
        if thin.any():
            T = np.asarray(idx, dtype=np.int64).reshape(-1, 3)[~thin].reshape(-1).tolist()
            hbone = [struct.unpack_from("<h", vtx, t[0] * 8 + 6)[0] for t in triples]
            hweld = {}
            hpid = [hweld.setdefault((pos[v], hbone[v]), len(hweld)) for v in range(len(pos))]
            dec = lambda d: _decimate(T, pos, hpid, hbone, 0.01, dmin=8, hmax=LOD_ERR_PX * d / LOD_PX_PER_UNIT * unit) if T else []
            hyb = [dec(LOD_DIST), dec(LOD2_DIST)]
            hyb = [h or [T[0], T[0], T[0]] if T else [idx[0]] * 3 for h in hyb]   # all twigs: one degenerate triangle (an empty far list = the full list)
            STATS["hyb_parts"] = STATS.get("hyb_parts", 0) + 1
            STATS["hyb_tris"] = STATS.get("hyb_tris", 0) + len(idx) // 3
            STATS["hyb_far"] = STATS.get("hyb_far", 0) + len(hyb[0]) // 3
    if keep < 1:                                 # RE4 Lite: fewer triangles, then only the vertices still used
        n0 = len(idx)
        bone = [struct.unpack_from("<h", vtx, t[0] * 8 + 6)[0] for t in triples]
        weld = {}                                # same coordinates (and bone) = one position, whatever the source index
        pid, hmax = [weld.setdefault((pos[v], bone[v]), len(weld)) for v in range(len(pos))], LOD_ERR_PX * NEAR_DIST / LOD_PX_PER_UNIT * unit   # 2026-11-21: near list within 2 px at 3 m
        opt = dict(uv=[(w[3], w[4]) for w in verts], uvtol=UV_TOL * (256 if tex_s16 else 32768), attr=None if enemy or skin else [(w[5], w[8]) for w in verts])
        idx = _keep_thin(idx, [lambda h=h: _decimate(idx, pos, pid, bone, keep, hmax=h, **opt) for h in (hmax, hmax / 4)], pos, pid, bone, THIN_NEAR, hmax * hmax / 4)
        used = sorted(set(idx).union(*(hyb or [])))
        remap = {v: i for i, v in enumerate(used)}
        idx = [remap[v] for v in idx]
        hyb = hyb and [[remap[v] for v in h] for h in hyb]
        triples, verts, pos = [triples[v] for v in used], [verts[v] for v in used], [pos[v] for v in used]
        nv = len(verts)
        STATS["em_tris"] += n0 // 3; STATS["em_tris_left"] += len(idx) // 3
    bmin = [min(q[k] for q in pos) for k in range(3)]
    bmax = [max(q[k] for q in pos) for k in range(3)]
    small = int(all((bmax[k] - bmin[k]) / float(1 << frac) <= SMALL for k in range(3)))
    rel = 1.0 / keep if 0 < keep < 1 else 1.0    # the far levels are shares of the original, idx may already be at BASE_KEEP
    fk = min(1.0, (EM_LOD_KEEP if enemy else LOD_KEEP) * rel)
    fuv = dict(uv=[(w[3], w[4]) for w in verts], uvtol=UV_TOL * (256 if tex_s16 else 32768), attr=None if enemy or skin else [(w[5], w[8]) for w in verts])
    lod = hyb[0] if hyb else _far_gated(idx, pos, vtx, triples, fk, EM_LOD_MIN if enemy else LOD_MIN_TRIS, unit, LOD_DIST, **fuv)
    # far2 for every rigid part, small ones too (2026-11-20 probe: 80 % of far2 draws fell back to the full mesh)
    # gated (2026-11-21): a failing far2 doubles its share up to the far share; past that it is the far list itself
    lod2 = hyb[1] if hyb else (_far_gated(idx, pos, vtx, triples, min(1.0, LOD2_KEEP * rel), 8, unit, LOD2_DIST, small=True, cap=fk, **fuv) or lod) if not enemy else []   # super-low level (rigid streams only)
    if lod:
        STATS["lod"] += 1
    sidx = _split(idx, verts, 1e30 if skin else limit)   # a GE-skinned part is not split (the GE clips nothing but the near plane, but the bones move the vertices anyway)
    nosplit = len(verts) - nv > NOSPLIT_GROW * nv
    if nosplit and NOSPLIT_SPLIT > SPLIT:
        del verts[nv:]
        sidx = _split(idx, verts, limit * NOSPLIT_SPLIT / SPLIT)
        nosplit = len(verts) - nv > NOSPLIT_GROW * nv
    if not nosplit and not skin:
        _seal(sidx, verts, nv, max(1.0, SEAL_MM * unit))
    lod_flat = 0
    if not lod and not nosplit and len(sidx) > len(idx) * 5 // 4:
        lod, lod_flat = idx, 8   # header flag 0x08: the far list is the unsplit list (same shape; gx.c uses it from 8 m). no far list: the unsplit list (the split only matters close by; the split grew r101's parts up to 5x)
    if nosplit:                # shortcut: a part that would grow over 1 + NOSPLIT_GROW x (sky domes, sea planes, r101's big ground 38cc4159) stays whole; gxdbg 400000 1 logs its holes
        del verts[nv:]
    else:
        idx = sidx
    STATS["split_verts"] += len(verts) - nv
    nv0, nv = nv, len(verts)
    skin_ok = bool(skin) and nv == nv0 and all(
        0 <= struct.unpack_from("<h", vtx, t[0] * 8 + 6)[0] < skin for t in triples)   # the batches have no colours (the plain layout)
    vb, vbp = bytearray(), bytearray()
    for x, y, z, u, v, c, pa, pb, nn in verts:
        nb = struct.pack("<bbbb", nn[0], nn[1], nn[2], 0) if nrm else b""
        vbp += struct.pack("<HH", u, v) + nb + struct.pack("<hhh", x, y, z)
        vb += struct.pack("<HH", u, v)
        if col:
            r, g, b, a = c
            vb += struct.pack("<I", r | g << 8 | b << 16 | a << 24)
        vb += nb + struct.pack("<hhh", x, y, z) + (b"\0\0" if col else b"")

    head = struct.pack("<IIIBBBB3h3hI", nv, len(idx), len(lod), 2 if col == 2 else int(bool(col)), frac, small, int(bool(nrm)) | 2 * bool(tex_s16) | (0x10 if skin_ok else 0) | (0x20 if nosplit else 0) | (0 if skin_ok else 0x40) | lod_flat, *bmin, *bmax, nv0)
    pidx = [t[0] for t in triples] + [0] * (nv - nv0)
    out = _pad(head) + _pad(bytes(vb)) + _pad(struct.pack("<%dH" % nv, *pidx))
    out += _pad(struct.pack("<%dH" % len(idx), *idx))
    if lod:
        out += _pad(struct.pack("<%dH" % len(lod), *lod))
    if nv > nv0:
        out += _pad(struct.pack("<%dH" % (2 * (nv - nv0)), *[q for w in verts[nv0:] for q in w[6:8]]))
    if col:
        out += _pad(bytes(vbp))
        out += _pad(struct.pack("<%dH" % nv, *([t[1] for t in triples] + [0] * (nv - nv0))))
    if nrm:
        out += _pad(struct.pack("<%dH" % nv, *([t[3] for t in triples] + [0] * (nv - nv0))))
    if not skin_ok:                              # strip section (flags 0x40): u32 ns, ns_lod, 0, 0; u16 strip[ns]; u16 strip_lod[ns_lod]
        st, stl = _strips(idx), (_strips(lod) if lod else [])
        assert _strip_tris(st) == _list_tris(idx) and (not lod or _strip_tris(stl) == _list_tris(lod)), "strip check"
        out += _pad(struct.pack("<IIII", len(st), len(stl), 0, 0)) + _pad(struct.pack("<%dH" % len(st), *st))
        if stl:
            out += _pad(struct.pack("<%dH" % len(stl), *stl))
        STATS["strip_idx"] += len(st); STATS["list_idx"] += len(idx)
    if skin_ok:
        pal = [struct.unpack_from("<h", vtx, t[0] * 8 + 6)[0] for t in triples]
        out += _skin_section(idx, lod, pal, verts, triples, nrm, len(out), layered)
        STATS["skin_lists"] += 1
    if rigid is None:
        rigid = not bool(skin)
    # shortcut: PS2 baked-colour entries (col 2) stay indexed (the unindexed stream has no colour); give it a colour stream if GE time shows it
    if UNINDEX_RIGID and rigid and not skin_ok and idx and col != 2:
        # Lazy import keeps gemodel usable both as conv.py's top-level module and in package-based tests.
        try:
            from .unindex_rigid import unindex_entry
        except ImportError:
            from unindex_rigid import unindex_entry
        out = unindex_entry(out, lod2)
    return out



HAIR_KEEP = float(__import__("os").environ.get("GEMODEL_HAIR_KEEP", "1" if not REDUCE else "0.5"))   # triangles kept of the bigger hair card parts (1 = off)


def _hair_plan(d, base, size, pparts, ndl, col, shift, vtx, tex, clr, s16, limit):
    """Leon's hair (em/pl*): a model of >= 20 alpha-pair card parts (part flag 0x04). Each card is drawn up to twice: the same triangles
    in two parts (the same texture again, or an overlay layer with a second texture pair). RE4 Lite (2026-11-15, user: 'we cannot afford
    the triangle usage'): an exact repeat is dropped; of a layered pair the one with the higher texture id (the overlay) is dropped;
    the bigger remaining parts keep HAIR_KEEP of their triangles. Returns {part: 'drop' | keep fraction}; {} for other models."""
    parts, p = [], pparts
    for i in range(ndl):
        if p + 0x20 > size:
            break
        n = struct.unpack_from("<I", d, base + p + 0x18)[0]
        parts.append((p, n, d[base + p + 0x0B], d[base + p + 0x0C]))
        p += 0x20 + ((n + 31) & ~31)
    if len(parts) < 20 or sum(1 for q in parts if q[2] & 4) < 0.8 * len(parts):
        return {}
    plan, seen = {}, {}
    for i, (p, n, flag, tid) in enumerate(parts):
        dl = bytes(d[base + p + 0x20:base + p + 0x20 + n])
        r = build(dl, col, shift, vtx, tex, clr, s16, limit, keep=-2) if len(dl) == n and n >= 8 else None
        if not r:
            continue
        triples, idx = r[0], r[1]
        pos = [struct.unpack_from("<hhh", vtx, t[0] * 8) for t in triples]
        sig = frozenset(tuple(sorted(pos[v] for v in idx[k:k + 3])) for k in range(0, len(idx) - 2, 3))
        if sig in seen:
            j = seen[sig]
            if parts[j][3] == tid or tid > parts[j][3]:
                plan[i] = "drop"
                continue
            plan[j] = "drop"                       # this one has the lower texture id: it stays
        seen[sig] = i
        if len(idx) // 3 >= 60 and HAIR_KEEP < 1:
            plan[i] = HAIR_KEEP
    return plan


LIFT_MM = float(os.environ.get("LIFT_MM", "12"))   # a layer glued on a surface comes at least this far off it: the PSP's 16-bit depth
                        # steps by 1.0 mm at 5 m and 6 mm at 12 m, r118's emblem lies 1.1 mm off its door and flickered (2026-12-25). 0: off


def _layer_place(r, base, pos, ang, sc, tris, owner, turns):
    import math
    import numpy as np
    V, I, unit = r
    (sx, sy, sz), (cx, cy, cz) = [math.sin(a) for a in ang], [math.cos(a) for a in ang]
    R = np.array([[cz * cy, cz * sx * sy - sz * cx, cz * cx * sy + sz * sx], [sz * cy, sz * sx * sy + cz * cx, sz * cx * sy - cz * sx],
                  [-sy, cy * sx, cy * cx]]) * np.array(sc)      # math_sub.cpp rotMatrixReference
    tris.append((V[I] * unit @ R.T + np.array(pos)).reshape(-1, 9))
    owner += [(base, i, len(turns)) for i in range(len(I))]
    turns.append(R)


def _layer_lift(raw, still, T, front, owner, turns):
    """layers closer than LIFT_MM to the surface behind them move out along their normal; every vertex at one place of a model moves alike"""
    import numpy as np
    move = {}
    for k in np.nonzero((front > 1e-3) & (front < LIFT_MM * 0.9))[0]:
        base, i, t = owner[k]
        if base in still or abs(np.linalg.det(turns[t])) < 1e-9:
            continue
        a, b, c = T[k].reshape(3, 3)
        n = np.cross(b - a, c - a)
        V, I, unit = raw[base]
        v = np.linalg.inv(turns[t]) @ (n / np.linalg.norm(n) * (LIFT_MM - front[k])) / unit
        own = move.setdefault(base, {})
        for j in I[i]:
            q = tuple(int(x) for x in V[j])
            if q not in own or v @ v > own[q] @ own[q]:
                own[q] = v
    for base, own in move.items():
        V = raw[base][0]
        for j in range(len(V)):
            v = own.get(tuple(int(x) for x in V[j]))
            if v is not None:
                V[j] = np.clip(np.rint(V[j] + v), -32768, 32767)
                STATS["lifted"] = STATS.get("lifted", 0) + 1
    return bool(move)


def layers(d, places):
    """before a room's models are converted (big-endian data). places: [(model offset, position, angles, scale)] of its works.
    -> LAYERED: these positions stay where a list could move further than the gap, so a reduced surface cannot cross the one it lies on"""
    import numpy as np
    raw, still = {}, set()
    for base, pos, ang, sc in places:
        if base not in raw:
            rd = lambda o: struct.unpack_from(">I", d, base + o)[0]
            ndl, p, flags, vtxo, nvtx = struct.unpack_from(">H", d, base + 0x1A)[0], rd(0x1C), rd(0x20), rd(0x30), struct.unpack_from(">H", d, base + 0x38)[0]
            raw[base] = None
            if not p or not vtxo or not nvtx:
                continue
            V = np.frombuffer(bytes(d[base + vtxo:base + vtxo + nvtx * 8]), ">i2").reshape(-1, 4)[:, :3].astype(np.int32)
            stride, idx = 8 if flags & 0x80000000 and rd(0x0C) else 6, []
            for _ in range(ndl):
                n = struct.unpack_from(">I", d, base + p + 0x18)[0]
                q, end = base + p + 0x20, base + p + 0x20 + n
                while q + 3 <= end:
                    op, cnt = d[q] & 0xF8, d[q + 1] << 8 | d[q + 2]
                    if op not in (0x80, 0x90, 0x98, 0xA0) or q + 3 + cnt * stride > end:
                        q += 1
                        continue
                    v = [d[q + 3 + stride * i] << 8 | d[q + 4 + stride * i] for i in range(cnt)]
                    idx += ([v[i:i + 3] for i in range(0, cnt - 2, 3)] if op == 0x90
                            else [[v[i + (i & 1)], v[i + 1 - (i & 1)], v[i + 2]] for i in range(cnt - 2)] if op == 0x98
                            else [[v[0], v[i], v[i + 1]] for i in range(1, cnt - 1)] if op == 0xA0
                            else [t for i in range(0, cnt - 3, 4) for t in (v[i:i + 3], [v[i], v[i + 2], v[i + 3]])])
                    q += 3 + cnt * stride
                p += 0x20 + ((n + 31) & ~31)
            idx = [t for t in idx if max(t) < nvtx]
            raw[base] = (V.copy(), np.array(idx), 1.0 / (1 << d[base + 0x28])) if idx else None
            if rd(0x2C) or d[base + 0x18] > 1 or struct.unpack_from(">H", d, base + 0x2A)[0] > 0xFF:   # shapes, bones: as they are
                still.add(base)
            swap = lambda b: b"".join(b[i + 1:i + 2] + b[i:i + 1] for i in range(0, len(b), 2))
            k2 = fnv(swap(bytes(d[base + rd(0x10):base + rd(0x10) + 4])), fnv(swap(bytes(d[base + vtxo:base + vtxo + 8 * min(4, nvtx)]))))
            if any(os.path.isfile(os.path.join(BB_DIR, f % k2)) for f in ("%08x.bin", "crown_%08x.bin")):   # baked pictures go by this key (model())
                still.add(base)
    for turn in range(4):                        # a layer on a lifted layer needs another turn; the last one only measures
        tris, owner, turns = [], [], []
        for base, pos, ang, sc in places:
            if raw[base]:
                _layer_place(raw[base], base, pos, ang, sc, tris, owner, turns)
        if not tris:
            return
        T = np.ascontiguousarray(np.concatenate(tris), dtype=np.float64)
        gap, front = np.zeros(len(T)), np.zeros(len(T))
        if not _decim_lib().layers(len(T), T.ctypes.data, LAYER_MM, gap.ctypes.data, front.ctypes.data):
            raise MemoryError("layers")
        if turn == 3 or not _layer_lift(raw, still, T, front, owner, turns):
            break
    for base, r in raw.items():
        if r and base not in still:
            vtxo = struct.unpack_from(">I", d, base + 0x30)[0]
            a = np.frombuffer(bytes(d[base + vtxo:base + vtxo + 8 * len(r[0])]), ">i2").reshape(-1, 4).copy()
            a[:, :3] = r[0]
            d[base + vtxo:base + vtxo + 8 * len(r[0])] = a.tobytes()
    for k in np.nonzero(gap < LAYER_MM)[0]:
        base, i, _ = owner[k]
        V, I, unit = raw[base]
        own, g = LAYERED.setdefault((id(d), base), {}), gap[k] / (unit * SCALE.get((id(d), base), 1.0))
        for v in I[i]:
            c = tuple(int(x) for x in V[v])
            own[c] = min(own.get(c, g), g)


def model(d, base, size):
    """a converted (little-endian) model .bin at d[base:base+size]: every part's display list -> ENTRIES"""
    rd = lambda o: struct.unpack_from("<I", d, base + o)[0]
    pclr, ptex, ndl, pparts, flags = rd(0x0C), rd(0x10), struct.unpack_from("<H", d, base + 0x1A)[0], rd(0x1C), rd(0x20)
    shift, vtxo, nvtx = d[base + 0x28], rd(0x30), struct.unpack_from("<H", d, base + 0x38)[0]
    if not pparts or not vtxo or not ptex or not nvtx:
        return
    col = ((2 if flags & 0x08000000 else 1) if flags & 0x80000000 and pclr else 0)   # 2: PS2 baked colours (ps2swap FLAG_PS2_BAKED), 128 = 1.0
    vtx = bytes(d[base + vtxo:base + vtxo + nvtx * 8])
    tex = bytes(d[base + ptex:base + size])
    clr = bytes(d[base + pclr:base + size]) if col else b""
    nrmo, nnrm, nrm_s8 = rd(0x34), struct.unpack_from("<H", d, base + 0x3A)[0], bool(flags & 0x20000000)
    nrm = bytes(d[base + nrmo:base + nrmo + nnrm * (4 if nrm_s8 else 8)]) if nrmo and nnrm else b""
    k2 = fnv(tex[:4], fnv(vtx[:min(4, nvtx) * 8]))
    bb = os.path.join(BB_DIR, "%08x.bin" % k2)
    if os.path.isfile(bb):                       # billboards baked for this model (bbbake.py): gx/model_renderer.inl draws them far away
        ENTRIES[(BB_K1, k2)] = open(bb, "rb").read()
    global HYB
    cr = os.path.join(BB_DIR, "crown_%08x.bin" % k2)
    HYB = HYBRID and os.path.isfile(cr)          # hybrid.py: crown billboard + far lists of the thick triangles (build)
    if HYB:
        ENTRIES[(CROWN_K1, k2)] = open(cr, "rb").read()
    skinned = d[base + 0x18] > 1 or d[base + 0x19] > 1 or struct.unpack_from("<H", d, base + 0x2A)[0] > 0xFF
    enemy = FILE.startswith("em/em") and skinned and not rd(0x2C) and EM_KEEP < 1   # no face-morph (shape) models
    limit = SPLIT / SCALE.get((id(d), base), 1.0) * (1 << shift)   # raw position units
    ge_skin = skinned and not rd(0x2C)
    palcount = struct.unpack_from("<H", d, base + 0x2A)[0] if struct.unpack_from("<H", d, base + 0x2A)[0] > 0xFF else d[base + 0x18]
    hero = FILE.startswith("em/pl") and skinned and not rd(0x2C)
    scenery = FILE.startswith("st") and not skinned
    keep = 1.0
    LAYER.clear()
    LAYER.update(LAYERED.get((id(d), base), {}))
    if hero or enemy or scenery:                 # the budget: count this model's triangles first
        p, small, big = pparts, 0, 0
        FIXED.clear()
        seen = {}                                # position -> first part that uses it
        for _ in range(ndl if scenery or REDUCE else 0):   # without REDUCE only scenery needs the pass (FIXED)
            if p + 0x20 > size:
                break
            n = struct.unpack_from("<I", d, base + p + 0x18)[0]
            dl = bytes(d[base + p + 0x20:base + p + 0x20 + n])
            r = build(dl, col, shift, vtx, tex, clr, bool(flags & 0x80000000), limit, keep=-2) if len(dl) == n and n >= 8 else None
            t = len(r[1]) // 3 if r else 0
            if t:
                if t < DEC_MIN: small += t
                else: big += t
                for ip in {q[0] for q in r[0]} if scenery else ():
                    if ip * 8 + 6 <= len(vtx):
                        c = struct.unpack_from("<hhh", vtx, ip * 8)
                        if seen.setdefault(c, p) != p:
                            FIXED.add(c)
            p += 0x20 + ((n + 31) & ~31)
        if scenery and COUNT:
            z = ZONES.setdefault(zone(FILE), [0, 0]); z[0] += small; z[1] += big
            return
        budget = HERO_TRIS if hero else NPC_TRIS if enemy else None
        keep = _zone_keep(FILE) if scenery else max(0.1, min(1.0, (budget - small) / big)) if big else 1.0
    if not REDUCE:                               # 2026-11-20 (user): every model at BASE_KEEP of its triangles (small screen); face-morph (shape) models stay whole
        # 2026-12-19 (user): Leon, Ashley and the other player models keep every triangle up close; their far list is as before
        keep = BASE_KEEP if not rd(0x2C) and not hero else 1.0
    if BAKE and scenery and not COUNT:
        PENDING.append(dict(d=d, base=base, size=size, col=col, shift=shift, vtx=vtx, tex=tex, clr=clr, nrm=nrm, nrm_s8=nrm_s8,
                            s16=bool(flags & 0x80000000), k2=k2, limit=limit, keep=keep, pparts=pparts, ndl=ndl, ntex=rd(0x24)))
        return
    nbuilt, nskin = 0, 0
    stamps = []                                  # (file offset of the list, k1): written after every list of the model is hashed
    p = pparts
    hair = _hair_plan(d, base, size, pparts, ndl, col, shift, vtx, tex, clr, bool(flags & 0x80000000), limit) if FILE.startswith("em/pl") and REDUCE else {}
    for pn in range(ndl):
        if p + 0x20 > size:
            break
        n = struct.unpack_from("<I", d, base + p + 0x18)[0]
        dl = bytes(d[base + p + 0x20:base + p + 0x20 + n])
        e = None
        if hair.get(pn) == "drop" and len(dl) == n and n >= 8:
            e = _entry_empty([struct.unpack_from("<hhh", vtx, 0)], shift)
            ENTRIES[(fnv(dl), k2)] = e
            stamps.append((base + p + 0x20, fnv(dl)))
            nbuilt += 1; nskin += 1                                  # an empty entry draws nothing and keeps the model's GE-skin flag
            STATS["hair_dropped"] = STATS.get("hair_dropped", 0) + 1
            p += 0x20 + ((n + 31) & ~31)
            continue
        if len(dl) == n and n >= 8:
            e = build(dl, col, shift, vtx, tex, clr, bool(flags & 0x80000000), limit, nrm, nrm_s8,
                      enemy, palcount if ge_skin else 0, hair.get(pn, keep) if hair else keep, rigid=not skinned,
                      layered=bool(d[base + p + 0x0B] & 4))      # colour + mask: half-transparent layers (hair)
            if e is None:
                STATS["skipped"] += 1
                nbuilt = -1000000
            else:
                nbuilt += 1
                nskin += (e[15] & 0x10) != 0
                k1 = fnv(dl)
                ENTRIES[(k1, k2)] = e
                stamps.append((base + p + 0x20, k1))
                STATS["lists"] += 1
        p += 0x20 + ((n + 31) & ~31)
    # 2026-11-26: the PSP never reads GX list bytes (GXCallDisplayList is a no-op): the list's first 12 bytes carry its sidecar
    # keys, so the glue looks the entry up without hashing GX bytes (gx/model_geometry.inl dl_content_key, gx/mesh_cache.inl nr_find_mesh). Lists under 12 bytes keep the hash.
    for o, k1 in stamps:
        if struct.unpack_from("<I", d, o - 8)[0] >= 12:
            struct.pack_into("<III", d, o, STAMP, k1, k2)
            STATS["stamped"] = STATS.get("stamped", 0) + 1
    nstamp = sum(struct.unpack_from("<I", d, o - 8)[0] >= 12 for o, _ in stamps)
    gesk = ge_skin and nbuilt > 0 and nskin == nbuilt
    if gesk:   # every list has GE skin data: the game may skip its CPU skinning (prep.py trans.cpp); model flag bit 28 is read by nothing
        struct.pack_into("<I", d, base + 0x20, flags | 0x10000000)
        STATS["skin_models"] += 1
    # 2026-11-27 strip predicate (conv.py strip_model; gx/model_geometry.inl glue_model_probe is the runtime twin): every list stamped (the
    # PSP draws only the sidecar), no shape data (ResetShape copies vtxOrig), skinned only when GE-skinned (CPU skinning reads
    # vtxOrig / nrmOrig). Then the game reads the GC arrays only in getBoundingBox at create time.
    why = ("unstamped" if not (nbuilt == ndl and nstamp == ndl) else "shape" if rd(0x2C)
           else "cpu skin" if skinned and not gesk else None)
    STRIP_WHY[why] = STRIP_WHY.get(why, 0) + 1
    return why is None


def texture(gx0, w, h, fmt):
    """a texture whose level 0 stays GX in the converted file (texconv rule): its padded GE layout, keyed by
    k1 = FNV-1a of the GX level bytes (as the glue sees them at the texture's address), k2 = w | h << 12 | fmt << 24.
    Entry: u32 psm, pitch (texels), height, swizzled; the texels (16-aligned)."""
    import texconv
    r = texconv.padded(gx0, w, h, fmt)
    if r is None:
        STATS["tex_left"] += 1
        return
    psm, pitch, ph, swz, data = r
    ENTRIES[(fnv(gx0), w | h << 12 | fmt << 24)] = struct.pack("<IIII", psm, pitch, ph, int(swz)) + data
    STATS["tex"] += 1


STRIP_WHY = {}          # conv.py --strip: models by reason they keep their GC arrays (None = stripped)
STAMP = 0x44494547      # 'GEID': a stamped display list (gemodel.model; gx/model_geometry.inl DL_STAMP)
BB_K1 = 0xB111B0A2      # billboard blob of a model: (BB_K1, k2), bbbake.py, gx/billboards.inl nr_billboard_load
CROWN_K1 = 0xB111B0A3   # crown billboard (hybrid.py: the thin triangles; drawn with the far / far2 lists, which then hold only the thick ones)
HYBRID = os.environ.get("GEMODEL_HYBRID", "1") != "0"
HYB = False             # set per model by model(): it has a crown
BB_DIR = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "build", "billboards") if os.environ.get("GEMODEL_BB") == "1" else ""   # off since 2026-12-19 (halos, smears, no gain on the PSP); 1: bake them first (viewpaths.py, lod_export.py, bbbake.py)
PAIR_SALT = 0x5A17F00D
MIP_SALT = 0x3A1F00D5
T4_SALT = 0x7C1A40D5


def texture_clut(t4, w, h, pal, nmip=0, mips=b""):
    """palette of a CMPR texture converted to swizzled T4 in place (texconv.cmpr_t4), keyed k1 (returned, for the header stamp:
    conv.tex_stamp) = FNV-1a of the T4 texels + palette (2026-12-19: texels alone gave r205's flat black another flat
    texture's palette), k2 = (w | h << 12 | 14 << 24) ^ T4_SALT. Entry: u32 16 colours ABGR (GE 8888 CLUT); with mip levels then
    u32 nmip and the swizzled T4 levels 1..nmip (texconv.t4_mips, same palette)."""
    clut = b"".join(struct.pack("<BBBB", *c) for c in pal)
    k1 = fnv(bytes(t4) + clut)
    ENTRIES[(k1, (w | h << 12 | 14 << 24) ^ T4_SALT)] = clut + (
        struct.pack("<I", nmip) + mips if nmip else b"")
    STATS["tex_t4"] = STATS.get("tex_t4", 0) + 1
    return k1


def texture_t8(clut, texels, w, h):
    """a 256-colour picture as swizzled GE T8 beside its DXT1 texels; same k2 as texture_clut, told apart by the size.
    Entry: 256 x 8888 CLUT (1 KB), w x h texels. Returns k1 for the header stamp."""
    k1 = fnv(clut + texels)
    ENTRIES[(k1, (w | h << 12 | 14 << 24) ^ T4_SALT)] = clut + texels
    STATS["tex_t8"] = STATS.get("tex_t8", 0) + 1
    return k1


def texture_mips(ge0, w, h, nmip, mips):
    """DXT1 levels 1..nmip of a single-level CMPR texture (texconv.cmpr_mips), keyed k1 = FNV-1a of its converted
    level 0 (as the glue sees it in memory), k2 = (w | h << 12 | 14 << 24) ^ MIP_SALT.
    Entry: u32 psm = 8 DXT1, w, h, levels (1 + nmip); levels 1.. one after another (w / 2 x h / 2 first, 4 bits a texel)."""
    ENTRIES[(fnv(ge0), (w | h << 12 | 14 << 24) ^ MIP_SALT)] = struct.pack("<IIII", 8, w, h, 1 + nmip) + mips
    STATS["tex_mips"] = STATS.get("tex_mips", 0) + 1


def texture_pair(col, mask, data, w, h, nmip=0, mips=b""):
    """a DXT3 copy of a colour texture (converted DXT1 level 0 `col`) with the alpha of a mask texture (converted level 0
    `mask`), keyed k1 = FNV-1a of col, k2 = FNV-1a of mask ^ PAIR_SALT (as the glue sees both in memory).
    Entry: u32 psm = 9 DXT3, pitch, height, levels; level 0's blocks, then the smaller levels' (texconv.pair_mips)."""
    ENTRIES[(fnv(col), fnv(mask) ^ PAIR_SALT)] = struct.pack("<IIII", 9, (w + 3) // 4 * 4, (h + 3) // 4 * 4, 1 + nmip) + data + mips   # word 3: levels (DXT3 mips follow level 0)
    STATS["tex_pairs"] += 1


def texture_pair_t8(col, mask, clut, nl, data, w, h):
    """the colour + mask pair as swizzled GE T8 (texconv.pair_t8), same keys as texture_pair.
    Entry: u32 psm = 5 T8, w, h, levels; 256 x 8888 CLUT (1 KB); level 0 then the smaller levels (1 byte a texel)."""
    ENTRIES[(fnv(col), fnv(mask) ^ PAIR_SALT)] = struct.pack("<IIII", 5, w, h, nl) + clut + data
    STATS["tex_pairs"] += 1
    STATS["tex_pairs_t8"] = STATS.get("tex_pairs_t8", 0) + 1


def _parts(m):
    """the model's parts: (display list bytes, texture id)"""
    d, base, size, p, out = m["d"], m["base"], m["size"], m["pparts"], []
    for _ in range(m["ndl"]):
        if p + 0x20 > size:
            break
        n = struct.unpack_from("<I", d, base + p + 0x18)[0]
        dl = bytes(d[base + p + 0x20:base + p + 0x20 + n])
        if len(dl) == n and n >= 8:
            out.append((dl, d[base + p + 0x0C]))
        p += 0x20 + ((n + 31) & ~31)
    return out


def _plain_model(m):
    for dl, _tid in _parts(m):
        e = build(dl, m["col"], m["shift"], m["vtx"], m["tex"], m["clr"], m["s16"], m["limit"],
                  m["nrm"], m["nrm_s8"], False, 0, m["keep"], rigid=True)
        if e is not None:
            ENTRIES[(fnv(dl), m["k2"])] = e
            STATS["lists"] += 1


def _cards(pid, idx):
    """many tiny separate pieces (grass, straw, leaf cards): >= 20 pieces, median <= 4 triangles"""
    par = list(range(max(pid) + 1))
    def f(x):
        while par[x] != x:
            par[x] = par[par[x]]; x = par[x]
        return x
    for t in range(0, len(idx) - 2, 3):
        a, b, c = f(pid[idx[t]]), f(pid[idx[t + 1]]), f(pid[idx[t + 2]])
        par[a] = b; par[f(b)] = f(c)
    n = {}
    for t in range(0, len(idx) - 2, 3):
        r = f(pid[idx[t]]); n[r] = n.get(r, 0) + 1
    v = sorted(n.values())
    return len(v) >= 20 and v[len(v) // 2] <= 4



def _thin_cards(idx, pid, pos, keep):
    """far list of a card part (tree leaves, straw): only the biggest separate pieces, `keep` of the triangles.
    2026-11-13: one r101 tree model is placed 7 times; its far list (cards do not decimate) was 10k triangles a frame."""
    par = list(range(max(pid) + 1))
    def f(x):
        while par[x] != x:
            par[x] = par[par[x]]; x = par[x]
        return x
    for t in range(0, len(idx) - 2, 3):
        a, b, c = f(pid[idx[t]]), f(pid[idx[t + 1]]), f(pid[idx[t + 2]])
        par[a] = b; par[f(b)] = f(c)
    piece = {}
    for t in range(0, len(idx) - 2, 3):
        p0, p1, p2 = (pos[idx[t + k]] for k in range(3))
        u = [p1[k] - p0[k] for k in range(3)]; v = [p2[k] - p0[k] for k in range(3)]
        cr = (u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0])
        e = piece.setdefault(f(pid[idx[t]]), [0.0, []])
        e[0] += sum(q * q for q in cr) ** .5; e[1] += idx[t:t + 3]
    out, budget = [], int(len(idx) // 3 * keep)
    for area, tri in sorted(piece.values(), key=lambda e: -e[0]):
        if len(out) // 3 >= budget:
            break
        out += tri
    return out

def _bake_model(m):
    import numpy as np
    import bake
    src = WORKS.get(m["base"])
    if src:
        tpl = src[0][src[1]:]
    else:                                        # no room work: the file's TPL with as many textures, nearest
        c = [(abs(o - m["base"]), snap) for o, n, snap in TPLS if n == m["ntex"]]
        tpl = min(c, key=lambda x: x[0])[1] if c else None
    vtx, tex, clr, s16, sh = m["vtx"], m["tex"], m["clr"], m["s16"], 1 << m["shift"]
    parts = []
    for dl, tid in _parts(m):
        r = build(dl, m["col"], m["shift"], vtx, tex, clr, s16, m["limit"], keep=-2)
        if r:
            parts.append((dl, r[0], r[1], bake.gx_rgba(tpl, tid) if tpl else None))
    total = sum(len(i) // 3 for _d, _t, i, _x in parts)
    near, far = (BAKE_SMALL_NEAR, BAKE_SMALL_FAR) if total < BAKE_SMALL else (BAKE_NEAR, BAKE_FAR)
    BAKE_STATS["models"] += 1; BAKE_STATS["tris"] += total
    for dl, triples, idx, img in parts:
        pp = [struct.unpack_from("<hhh", vtx, t[0] * 8) for t in triples]
        weld = {}
        pid = [weld.setdefault(pp[v], len(weld)) for v in range(len(pp))]
        first = {}
        ii = [first.setdefault(pid[v], v) for v in idx]       # one vertex per position: the bake replaces the texcoords
        zero = [0] * len(pp)
        diag = sum((max(q[i] for q in pp) - min(q[i] for q in pp)) ** 2 for i in range(3)) ** .5
        leafy = _cards(pid, idx) or (img is not None and img.shape[2] == 4 and (img[..., 3] < 128).mean() >= 0.15)
        tn = BAKE_FOLIAGE * sh if leafy else min(near * sh, BAKE_ROUND * diag)
        red = _decimate(list(ii), pp, pid, zero, 0, loose=True, tol=tn, sym=True)
        if not red:                              # the part reduces away (grass cards): kept as it is (unbaked, its colours). Empty entries
            e = build(dl, m["col"], m["shift"], vtx, tex, clr, s16, m["limit"], m["nrm"], m["nrm_s8"],
                      False, 0, m["keep"], rigid=True)   # lost the
            ENTRIES[(fnv(dl), m["k2"])] = e if e is not None else _entry_empty(pp, m["shift"])   # grass patches (2026-11-13)
            BAKE_STATS["parts"] += 1
            continue
        used = sorted(set(red))
        loc = {v: i for i, v in enumerate(used)}
        P = np.array([pp[v] for v in used], float)
        T = np.array([loc[v] for v in red]).reshape(-1, 3)
        OP = np.array(pp, float)
        OUV = np.array([[a / (256.0 if s16 else 32768.0) for a in struct.unpack_from("<hh" if s16 else "<HH", tex, t[2] * 4)]
                        if t[2] * 4 + 4 <= len(tex) else [0.0, 0.0] for t in triples])
        OC = np.array([list(clr[t[1] * 4:t[1] * 4 + 3]) if clr and t[1] * 4 + 4 <= len(clr) else [255, 255, 255] for t in triples], float)
        side = bake.atlas_side(P, T, BAKE_TEXEL * sh, BAKE_MAX)
        while True:                              # many small charts: a bigger texture rather than the old path
            try:
                bpos, buv, bidx, atlas = bake.bake(P, T, [(OP, OUV, OC, np.array(idx, int).reshape(-1, 3), img)], side)
                break
            except ValueError:
                if side >= 256:
                    raise
                side *= 2
        # far list: the baked mesh reduced again; chart borders are texture seams, so the careful mode
        vpos = [tuple(int(round(c)) for c in q) for q in bpos]
        w2 = {}
        pid2 = [w2.setdefault(q, len(w2)) for q in vpos]
        far_idx = _decimate(list(bidx), vpos, pid2, [0] * len(vpos), 0, tol=(far if not leafy else BAKE_FOLIAGE * 2) * sh, sym=True)
        if leafy and far_idx:
            far_idx = _thin_cards(far_idx, pid2, vpos, BAKE_LEAF_FAR)
        tb = bake.dxt1(atlas)
        ENTRIES[(fnv(dl), m["k2"])] = _entry_baked(vpos, buv, list(bidx), far_idx, m["shift"], m["limit"], side, tb)
        BAKE_STATS["parts"] += 1; BAKE_STATS["near"] += len(bidx) // 3; BAKE_STATS["far"] += len(far_idx) // 3
        BAKE_STATS["tex_bytes"] += len(tb)


def _entry_empty(pp, frac):
    """a part with nothing left to draw: a one-vertex entry with no triangles"""
    head = struct.pack("<IIIBBBB3h3hI", 1, 0, 0, 0, frac, 1, 0, *pp[0], *pp[0], 1)
    return _pad(head) + _pad(struct.pack("<HHhhh", 0, 0, *pp[0])) + _pad(struct.pack("<H", 0))


def _entry_baked(vpos, uv, idx, lod, frac, limit, side, tex):
    """a baked part (flags 0x80): plain vertices (u16 u, v frac 15; s16 x, y, z), no colours or normals, the split for
    the guard band, strips, then the texture section: u32 w, h, psm (8 = DXT1), 0; the GE DXT1 texels"""
    verts = [[x, y, z, min(65535, max(0, int(round(u * 32768)))), min(65535, max(0, int(round(v * 32768)))), (), -1, -1, (0, 0, 0)]
             for (x, y, z), (u, v) in zip(vpos, uv)]
    nv = len(verts)
    if len(lod) >= len(idx):
        lod = []
    ni_in = len(idx)
    sidx = _split(idx, verts, limit)
    nosplit = len(verts) - nv > NOSPLIT_GROW * nv   # (always splitting: r101 near 35k -> 214k triangles; those parts get the clipper)
    if nosplit and NOSPLIT_SPLIT > SPLIT:
        del verts[nv:]
        sidx = _split(idx, verts, limit * NOSPLIT_SPLIT / SPLIT)
        nosplit = len(verts) - nv > NOSPLIT_GROW * nv
    if not nosplit:
        _seal(sidx, verts, nv, max(1.0, SEAL_MM * limit / SPLIT))
    if not lod and not nosplit and len(sidx) > ni_in * 5 // 4:
        lod = idx              # no far list: the unsplit list (r101: a 369-triangle house part split to 1421, drawn 7 times)
    if nosplit:
        del verts[nv:]
    else:
        idx = sidx
    nv0, nv = nv, len(verts)
    if nv > 65535:
        raise ValueError("too many vertices")
    pos = [w[:3] for w in verts]
    bmin = [min(q[k] for q in pos) for k in range(3)]
    bmax = [max(q[k] for q in pos) for k in range(3)]
    small = int(all((bmax[k] - bmin[k]) / float(1 << frac) <= SMALL for k in range(3)))
    vb = bytearray()
    for x, y, z, u, v, *_ in verts:
        vb += struct.pack("<HHhhh", u, v, x, y, z)
    head = struct.pack("<IIIBBBB3h3hI", nv, len(idx), len(lod), 0, frac, small, 0x80 | 0x40 | (0x20 if nosplit else 0), *bmin, *bmax, nv0)
    out = _pad(head) + _pad(bytes(vb)) + _pad(struct.pack("<%dH" % nv, *([0] * nv)))
    out += _pad(struct.pack("<%dH" % len(idx), *idx))
    if lod:
        out += _pad(struct.pack("<%dH" % len(lod), *lod))
    if nv > nv0:
        out += _pad(struct.pack("<%dH" % (2 * (nv - nv0)), *[q for w in verts[nv0:] for q in w[6:8]]))
    st, stl = _strips(idx), (_strips(lod) if lod else [])
    out += _pad(struct.pack("<IIII", len(st), len(stl), 0, 0)) + _pad(struct.pack("<%dH" % len(st), *st))
    if stl:
        out += _pad(struct.pack("<%dH" % len(stl), *stl))
    out += struct.pack("<IIII", side, side, 8, 0) + _pad(tex)
    return out


def sidecar():
    """the sidecar bytes for ENTRIES (then cleared), or None when there are none"""
    for m in PENDING:
        try:
            _bake_model(m)
        except Exception as ex:                  # one model that does not bake keeps the old path
            BAKE_STATS["failed"] += 1
            print("gemodel: %s: model at %#x not baked (%s)" % (FILE, m["base"], ex))
            _plain_model(m)
    PENDING.clear()
    if not ENTRIES:
        return None
    keys = sorted(ENTRIES)
    off = 16 + 16 * len(keys)
    index, data = bytearray(), bytearray()
    for k in keys:
        e = ENTRIES[k]
        index += struct.pack("<IIII", k[0], k[1], off + len(data), len(e))
        data += e
    ENTRIES.clear()
    return b"GESC" + struct.pack("<III", VERSION, len(keys), 0) + bytes(index) + bytes(data)
