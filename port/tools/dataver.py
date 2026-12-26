#!/usr/bin/env python3
"""Which converted files are out of date: CHANGES lists what every change of a converter touches (ps2build.sh, conv.py --update).

After a change to a converter:
  1. convert into a new folder:  port/tools/ps2build.sh build/disc_new
  2. dataver.py diff build/disc_act build/disc_new     the files that came out different
  3. add a line with their patterns to CHANGES
  4. dataver.py seal                                   writes dataver.sum, the checksum of the converters this list is right for
Changes of comments and layout do not count. release.sh refuses converters that are not sealed.

usage: dataver.py diff OLD NEW | seal | check | todo OUT | step OUT STEP | done OUT STEP"""
import fnmatch
import glob
import hashlib
import io
import multiprocessing
import os
import re
import struct
import sys
import tokenize

HERE = os.path.dirname(os.path.abspath(__file__))
SUM = os.path.join(HERE, "dataver.sum")
# (step of ps2build.sh, file patterns, reason). The place in the list is the version: append only. Steps other than conv run as a whole.
CHANGES = [
    ("*", "*", "release of 2026-12-22, 21:08"),
    ("conv", "ss/item/*,ss/cmn/itm*", "models of the items to examine"),
    ("conv", "st3/r333.das", "course of the jet-ski ride"),
    ("conv", "st?/*", "far geometry no longer crosses the surface behind it; mip levels for the island rooms"),
    ("conv", "em/em[456]6.*,em/em[456]c.*,em/em[456]d.*,em/em[456]f.*,em/em[567]0.*,em/pl0[bc].*,em/pl15.*,em/wep03.*,em/wep18.*,em/wep2[0145].*,"
             "em/wep3[12].*,em/wep46.*", "the code module of the files that share one"),
    ("conv", "etc/memcard.das", "save and load messages say PSP and Memory Stick"),
    ("conv", "em/*", "soft edges of effect and scope pictures, hair without holes in the enemy, player and weapon files"),
    ("conv", "st?/*", "room textures at the PS2's size (256); halved ones keep their grain instead of flat patches; hair without holes in the room files"),
    ("conv", "st?/*", "thin layers of scenery and doors lie at least 12 mm in front of the surface behind them"),
    ("conv", "st?/*,em/*", "the corners that cut big triangles cover the crack to the neighbour part (dots along seams, r308's ceiling)"),
    ("conv", "ss/eng/chap*,ss/eng/result*,ss/eng/title*,ss/eng/omk_*,ss/eng/ss_item*,ss/eng/ss_pzzl*,ss/eng/ss_cap*,ss/eng/ss_shop*",
     "title, results and menus with all 256 colours"),
    ("conv", "etc/core.das", "the GameCube's pictures of highlights (shine on jackets, gloves, weapons)"),
    ("conv", "em/*,ss/item/*,ss/cmn/itm*,ss/eng/ss_pzzl.dat", "bump pictures as the shine sorts by; the shine of parts whose numbers the PS2 disc lost (shine.tsv)"),
    ("conv", "em/pl09.*,st1/r100.das", "Leon's armor and one r100 picture are solid again (taken for a transparency mask)"),
]
LIST = ".converted"                              # OUT/.converted: "version path" for every file conv.py finished, last line wins


def newest(step, path=""):
    """the last version that changed this step (conv: this file)"""
    return max(i for i, (s, pats, _) in enumerate(CHANGES, 1)
               if s in ("*", step) and (step != "conv" or any(fnmatch.fnmatch(path, p) for p in pats.split(","))))


def record(out, paths, version=None):
    with open(os.path.join(out, LIST), "a") as f:
        f.writelines("%d %s\n" % (version or len(CHANGES), p) for p in paths)


def outdated(out, paths):
    """the files of paths that conv.py has to convert (again) in out"""
    name = os.path.join(out, LIST)
    if not os.path.exists(name) and all(os.path.exists(os.path.join(out, ".done_" + s)) for s in ("conv", "shadows")):
        record(out, [p for p in paths if os.path.exists(os.path.join(out, p))], 1)   # finished by the release that had no list yet
    have = {}
    if os.path.exists(name):
        for line in open(name):
            v, _, p = line.rstrip("\n").partition(" ")
            if p and line.endswith("\n"):        # a line cut off by a crash does not count
                have[p] = int(v)
    return [p for p in paths if have.get(p, 0) < newest("conv", p)]


def step_done(out, step):
    """a step's stamp holds the version it was made with; empty: made before there were versions"""
    try:
        return int(open(os.path.join(out, ".done_" + step)).read() or 1) >= newest(step)
    except FileNotFoundError:
        return False


def sources():
    """the converters: the scripts ps2build.sh runs, every module of ours they import, the C helpers"""
    dirs = [HERE, os.path.join(HERE, "..", "..", "decomp", "tools", "motion")]
    todo = set(re.findall(r"([a-z0-9_]+)\.py", open(os.path.join(HERE, "ps2build.sh")).read())) - {"dataver", "build", "asset_index"}
    found = {}
    while todo:
        n = todo.pop()
        f = next((p for p in (os.path.join(d, n + ".py") for d in dirs) if os.path.exists(p)), None)
        if n in found or not f or n == "dataver":
            continue
        found[n] = f
        for names in re.findall(r"^\s*(?:from\s+\.?|import\s+)([a-z0-9_, ]+)", open(f).read(), re.M):
            todo |= set(re.findall(r"[a-z0-9_]+", names))
    return sorted(found.values()) + [os.path.join(HERE, c) for c in ("decim.c", "pvsrast.c", "sndconv.c")]


def checksum():
    h = hashlib.sha1()
    skip = (tokenize.COMMENT, tokenize.NL, tokenize.NEWLINE, tokenize.INDENT, tokenize.DEDENT, tokenize.ENCODING)
    for f in sources():
        s = open(f).read()
        if f.endswith(".py"):
            s = " ".join(t.string for t in tokenize.generate_tokens(io.StringIO(s).readline) if t.type not in skip)
        h.update(os.path.basename(f).encode() + b"\0" + s.encode() + b"\0")
    return h.hexdigest()


def content(job):
    """checksum of a converted file; a sidecar: of its entries, wherever they are in ge.pak"""
    disc, name = job
    p, h = os.path.join(disc, name), hashlib.md5()
    with open(p, "rb") as f:
        if not name.endswith(".ge"):
            h.update(f.read())
            return h.digest()
        _magic, ver, n, _ = struct.unpack("<4I", f.read(16))
        rows = [struct.unpack("<4I", f.read(16)) for _ in range(n)]
        with open(os.path.join(disc, "ge.pak") if ver == 4 else p, "rb") as g:
            for k1, k2, off, size in rows:
                g.seek(off)
                h.update(struct.pack("<3I", k1, k2, size) + g.read(size))
    return h.digest()


def diff(old, new):
    def files(d):
        return {os.path.relpath(p, d) for p in glob.glob(os.path.join(d, "**", "*"), recursive=True)
                if os.path.isfile(p) and not p.endswith(("ge.pak", "files.idx"))}
    a, b = files(old), files(new)
    both = sorted(a & b)
    with multiprocessing.Pool() as pool:
        same = pool.map(content, [(old, p) for p in both], 8), pool.map(content, [(new, p) for p in both], 8)
    out = [("changed", p) for p, x, y in zip(both, *same) if x != y] + [("only old", p) for p in sorted(a - b)] + [("only new", p) for p in sorted(b - a)]
    for kind, p in out:
        print("%-8s %s" % (kind, p))
    print("%d of %d files differ" % (len(out), len(a | b)))
    return bool(out)


def self_check():
    import tempfile
    with tempfile.TemporaryDirectory() as d:
        paths = ["none/unchanged.das", "st3/r333.das", "ss/item/idm00.bin"]
        assert outdated(d, paths) == paths                       # nothing yet: everything
        record(d, paths[:1])
        assert outdated(d, paths) == paths[1:]                   # stopped in the middle: the rest
        os.remove(os.path.join(d, LIST))
        for p in paths[:2]:
            os.makedirs(os.path.dirname(os.path.join(d, p)))
            open(os.path.join(d, p), "w").close()
        for s in ("conv", "shadows"):
            open(os.path.join(d, ".done_" + s), "w").close()
        assert outdated(d, paths) == paths[1:]                   # the release without a list: only what changed since
        record(d, paths[1:])
        assert outdated(d, paths) == []
        assert step_done(d, "shadows") and not step_done(d, "bgm")


def main():
    cmd, args = (sys.argv + [""])[1], sys.argv[2:]
    self_check()
    if cmd == "diff" and len(args) == 2:
        return diff(*args)
    if cmd == "seal":
        open(SUM, "w").write(checksum() + "\n")
    elif cmd == "check":
        if os.path.exists(SUM) and open(SUM).read().strip() != checksum():   # not in a release download
            print("dataver: a converter changed and CHANGES in port/tools/dataver.py may miss it: old data would stay as it is. See the text at its top.")
            return 1
    elif cmd == "todo" and len(args) == 1:
        import ps2body
        print(len(outdated(args[0], sorted(ps2body.Ps2Disc().files))))
    elif cmd == "step" and len(args) == 2:
        return not step_done(*args)
    elif cmd == "done" and len(args) == 2:
        open(os.path.join(args[0], ".done_" + args[1]), "w").write("%d\n" % len(CHANGES))
    else:
        sys.exit(__doc__)


if __name__ == "__main__":
    sys.exit(main())
