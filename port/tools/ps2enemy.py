#!/usr/bin/env python3
"""Enemy code: the numbers the PS2's module uses against the numbers in our source, function by function.
usage: ps2enemy.py em10.rel decomp/src/em10/em10.cpp [ints]     ints: whole numbers too (many are register offsets or loop bounds)
Both sides keep the source order, so the functions are matched in order by their calls and float numbers."""
import collections, math, re, struct, subprocess, sys
import os; sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import ps2rel

INL, INTS = True, "ints" in sys.argv
NOISE = set("Vu0Atan2f Vu0Sinf Vu0Cosf IsGanado PSVECNormalize SQRTF EmReserveDropItem EmSetDie memset PlSetFace PlSetDamageSe PSMTXMultVec setEffAlways setEffAlways2 setEffFall setStatus clearStatus PlDeleteEff SubCharSetFace ckTrans addModel create".split())
def f32(v): return struct.unpack("<f", struct.pack("<I", v & 0xFFFFFFFF))[0]
def key(x): return "%.5g" % abs(x)

def ps2(name):
    L, _ = ps2rel.lines(name)
    fn, cur, hi, end = [], None, {}, 0
    for a, t, s in L:
        op, _, arg = t.partition(" ")
        if cur is None:
            if op == "nop": continue
            cur = {"at": a, "f": collections.Counter(), "c": collections.Counter(), "i": collections.Counter(), "far": 0, "n": 0}; hi = {}
        cur["n"] += 1
        if op.startswith("b") or op == "j":
            m = re.search(r"0x([0-9a-f]+)$", arg)
            if m and int(m[1], 16) > a: cur["far"] = max(cur["far"], int(m[1], 16))
        if op == "lui" and not s:
            r, v = arg.split(","); hi[r] = int(v, 0) << 16
        elif op == "ori":
            p = arg.split(",")
            if p[0] == p[1] and p[0] in hi: hi[p[0]] |= int(p[2], 0)
        elif op == "mtc1":
            r, _d = arg.split(",")
            if r in hi and 0.0005 < abs(f32(hi[r])) < 1e12: cur["f"][key(f32(hi[r]))] += 1
        elif op == "jal" and s:
            n = s[0].split("__")[0]; cur["c"][n] += 1
        elif op in ("li", "slti", "sltiu"):
            v = int(arg.split(",")[-1], 0)
            if v > 3: cur["i"][v] += 1
        if end: fn.append(cur); cur = None; end = 0
        elif op == "jr" and arg.startswith("ra") and a >= cur["far"] - 4: end = 1
    return fn

def ours(path):
    s = subprocess.run(["git", "show", "HEAD:" + os.path.relpath(path)], capture_output=True, text=True).stdout or open(path).read()
    s = re.sub(r"/\*.*?\*/", "", re.sub(r"//.*", "", s), flags=re.S)
    fn = []
    for m in re.finditer(r"^(?:static )?(?:inline )?[\w\*]+[ \*]+([\w:~]+)\(([^;{}]*)\)\s*\n\{(.*?)^\}", s, re.M | re.S):
        b = m[3]
        F = collections.Counter(key(float(x)) for x in re.findall(r"(?<![\w.])(\d+\.\d*(?:e[+-]?\d+)?)f", b) if 0.0005 < float(x))
        if "PI" in b: F[key(math.pi)] += 1
        C = collections.Counter(re.findall(r"\b([A-Za-z_]\w+)\(", b))
        I = collections.Counter(int(x, 0) for x in re.findall(r"(?<![\w.])(0x[0-9A-Fa-f]+|\d+)(?![\w.])", b))
        fn.append({"name": m[1], "i": I, "f": F, "c": C, "line": s[:m.start()].count("\n") + 1})
    return fn

def score(p, o):
    f = sum((p["f"] & o["f"]).values()); c = sum(1 for k in p["c"] if k in o["c"])
    bad = sum((p["f"] - o["f"]).values()) + sum(1 for k in p["c"] if k not in o["c"])
    miss = sum(1 for k in o["f"] if k not in p["f"])
    return 3 * f + 2 * c - 1.2 * bad - 0.8 * miss

def main():
    P, O = ps2(sys.argv[1]), ours(sys.argv[2])
    n, m = len(P), len(O)
    best = [[0.0] * (m + 1) for _ in range(n + 1)]; how = [[0] * (m + 1) for _ in range(n + 1)]
    for i in range(n - 1, -1, -1):
        for j in range(m - 1, -1, -1):
            t = (best[i + 1][j + 1] + score(P[i], O[j]) + 0.1, 1); u = (best[i + 1][j], 2); v = (best[i][j + 1], 3)
            best[i][j], how[i][j] = max(t, u, v)
    i = j = same = 0; free_p, free_o = [], []
    while i < n and j < m:
        h = how[i][j]
        if h == 1:
            p, o = P[i], O[j]; a = {k for k in p["f"] if k not in o["f"]}; b = {k for k in o["f"] if k not in p["f"]}
            ca = {k for k in p["c"] if k not in o["c"]}
            a -= {"0.31831", "3.1416", "0.0039062"} - o["f"].keys() if INL else set()
            ca -= NOISE
            pi = {k for k, v in p["i"].items() if k not in o["i"]}
            oi = {k for k in o["i"] if k not in p["i"]} if p["i"] else set()
            if a or b or ca or (INTS and pi and len(pi) < 12): print("%s (0x%x, line %d): only PS2 %s %s | only ours %s" % (o["name"], p["at"], o["line"], sorted(a), sorted(ca), sorted(b)) + (" ints PS2 %s" % sorted(pi) if INTS and pi else ""))
            else: same += 1
            i += 1; j += 1
        elif h == 2: free_p.append(P[i]); i += 1
        else: free_o.append(O[j]); j += 1
    print("%d PS2 functions, %d ours, %d equal" % (n, m, same))
    for p in free_p:
        if p["n"] > 30: print("PS2 without partner: 0x%x, %d instructions, floats %s calls %s" % (p["at"], p["n"], sorted(p["f"])[:8], sorted(p["c"])[:8]))
    print("ours without partner:", " ".join(o["name"] for o in free_o))

if __name__ == "__main__": main()
