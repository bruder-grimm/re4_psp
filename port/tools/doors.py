#!/usr/bin/env python3
"""The doors of the converted stage 1 rooms (build/disc_act/st1): run it for a list; viewpaths.py uses doors() and approach().
A door is a type-1 AEV area (sce_at.h / sce_at.cpp sceAtFunc_door): a quad or cylinder, trigger bit 2 (walk in) or bit 3
(action button), a destination room + arrival position."""
import glob, math, os, struct

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
ST1 = os.path.join(ROOT, "build/disc_act/st1")


def doors():
    """{room: {no: dict}} for every st1 room file"""
    out = {}
    for f in sorted(glob.glob(os.path.join(ST1, "r1??.das"))):
        d = open(f, "rb").read()
        room = int(os.path.basename(f)[1:4], 16)
        i = -1
        while True:
            i = d.find(b"AEV\0", i + 1)
            if i < 0:
                break
            ver, n = struct.unpack_from("<HH", d, i + 4)
            if ver != 0x104 or n > 128:
                continue
            for k in range(n):
                o = i + 0x10 + 0x9C * k
                if d[o + 0x35] != 1:
                    continue
                typ = d[o + 5]
                floor, height, rad = struct.unpack_from("<3f", d, o + 8)
                if typ == 1:
                    q = struct.unpack_from("<8f", d, o + 0x14)
                    cx, cz = sum(q[0::2]) / 4, sum(q[1::2]) / 4
                else:
                    cx, cz = struct.unpack_from("<2f", d, o + 0x14)
                px, py, pz, ang = struct.unpack_from("<4f", d, o + 0x5C)
                out.setdefault(room, {})[d[o + 0x36]] = dict(
                    no=d[o + 0x36], trg=d[o + 0x38], cx=cx, cz=cz, floor=floor, dst=d[o + 0x6C] << 8 | d[o + 0x6D], stage=d[o + 0x6C],
                    key=d[o + 0x6E], arr=(px, py, pz, ang))
    return out


def approach(D, room, dr):
    """TP point + facing for door dr of room: the arrival point of the door back to this room, else in the centre"""
    best = None
    for e in D.get(dr["dst"], {}).values():
        if e["dst"] == room:
            ax, ay, az, aa = e["arr"]
            dist = math.hypot(ax - dr["cx"], az - dr["cz"])
            if best is None or dist < best[0]:
                best = (dist, ax, ay, az, aa + math.pi)
    if best and best[0] < 3000:
        a = math.atan2(dr["cx"] - best[1], dr["cz"] - best[3])
        return best[1], best[2], best[3], a
    return dr["cx"], dr["floor"] + 100, dr["cz"], None     # one-way door: stand in the area (its front point stays inside)


def main():
    D = doors()
    for r in D:
        for dr in D[r].values():
            print("r%03x n%02d -> r%03x trg %02x key %d centre %.0f %.0f arrive %s" % (
                r, dr["no"], dr["dst"], dr["trg"], dr["key"], dr["cx"], dr["cz"], ["%.0f" % v for v in dr["arr"]]))


if __name__ == "__main__":
    main()
