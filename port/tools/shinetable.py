#!/usr/bin/env python3
"""shine.tsv: the shine (specular) numbers of the parts whose GameCube version shines and whose PS2 version does not. The PS2 disc has
the numbers of most parts itself; where its models were merged or remade they are 0. Made once from both discs, then the build needs
the PS2 disc only (ps2body.shine). Material numbers alone: no geometry, no pictures.

usage (developer, both images): shinetable.py GAMECUBE_IMAGE > port/tools/shine.tsv"""
import collections
import multiprocessing
import os
import sys
import zlib

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import conv
import ps2body
import ps2swap
import meshbin

NEAR = 0.02       # of the model's size: a GameCube triangle further away is another thing
SHARE = 0.7       # of a PS2 part's triangles that must lie on one shiny GameCube material


def middles(mesh, part):
    tri = part.triangles()
    if not tri:
        return np.zeros((0, 3))
    pos = np.array([v[:3] for v in mesh.vtx], float) / (1 << mesh.shift)
    return pos[np.array([[v[0] for v in t] for t in tri])].mean(1)


def material(p):
    return (p.spec_tex, *p.spec_rgb, p.spec_pow or 50) if p.flags & 3 and not p.flags & 0x90 and p.spec_type == 0 else None


def compare(gc, ps):
    """[(part, material)] of the PS2 mesh, and the share of its triangles that lie on the GameCube mesh"""
    where = [middles(gc, p) for p in gc.parts]
    points = np.concatenate(where) if where else np.zeros((0, 3))
    if not len(points):
        return [], 0.0
    owner = np.repeat(np.arange(len(where)), [len(w) for w in where])
    size = np.linalg.norm(points.max(0) - points.min(0)) or 1.0
    out, hit, total = [], 0, 0
    for k, p in enumerate(ps.parts):
        m = middles(ps, p)[:: max(1, p.n_poly // 150)]
        if not len(m):
            continue
        d = np.linalg.norm(m[:, None] - points[None], axis=2)
        i = d.argmin(1)
        near = d[np.arange(len(m)), i] < NEAR * size
        hit, total = hit + near.sum(), total + len(m)
        votes = collections.Counter(material(gc.parts[owner[j]]) for j, ok in zip(i, near) if ok)
        if not votes or p.flags & 0x93:
            continue
        best, n = votes.most_common(1)[0]
        if best and n >= SHARE * len(m):
            out.append((k, best))
    return out, hit / max(total, 1)


def bodies(path, disc):
    """(GameCube models, PS2 models) of a file: {entry: bytes}"""
    name = ps2body.Ps2Disc().map[path]
    ps, gc = bytes(ps2swap.afs().get(name)), bytes(disc.file(path))
    if path.endswith(".bin"):
        return {0: gc}, {0: ps}
    if path.endswith((".das", ".drs")):
        gc = gc[int.from_bytes(gc[0x2C:0x30], "big"):]
    out = []
    for d, be in ((gc, True), (ps, False)):
        _, rel, ents = ps2swap.parse_body(d, be)
        out.append({i: ps2swap.entry_bytes(d, ents, rel, i) for i, (tag, o) in enumerate(ents) if tag == "BIN" and o})
    return out


def one(job):
    path, image = job
    rows = []
    try:
        gcs, pss = bodies(path, conv.Disc(image))
    except Exception as ex:
        return path, rows, str(ex)
    def load(f, b):
        try:
            return f(b)
        except Exception:
            return None                          # BIN is a generic tag
    gcs = {i: m for i, m in ((i, load(meshbin.parse, b)) for i, b in gcs.items()) if m}
    for i, b in pss.items():
        m = load(lambda b: meshbin.parse(ps2body.bin_be(b, False)), b)
        if not m or not gcs:
            continue
        found, share = compare(gcs[i], m) if i in gcs else ([], 0.0)
        if share < 0.6:                          # the entries are numbered differently: the model that fits best
            found, share = max((compare(g, m) for g in gcs.values()), key=lambda r: r[1])
        if share >= 0.6:
            rows += [(zlib.crc32(b), k, *mat, path) for k, mat in found]
    return path, rows, ""


if __name__ == "__main__":
    image = sys.argv[1]
    have = conv.Disc(image).files
    paths = [p for p in ps2body.Ps2Disc().map if p in have and p.startswith(("em/", "ss/")) and p.endswith((".drs", ".dat", ".bin"))]
    rows = {}
    with multiprocessing.Pool(5) as pool:
        for path, r, err in pool.imap_unordered(one, [(p, image) for p in paths]):
            if err:
                print("%s: %s" % (path, err), file=sys.stderr)
            for x in r:
                rows.setdefault(x[:2], x)
    print("# crc32 of the PS2 model, part, highlight picture, red, green, blue, size, file (shinetable.py)")
    for x in sorted(rows.values(), key=lambda x: (x[-1], x[0], x[1])):
        print("%08x\t%s" % (x[0], "\t".join(map(str, x[1:]))))
