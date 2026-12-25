#!/bin/bash
# Every room at the place the PS2 pictures were taken (debug/refsweep.py: build/refsweep/ps2/pose.txt), 4 PPSSPPs at once, then the
# comparison with those pictures (roomcmp.py). About 10 minutes for all 157 rooms.
# usage: roomsweep.sh TAG ["111 504 ..."]   out: build/pp/TAG/rNNN.tga, build/pp/TAG?.txt     EB, DISC, SW="switch.txt=value ...": pprun.sh
cd "$(dirname "$0")/../.." || exit 1
T=$1 K=build/pp; mkdir -p "$K/$T"
python3 - "$T" "$2" <<'P' || exit 1
import sys
tag, want = sys.argv[1], sys.argv[2].split()
SKIP = {'120', '313', '314', '51f', '532', '533', '534'}       # movies and empty rooms
LAST = ['207', '229', '101', '100']                            # their opening events hold the next jump back: one ends each script
pose = {l.split()[0][1:]: l.split() for l in open('build/refsweep/ps2/pose.txt') if l.strip()}
rooms = [r for r in pose if r not in SKIP and (r in want if want else r not in LAST)]
with open('build/pp/%s.map' % tag, 'w') as m:
    for k in range(4):
        t, out = 330, ['240 START']
        for r in rooms[k::4] + ([LAST[k]] if not want else []):
            p = pose[r]
            out += ['%d ROOM %s %s %s %s %s%s' % (t, r, *p[1:4], p[-1], ' ffffffff' * (r == '100')), '%d SHOT' % (t + 150)]
            m.write('%d %05d r%s\n' % (k, t + 150, r))
            t += 170
        open('build/pp/%s%d.in' % (tag, k), 'w').write('\n'.join(out + ['%d QUIT' % (t + 10)]) + '\n')
P
for k in 0 1 2 3; do port/tools/pprun.sh "$T$k" "${SEC:-600}" scenetest.txt=only stats.txt=0 $SW & done; wait
while read -r k n r; do mv "$K/shots_$T$k/shot_$n.tga" "$K/$T/$r.tga" 2>/dev/null || echo "NO PICTURE $r"; done < "$K/$T.map"
python3 port/tools/roomcmp.py "$T" | head -"${TOP:-20}"
