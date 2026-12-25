#!/usr/bin/env python3
"""A run through a room for the frame trace: the way over the floor through the given places -> route.txt (compat.cpp re4_test_walk).
usage: RE4_PS2_ISO=DISC.iso route.py ROOM FIRST_READ OUT x,z x,z ...     e.g. route.py r101 520 build/link/dev_x/route.txt -9623,6844 12875,-125
       route.py --check ROOM ROUTE.txt ...     which steps of a route go through a wall
Places are moved to the nearest floor a player can reach from the first one. No step crosses a wall of the PS2 collision, from either side:
the game's walls stop only who comes from the front, so a route behind one leads through the scenery (2026-12-23)."""
import math, os, sys
sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
import viewpaths, walkpaths    # noqa: E401, E402

STEP, LONGEST = 1500.0, 2500.0


def check(room, files):
    walls, bad = walkpaths.Walls(walkpaths.sats(room)), 0
    for f in files:
        pts = [tuple(map(float, s.split())) for s in open(f).read().splitlines()[1:] if s.strip()]
        hops = [i for i, (p, q) in enumerate(zip(pts, pts[1:])) if walls.between(p, q)]
        bad += len(hops)
        print("%s: %d points, %d steps through a wall %s" % (f, len(pts), len(hops), hops or ""))
    return bad


def main():
    room, first, out, places = sys.argv[1], int(sys.argv[2]), sys.argv[3], [tuple(map(float, a.split(","))) for a in sys.argv[4:]]
    cen, adj, walls = walkpaths.walkable(walkpaths.sats(room))
    near = lambda among, x, z: min(among, key=lambda n: (cen[n][0] - x) ** 2 + (cen[n][2] - z) ** 2)   # noqa: E731
    a = near([n for n in adj if len(adj[n]) >= 6], *places[0])
    reach, todo = {a}, [a]
    while todo:
        for m, _w in adj[todo.pop()]:
            if m not in reach:
                reach.add(m)
                todo.append(m)
    roomy = [n for n in reach if len(adj[n]) == 8]
    # away from the walls where there is room
    adj = {n: [(m, w * (1 if len(adj[m]) == 8 else 4)) for m, w in adj[n]] for n in reach}
    way = [a]
    for x, z in places[1:]:
        b = near(roomy, x, z)
        print("place %.0f,%.0f -> %.0f,%.0f" % (x, z, cen[b][0], cen[b][2]))
        way += viewpaths.dijkstra(adj, way[-1], b)[1:]
    pts, keep, i = [cen[n] for n in way], [cen[a]], 0
    while i < len(pts) - 1:     # the farthest place with a free corridor to it
        j = i + 1
        for k in range(i + 1, len(pts)):
            d = math.dist(pts[k], pts[i])
            if d > LONGEST:
                break
            if walls.corridor(pts[i], pts[k]):
                j = k
                if d >= STEP:
                    break
        i = j
        keep.append(pts[i])
    if len(keep) > 160:     # re4_test_walk's array
        print("%d points: cut after 160" % len(keep))
        keep = keep[:160]
    open(out, "w").write("%d\n" % first + "".join("%.0f %.0f %.0f\n" % p for p in keep))
    print("%s: %d points, %.0f m" % (room, len(keep), sum(math.dist(p, q) for p, q in zip(keep, keep[1:])) / 1000))
    return check(room, [out])


if __name__ == "__main__":
    sys.exit(1 if (check(sys.argv[2], sys.argv[3:]) if sys.argv[1] == "--check" else main()) else 0)
