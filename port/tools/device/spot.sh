#!/bin/bash
# One boot of a snapshot straight to the r101 house slow spot (CULLING.md), averages of the lines at the spot.
# usage: spot.sh SNAPSHOT TAG [switch=value ...]     e.g. spot.sh occ11 off kick.txt=24 nooccl.txt=
# SPOT="ROOM 101 x y z rot" overrides the place; SHOT=1 takes a screenshot after the measured window.
# SAMP=frame (a multiple of 120): the PC sampler for the 20 s after it -> build/run/samp_TAG.txt; END must be later than that.
# AT=330 with END=720 (a multiple of 120): the quick run, right after the boot (a script skips the codec call).
cd "$(dirname "$0")/../../.." || exit 1
D=build/link/dev_$1; T=$2; shift 2
P=psp; psp() { perl -e 'alarm 8; exec @ARGV' ~/pspdev/bin/pspsh "$@"; }   # a hung PSP must not hang the script
[ -e "$D/disc/ge.pak" ] || { echo "$T: not started, $D/disc is no converted disc"; exit 6; }   # a game without data never leaves
S=()
for kv in "$@"; do printf '%s' "${kv#*=}" > "$D/${kv%%=*}"; S+=("$D/${kv%%=*}"); done
# the game leaves by itself: a reset of the running game leaves the Media Engine running, that froze the PSP (2026-12-22)
printf '240 START\n%d %s\n%d QUIT\n' ${AT:-450} "${SPOT:-ROOM 101 -6416 0 -12026 0.68}" $((${END:-1560} + ${SHOT:+100} + 50)) > "$D/input.txt"
# a game that hung with the Media Engine running: the next reset freezes the PSP for good (2026-12-23). Delete the file after a power cycle
STUCK=build/run/psp_stuck
[ -e $STUCK ] && { rm -f "$D/input.txt" "${S[@]}"; echo "$T: not started, the last run hung ($(cat $STUCK)). Power-cycle the PSP, start psplink, delete $STUCK"; exit 5; }
up() { for _ in $(seq 40); do [ $SECONDS -gt "$1" ] && return 1; $P -n -e modlist 2>/dev/null | grep -q USBHostFS && return 0; sleep 1; done; return 1; }
$P -n -e reset >/dev/null 2>&1
sleep 4   # the old psplink still answers for a moment: a start then finds the old game's memory in use
up 75 || { rm -f "$D/input.txt" "${S[@]}"; echo "$T: PSP does not answer: power-cycle it and start psplink"; exit 2; }
# psplink started from the PSP's menu has 51 MB (partition 11 takes 4): "NOT ENOUGH MEMORY". One reset gives it 55
if $P -n -e meminfo 2>/dev/null | grep -qE '^2 .* 53477376 '; then
  $P -n -e reset >/dev/null 2>&1; sleep 4; up 120 || { rm -f "$D/input.txt" "${S[@]}"; echo "$T: PSP does not answer after the second reset"; exit 2; }
fi
rm -f "$D/log.txt"
[ -n "$HOLD" ] && $P -n -e "ldstart host0:/holdmem.prx" >/dev/null && sleep 1   # HOLD=1: only the memory a start from the menu has
start() { rm -f "$D/boot.txt"; $P -n -e "ldstart host0:/link/$(basename "$D")/re4stub.prx" >/dev/null; sleep 3; }
refused() { grep -aq "memory too small" "$D/boot.txt" 2>/dev/null; }   # the stub left by itself, no game ran: not a hang
start
# the reset was not through yet, the old game still had its memory (2026-12-25, taken for a hang twice)
if refused; then sleep 10; up 75 && start; fi
refused && { rm -f "$D/input.txt" "${S[@]}"; echo "$T: not started, $(grep -a '^free' "$D/boot.txt")"; exit 7; }
for _ in $(seq 19); do grep -aqE "me: worker (loop|ping|boot -)" "$D/log.txt" 2>/dev/null && break; sleep 1; done
grep -aqE "me: worker (loop|ping|boot -)" "$D/log.txt" 2>/dev/null || { rm -f "$D/input.txt" "${S[@]}"; echo "$T at start, $(date)" > $STUCK; echo "$T: hung at Starting...: $(tail -1 "$D/log.txt" | cut -c1-120)"; exit 3; }
if [ -n "$SAMP" ]; then
  rm -f build/cpusamp.bin
  for _ in $(seq 400); do grep -aq "^gx: frame $SAMP:" "$D/log.txt" 2>/dev/null && break; sleep 0.25; done
  $P -n -e "ldstart host0:/cpusamp.prx" >/dev/null
  U=$(awk '/LoadModule.*re4\.prx/ {print $NF}' "$D/boot.txt")
  B=$($P -n -e "modinfo $((0x$U))" | tr -d '\r' | awk 'tolower($0) ~ /textaddr/ {print $NF}')
fi
for _ in $(seq ${WAIT:-100}); do grep -aqE "^gx: frame ${END:-1560}:|me: worker exit" "$D/log.txt" 2>/dev/null && break; sleep 1; done
L=build/run/spot_$T.log; cp "$D/log.txt" "$L"
[ -n "$SHOT" ] && { $P -n -e "scrshot host0:/run/spot_$T.bmp" >/dev/null 2>&1; sips -s format png "build/run/spot_$T.bmp" --out "build/run/spot_$T.png" >/dev/null; rm -f "build/run/spot_$T.bmp"; }
for _ in $(seq 90); do grep -aq 'me: worker exit' "$D/log.txt" 2>/dev/null && break; sleep 1; done
LEFT=0
grep -aq 'me: worker exit' "$D/log.txt" || { LEFT=4; echo "$T did not leave, $(date)" > $STUCK; echo "$T: the game did not leave by itself, the next reset may hang: do not start another run"; }
rm -f "$D/input.txt" "${S[@]}"
if [ -n "$SAMP" ] && [ -s build/cpusamp.bin ]; then
  cp build/cpusamp.bin "build/run/samp_$T.bin"; echo "$B" > "build/run/samp_$T.base"
  python3 port/tools/debug/cpusamp.py "$B" --bin "build/run/samp_$T.bin" --elf "$D/re4.elf" --tags --top 70 > "build/run/samp_$T.txt"
fi
grep -aq 'worker ping timeout' "$L" && echo "INVALID ($T): the ME did not start, its jobs ran on the CPU"
printf '%-8s ' "$T"
grep -a '^osd:' "$L" | tail -5 | awk '{f+=$2; t+=$4; c+=$7; g+=$10; k++} END {printf "fps %.2f CPU %.2f GE %.2f tris %.0f (n %d) ", f/k, c/k, g/k, t/k, k}'
grep -a '^osd:' "$L" | tail -1 | grep -o ' x .* yaw *[-0-9]*' 
grep -aE "${LINES_RE:-^kicks}" "$L" | tail -1 | cut -c1-200
exit $LEFT   # 4: a caller with more runs must stop here
