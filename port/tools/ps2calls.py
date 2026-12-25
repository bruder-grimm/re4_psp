#!/usr/bin/env python3
"""Compare the room scripts of our program with the PS2's own: calls whose constant arguments differ (object numbers, positions,
flags). The game code comes from the GameCube, the data from the PS2 disc, so such a difference can break a room.
usage: ps2calls.py ELF [ROOM ...] [--extra] | --theirs | --enemies   (uses build/ps2/rel cache through ps2rel.lines)"""
import collections, difflib, os, re, struct, subprocess, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import ps2rel
MODS = ["st1_%d" % i for i in range(4)] + ["st2_%d" % i for i in range(5)] + ["st3_%d" % i for i in range(4)] + ["st4_0", "st5_0"]
BIN = os.path.expanduser("~/pspdev/bin/")
ARGS = ["a0", "a1", "a2", "a3", "t0", "t1", "t2", "t3"]
FARG = ["$f%d" % i for i in range(12, 20)]


class Track:
    """constants in registers, straight-line"""
    def __init__(s): s.r = {"zero": 0}; s.f = {}
    def step(s, t):
        p = t.replace(",", " ").split()
        if not p: return
        o, a = p[0], p[1:]
        r, f = s.r, s.f
        def n(x):
            try: return int(x, 0)
            except ValueError: return None
        if o == "lui": r[a[0]] = (n(a[1]) or 0) << 16 & 0xFFFFFFFF
        elif o == "li": r[a[0]] = n(a[1])
        elif o in ("ori", "addiu") and len(a) == 3:
            b = r.get(a[1]); i = n(a[2])
            r[a[0]] = None if b is None or i is None else ((b | i) if o == "ori" else (b + i) & 0xFFFFFFFF)
        elif o == "move": r[a[0]] = r.get(a[1])
        elif o == "mtc1": f[a[1]] = r.get(a[0])
        elif o == "mov.s": f[a[0]] = f.get(a[1])
        elif a and a[0].startswith("$f"):
            if o not in ("swc1", "c.lt.s", "c.le.s", "c.eq.s"): f[a[0]] = None
        elif a and o[0] != "s" and o[0] != "b" and o[0] != "j": r[a[0]] = None
        elif o in ("sll", "slt", "sltu", "slti", "sltiu", "sra", "srl", "subu", "seb", "seh"): r[a[0]] = None
    def args(s):
        g = lambda v: None if v is None else v - (1 << 32) if v >= 1 << 31 else v
        fl = lambda v: None if v is None else round(struct.unpack("<f", struct.pack("<I", v & 0xFFFFFFFF))[0], 3)
        return [g(s.r.get(x)) for x in ARGS] + [fl(s.f.get(x)) for x in FARG]
    def called(s):
        for x in list(s.r):
            if x[0] in "atv": s.r.pop(x)
        for x in list(s.f):
            if int(x[2:]) < 20: s.f.pop(x)


def functions(ins):
    """[(start, text, callee)] -> functions as lists of (callee, args, address)"""
    out, cur, t, i = [], [], Track(), 0
    while i < len(ins):
        a, x, c = ins[i]
        if x.startswith("jal"):
            if i + 1 < len(ins): t.step(ins[i + 1][1])
            if c: cur.append((c, t.args(), a))
            t.called(); i += 2; continue
        if x.startswith("jr ra"):
            i += 2; out.append(cur); cur = []; t = Track(); continue
        t.step(x); i += 1
    return out


def bare(n):
    m = re.match(r"(__\w\w|[A-Za-z_]\w*?)__\d*[A-Z0-9]", n)
    return m[1] if m else n


def ps2(mod):
    L, _ = ps2rel.lines(mod + ".rel")
    return functions([(a, t, bare(s[0]) if s and s[1] == 4 else local(L).get(t)) for a, t, s in L if a >= 0x100])


_local = {}
def local(L):
    """em_wrap's setEm and cEmWrap::setEm are in every module without a name: {"jal 0x..": name}"""
    if id(L) not in _local:
        starts = [0] + [L[i + 2][0] for i, x in enumerate(L[:-2]) if x[1].startswith("jr ra")]
        first = lambda a: max(x for x in starts if x <= a)
        got, r = collections.defaultdict(set), {}
        for a, t, s in L[:0x4000]:
            if s and s[1] == 4: got[first(a)].add(bare(s[0]))
        nop = {a for a, t, _ in L[:0x4000] if t == "nop"}
        real = lambda a: a if a not in nop else real(a + 4)
        w = [real(a) for a, c in got.items() if {"GetEmPtrFromList", "EmSetFromList2", "EmListSetAlive"} <= c]
        if w:
            r["jal 0x%x" % w[0]] = "Wrap.setEm"
            c = [real(first(a)) for a, t, _ in L[:0x4000] if t == "jal 0x%x" % w[0]]
            if c: r["jal 0x%x" % c[0]] = "setEm"
        _local[id(L)] = r
    return _local[id(L)]


def ours(elf):
    nm = subprocess.run([BIN + "psp-nm", "-C", "-n", elf], capture_output=True, text=True).stdout
    fs = [(int(l[:8], 16), l[11:]) for l in nm.splitlines() if l[9:10] in "tT"]
    out = {}
    for (a, n), (b, _) in zip(fs, fs[1:] + [(fs[-1][0] + 4, "")]):
        m = re.match(r"[rR]([1-5][0-9a-f]{2})_?\w*\(", n)
        if m and b > a: out.setdefault((m[1], n), []).append((a, b))
    lo, hi = min(x[0][0] for x in out.values()), max(y[1] for x in out.values() for y in x)
    s = subprocess.run([BIN + "psp-objdump", "-dC", "--no-show-raw-insn", "--start-address=%d" % lo, "--stop-address=%d" % hi, elf], capture_output=True, text=True).stdout
    ins = {}
    for l in s.splitlines():
        m = re.match(r"\s*([0-9a-f]+):\t(.*)", l)
        if m:
            t = m[2]; c = re.search(r"<(.*?)(\+0x[0-9a-f]+)?>$", t)
            c = c and not c[2] and re.sub(r"\(.*", "", c[1]).split("::")[-1]
            ins[int(m[1], 16)] = (re.sub(r"\s*<.*", "", t).replace("\t", " "), c)
    res = {}
    for k, v in out.items():
        a, b = v[0]
        f = functions([(x,) + ins[x] for x in range(a, b, 4) if x in ins])
        res[k] = [c for g in f for c in g]
    return res


if __name__ == "__main__":
    if "--enemies" in sys.argv:   # list numbers the PS2's room sets and area events it has that our room's source does not name
        src = os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../decomp/src/")
        key = {"setEm": 0, "Wrap.setEm": 1, "EmSetFromList2": 0, "EmSetFromList": 0, "SceAtDataSet_exec": 0, "SceAtDataSet_hide": 0, "SceSetItemEvent": 0, "SmdSetTrans": 0, "SceAtSetEnable": 0, "EstSet": 5, "SetPatrol": 0,
               "SeAtSetOnOff": 0, "EmReadSearch": 0}
        for m in MODS[:-1]:
            fs = ps2(m); starts = sorted((v, n[1:4].lower()) for v, n in ps2rel.lines(m + ".rel")[1] if re.match(r"R[0-9a-fA-F]{3}Init__Fv", n))
            for (lo, room), (hi, nxt) in zip(starts, starts[1:] + [(1 << 30, "")]):
                p = src + "st%s/r%s.cpp" % (room[0], room)
                if not os.path.exists(p): continue
                t = re.sub(r"//.*", "", open(p, errors="replace").read())
                q = src + "st%s/r%s.cpp" % (nxt[:1], nxt)   # a room's helpers can stand before its Init: also the next room's source
                own = len(re.findall(r"\bSceExec\(", t))
                if nxt and os.path.exists(q): t += re.sub(r"//.*", "", open(q, errors="replace").read())
                lit = lambda x: {int(v, 0) for v in re.findall(r"\b(0x[0-9A-Fa-f]+|\d+)\b", x) if v == "0" or not re.match(r"0\d", v)}
                all_ = lit(t); direct = collections.defaultdict(set)
                for n in key:
                    for g in re.findall(re.escape(n.replace("Wrap.", "")) + r"\(([^;]*)", t): direct[n] |= lit(g)
                new = sorted({(c[0], c[1][key[c[0]]]) for f in fs for c in f if c[0] in key and lo <= c[2] < hi and c[1][key[c[0]]] is not None})
                new = ["%s %d" % x for x in new if x[1] not in direct[x[0]] and (x[1] < 16 or x[1] not in all_)]
                n = sum(c[0] == "SceExec" for f in fs for c in f if lo <= c[2] < hi), own
                if new or n[0] > n[1]: print(room, m, "SceExec %d / ours %d" % n, "|", ", ".join(new))
        sys.exit()
    if "--theirs" in sys.argv:   # whole rooms: functions the PS2's room calls whose name is nowhere in our room's source
        src = os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../decomp/src/")
        noise = re.compile(r"^(OSReport|abort|malloc|free|str\w+|mem\w*|Mem\w*|_\w*|EvtPosSet|get|set|err|PSMTX\w*|PSVEC\w*|Rnd|\w*Matrix)$")
        for m in MODS[:-1]:
            fs = ps2(m); starts = sorted((v, n[1:4].lower()) for v, n in ps2rel.lines(m + ".rel")[1] if re.match(r"R[0-9a-fA-F]{3}Init__Fv", n))
            for (lo, room), (hi, _) in zip(starts, starts[1:] + [(1 << 30, "")]):
                p = src + "st%s/r%s.cpp" % (room[0], room)
                if not os.path.exists(p): print(room, m, "no source"); continue
                t = open(p, errors="replace").read()
                new = {}
                for B in fs:
                    if B and lo <= B[0][2] < hi:
                        for c in B:
                            if not noise.match(c[0]) and not re.search(r"\b%s\b" % re.escape(c[0]), t):
                                new.setdefault(c[0], []).append("%s,%s" % tuple("?" if v is None else v for v in c[1][:2]))
                if new: print(room, m, " ".join("%s(%s)" % (n, " | ".join(sorted(set(v))[:4])) for n, v in sorted(new.items())))
        sys.exit()
    extra = "--extra" in sys.argv; argv = [x for x in sys.argv if x != "--extra"]
    mine = ours(argv[1]); only = argv[2:]
    theirs = {}
    for m in MODS: theirs[m] = [f for f in ps2(m) if f]
    skip = re.compile(r"^(err|SceSleep|SceExit|EtcSetAddAmb|memset|memcpy|DebugTrg)$")
    clean = lambda l: [c for c in l if not re.match(r"[rR][1-5][0-9a-f]{2}_", c[0]) and not c[0].startswith("_") and not skip.match(c[0])]
    theirs = {m: [c for c in map(clean, v) if c] for m, v in theirs.items()}
    mine = {k: clean(v) for k, v in mine.items() if clean(v)}

    def match(A, cand):
        an, best = [c[0] for c in A], (0, None, None, None)
        for m, B in cand:
            if min(len(A), len(B)) * 3 < max(len(A), len(B)): continue
            sm = difflib.SequenceMatcher(None, an, [c[0] for c in B], autojunk=False)
            if sm.real_quick_ratio() + 0.2 < best[0]: continue
            r = sm.ratio() + 0.2 * sum(x == y and x is not None for i, j, n in sm.get_matching_blocks() for k in range(n) for x, y in zip(A[i + k][1], B[j + k][1])) / (1 + sum(x is not None for c in A for x in c[1]))
            if r > best[0]: best = (r, m, B, sm)
        return best
    # a module holds its rooms one after the other: sure matches of long functions give each room its stretch
    span = {}
    for (room, fn), A in mine.items():
        if len(A) < 8: continue
        r, m, B, _ = match(A, [(m, B) for m in MODS if m[2] == room[0] for B in theirs[m]])
        if r > 0.85: span.setdefault(room, {}).setdefault(m, []).append((B[0][2], len(A)))
    for room, d in span.items():
        m = max(d, key=lambda k: sum(n for _, n in d[k])); v = sorted(d[m])
        mid = v[len(v) // 2][0]
        v = [a for a, _ in v if abs(a - mid) < 0x5000]
        span[room] = (m, min(v), max(v))
    for (room, fn), A in sorted(mine.items()):
        if only and room not in only: continue
        if room not in span: print("%s %-40s room not found" % (room, fn[:40])); continue
        m, lo, hi = span[room]
        near = [(m, B) for B in theirs[m] if lo - 0x1800 <= B[0][2] <= hi + 0x1800]
        r, m, B, sm = match(A, near)
        if r < 0.5: print("%s %-40s no match (%.2f) %s" % (room, fn[:40], r, " ".join(c[0] for c in A)[:100])); continue
        if extra:   # order ignored: what only one side has (name, constant small arguments)
            K = lambda l: collections.Counter((c[0],) + tuple(v if v is not None and abs(v) < 1 << 16 else None for v in c[1][:2 if c[0] != "SceAtDataSet_exec" else 1]) for c in l if c[0] not in ("getRoomSavePtr", "SceExec", "mem_calloc", "SndCall"))
            a, b = K(A), K(B)
            blur = lambda x, y: [k for k in (x - y).elements() if not any(k[0] == q[0] and all(p is None or r is None or p == r for p, r in zip(k[1:], q[1:])) for q in (y - x))]
            f = lambda l: " ".join("%s(%s)" % (k[0], ",".join("?" if v is None else str(v) for v in k[1:])) for k in l)
            o, t = f(blur(a, b)), f(blur(b, a))
            if (o or t) and r > 0.75: print("%s %-32s OURS %s | PS2 %s  [%s:%x %.2f]" % (room, fn[:32], o or "-", t or "-", m, B[0][2], r))
            continue
        show = lambda l: " ".join("%s(%s)" % (c[0], ",".join(str(v) for v in c[1][:4] if v is not None and abs(v) < 1 << 16)) for c in l) or "-"
        for op, i1, i2, j1, j2 in sm.get_opcodes():
            if op == "equal":
                for x, y in zip(A[i1:i2], B[j1:j2]):
                    d = ["%s %s/%s" % (nm, p, q) for nm, p, q in zip(ARGS + FARG, x[1], y[1]) if p is not None and q is not None and p != q and (isinstance(p, float) or max(abs(p), abs(q)) < 1 << 16)]
                    if d: print("%s %-34s %-24s ours/PS2 %s  [%s:%x %.2f]" % (room, fn[:34], x[0], ", ".join(d), m, y[2], r))
            else:
                print("%s %-34s only ours: %s | only PS2: %s  [%s:%x %.2f]" % (room, fn[:34], show(A[i1:i2]), show(B[j1:j2]), m, B[min(j1, len(B) - 1)][2], r))
