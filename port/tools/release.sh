#!/bin/bash
# release.sh VERSION: the download for players -> build/release/re4-psp-VERSION.zip. Needs a finished build (build.py, link.py).
# Holds the built game (prebuilt/) and the converters; no game data. The player runs build.sh with the own PS2 disc image.
set -e
cd "$(dirname "$0")/../.."
[[ "$1" =~ ^[A-Za-z0-9._-]+$ ]] || { echo "usage: release.sh VERSION"; exit 2; }
python3 port/tools/dataver.py check || exit 1
N=re4-psp-$1; R=build/release/$N
[ ! -e "$R" ] || { echo "$R exists: use another version or delete it"; exit 1; }
mkdir -p $R/prebuilt/link/stub $R/prebuilt/gen $R/port/tools $R/decomp/tools/motion $R/decomp/src/game
cp build/link/stub/{EBOOT.PBP,re4.prx} $R/prebuilt/link/stub/
python3 - $R/prebuilt/link/stub/EBOOT.PBP <<'PY'
# the pictures and the sound of the PSP's menu (port/assets) are the game's: out of the download
import struct, sys
b = open(sys.argv[1], "rb").read()
o = struct.unpack("<8I", b[8:40])
sfo = b[o[0]:o[1]]
at = 40 + len(sfo)
open(sys.argv[1], "wb").write(b[:8] + struct.pack("<8I", 40, *[at] * 6, at + o[7] - o[6]) + sfo + b[o[6]:])
PY
cp build/{edram4,mefw}.prx build/manifest.json $R/prebuilt/
cp build/gen/rel_table.c $R/prebuilt/gen/                    # module ids for asset_index.py
cp port/tools/{sndconv,pvsrast,decim}.c port/tools/{ps2build,package}.sh $R/port/tools/
python3 - $R <<'PY'
# the converters: the scripts the .sh files name and every module of ours they import, at any depth
import os, re, shutil, sys
dirs = ["port/tools", "decomp/tools/motion"]
text = "".join(open(f).read() for f in ("build.sh", "port/tools/ps2build.sh", "port/tools/package.sh"))
todo, done = set(re.findall(r"([a-z0-9_]+)\.py", text)) - {"build", "link"} | {"ps2iso", "gcsave"}, set()
while todo:
    name = todo.pop()
    done.add(name)
    f = next((d + "/" + name + ".py" for d in dirs if os.path.exists(d + "/" + name + ".py")), None)
    if f:
        shutil.copy(f, os.path.join(sys.argv[1], f))
        for t in re.findall(r"""["']([a-z0-9_]+\.tsv)["']""", open(f).read()):   # the tables of ours it reads (shine.tsv)
            if os.path.exists("port/tools/" + t):
                shutil.copy("port/tools/" + t, os.path.join(sys.argv[1], "port/tools", t))
        for names in re.findall(r"^\s*(?:from\s+\.?|import\s+)([a-z0-9_, ]+)", open(f).read(), re.M):
            todo |= set(re.findall(r"[a-z0-9_]+", names)) - {"import"} - done
PY
python3 - decomp/src/game/snd_sub0.cpp $R/decomp/src/game/snd_sub0.cpp <<'PY'
import re, sys                                               # ps2snd.py reads this one table from the source
open(sys.argv[2], "w").write(re.search(r"Snd_dls_vol_tbl\[128\] = \{[^}]*\};", open(sys.argv[1]).read())[0] + "\n")
PY
cp build.sh $R/
cat port/third_party/me-{core-mapper,mist}/LICENSE.md > $R/LICENSE-media-engine.md
python3 - README.md $R/README.md <<'PY'
import re, sys
s = open(sys.argv[1]).read()
s = re.sub(r"  - only to build from source:.*\n", "", s)
s = re.sub(r"## For developers\n.*?(?=## Credits)", "", s, flags=re.S)
s = re.sub(r"\]\((?!http|#)", "](https://github.com/bruder-grimm/re4_psp/blob/main/", s)   # the docs are not in the zip
open(sys.argv[2], "w").write(s)
PY
python3 - $R <<'PY'
# every import of every packed converter must resolve inside the package (or be Python's / numpy / scipy)
import glob, importlib.util, os, re, sys
root = os.path.abspath(sys.argv[1])
sys.path = [p for p in sys.path if p] + [root + "/port/tools", root + "/decomp/tools/motion"]
bad = set()
for f in glob.glob(root + "/port/tools/*.py") + glob.glob(root + "/decomp/tools/motion/*.py"):
    for n in re.findall(r"^\s*(?:from\s+\.?(?=\w+ import)|import\s+)([A-Za-z0-9_]+)", open(f).read(), re.M):
        if importlib.util.find_spec(n) is None:
            bad.add(os.path.basename(f) + " -> " + n)
    # a data file of ours beside the scripts that a packed one names (those two: for developers only)
    for n in re.findall(r"""["']([\w-]+\.\w+)["']""", open(f).read()):
        if n not in ("dataver.sum", "meshview.html") and os.path.isfile("port/tools/" + n) and not os.path.exists(root + "/port/tools/" + n):
            bad.add(os.path.basename(f) + " -> " + n)
if bad:
    sys.exit("release: missing files: " + ", ".join(sorted(bad)))
PY
# only code may ship: no asset of the game, whatever its source
BAD=$(find $R -type f ! -name '*.py' ! -name '*.c' ! -name '*.cpp' ! -name '*.sh' ! -name '*.md' ! -name shine.tsv ! -name manifest.json ! -name '*.prx' ! -name EBOOT.PBP)
python3 - $R/prebuilt/link/stub/EBOOT.PBP <<'PY' || BAD="$BAD EBOOT.PBP"
import struct, sys                                           # an icon, picture or sound in the EBOOT would be an asset
o = struct.unpack("<8I", open(sys.argv[1], "rb").read()[8:40])
sys.exit(o[1] != o[6])
PY
[ -z "$BAD" ] || { echo "release: not code: $BAD"; exit 1; }
(cd build/release && zip -qr -X $N.zip $N)
ls -la build/release/$N.zip
