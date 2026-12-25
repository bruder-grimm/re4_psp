#!/usr/bin/env python3
"""Quick PSP look at a PS2 reference (user 2026-12-21: "spawn the PSP at the PS2 reference, compare, 30 s a try").
One boot per room: debug-menu room spawn (enemies and scenario off), two framebuffer shots one second apart with the sun
shadows off then on (sunshadow.txt "3": on in even seconds), then build/run/qs_ROOM.jpg = PS2 | PSP off | PSP on.
usage: quickshot.py SNAPSHOT rNNN [rNNN ...] [--sun "x y z"] [--sw name.txt=content ...]
SNAPSHOT: a folder made by snap.sh (its input.txt and switch files are replaced here). Needs psplink up."""
import os, subprocess, sys, time
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
import rooms

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", "..", ".."))
PSPSH = os.path.expanduser("~/pspdev/bin/pspsh")
rooms.ROOMINFO = os.path.join(ROOT, "build/disc_r2/debug/roominfo.dat")
STUCK = os.path.join(ROOT, "build/run/psp_stuck")
SETTLE = 330          # frames after the menu's START: room loaded, camera behind Leon


def psh(cmd, t=15):
    try:
        return subprocess.run([PSPSH, "-n", "-e", cmd], capture_output=True, text=True, timeout=t).stdout
    except subprocess.TimeoutExpired:
        return ""


def script(code):
    stages = rooms.read_stages(bytearray(rooms.roominfo()))
    st = code >> 8
    idx = [i for i in rooms.firsts(stages[st]) if stages[st][i] == code][0]
    ev = rooms.build(stages, st, idx) + ["DOWN"] * 4 + ["RIGHT"] + ["DOWN"] * 3 + ["RIGHT"]   # ENEMY SET off, SCENARIO off
    lines = ["%d %s %d" % (rooms.FIRST + rooms.GAP * i, e, rooms.HOLD) for i, e in enumerate(ev)]
    start = rooms.FIRST + rooms.GAP * len(ev) + 30
    lines.append("%d START %d" % (start, rooms.HOLD))
    f = (start + SETTLE) // 60 * 60
    shots = tuple(f + int(x) for x in os.environ.get("QS_SHOTS", "45,75").split(","))   # default: odd second off, even second on
    lines += ["%d SHOT" % s for s in shots] + ["%d QUIT" % (shots[-1] + 60)]
    return "\n".join(lines) + "\n", shots


def hung(snap, room, why):
    """no reset now: spot.sh and this script refuse to start until the PSP was power-cycled"""
    open(STUCK, "w").write("quickshot %s: %s" % (room, why))
    sys.exit("%s: %s (log: %s/log.txt). Power-cycle the PSP, then delete %s" % (room, why, snap, STUCK))


def run(snap, room, sun, sw=()):
    if os.path.exists(STUCK):
        sys.exit("the last run hung: power-cycle the PSP, then delete " + STUCK)
    code = int(room[1:], 16)
    text, shots = script(code)
    open(os.path.join(snap, "input.txt"), "w").write(text)
    open(os.path.join(snap, "sunshadow.txt"), "w").write("3")
    if sun:
        open(os.path.join(snap, "sundir.txt"), "w").write(sun)
    for n, v in sw:   # after the defaults: --sw sunshadow.txt=1 holds the shadows on
        open(os.path.join(snap, n), "w").write(v)
    for n in os.listdir(snap):
        if n.startswith("shot_") or n in ("log.txt", "boot.txt"):
            os.remove(os.path.join(snap, n))
    t0 = time.time()
    psh("reset")
    while "Name: USBHostFS" not in psh("modlist", 8):
        time.sleep(0.5)
        if time.time() - t0 > 30:
            sys.exit("psplink does not answer")
    psh("ldstart host0:/link/%s/re4stub.prx" % os.path.basename(snap))
    want = [os.path.join(snap, "shot_%05u.tga" % s) for s in shots]
    while not all(os.path.exists(w) and os.path.getsize(w) > 300000 for w in want):
        time.sleep(0.5)
        if time.time() - t0 > 150:
            hung(snap, room, "no shots after 150 s")
    # the game leaves by itself: a reset of the running game leaves the Media Engine running and froze the PSP (2026-12-22)
    while b"me: worker exit" not in open(os.path.join(snap, "log.txt"), "rb").read():
        time.sleep(0.5)
        if time.time() - t0 > 240:
            hung(snap, room, "the game did not leave")
    out = []
    for w, tag in zip(want, ("off", "on")):
        png = os.path.join(ROOT, "build/run/qs_%s_%s.png" % (room, tag))
        subprocess.run(["sips", "-s", "format", "png", w, "--out", png], stdout=subprocess.DEVNULL, check=True)
        out.append(png + "|" + room + " PSP " + tag)
    jpg = os.path.join(ROOT, "build/run/qs_%s.jpg" % room)
    subprocess.run([os.path.join(ROOT, "build/bin/tile"), jpg, "3", "480",
                    os.path.join(ROOT, "build/refsweep/ps2", room + ".png") + "|" + room + " PS2"] + out, check=True,
                   stdout=subprocess.DEVNULL)
    print("%s: %.0f s -> %s" % (room, time.time() - t0, jpg), flush=True)


def main():
    a = sys.argv[1:]
    sun = None
    sw = []
    while "--sw" in a:   # --sw name.txt=content: an extra switch file for the run
        i = a.index("--sw")
        sw.append(a[i + 1].split("=", 1))
        del a[i:i + 2]
    if "--sun" in a:
        i = a.index("--sun")
        sun = a[i + 1]
        del a[i:i + 2]
    snap = a[0].rstrip("/")
    lock = os.path.join(ROOT, "build/.device-run.lock")
    os.mkdir(lock)
    try:
        for room in a[1:]:
            run(snap, room, sun, sw)
    finally:
        os.rmdir(lock)


if __name__ == "__main__":
    main()
