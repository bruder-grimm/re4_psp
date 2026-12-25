#!/bin/bash
# One PPSSPP run in a game folder of its own, so several can run at the same time (4 on an 8-core Mac) and nothing is left in RE4PSP.
# usage: pprun.sh TAG SECONDS [switch.txt=value ...]      in: build/pp/TAG.in (pad script)   out: build/pp/TAG.txt (log), build/pp/shots_TAG/
# EB=build (default build/link/EBOOT.PBP)  DISC=converted disc (default build/disc_act)  SAVE_IN / SAVE_OUT=save.bin to start with / to keep
cd "$(dirname "$0")/../.." || exit 1
K=$PWD/build/pp T=$1 MAX=$2; shift 2; mkdir -p "$K"
[ -s "$K/$T.in" ] || { echo "no $K/$T.in"; exit 1; }
G=~/.config/ppsspp/PSP/GAME/RE4PP_$T L=$K/$T.log; mkdir -p "$G" || exit 1
ln -sfn "$(cd "${DISC:-build/disc_act}" && pwd -P)" "$G/disc"
cp "${EB:-build/link/EBOOT.PBP}" "$G/EBOOT.PBP" && cp "$K/$T.in" "$G/input.txt" && echo 1 > "$G/stats.txt" || exit 1
[ -z "$SAVE_IN" ] || cp "$SAVE_IN" "$G/save.bin" || exit 1
for x in "$@"; do echo "${x#*=}" > "$G/${x%%=*}"; done
sed -i '' 's/^GameVolume = .*/GameVolume = 0/' ~/.config/ppsspp/PSP/SYSTEM/ppsspp.ini
: > "$L"; /Applications/PPSSPPSDL.app/Contents/MacOS/PPSSPPSDL --loglevel=4 --windowed --log="$L" "$G/EBOOT.PBP" >/dev/null 2>&1 & P=$!
for i in $(seq "$MAX"); do grep -aq 'exit (test script)' "$L" && break; kill -0 $P 2>/dev/null || break; sleep 1; done
sleep 0.5; kill $P 2>/dev/null; wait $P 2>/dev/null
sed 's/.*stdout: //' "$L" > "$K/$T.txt"; echo "$T: $i s of $MAX" | tee -a "$K/$T.txt"
rm -rf "$K/shots_$T"; mkdir -p "$K/shots_$T"; find "$G" -maxdepth 1 -name 'shot_*' -exec mv {} "$K/shots_$T/" \;
[ -z "$SAVE_OUT" ] || cp "$G/save.bin" "$SAVE_OUT"
grep -a 'FATAL\|HALT\|heap full\|read failed\|NOT SAVED\|GE wait timeout' "$K/$T.txt" | sort | uniq -c | head
rm -f "$L"; rm -rf "$G"      # the disc is a link: only the link goes
