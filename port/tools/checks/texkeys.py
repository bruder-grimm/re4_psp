#!/usr/bin/env python3
"""texkeys.py [DISC]: T4 palette rows of all sidecars with one key but different palettes: the glue then draws one of them with the
other's colours (r205: a flat black shadow texture came out white, 2026-12-19). Run after gedup.py. Exit 1 if any."""
import collections, glob, hashlib, os, struct, sys    # noqa: E401
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
import gedup, gemodel    # noqa: E401, E402
disc = sys.argv[1] if len(sys.argv) > 1 else os.path.join(gedup.ROOT, "build", "disc_act")
pak = open(os.path.join(disc, "ge.pak"), "rb")
seen, done = collections.defaultdict(lambda: collections.defaultdict(list)), {}
for p in sorted(glob.glob(os.path.join(disc, "**", "*.ge"), recursive=True)):
    ver, rows = gedup.read_index(p)
    if ver is None:
        continue
    for k1, k2, off, size in rows:
        t = k2 ^ gemodel.T4_SALT
        if t >> 24 != 14 or max(t & 0xFFF, t >> 12 & 0xFFF) > 512 or not size or (size - 64 and size < 68):
            continue
        if off not in done:
            pak.seek(off); done[off] = pak.read(64)
        seen[(k1, t)][done[off]].append(os.path.relpath(p, disc))
bad = {k: v for k, v in seen.items() if len(v) > 1}
print("texkeys: %d T4 keys, %d with more than one palette, in %d files" % (len(seen), len(bad), len({f for v in bad.values() for fs in v.values() for f in fs})))
for (k1, t), v in sorted(bad.items(), key=lambda kv: -sum(map(len, kv[1].values())))[:12]:
    print("  %08x %dx%d:" % (k1, t & 0xFFF, t >> 12 & 0xFFF), "; ".join("%s %d files (%s)" % (pal[:4].hex(), len(fs), fs[0]) for pal, fs in list(v.items())[:5]))
sys.exit(bool(bad))
