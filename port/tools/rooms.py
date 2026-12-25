#!/usr/bin/env python3
"""The rooms of debug/roominfo.dat and the pad presses that pick one in the developer room menu.
Menu model (decomp title.cpp titleDebugMenu / room_jmp.cpp): cursor starts on row 0; UP/DOWN move rows (wrap),
row 3 STAGE and row 4 ROOM step with LEFT/RIGHT; START ends the menu and starts the room with the row-8 ENEMY SET
and row-11 SCENARIO defaults (ON). Start state is the port's patch: stage 1, room 1 (record index of 0x101).
ROOM steps through the roominfo records, one step = the first record of the next / previous distinct roomNo."""
import os, struct, sys
sys.path.insert(0, os.path.dirname(__file__))
import conv

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
ROOMINFO = os.path.join(ROOT, "build/disc_act/debug/roominfo.dat")   # ps2roominfo.py (PS2 rooms' door arrivals)


def roominfo():
    """debug/roominfo.dat of the converted disc (little-endian) as the big-endian bytes the readers here parse"""
    d = bytearray(open(ROOMINFO, "rb").read())
    n = struct.unpack_from("<I", d, 0)[0]
    ofs = struct.unpack_from("<%dI" % n, d, 4)
    struct.pack_into(">%dI" % (n + 1), d, 0, n, *ofs)
    for o in ofs:
        if not o:
            continue
        c = struct.unpack_from("<I", d, o)[0]
        struct.pack_into(">I", d, o, c)
        for i in range(c):
            r = o + 4 + 32 * i
            struct.pack_into(">HH4f3I", d, r, *struct.unpack_from("<HH4f3I", d, r))
    return d
FIRST, GAP, HOLD = 200, 12, 4      # first menu press frame, frames between presses, frames held
START_STAGE, START_ROOM = 1, 1     # prep.py: pG->stage_no = 1; pG->room_no = 1


def read_stages(d):
    n = struct.unpack(">I", d[:4])[0]
    ofs = struct.unpack(">%dI" % n, d[4:4 + 4 * n])
    out = []
    for o in ofs:
        c = struct.unpack(">I", d[o:o + 4])[0] if o else 0
        out.append([struct.unpack(">HH", d[o + 4 + 32 * i:o + 8 + 32 * i])[1] for i in range(c)])
    return out


def firsts(recs):
    """Record indices where a new distinct roomNo starts (what ROOM +1 lands on); wrap-aware."""
    return [i for i, r in enumerate(recs) if i == 0 or recs[i - 1] != r]


def moves(n, cur, tgt):
    """(key, count) over n distinct-room steps: the shorter way round."""
    f = (tgt - cur) % n
    return ("RIGHT", f) if f <= n - f else ("LEFT", n - f)


def build(stages, st, idx):
    ns = len(stages)
    key, k = moves(ns, START_STAGE, st)
    ev = ["DOWN"] * 3 + [key] * k + ["DOWN"]
    f = firsts(stages[st])
    cur = f.index(stages[st].index(START_ROOM | st << 8)) if st == START_STAGE else 0
    key, k = moves(len(f), cur, f.index(idx))
    ev += [key] * k
    return ev
