# port/tools: build, convert, test

Every script explains its arguments in the comment at its top. Run them from the top folder of the repository.

## Build the program

| Script | What |
|---|---|
| `prep.py` | copies `decomp/` to `build/tree` and applies the changes the PSP needs. `PATCHES` holds small edits per file |
| `func_patches.py`, `sound_api.txt` | whole functions that replace PowerPC assembly; the list of sound functions |
| `build.py`, `manifest.py` | compile the game code; `manifest.py` decides which files |
| `link.py` | compiles `port/glue`, links everything into `build/link/EBOOT.PBP` and `re4.prx` |
| `hotorder.py`, `hot_order.txt` | order of the most used functions in memory |
| `package.sh`, `release.sh` | the folder for the memory stick; the zip for a release (GitHub Actions runs `release.sh` on every push to main: `.github/workflows/build.yml`) |
| `format.sh` | code layout, run it before a commit |

## Convert the game data

`ps2build.sh` runs all steps in order. In a folder that has data already it makes only the files and steps whose converter changed since
(`dataver.py`: after a change to a converter, add the files it touches to `CHANGES` there; the text at its top has the steps).

| Script | What |
|---|---|
| `ps2iso.py` | reads files out of the PS2 disc image |
| `conv.py` | the main converter: one function per file type, used for every file |
| `ps2body.py`, `ps2swap.py` | PS2 rooms, models and textures |
| `ps2snd.py`, `ps2bgm.py`, `sndconv.py`, `sndconv.c` | sound effects and music |
| `avconv.py`, `pmf.py` | movies |
| `ps2roominfo.py` | the table of rooms |
| `gemodel.py`, `strips.py`, `cliptab.py` | models as GE geometry: distance versions, triangle strips, cells for clipping |
| `shadowmesh.py` | one small mesh per character for its cast shadow |
| `texconv.py`, `quant.py` | textures and palettes in GE formats |
| `pvs.py`, `pvsrast.c`, `occl.py`, `lod_export.py` | what is hidden from where |
| `gedup.py`, `asset_index.py` | pack all geometry and palettes into `ge.pak`; the list of files |
| `bake.py`, `unindex_rigid.py` | helpers of `gemodel.py` |
| `billboards.py`, `bbbake.py`, `hybrid.py`, `viewpaths.py`, `meshview.py` | flat stand-ins for far models (off by default) and a viewer |

## Run and test

| Script | What |
|---|---|
| `setup.sh`, `run.sh` | set up PPSSPP on a Mac; build, start the game and take screenshots |
| `roomsweep.sh`, `roomcmp.py` | every room at the places of the PS2 pictures, 4 PPSSPPs at once; the list of the rooms that differ most |
| `pprun.sh` | one scripted PPSSPP run (`input.txt` pad script, switch files) in a folder of its own: log and pictures in `build/pp/` |
| `checks/` | unit tests, each a program of its own |
| `tour.py`, `rooms.py`, `doors.py`, `walkpaths.py`, `walkspot.py` | visit rooms one after the other; lists of rooms, doors and places a player can reach |
| `device/` | the same on a real PSP over USB (PSPLink): `snap.sh` makes a test build, `devrun.sh` runs and measures it, `sweep.py` visits every room, `stick.py` copies a package |
| `mac/` | screenshot helpers |
| `progress.py` | shows how far a long job is |

## Debug and analyse: `debug/`

| Script | What |
|---|---|
| `ppdbg.py` | stops the game in PPSSPP: threads, registers, memory, watchpoints |
| `cpusamp.py`, `fnprof.py`, `fnprof_tree.py` | where the CPU time goes, from measurements on a PSP |
| `refsweep.py`, `refstats.py`, `pine.py`, `gsdump.py` | compare the picture with the PS2 version in PCSX2 |
| `tdmap.py`, `arccheck.py`, `vudis.py` | map of a frame's triangles; room archive check; PS2 VU disassembler |
| `cgx.sh`, `multishot.sh`, `rec.sh` | compile `gx.c` alone; screenshots at intervals; record a run |
