#!/usr/bin/env python3
"""Write port/tools/hot_order.txt: the functions the per-frame loop runs most, in the order link.py places them at the
start of .text (2026-11-21). Measure the resulting
layout in the 16 KB two-way I-cache with the normal build.

usage: hotorder.py FNPROF_TABLE.txt [--elf build/link/re4.elf] [--kb 32]
FNPROF_TABLE.txt = fnprof.py output (--sort excl). Picks functions with >= 20 calls/frame or >= 0.3 ms/frame exclusive,
most I-misses per frame and byte first (the code that keeps falling out of the cache), until KB of code."""
import argparse, os, subprocess
ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
NM = os.path.expanduser("~/pspdev/bin/psp-nm")
SKIP = ("glue_unlock", "fnprof_", "me_clip_run", "<outside")

ap = argparse.ArgumentParser()
ap.add_argument("table")
ap.add_argument("--elf", default=os.path.join(ROOT, "build", "link", "re4.elf"))
ap.add_argument("--kb", type=int, default=32)
a = ap.parse_args()

def nm(*f):   # (address, size, name) in nm order: the same line order with and without -C
    out = []
    for l in subprocess.run([NM, "-S", *f, a.elf], capture_output=True, text=True).stdout.splitlines():
        p = l.split(" ", 3)
        if len(p) == 4 and p[0] and p[1] and p[2] in "tT":
            out.append((int(p[1], 16), p[3], int(p[0], 16)))
    return out
raw, dem = nm(), nm("-C")
assert len(raw) == len(dem)
by_dem = {}
at = {}
for sz, m, ad in raw:
    at.setdefault(ad, []).append(m)
for (sz, n, ad), (_, m, _) in zip(dem, raw):
    by_dem.setdefault(n, (sz, " ".join(at[ad])))   # aliases (PSMTXConcat = C_MTXConcat): the section carries the target's name
rows = []
for l in open(a.table):
    p = l.split(None, 14)
    if len(p) < 15 or not p[0].endswith("%") or p[0] == "excl%":
        continue
    excl, calls, imiss, fn = float(p[1]), float(p[3]), float(p[10]), p[14].strip()
    if fn.startswith(SKIP) or "+" in fn or (calls < 20 and excl < 0.3):
        continue
    if fn in by_dem:
        rows.append((imiss, fn, *by_dem[fn]))
rows.sort(key=lambda r: r[0] / max(r[2], 64), reverse=True)   # I-misses per byte: small hot helpers first
tot, out = 0, []
for imiss, fn, sz, mangled in rows:
    if tot + sz > a.kb * 1024:
        continue
    tot += sz
    out.append(mangled)
open(os.path.join(ROOT, "port", "tools", "hot_order.txt"), "w").write(
    "# hotorder.py: hot functions, placed first in .text by link.py (%d functions, %d bytes)\n" % (len(out), tot) + "\n".join(out).replace(" ", "\n") + "\n")
print("hot_order.txt: %d functions, %d bytes" % (len(out), tot))
