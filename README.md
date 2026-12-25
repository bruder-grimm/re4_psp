# Resident Evil 4 for the PSP (alpha)

A native PSP port of Resident Evil 4, built from the [GameCube decompilation](https://github.com/adonis-singh/re4) and the data of your
own PlayStation 2 disc. It is not an emulator. **No game data is included**, neither here nor in the releases.

**State:** alpha. The rooms load and can be walked through on a real PSP-2000, most at 27 to 30 fps. Movies, music, sound, menus and
saving work. **The game has not been played from start to end**, so expect places where it stops. See [Known problems](#known-problems).

## What you need

- **A PSP-2000, PSP-3000 or PSP Go** with custom firmware (tested: PSP-2000 with ARK-4). A PSP-1000 has too little memory.
- **A memory stick with 2.5 GB free.**
- **Your own PS2 disc of Resident Evil 4, USA version (SLUS-21134)**, saved as an `.iso` file. Other versions do not work.
- **A Mac or a Linux PC** with 12 GB of free disk space. Windows: use WSL (untested).

## Install

1. **Get the tools** (once). You need Python 3.13 or newer (`python3 --version`).

   Mac, in the Terminal app, one line at a time (the second needs [Homebrew](https://brew.sh)):

   ```sh
   xcode-select --install
   brew install python ffmpeg
   ```

   Linux (Debian 13, Ubuntu 25.04 or newer):

   ```sh
   sudo apt install build-essential python3 python3-venv ffmpeg zip unzip
   ```

2. **Download** the newest `re4-psp-....zip` from [Releases](https://github.com/bruder-grimm/re4_psp/releases/latest) and unpack it.

3. **Convert your disc.** Set up Python once in the unpacked folder:

   ```sh
   cd ~/Downloads/re4-psp-...          # the folder you unpacked
   python3 -m venv .venv               # Mac: "$(brew --prefix)/bin/python3" -m venv .venv
   .venv/bin/pip install numpy scipy
   ```

   Then convert, with the path to your own `.iso` between the quotes (you can drag the file into the Terminal window):

   ```sh
   source .venv/bin/activate
   ./build.sh "/path/to/Resident Evil 4 (USA).iso"
   ```

   This takes about 15 minutes on a recent Mac and ends with `Done.` If it stops, run the same two lines again: it goes on where it
   stopped.

4. **Copy** the folder `build/psp/PSP` into the top folder of the memory stick (PSP: Settings, USB Connection). It merges with the `PSP`
   folder there; afterwards the stick has `PSP/GAME/RE4PSP/EBOOT.PBP`. Eject the stick before you unplug it.

5. **Play:** Game, Memory Stick, "Resident Evil 4 (PSP port)". Save at a typewriter.

**Update:** do steps 2 to 4 with the new zip and copy over the old folder on the stick. Your saves (`PSP/GAME/RE4PSP/save.bin`) stay. You
need nothing from the old release. Optional, to save time: move the old release's `build` folder into the new one before step 3; then
only changed files are converted.

### Use GameCube saves

`port/tools/gcsave.py` converts saves between the GameCube version (`.gci` files, as Dolphin uses them) and the PSP. Copy
`PSP/GAME/RE4PSP/save.bin` from the memory stick to the computer first and keep a backup. Then, in the unpacked folder:

```sh
python3 port/tools/gcsave.py save.bin FILE.gci                  # GameCube to PSP: into the next free slot; then copy save.bin back
python3 port/tools/gcsave.py --export save.bin FOLDER MINE.gci  # PSP to GameCube: every slot as a .gci file in FOLDER
```

`MINE.gci` is any RE4 save of your own GameCube game: the files are then for its region. Without it they are for the USA version. Unlocked
extras are not converted. Tested with the USA game in Dolphin and with saves of the European one.

### If something goes wrong

- **`missing: ...`:** install what it names (step 1), then run `build.sh` again.
- **"This is not the USA PS2 disc":** the `.iso` is another version or damaged. Make it again from your disc.
- **The PSP shows an error at start:** the screen says why, `PSP/GAME/RE4PSP/boot.txt` has the details. Usual causes: a file missing after
  the copy (copy again), or plugins that use memory (turn them off).
- **Check the copy:** `cd` to the memory stick and run `shasum -c /path/to/build/psp/files.sha1 | grep -v OK$`. It prints nothing when
  every file is right.
- **Not enough space on the stick:** the movies take 0.5 GB and are optional. Delete pairs of `NAME.pmf` and `NAME.vgs` in
  `PSP/GAME/RE4PSP/disc/movie`.

## Controls

| Button | Action |
|---|---|
| Stick | walk and turn, aim, menus |
| D-pad | look around |
| Cross | fire, action, confirm |
| Square | run, back |
| Circle | Ashley: wait / follow |
| Triangle | inventory |
| L / R | knife / aim |
| SELECT / START | map / options |
| hold SELECT, press Circle | screenshot |

Options, Screen Adjust, Sharpness: 0 is the soft picture, 10 the sharp one (5 at first).

## Known problems

All of them: [docs/bugs.md](docs/bugs.md). The ones you will notice:

- **Progress:** save often, in more than one slot. Separate Ways is not included; the other extra modes are hardly tested.
- **Freezes:** rare. Hold the power switch up for ten seconds and start again from your last save.
- **Speed:** below 30 fps in the heaviest rooms: castle hall with the water (r208) 25 to 29, tower (r227) about 28, island r31c 24 to
  30, lake merchant's cave 20 to 23.
- **Picture:** enemies' textures have half the PS2's size; single rooms have wrong or missing pieces.
- **Sound:** an effect can keep playing after its cause is gone.
- **Battery:** the PSP runs at 333 MHz, so it empties faster than in other games. Sleep mode while playing is untested.

## Report a problem

1. Note the room number at the top of the screen (`r101`). A report is only useful with it. (An empty file `noosd.txt` in
   `PSP/GAME/RE4PSP` hides the text.)
2. Hold SELECT and press Circle: the screenshot goes to `PSP/GAME/RE4PSP` as `shot_r101_00.png`. If the game is frozen, take a photo.
3. Copy `log.txt` from that folder **before you start the game again** (afterwards it is `log_prev.txt`). After an error screen, also
   `boot.txt`.
4. If it is not in [docs/bugs.md](docs/bugs.md) or the [open issues](https://github.com/bruder-grimm/re4_psp/issues), open an
   [issue](https://github.com/bruder-grimm/re4_psp/issues/new) with the room number, release name, PSP model and firmware, what
   happened, and these files.

**Never attach game data**: no disc image, nothing from the `disc` folder.

## For developers

The game code is the complete [decompilation](https://github.com/adonis-singh/re4) of a GameCube debug build (C and C++). This project
compiles it for the PSP and replaces what the GameCube provided: graphics, sound, threads, disc and memory card. Models, textures,
rooms, sound and movies come from the PS2 disc. The PSP has a 333 MHz CPU and about 50 MB for the program and its data, so:

- **Convert early.** A script prepares all data on the computer in the exact form the PSP needs. The PSP only loads it.
- **Draw natively.** 3D models are prepared command lists for the PSP's graphics chip, not emulated GameCube graphics calls.
- **Measure on a PSP.** The target is 30 fps: 33.3 ms of CPU time per frame. An emulator cannot tell you that.

```
 decomp/ -> prep.py (PSP changes) -> build.py -> link.py (+ port/glue) -> EBOOT.PBP, re4.prx --+
                                                                                               +-> package.sh -> build/psp/PSP
 PS2 disc image -> ps2build.sh (models, textures, sound, movies, rooms) -> disc/ --------------+
```

### Find your way around

| Folder | What |
|---|---|
| [`decomp/`](decomp/README.md) | the game: rules, enemies, rooms, menus. A git subtree with the PSP changes made in place |
| [`port/glue/`](port/glue/README.md) | the PSP side: graphics, sound, threads, files |
| [`port/tools/`](port/tools/README.md) | build, data conversion, tests, analysis |
| `port/src/`, `port/include/` | PSP versions of single game files; the header every game file gets first (`psp_prelude.h`) |
| `port/pspsys/` | program entry and the small boot program |
| `port/devtest/` | small PSP programs that measure the hardware |
| `port/third_party/` | Media Engine libraries |
| `docs/` | [known bugs](docs/bugs.md), [text of the next release](docs/release_notes.md) (a push to `main` publishes it with the build) |
| `build/` | everything generated. Never in git |

| You want to change | Start in |
|---|---|
| how the game plays | `decomp/src/game/`; enemies `decomp/src/em*`, weapons `decomp/src/wep*`, the player `pl*.cpp` |
| one room, for example r205 | `decomp/src/st2/r205.cpp`: the first digit is the stage |
| inventory, map, codec | `decomp/src/Sscrn/` |
| how a 3D model is drawn | `port/glue/gx/model_renderer.inl`, `port/glue/gx/mesh_draw.inl` |
| text, HUD, effects on the screen | `port/glue/ge_imm.h`, `port/glue/gx/immediate_draw.inl` |
| the shape or texture of a converted model | `port/tools/gemodel.py`, `port/tools/texconv.py` |
| buttons | `port/glue/io.c` |
| sound, music | `port/glue/snd.c`, `port/glue/mus.c` |

Names: `rSNN` is room NN of stage S (1 village, 2 castle, 3 island). `GX` is the GameCube's graphics interface, `GE` the PSP's graphics
chip, `ME` its second CPU (Media Engine). `RE4_PSP` and "PSP port" mark changes in the game code.

### Contribute

1. Clone this repository and install `make` and the [pspdev toolchain](https://pspdev.github.io) in `~/pspdev` (or set `PSPDEV`). Then
   `./build.sh "path/to/disc.iso"` compiles the game and converts the disc.
2. Pick something from [docs/bugs.md](docs/bugs.md), or a room that looks wrong.
3. Change the code and compile it (about a minute):

   ```sh
   python3 port/tools/build.py -j 8 && python3 port/tools/link.py
   ```

   After a change to a converter, convert again into a new folder: `port/tools/ps2build.sh build/disc_new`.
4. Try it. On a Mac, PPSSPP: `port/tools/setup.sh` once, then `port/tools/run.sh -l 120 NAME`; it says nothing about speed. On a PSP:
   copy `build/link/stub/EBOOT.PBP` and `build/link/stub/re4.prx` over the installed ones.
5. Run `port/tools/format.sh` (needs `clang-format`) and open a pull request: what you changed, how you tested it, on which device.

**Never commit game data:** no disc images, converted files or screenshots of the game.

## Credits

- The decompilation: https://github.com/adonis-singh/re4 and its contributors
- Media Engine libraries: mcidclan (MIT, `port/third_party`)
- The PSP toolchain: pspdev
- Special thanks to: 
- - sacredmilk.og for extensive alpha testing and countless bug reports
- - classicjam for the XMB assets

Resident Evil 4 belongs to Capcom. This project is not connected with Capcom, Nintendo or Sony.
