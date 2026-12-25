#!/usr/bin/env python3
"""scenes.py ELF FUNCTION[:arg]...: the hex offsets of room scene starters for scenetest.txt (port/src/psp/scene_test.cpp), from psp-nm."""
import os, subprocess, sys


def offsets(elf, names):
    nm = os.path.expanduser(os.environ.get("PSPDEV", "~/pspdev") + "/bin/psp-nm")
    table = {}
    for line in subprocess.run([nm, "-C", elf], capture_output=True, text=True, check=True).stdout.splitlines():
        p = line.split(None, 2)
        if len(p) == 3 and p[1] in "tT":
            table.setdefault(p[2].split("(")[0], []).append(int(p[0], 16))
    base, out = table["re4_scene_base"][0], []
    for name in names:
        n, _, arg = name.partition(":")
        if len(table.get(n, [])) != 1:
            sys.exit("%s: %d functions of that name" % (n, len(table.get(n, []))))
        out.append("%x:%s" % ((table[n][0] - base) & 0xFFFFFFFF, arg or 0))
    return out


if __name__ == "__main__":
    print(" ".join(offsets(sys.argv[1], sys.argv[2:])))
