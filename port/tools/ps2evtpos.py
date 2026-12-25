#!/usr/bin/env python3
"""Every EvtPosSet of the PS2's room modules: where the player stands after a movie scene (event name, x y z angle)."""
import os, re, struct, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import ps2calls, ps2rel, ps2swap
seen = {}
for m in ps2calls.MODS:
    d = bytes(ps2swap.afs().get(m + ".rel")); L, _ = ps2rel.lines(m + ".rel")
    t, ev, i = ps2calls.Track(), "?", 0
    L = [x for x in L if x[0] >= 0x100]
    while i < len(L):
        a, x, s = L[i]
        if x.startswith("jal"):
            t.step(L[i + 1][1]); n = ps2calls.bare(s[0]) if s and s[1] == 4 else "local"
            if n.startswith("EvtRead") or n.startswith("EvtSet"):
                p = t.r.get("a1")
                if p and p < len(d):
                    e = d[p:p + 40].split(b"\0")[0].decode("latin-1")
                    if ".evd" in e: ev = "%s:%s" % (n, e.split("/")[-1])
            if n == "EvtPosSet": seen.setdefault((ev, tuple(t.args()[8:12])), []).append("%s:%x" % (m, a))
            t.called(); i += 2; continue
        if x.startswith("jr ra"): t = ps2calls.Track(); ev = "?"
        else: t.step(x)
        i += 1
for (e, p), w in sorted(seen.items(), key=lambda k: k[0][0].split(":")[-1]): print("%-36s %s  %s" % (e, " ".join(map(str, p)), " ".join(w)))
