#!/usr/bin/env python3
"""debug/roominfo.dat from the converted PS2 rooms (2026-12-17: no GameCube disc; the PS2 disc has no roominfo).

The developer room menu (title.cpp / room_jmp.cpp) and the test tools (tour.py, rooms.py) read it:
u32 nstage, u32 ofs[nstage]; at each ofs u32 count + CRoomInfo[count] (0x20: u16 flag (bit 0 pos valid), u16 stage << 8
| room, Vec pos, f32 angle, u32 name / person / person2 string offsets from the table start); strings after the tables.
Little-endian (the converted layout the game reads). A room's records are the arrival points of every door (type-1 AEV
area, sce_at.h) that leads into it, first the one from the lowest room number; a room no door leads to gets one record
without a position (setNextPos then leaves NextPos 0).

usage: ps2roominfo.py [DISC]     (default build/disc_act; writes DISC/debug/roominfo.dat)"""
import glob
import os
import struct
import sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
NSTAGE = 6                                       # stage 0 (none) .. 5 (Separate Ways): the GC table had 5


def doors(path):
    """[(dst stage, dst room, x, y, z, angle)] of the door areas in a converted room file"""
    d = open(path, "rb").read()
    out, i = [], -1
    while True:
        i = d.find(b"AEV\0", i + 1)
        if i < 0:
            return out
        ver, n = struct.unpack_from("<HH", d, i + 4)
        if ver != 0x104 or n > 128 or i + 0x10 + 0x9C * n > len(d):
            continue
        for k in range(n):
            o = i + 0x10 + 0x9C * k
            if d[o + 0x35] == 1:
                out.append((d[o + 0x6C], d[o + 0x6D]) + struct.unpack_from("<4f", d, o + 0x5C))


def build(disc):
    rooms = sorted({int(os.path.basename(f)[1:4], 16) for f in glob.glob(os.path.join(disc, "st[1-5]", "r[1-5]??.das"))})
    arrive = {}
    for src in rooms:
        for st, rm, x, y, z, a in doors(os.path.join(disc, "st%d" % (src >> 8), "r%03x.das" % src)):
            dst = st << 8 | rm
            if dst != src and dst in rooms:
                arrive.setdefault(dst, []).append((src, x, y, z, a))
    stages = [[] for _ in range(NSTAGE)]
    for r in rooms:
        pts = sorted(arrive.get(r, []))
        stages[r >> 8] += [(r, 1, p[1:]) for p in pts] or [(r, 0, (0.0, 0.0, 0.0, 0.0))]
    head = 4 + 4 * NSTAGE
    tables = bytearray()
    ofs, strs, recs = [], bytearray(b"\0"), []
    for st in stages:
        ofs.append(head + len(tables) if st else 0)
        if not st:
            continue
        tables += struct.pack("<I", len(st))
        for r, flag, (x, y, z, a) in st:
            recs.append((len(tables), "r%03x" % r))
            tables += struct.pack("<HH4f3I", flag, r, x, y, z, a, 0, 0, 0)
    base = head + len(tables)
    out = bytearray(struct.pack("<I%dI" % NSTAGE, NSTAGE, *ofs)) + tables
    for at, name in recs:                         # name string; person / person2 point at the empty string
        struct.pack_into("<3I", out, head + at + 0x14, base + len(strs), base, base)
        strs += name.encode() + b"\0"
    out += strs
    return bytes(out + bytes(-len(out) & 3)), sum(len(s) for s in stages), len(arrive)


def main():
    disc = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, "build", "disc_act")
    data, n, with_pos = build(disc)
    os.makedirs(os.path.join(disc, "debug"), exist_ok=True)
    with open(os.path.join(disc, "debug", "roominfo.dat"), "wb") as f:
        f.write(data)
    print("ps2roominfo: %d records, %d rooms with a door arrival -> %s/debug/roominfo.dat" % (n, with_pos, disc))


if __name__ == "__main__":
    sys.exit(main())
