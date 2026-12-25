#!/usr/bin/env python3
"""roomcmp.py TAG [TAG2]: the pictures of roomsweep.sh against the PS2's, the most different room first. Per side the mean, 5 %, 50 % and
95 % brightness; "grid": mean and largest difference over 6 x 4 fields. References with another view (r500, r518, ...) lead the list."""
import os, subprocess, sys
from concurrent.futures import ThreadPoolExecutor
import numpy as np

ROOT = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))
PS2, PP = os.path.join(ROOT, "build/refsweep/ps2"), os.path.join(ROOT, "build/pp")


def measure(path):
    """(brightness numbers, 4 x 6 field means) of a picture, or None"""
    if not os.path.exists(path):
        return None
    raw = subprocess.run(["ffmpeg", "-v", "error", "-i", path, "-vf", "scale=480:272", "-f", "rawvideo", "-pix_fmt", "rgb24", "-"],
                         capture_output=True).stdout
    if len(raw) != 480 * 272 * 3:
        return None
    y = (np.frombuffer(raw, np.uint8).reshape(272, 480, 3) @ np.array([.299, .587, .114]))[34:236]   # without letterbox and info lines
    seen = np.ones_like(y, bool)
    seen[130:, 330:] = False                                                                       # nor the ammo display
    v = y[seen]
    return [v.mean(), *np.percentile(v, (5, 50, 95))], np.array([[y[i * 50:i * 50 + 50, j * 80:j * 80 + 80].mean() for j in range(6)] for i in range(4)])


def room(name):
    ref = measure(os.path.join(PS2, name + ".png"))
    if not ref:
        return None
    text, first = "%s PS2 %4.0f %4.0f %4.0f %4.0f" % (name, *ref[0]), None
    for tag in sys.argv[1:]:
        got = measure(os.path.join(PP, tag, name + ".tga"))
        if not got:
            text += " | -"
            continue
        d = np.abs(got[1] - ref[1])
        d[2:, 4:] = 0
        first = d.mean() if first is None else first
        text += " | %4.0f %4.0f %4.0f %4.0f grid %5.1f max %3.0f" % (*got[0], d.mean(), d.max())
    return -(first or 0), text


names = sorted(f[:-4] for f in os.listdir(os.path.join(PP, sys.argv[1])) if f.endswith(".tga"))
with ThreadPoolExecutor(8) as pool:
    for _, line in sorted(filter(None, pool.map(room, names))):
        print(line)
