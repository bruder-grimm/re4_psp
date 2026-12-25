#!/usr/bin/env python3
"""Places for test pictures where the player can really stand: on floor he reaches on foot from the room's spawn point (PS2
collision, walkpaths.walkable), away from walls. Never guess a warp position from a model's box (user, 2026-12-23).
usage: walkspot.py ROOM see X Y Z [NEAR FAR]   up to 3 spots facing that point, NEAR..FAR m away (3..15)
       walkspot.py ROOM check X Y Z            is this position such a place?
output: ROOM x y z yaw, as the pad script's ROOM command and ps2at.py take it"""
import math, os, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import tour, walkpaths    # noqa: E401, E402
EYE = 1500.0


def reachable(room):
    """(node positions, reachable nodes with free floor two cells around, collision)"""
    sats = walkpaths.sats(room)
    cen, adj, _ = walkpaths.walkable(sats)
    x, y, z = next(s for s in tour.select() if s[0] == int(room[1:], 16))[1:4]
    ok = [n for n in range(len(cen)) if len(adj[n]) >= 6]
    start = min(ok, key=lambda t: (cen[t][0] - x) ** 2 + 4 * (cen[t][1] - y) ** 2 + (cen[t][2] - z) ** 2)
    seen, todo = {start}, [start]
    while todo:
        for m, _w in adj[todo.pop()]:
            if m not in seen:
                seen.add(m)
                todo.append(m)
    open_ = {n for n in seen if len(adj[n]) == 8}
    return cen, [n for n in open_ if all(m in open_ for m, _w in adj[n])], sats


def crosses(p, q, a, b, c):
    """does the segment p-q pass through the triangle (Moeller-Trumbore)"""
    d, e, f = ([v[k] - u[k] for k in range(3)] for u, v in ((p, q), (a, b), (a, c)))
    cr = lambda u, v: (u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0])
    dot = lambda u, v: sum(i * j for i, j in zip(u, v))
    h = cr(d, f)
    det = dot(e, h)
    if abs(det) < 1e-9:
        return False
    s = [p[k] - a[k] for k in range(3)]
    u, g = dot(s, h) / det, cr(s, e)
    v, t = dot(d, g) / det, dot(f, g) / det
    return u >= 0 and v >= 0 and u + v <= 1 and 0.0 < t < 0.97   # the target may lie on a surface itself


def main():
    room, mode = sys.argv[1:3]
    t = tuple(map(float, sys.argv[3:6]))
    cen, good, sats = reachable(room)
    assert good, room + ": no reachable floor"
    if mode == "check":
        d, n = min((math.dist(cen[n], t), n) for n in good)
        print(room, "ok" if d < 700 else "NOT REACHABLE", "%.0f mm from the nearest free floor" % d, *(round(v) for v in cen[n]))
        sys.exit(d >= 700)
    near, far = (float(v) * 1000 for v in (sys.argv[6:8] or (3, 15)))
    tris = [(V[a], V[b], V[c]) for V, P in sats for a, b, c, _n in P]
    order = sorted((n for n in good if near <= math.dist(cen[n], t) <= far), key=lambda n: math.dist(cen[n], t))
    out = []
    for clear in (True, False):   # collision between may be an invisible railing: such places come last, marked
        for n in order if len(out) < 3 else ():
            x, y, z = cen[n]
            if any(math.dist(cen[n], o) < 3000 for o in out) or clear and any(crosses((x, y + EYE, z), t, *tr) for tr in tris):
                continue
            out.append(cen[n])
            print(room, round(x), round(y), round(z), round(math.atan2(t[0] - x, t[2] - z), 3), "%.1f m" % (math.dist(cen[n], t) / 1000),
                  "" if clear else "collision between")
            if len(out) == 3:
                break
    if not out:
        print(room, "no reachable place in that range; nearest free floor %.1f m away" % (min(math.dist(cen[n], t) for n in good) / 1000))


if __name__ == "__main__":
    main()
