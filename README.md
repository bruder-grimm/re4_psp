# Resident Evil 4 for the PSP (alpha)

A native PSP port of Resident Evil 4, built from the [GameCube decompilation](https://github.com/adonis-singh/re4) and
the data of your own PlayStation 2 disc. **No game data is included**, neither here nor in the releases: you need a disc
image of the USA version (SLUS-21134) that you made from your own disc.

The game runs as a PSP program. It does not emulate, and it converts nothing while it runs: a script on your computer
converts the disc once, and the result goes on the memory stick.

## State

Alpha. The rooms load and can be walked through on a real PSP-2000. **The game has not been played from start to end**, so
expect places where it stops. Most rooms run at 27 to 30 fps. Movies, music, sound, menus and saving work.
Read [Known problems](#known-problems) before you start.

## What you need

- **A PSP-2000, PSP-3000 or PSP Go** with custom firmware (tested: PSP-2000 with ARK-4). A PSP-1000 has too little memory.
- **A memory stick with 2.5 GB free.**
- **Your own PS2 disc of Resident Evil 4, USA version (SLUS-21134)**, saved as an `.iso` file. Other versions do not work.
- **A Mac or a Linux PC** with 12 GB of free disk space. Windows: use WSL (untested).

## Install, step by step

### 1. Get the tools (once)

**Mac:** open the Terminal app and paste these two lines one at a time. The first installs Apple's compiler; the second needs
[Homebrew](https://brew.sh).

```sh
xcode-select --install
brew install python ffmpeg
```

**Linux (Debian 13, Ubuntu 25.04 or newer):**

```sh
sudo apt install build-essential python3 python3-venv ffmpeg zip unzip
```

You need Python 3.13 or newer: `python3 --version` shows yours.

### 2. Download the game program

Download the newest `re4-psp-....zip` from [Releases](https://github.com/bruder-grimm/re4_psp/releases/latest) and unpack it.
You get a folder `re4-psp-...`. It holds the finished game program, but no game data.

### 3. Convert your disc

In the Terminal, go into that folder and set up Python once:

```sh
cd ~/Downloads/re4-psp-...          # the folder you unpacked
python3 -m venv .venv               # Mac: "$(brew --prefix)/bin/python3" -m venv .venv
.venv/bin/pip install numpy scipy
```

Then start the conversion. Put the path to your own `.iso` between the quotes (you can drag the file into the Terminal window):

```sh
source .venv/bin/activate
./build.sh "/path/to/Resident Evil 4 (USA).iso"
```

This takes about 15 minutes on a recent Mac. It checks first that everything is there and that the disc is the right one, and says what is
missing. If it stops, run the same two lines again: it goes on where it stopped. At the end it prints `Done.`

### 4. Copy to the memory stick

1. Connect the PSP by USB (Settings, USB Connection) or put the memory stick into a card reader.
2. Copy the folder `build/psp/PSP` (inside the folder from step 2) onto the memory stick, into its top folder. It merges with
   the `PSP` folder that is already there. Afterwards the stick has `PSP/GAME/RE4PSP/EBOOT.PBP`.
3. Eject the stick properly before you unplug it.

### 5. Play

On the PSP: Game, Memory Stick, "Resident Evil 4 (PSP port)". Save at a typewriter.

To update to a new release: unpack the new zip, move the folder `build` from the old folder into the new one, and do steps 3 and 4
again. Only the files that changed are converted. Copy over the old folder on the stick. Your saves
(`PSP/GAME/RE4PSP/save.bin`) stay.

### If something goes wrong

- **`build.sh` says `missing: ...`:** install what it names (step 1), then run it again.
- **"This is not the USA PS2 disc":** the `.iso` is another version or damaged. Make it again from your disc.
- **The PSP shows an error at start:** the screen says why, and `PSP/GAME/RE4PSP/boot.txt` has the details. Usual causes: a
  file missing after the copy (copy again), or plugins that use memory (turn them off).
- **Check the copy:** in the Terminal, `cd` to the memory stick and run
  `shasum -c /path/to/build/psp/files.sha1 | grep -v OK$`. It prints nothing when every file is right.
- **Not enough space on the stick:** the movies take 0.5 GB. A missing movie is skipped, so you can delete pairs of files
  `NAME.pmf` and `NAME.vgs` in `PSP/GAME/RE4PSP/disc/movie`.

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

The full list is [docs/bugs.md](docs/bugs.md). The ones you will notice:

- **Progress:** not played from start to end. Save often, in more than one slot. Separate Ways is not included (its rooms are
  there, its story code is not). The other extra modes are hardly tested.
- **Freezes:** rare. If the PSP freezes, hold the power switch up for ten seconds and start again from your last save.
- **Speed:** below 30 fps in the heaviest rooms: the castle hall with the water (r208) 25 to 29 with enemies, the tower (r227)
  about 28, the island's r31c 24 to 30, the lake merchant's cave 20 to 23.
- **Picture:** enemies' textures have half the PS2's size; single rooms have wrong or missing pieces (list in docs/bugs.md).
- **Sound:** an effect can keep playing after its cause is gone.
- The game runs the PSP at 333 MHz, so the battery runs down faster than in other games. Sleep mode while playing is untested.

## Report a problem

The text at the top of the screen shows the frame rate and the room number (`r101`). A report is only useful with the room
number. An empty file named `noosd.txt` in `PSP/GAME/RE4PSP` hides the text.

1. Hold SELECT and press Circle when you see the problem: the screenshot goes to `PSP/GAME/RE4PSP` as `shot_r101_00.png`. If the
   game is frozen, take a photo of the screen.
2. Copy `log.txt` from that folder **before you start the game again** (afterwards it is `log_prev.txt`). After an error
   screen, also `boot.txt`.
3. Check [docs/bugs.md](docs/bugs.md) and the [open issues](https://github.com/bruder-grimm/re4_psp/issues).
4. Open an [issue](https://github.com/bruder-grimm/re4_psp/issues/new) with the room number, the release name, your PSP model and
   firmware, what happened, and the files from steps 1 and 2.

**Never attach game data**: no disc image, nothing from the `disc` folder.

## For developers

### About the project

The game code is the complete [decompilation](https://github.com/adonis-singh/re4) of a GameCube debug build: C and C++ that
compiles back to the original program. This project compiles that code for the PSP and replaces everything the GameCube
provided: graphics, sound, threads, disc and memory card. Models, textures, rooms, sound and movies come from the PS2
version, so one disc is all you need.

The PSP has a 333 MHz CPU and, in practice, about 50 MB for the program and its data. So three rules apply:

- **Convert early.** A script prepares all data on the computer in the exact form the PSP needs. The PSP only loads it.
- **Draw natively.** 3D models do not go through an emulation of the GameCube's graphics calls. They are prepared lists of
  commands for the PSP's graphics chip.
- **Measure on a PSP.** The target is 30 frames per second, which is 33.3 ms of CPU time per frame. An emulator cannot tell you that.

```
 decomp/  (game code)          your PS2 disc image
     |                              |
 prep.py: PSP changes           ps2build.sh: convert models, textures,
     |                          sound, movies, rooms
 build.py: compile                  |
     |                              |
 link.py: + port/glue               |
     |                              |
 EBOOT.PBP, re4.prx             disc/
     +--------------+---------------+
                package.sh
                    |
         build/psp/PSP  ->  memory stick
```

### Find your way around

| Folder | What | More |
|---|---|---|
| `decomp/` | the game: rules, enemies, rooms, menus. A git subtree with the PSP changes made in place | [README](decomp/README.md) |
| `port/glue/` | the PSP side: graphics, sound, threads, files | [README](port/glue/README.md) |
| `port/tools/` | build, data conversion, tests, analysis | [README](port/tools/README.md) |
| `port/src/`, `port/include/` | PSP versions of single game files; the header every game file gets first (`psp_prelude.h`) | |
| `port/pspsys/` | program entry and the small boot program | |
| `port/devtest/` | small PSP programs that measure the hardware | |
| `port/third_party/` | Media Engine libraries | |
| `docs/` | known bugs, measurements, file formats, development log | [below](#documents) |
| `build/` | everything generated. Never in git | |

Where to look for a change:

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

Names: `rSNN` is room NN of stage S (stage 1 village, 2 castle, 3 island). `GX` is the GameCube's graphics interface, `GE` the
PSP's graphics chip, `ME` its second CPU (Media Engine). `RE4_PSP` and "PSP port" mark changes in the game code.

### Contribute

1. Clone this repository and install the [pspdev toolchain](https://pspdev.github.io) in `~/pspdev` (or set `PSPDEV`), plus
   `make`. Then `./build.sh "path/to/disc.iso"` compiles the game and converts the disc in one go.
2. Pick something from [docs/bugs.md](docs/bugs.md), or a room that looks wrong.
3. Change the code, then compile it. This takes about a minute:

   ```sh
   python3 port/tools/build.py -j 8 && python3 port/tools/link.py
   ```

4. Try it. On a Mac, PPSSPP: `port/tools/setup.sh` once, then `port/tools/run.sh -l 120 NAME`. On a PSP: copy
   `build/link/stub/EBOOT.PBP` and `build/link/stub/re4.prx` over the installed ones. PPSSPP shows whether the picture and the
   game work. It says nothing about speed.
5. Run `port/tools/format.sh` (needs `clang-format`) and open a pull request. Say what you changed, how you tested it, and on
   which device.

After a change to a converter, convert again into a new folder: `port/tools/ps2build.sh build/disc_new`.

**Never commit game data:** no disc images, converted files or screenshots of the game. `build/` is ignored by git for that reason.

#### Documents

- [docs/bugs.md](docs/bugs.md): all open defects
- [docs/release_notes.md](docs/release_notes.md): the text of the next release. A push to `main` publishes it with the build.
- [docs/performance.md](docs/performance.md): measurements on the PSP, what helped and what did not. Read it before you optimise.
- [docs/locked_doors.md](docs/locked_doors.md): doors the story keeps shut, and what opens them
- [docs/me.md](docs/me.md): rules for code on the Media Engine
- [docs/ps2_assets.md](docs/ps2_assets.md): the file formats on the PS2 disc
- [docs/devlog.md](docs/devlog.md): technical reference and the dated history of causes and fixes. Long; search it for a file or room

## Credits

- The decompilation: https://github.com/adonis-singh/re4 and its contributors
- Media Engine libraries: mcidclan (MIT, `port/third_party`)
- The PSP toolchain: pspdev
- Special thanks to: 
- - sacredmilk.og for extensive alpha testing and countless bug reports
- - classicjam for the XMB assets

Resident Evil 4 belongs to Capcom. This project is not connected with Capcom, Nintendo or Sony.
