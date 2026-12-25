#!/usr/bin/env python3
"""gcsave.py SAVE.bin FILE.gci...            GameCube RE4 saves (Dolphin .gci) into the port's save.bin, each in the first free slot
gcsave.py --export SAVE.bin DIR [MINE.gci]   every save of save.bin as a .gci file in DIR, for the USA version of the GameCube game
With MINE.gci, any RE4 save of your own GameCube game, the files are for its region and get its picture for the memory card screen.
An existing SAVE.bin keeps its saves; an existing .gci is never overwritten. The GameCube stores big-endian numbers, the port little-endian ones; the layout is the same
(decomp/src/game/card.cpp SAVE_*). The system file (unlocked extras) is not taken over."""
import os, struct, sys, time

ENTRY, NFILES, SIZE, CRC_AT = 4 + 32 + 4 + 0x6C, 64, 0x10000, 0xEAF8  # port/glue/card.c Ent
EM, ITEM = "4BIH2B6HHH4B", "4B6H"  # EM_LIST, ITEM_SAVE_WORK
# GLOBAL_WK 0x4F80..0x8678 (decomp/include/global.h), field sizes in order: B 1, H 2, I 4 bytes
GAME = ("4BI4B3H2B2IH2BH2B4H4B" "6B2B4B2BH4I60B" "4I96I8I8I2II64I" + EM * 256 + ITEM * 256 +
        "I4B3III40B" "I4H2H6I4BI796B")
ROOM = "4B9I64H12I"  # ROOM_SAVE_DATA; the port keeps stage and room as two bytes here (roomdata.cpp init)
SECTIONS = ((0x2000, "13I"), (0x2034, GAME), (0x572C, "2H" + "4H4B" * 0x180), (0x6930, "2I8B" + ROOM * 150), (0xE7D0, "I"),
            (0xE7D4, "2H4B" * 64 + "H6B" * 32 + "4B"))


def crc(data):
    c = 0
    for x in data:
        c ^= x << 24
        for _ in range(8):
            c = (c << 1 ^ 0x04C11DB7 if c & 0x80000000 else c << 1) & 0xFFFFFFFF
    return c


def swap(data, old, new, picture=None):
    b = bytearray(data)
    if len(b) != SIZE or crc(b[:CRC_AT]) != struct.unpack_from(old + "I", b, CRC_AT)[0]:
        sys.exit("damaged save: wrong size or checksum")
    for at, fmt in SECTIONS:
        struct.pack_into(new + fmt, b, at, *struct.unpack_from(old + fmt, b, at))
    if picture:
        b[0x40:0x2000] = picture   # before the checksum: it covers the picture
    struct.pack_into(new + "I", b, 0x2000, crc(b[0x2004:0x2200]))
    struct.pack_into(new + "I", b, CRC_AT, crc(b[:CRC_AT]))
    return bytes(b)


def read_gci(path):
    gci = open(path, "rb").read()
    if gci[:3] != b"G4B" or len(gci) != 0x40 + SIZE:
        sys.exit("%s: not a GameCube RE4 save" % path)
    return gci


def read_card(path):
    d, files, at = open(path, "rb").read(), [], ENTRY * NFILES
    for i in range(NFILES):
        e = d[i * ENTRY:(i + 1) * ENTRY]
        if struct.unpack_from("<I", e)[0]:
            n = struct.unpack_from("<I", e, 36)[0]
            files.append((e, d[at:at + n]))
            at += n
    if at != len(d):
        sys.exit("%s: unexpected size, not changed" % path)
    return files


def entry(name):  # as the game leaves it: used, name, length, CARDStat (name, length, then its icon settings)
    n = name.encode()
    return struct.pack("<I32sI", 1, n, SIZE) + struct.pack("<32s6I", n, SIZE, 0, 0, 0x60000, 0x40, 0x30001).ljust(0x6C, b"\0")


def export(card, folder, mine=None):
    gci = read_gci(mine) if mine else None
    os.makedirs(folder, exist_ok=True)
    for e, data in read_card(card):
        name = e[4:36].split(b"\0")[0]
        if not name.startswith(b"bh4_data"):
            continue
        data = swap(data, "<", ">", gci and gci[0x80:0x2040])
        # the card's directory entry: icon at 0x40 with banner, comment at 0, 8 blocks (decomp/src/game/card.cpp)
        head = struct.pack(">6s2B32s2I2H2B3HI", b"G4BE08", 0xFF, 6, name, int(time.time()) - 946684800, 0x40, 1, 3, 4, 0, 5, 8, 0xFFFF, 0)
        if gci:
            head = gci[:8] + head[8:0x2C] + gci[0x2C:0x40]
        path = os.path.join(folder, "08-%s-%s.gci" % (head[:4].decode(), name.decode()))
        if os.path.exists(path):
            sys.exit("%s exists, not overwritten" % path)
        with open(path, "wb") as f:
            f.write(head + data)
        print("slot %d -> %s" % (int(name[8:]) + 1, path))


def main(out, gcis):
    files = read_card(out) if os.path.exists(out) else []
    for path in gcis:
        data = swap(read_gci(path)[0x40:], ">", "<")
        names = {e[4:36].split(b"\0")[0].decode() for e, _ in files}
        slot = next((i for i in range(20) if "bh4_data%02d" % i not in names), None)
        if slot is None:
            sys.exit("no free slot, nothing written")
        files.append((entry("bh4_data%02d" % slot), data))
        room, = struct.unpack_from("<H", data, 0x2050)
        print("%s: slot %d, room r%03x, %d saves, %d pesetas" %
              (os.path.basename(path), slot + 1, room, *struct.unpack_from("<H", data, 0x2040), *struct.unpack_from("<I", data, 0x204C)))
    with open(out + ".new", "wb") as f:
        f.write(b"".join(e for e, _ in files).ljust(ENTRY * NFILES, b"\0") + b"".join(d for _, d in files))
    os.replace(out + ".new", out)


if __name__ == "__main__":
    ends = {0x2034: 0x36F8, 0x572C: 0x1204, 0x6930: 0x7EA0, 0xE7D4: 0x304}
    assert all(struct.calcsize("<" + f) == ends.get(a, struct.calcsize("<" + f)) for a, f in SECTIONS), \
        [(hex(a), hex(struct.calcsize("<" + f))) for a, f in SECTIONS]
    if len(sys.argv) in (4, 5) and sys.argv[1] == "--export":
        sys.exit(export(*sys.argv[2:]))
    if len(sys.argv) < 3 or sys.argv[1].startswith("-"):
        sys.exit(__doc__)
    main(sys.argv[1], sys.argv[2:])
