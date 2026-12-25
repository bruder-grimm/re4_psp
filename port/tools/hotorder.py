#!/usr/bin/env python3
"""Write port/tools/hot_order.txt, the functions link.py places first in .text, from PC samples of a PSP run.

usage: hotorder.py SAMPLES.bin BASE_HEX ELF [OUT]     (SAMP=600 port/tools/device/spot.sh SNAP TAG -> build/run/samp_TAG.bin / .base)
The functions are grouped by the part of the frame they run in (the sampler's phase tags), the most samples per byte first, so what
runs together does not push itself out of the 16 KB instruction cache. Measured 2026-12-25, r101, two views: -1.0 and -1.1 ms a frame
against the list of November, of which only 11 % of the samples were left. Half the budget gave -0.6, twice as much -0.5."""
import bisect, collections, os, struct, subprocess, sys

NM = os.path.expanduser("~/pspdev/bin/psp-nm")
GROUPS = [((111, 113, 116, 118, 119, 20), 64),      # models: phase tags, KB of code
          ((117,), 16),                             # effects
          ((6,), 16),                               # objTrans
          ((14,), 32),                              # EmMgr.move
          ((15, 13, 5, 16, 17, 18, 2, 7), 32)]      # Leon, scenario, camera, the rest


def main():
    samples, base, elf = sys.argv[1], int(sys.argv[2], 16), sys.argv[3]
    out = sys.argv[4] if len(sys.argv) > 4 else os.path.join(os.path.dirname(os.path.abspath(__file__)), "hot_order.txt")
    lines = [l.split(" ", 3) for l in subprocess.run([NM, "-S", elf], capture_output=True, text=True, check=True).stdout.splitlines()]
    functions = sorted((int(p[0], 16), int(p[1], 16), p[3]) for p in lines if len(p) == 4 and p[0] and p[1] and p[2] in "tT")
    starts, data = [f[0] for f in functions], open(samples, "rb").read()
    count = [collections.Counter() for _ in GROUPS]
    for pc, tag in struct.iter_unpack("<II", data[:len(data) & ~7]):
        k = bisect.bisect_right(starts, pc - base) - 1
        if k >= 0 and pc - base < sum(functions[k][:2]):
            for c, (tags, _) in zip(count, GROUPS):
                c[k] += tag >> 24 in tags
    order = []
    for c, (_, kb) in zip(count, GROUPS):
        size = 0
        for k in sorted(c, key=lambda k: (c[k] / max(functions[k][1], 64), k), reverse=True):
            if c[k] >= 8 and c is max(count, key=lambda q: q[k]) and size + functions[k][1] <= kb * 1024:
                size += functions[k][1]
                order.append(functions[k][2])
    if not order:
        sys.exit("no function has 8 samples: is BASE_HEX that of this run?")
    order = [n for n in order if n.replace("_", "").replace(".", "").replace("$", "").isalnum()]
    open(out, "w").write("# hotorder.py: %d functions, placed first in .text by link.py\n" % len(order) + "\n".join(order) + "\n")
    print("%s: %d functions" % (out, len(order)))


if __name__ == "__main__":
    main()
