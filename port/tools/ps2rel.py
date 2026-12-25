#!/usr/bin/env python3
"""PS2 room / enemy module (.rel, SN "SNR2") with its symbols: what the PS2 code really does.
usage: ps2rel.py dis st1_1.rel [FUNCTION]        disassembly, calls and addresses named
       ps2rel.py calls FUNCTION [MODULE ...]     constant arguments a0..a3 of every call of FUNCTION, by caller
SNR2: u32 magic, relocs {u32 offset, u32 symbol << 8 | type, u32 addend} at [1] x [2], symbols {u32 name, u32 value, u32 hash}
at [3] x [4]; all offsets are file offsets."""
import bisect, os, re, struct, subprocess, sys, tempfile
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import ps2swap


def load(name):
    d = bytes(ps2swap.afs().get(name))
    R, nr, S, ns = struct.unpack_from("<4I", d, 4)
    sym = []
    for i in range(ns):
        n, v, _ = struct.unpack_from("<3I", d, S + 12 * i)
        sym.append((d[n:d.index(b"\0", n)].decode("latin-1"), v))
    rel = {}
    for i in range(nr):
        o, info, add = struct.unpack_from("<3I", d, R + 12 * i)
        rel[o] = (info >> 8, info & 0xFF, add)
    return d, sym, rel


def lines(name):
    """(address, text, symbol or None) of every instruction; `functions`: sorted [(address, name)]"""
    d, sym, rel = load(name)
    with tempfile.NamedTemporaryFile(suffix=".bin") as f:
        f.write(d); f.flush()
        s = subprocess.run([os.path.expanduser("~/pspdev/bin/psp-objdump"), "-D", "-z", "-b", "binary", "-m", "mips:5900", "-EL", f.name],
                           capture_output=True, text=True).stdout
    out = []
    for l in s.splitlines():
        m = re.match(r"\s*([0-9a-f]+):\t[0-9a-f]+ \t(.*)", l)
        if m:
            a = int(m[1], 16)
            r = rel.get(a)
            out.append((a, m[2].replace("\t", " "), r and (sym[r[0]][0], r[1], r[2])))
    return out, sorted((v, n) for n, v in sym if v)


if __name__ == "__main__":
    if sys.argv[1] == "dis":
        L, F = lines(sys.argv[2])
        for a, t, s in L:
            print("%06x %-36s %s" % (a, t, s or ""))
        print(F[:40])
