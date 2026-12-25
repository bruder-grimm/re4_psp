#!/usr/bin/env python3
"""Where the slow frames of a run come from: frametrace.bin (switch frametrace.txt, port/glue/gx/frame_trace.inl).
usage: frame_trace.py FILE [FIRST_FRAME] [--worst N] [--csv OUT]
Times in ms. cpu = interval - GE wait. A frame is slow when it took more than two vertical blanks."""
import argparse, sys
import numpy as np

A = argparse.ArgumentParser()
A.add_argument("file")
A.add_argument("first", nargs="?", type=int, default=0)
A.add_argument("--worst", type=int, default=15)
A.add_argument("--csv")
a = A.parse_args()
PROF, FIELDS = 20, "interval wait vblanks tris draws far skinned culled clipped loads built opens tested copied x z yaw".split()
b = open(a.file, "rb").read()
names = [b[16 * k:16 * k + 16].split(b"\0")[0].decode() for k in range(PROF)]
names = [n for n in names if n]
t = np.dtype([(f, "<i2" if f in ("x", "z", "yaw") else "<u2") for f in FIELDS] + [("prof", "<u2", PROF)])
r = np.frombuffer(b[16 * PROF:], t)[a.first:]
ms = lambda f: r[f] / 100.0  # noqa: E731
dt, wait, prof = ms("interval"), ms("wait"), r["prof"][:, :len(names)] / 100.0
cpu, slow = dt - wait, r["vblanks"] > 2
print("%d frames, %.1f fps; slow %d (%.0f %%); interval mean %.1f median %.1f p95 %.1f max %.1f; cpu %.1f, GE wait %.1f, tris %.0f" %
      (len(r), 1000 / dt.mean(), slow.sum(), 100 * slow.mean(), dt.mean(), np.median(dt), np.percentile(dt, 95), dt.max(), cpu.mean(), wait.mean(), r["tris"].mean()))
print("vertical blanks a frame: " + ", ".join("%d: %d" % (v, n) for v, n in zip(*np.unique(r["vblanks"], return_counts=True))))
rows = [("GE wait", wait)] + [(n, prof[:, k]) for k, n in enumerate(names)] + [(f, r[f].astype(float)) for f in FIELDS[3:14]]
print("%-16s %8s %8s %8s" % ("mean of", "ok", "slow", "more"))
for n, v in rows:
    if v.any():
        ok, bad = v[~slow].mean() if (~slow).any() else 0, v[slow].mean() if slow.any() else 0
        print("%-16s %8.1f %8.1f %+8.1f" % (n, ok, bad, bad - ok))
order = [k for k in np.argsort(-prof.mean(0)) if prof[:, k].mean() > 0.3][:8]
print("\nworst frames:\nframe     ms   vb   wait  " + "  ".join("%9.9s" % names[k] for k in order) + "   tris skin load built open   x      z  yaw")
line = lambda i: "%5d %6.1f %4d %6.1f  " % (i + a.first, dt[i], r["vblanks"][i], wait[i]) + "  ".join("%9.1f" % prof[i, k] for k in order) + \
    " %6d %4d %4d %5d %4d %6.1f %6.1f %4d" % (*(r[f][i] for f in ("tris", "skinned", "loads", "built", "opens")), r["x"][i] / 100, r["z"][i] / 100, r["yaw"][i])  # noqa: E731
for i in sorted(np.argsort(-dt)[:a.worst]):
    print(line(i))
print("\n60-frame windows: frame  fps  slow   cpu  wait   tris skin   x      z  yaw")
for i in range(0, len(r) - 59, 60):
    s = slice(i, i + 60)
    print("%5d %5.1f %4d %6.1f %5.1f %6.0f %4.0f %6.1f %6.1f %4d" % (i + a.first, 1000 / dt[s].mean(), slow[s].sum(), cpu[s].mean(), wait[s].mean(),
          r["tris"][s].mean(), r["skinned"][s].mean(), r["x"][i] / 100, r["z"][i] / 100, r["yaw"][i]))
if a.csv:
    with open(a.csv, "w") as f:
        f.write(",".join(["frame"] + FIELDS + names) + "\n")
        for i in range(len(r)):
            f.write(",".join(map(str, [i + a.first] + [r[k][i] for k in FIELDS] + list(prof[i]))) + "\n")
