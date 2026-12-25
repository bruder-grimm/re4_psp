#!/bin/bash
# A run along a route with the frame trace: every frame's time, and what it was spent on. usage: route_run.sh SNAPSHOT TAG [switch.txt=value ...]
# ROUTE=file (port/tools/device/route.py), START="ROOM 101 x y z rot", END=a multiple of 120. Result: build/run/route_TAG.bin -> port/tools/debug/frame_trace.py
cd "$(dirname "$0")/../../.." || exit 1
S=$1; T=$2; shift 2; D=build/link/dev_$S
cp "${ROUTE:-build/routes/r101.txt}" "$D/route.txt"; rm -f "$D/frametrace.bin"
SPOT="${START:-ROOM 101 -9623 0 6844 0}" AT=330 END=${END:-2400} port/tools/device/spot.sh "$S" "$T" frametrace.txt=1 "$@"; R=$?
rm -f "$D/route.txt"; mv "$D/frametrace.bin" "build/run/route_$T.bin" 2>/dev/null || echo "$T: no frame trace"
exit $R
