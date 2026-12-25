#!/usr/bin/env python3
"""port/glue/gunlight_table.h: the GameCube's light on the player's weapon, per room and light set (cut). The PS2 rooms light Leon and his
gun with one light at a lower colour factor; the sides of the guns went dark. Made once from both discs, then the build needs the PS2
disc only. Numbers alone: the room-wide directional lights (type 5) for characters, the ambient, the colour scale.
Lamps and torches (lights with a zone) are not in it: the game's own stay.
Rooms of the extra chapters are copies: a set that is the same as a main room's on the PS2 takes that room's GameCube set.
Sets of rooms the GameCube does not have and that were relit are left out (trans_lit.cpp natLightWeapon has the rule for them).

usage (developer): gunlight.py GAMECUBE_DISC1 GAMECUBE_DISC2 > port/glue/gunlight_table.h"""
import math
import multiprocessing
import os
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path[:0] = [HERE, os.path.join(HERE, "../../decomp/tools/motion")]
import conv
import ps2body
import ps2swap
import yz2

ZONE = 50000                    # a light with a smaller radius belongs to a place
# byte order, header size, light size; offsets in a light: colour, intensity, block (direction, flag), radius
GC, PS2 = (">", 0x104, 0x12C, 0x14, 0x18, 0x2C, 0x10), ("<", 0x64, 0x70, 0x08, 0x0C, 0x2C, 0x04)


def sets(lit, form):
    """{cut: (scale, ambient, lights)} of a LIT entry"""
    e, head, size, col, power, block, radius = form
    out = {}
    count = struct.unpack_from(e + "H", lit)[0]
    for cut, o in enumerate(struct.unpack_from(e + "%dI" % count, lit, 4)):
        if not o:
            continue
        found = []
        for j in range(struct.unpack_from(e + "I", lit, o + 4)[0]):
            b = lit[o + head + size * j:o + head + size * (j + 1)]
            r = struct.unpack_from(e + "f", b, radius)[0]
            # on, directional, for characters (a PS2 mask of 0xFF: for one kind of scenery), not switched by the game (kind)
            if not b[0] & 1 or b[1] != 5 or not b[3] & 1 or (form is PS2 and b[3] == 0xFF) or b[0x1D] or 0 < r < ZONE:
                continue
            x, y, z, flag = struct.unpack_from(e + "3fI", b, block)
            length = math.sqrt(x * x + y * y + z * z)
            i = struct.unpack_from(e + "f", b, power)[0]
            if length > 0 and i > 0:
                found.append(tuple(round(v / length * 127) for v in (x, y, z)) + (flag & 1, *b[col:col + 3], min(65535, round(i * 256))))
        found.sort(key=lambda l: -sum(l[4:7]) * l[7])            # strongest first: the GE has four slots
        out[cut] = (lit[o + 0x40], tuple(lit[o:o + 3]), tuple(found))
    return out


def brightest(ambient, lights):
    """the most light any side can get, 1.0 = the GameCube's limit (camera and world directions taken as one space: a little too high or low)"""
    top = 0.0
    for k in range(400):
        z = 1 - (2 * k + 1) / 400
        r, a = math.sqrt(1 - z * z), k * 2.399963
        n = (r * math.cos(a), r * math.sin(a), z)
        top = max(top, max(ambient[c] / 255 + sum(max(0, sum(p * q for p, q in zip(n, l)) / 127) * l[4 + c] / 255 * l[7] / 256 for l in lights) for c in range(3)))
    return top


def lit_entry(body, big):
    _, rel, entries = ps2swap.parse_body(body, big)
    return next(ps2swap.entry_bytes(body, entries, rel, i) for i, (tag, o) in enumerate(entries) if tag == "LIT" and o)


def room(job):
    path, discs = job
    ps = sets(lit_entry(bytes(ps2swap.afs().get(ps2body.Ps2Disc().map[path])), False), PS2)
    for image in discs:
        d = conv.Disc(image)
        if path in d.files:
            return path, ps, sets(lit_entry(bytes(yz2.decode(bytes(d.file(path)), 0x400)[0]), True), GC)
    return path, ps, None


def main():
    paths = sorted(p for p in ps2body.Ps2Disc().map if p.startswith("st") and p.endswith(".das"))
    with multiprocessing.Pool(4) as pool:
        rooms = pool.map(room, [(p, sys.argv[1:3]) for p in paths], 1)
    same = {}
    for _, ps, gc in rooms:
        for cut, s in ps.items():
            if gc and s[2]:
                same.setdefault(s, gc.get(cut, gc.get(0)))      # as cLit::getSafeCutNo
    table, index, rows, left_out = [], [], [], []
    for path, ps, gc in rooms:
        first = len(index)
        for cut in range(max(ps, default=-1) + 1):
            s = gc.get(cut, gc.get(0)) if gc else same.get(ps.get(cut))
            if s is None:
                index.append(0xFFFF)
                continue
            # x 4 costs a second draw of the weapon: only where the light goes over half the limit
            if s[0] == 2 and brightest(s[1], s[2]) * 2 <= 1:
                s = (1, tuple(2 * v for v in s[1]), tuple((*l[:7], min(65535, 2 * l[7])) for l in s[2]))
            if s not in table:
                table.append(s)
            index.append(table.index(s))
        while len(index) > first + 1 and index[-1] == index[first]:
            index.pop()                                          # gunlight_find: a cut past the end is cut 0
        if any(i != 0xFFFF for i in index[first:]):
            rows.append((int(path[5:8], 16), first, len(index) - first))
        else:
            del index[first:]
            left_out.append(path[4:8])
    n = max(len(s[2]) for s in table)
    print("/* made by port/tools/gunlight.py: the GameCube's light on the player's weapon; do not edit */")
    print("#define GUNLIGHT_MAX %d" % n)
    print("static const GunLightSet gunlight_sets[%d] = { /* scale, ambient, lights: direction x 127, 1 = from the camera, colour, power x 256 */" % len(table))
    for scale, amb, lights in table:
        print("    {%d, {%d, %d, %d}, %d, {%s}}," % (scale, *amb, len(lights), ", ".join("{{%d, %d, %d}, %d, {%d, %d, %d}, %d}" % l for l in lights) or "{{0}}"))
    print("};\nstatic const u16 gunlight_cuts[%d] = {" % len(index))
    for i in range(0, len(index), 24):
        print("    " + " ".join("%d," % v for v in index[i:i + 24]))
    print("};\nstatic const GunLightRoom gunlight_rooms[%d] = { /* room, first cut, cuts */" % len(rows))
    for i in range(0, len(rows), 6):
        print("    " + " ".join("{0x%03x, %d, %d}," % r for r in rows[i:i + 6]))
    print("};")
    print("%d rooms, %d sets; without GameCube data: %s" % (len(rows), len(table), " ".join(left_out)), file=sys.stderr)


if __name__ == "__main__":
    main()
