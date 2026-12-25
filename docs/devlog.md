# RE4 PSP port: technical reference and development log

Notes elsewhere that say "README <date>" mean this file. Entries are dated, newest first; old ones are history.

This repository (https://github.com/bruder-grimm/re4_psp, branch `main`) holds everything. `decomp/` is the GameCube decompilation https://github.com/adonis-singh/re4 (G4BE08, the Nov 25 2004 review build), merged in as a git subtree with its history; PSP changes to the game code are committed in place. Upstream updates: `git fetch upstream && git merge -X subtree=decomp upstream/master`. Everything for the PSP lives in `port/`; `build/` is generated and never committed (it also holds
the converted game data). Open defects: `docs/bugs.md`. Older entries mention `STATE.md` and other planning
notes; those were private work notes and are not part of the repository.

## Orientation

How it works in one paragraph: `prep.py` copies the decomp to `build/tree` with mechanical rewrites, `build.py` compiles
it with psp-gcc (REL modules linked statically), and `link.py` links it with the SDK replacement in `port/glue` into
`build/link/EBOOT.PBP`. The data is converted offline from the PS2 disc image alone (`port/tools/ps2build.sh`: `conv.py ps2` /
ps2body.py, ps2bgm.py, ps2iso.py, ps2roominfo.py; no GameCube disc since 2026-12-17), little-endian, GE sidecars, GE textures, VAG sound, movies; the PSP reads it as is. Models draw through the native GE renderer
(`port/glue/gx/model_renderer.inl`); 2D, HUD, text and effects through `port/glue/ge_imm.h`.

Quick start (details in "Build" below):

```sh
./build.sh "path/to/disc.iso"      # once: game + converted data
port/tools/setup.sh                # PPSSPP folder, screenshot helpers (Mac)
python3 port/tools/build.py -j 10 && python3 port/tools/link.py
port/tools/run.sh -l 120 smoke
```

The map of the repository is in the [README](../README.md#find-your-way-around). File lists: [port/glue](../port/glue/README.md),
[port/tools](../port/tools/README.md). Older entries below name scripts that were moved to `port/tools/debug/` or removed.

## Current target and state (2026-11-14)

### 2026-12-25, second part: vanishing hair, ceiling seams, failed saves, clean-up

- **Leon's hair vanished for single frames (PSP).** A model that was culled had already set depth writes on, and the next sprites (mist, no depth
  write of their own) were drawn with that state: they wrote depth, and the hair behind failed the depth test. The state is sent again
  whenever the last one is not certain (`ge_state.inl`). PSP: 0 bad of 1,561 frames.
- **Seams in ceilings, floors and walls (r308; port-wide).** `gemodel._split` cuts big triangles at the middle of their edges. The new corner
  is rounded to the GE's grid and lies beside the uncut edge of the neighbour part: background shows through in single pixels. `_seal`
  moves new outer corners 3 mm outwards. Magenta background, r308 at three places: 157, 21 and 0 pixels before, 0 after (PPSSPP). All
  rooms converted: `build/disc_r14`. The count on the PSP is open.
- **Failed saves.** The PS2 disc has "dammy" as text for errors -5 and -0x80; `card.cpp` shows "Save failed." / "Failed to load data." instead.
  `CARDClose` and `CARDUnmount` gave the write's error back, the game takes that for "busy" and asked for ever. They always answer OK now, the
  error comes from the write. PPSSPP: failed save, retry, leaving. The load side is only read, not run.
- **Icon, pictures and sound for the PSP's menu** come from `port/assets` (not in git, not in the release).
- **All 157 rooms** (s108, `disc_r14`): every one loads, no fatal line. r117's rain streaks are on the PS2 picture too, fainter. r20b, r30c, r11c, r212,
  r102, r105, r106 and r100's trees match the PS2. r206's missing obm5500 belongs to a scene that is a movie: no fault.
- `snap.sh` refuses a snapshot without `re4.prx`: an empty one hung the PSP.
- **20 saves (PPSSPP).** Twenty slots filled by typewriter, each loaded through the title's Load menu: 20 of 20 the right room. A slot overwritten on the
  full list loads the new game, its neighbour is unchanged. Rooms that open with a radio call (r207, r210) do not take a scripted save.
  PSP: the full list shows, slot 5 overwritten, slots 3 and 20 load the right room.
- **The port's fog and draw limit are gone (big boss).** Stage 1 ended in solid fog at a distance that followed the frame time (18 to 110 m). It only grew
  while a frame needed under 28.5 ms, so the view into the village (28 ms) stayed at 35 m and the fog came back. Now every room draws up to the end of the
  game's own fog, and the sky takes the PS2's own sky fog, as stages 2 to 5 did already. Out: `draw_distance_follow`, `fog_fit`, `re4_w1_on`,
  `glue_fog_solid`, `worldoff.txt`, `fogramp.txt`, `fogvar.txt`, `far.txt`. Entries below about W1 or the 18 m cut are history.
  PSP, village walk, 2,089 frames: 29.5 to 29.1 fps, slow frames 15 to 63, triangles 20,300 to 22,800. The still view into the village: 31.7 ms.
  All 29 rooms of stage 1 looked at on the PSP: no fog wall, no black sky. Tower r227: picture and speed unchanged (it never had the limit), 27.6 fps at worst.
- r106's effect every 0.2 to 9 s is the closet Luis is locked in, shaking (`r106_setCloset`), as in the original. The sound tables ESE, DSE and STB are in
  the converted rooms since 2026-12-22; the note in bugs.md was old.
- **Menu pictures had 16 colours.** `ps2swap.gc_tpl` cut every opaque 256-colour picture of the menu files to 16, except the codec's. Error 8 to 14
  of 255, and the title lost its green and brown. `ps2body.T8_MENUS` names the files that keep 256: title, chapter ends, results, `omk_*`, item, puzzle,
  bottle cap and merchant screens. Up to 190 KB more in a menu opened in a room, 1.7 MB on the title (10 MB free there). Data: `build/disc_r15`.
- **Village frames: rigid models in runs (71c0831).** Without the fog limit the village walk had 39 slow frames of 1689 (it had 6 with it). Timed step by step on
  the PSP, a rigid model cost 133 us, 80 of them fixed: a prop of 12 triangles nearly as much as a house. Causes and fixes: every model sent its whole state
  (now only on a change, `nr_draw_run_model`); a tint, which half of r101's scenery has, ended the run of the far models (now only the colour is sent); baked scenery
  chose lights it does not use; the test for a character's shadow missed the cache between the draws (now one loop per batch); `hot_order.txt` was from November
  and covered 11 % of the samples (made anew by `hotorder.py` from PC samples).
  Final build, village walk: 39 -> 12 slow frames, 29.63 -> 29.87 fps, frames over 33.3 ms of work 256 -> 118. Work a frame, two standing views: 32.0 -> 30.7
  and 36.8 -> 33.4 ms. Without the last two parts (scenery reached by a scene light, and frames of the near pass, camera against a wall, also take the short
  way) it was 21 slow frames in the walk, but 30.3 and 32.6 ms standing (the numbers in the commit message). One run each: the 0.4 and 0.8 ms are not explained.
  What is left over 33.3 ms has 30 to 45 character parts on screen.
  Pictures of 40 rooms and 18 places against walls: the same but for smoke, rain and moving characters.
  A model with an effect of its own in `nr_draw` / `nb_draw` must be kept out of the runs (`nr_run_ready`, `ModelBatchAdd`).
- **Released state, village walk (PSP):** with the shine 29.6 fps, 38 to 47 slow frames of 1689, mean work 27.8 to 28.3 ms; `specular.txt=0`: 29.82 fps, 17 slow
  frames, 26.4 ms. The shine costs 1.5 to 1.9 ms and takes back most of the gain above.
- **Test switches removed** (their questions are answered in performance.md): immtime, gxcall, scopeperf, locktime, noround, cachedlist, tp0, tpv, ltabv,
  litfast, fdelay, sceneryfar, bbtexlist, bbfast, bbrunstate, stripprobe, mekick, musthread, kbench. 900 lines, 28 KB of memory. PPSSPP: 157 rooms run,
  40 compared with the build before: only mist, rain and moving characters differ. PSP walk: 0 to 0.5 ms slower, not explained (code layout is the guess;
  `hot_order.txt` made again from this build changed nothing beyond the spread).
- r333: the ride starts, runs, ends in the crash without steering and starts again (PPSSPP). The room sweep stands Leon on the open sea there: no real place.
- Scenery occlusion outdoors, tried again without the draw limit (`occlforce.txt`): hides 35 of 85 tested parts and costs 1.5 ms more than it saves. Stays off.
- r101 at x -30964 z 10393: neither the water in the fog nor the black sky is there any more (four directions, PPSSPP).
- Finished A/B switches are gone (perfbaseline, perfcombo, stategroups, scratchconcat, viewepoch, lightrecip, posevfpu, rotvfpu, posefuse,
  hokanscale, hokanverify, hermite, texprobe, meshlvl, lightpart). Results: performance.md. Old test gates gone: `roomsweep.sh`, `pprun.sh`.

### 2026-12-25: white rims on leaves and wire, black trees, Leon grey instead of brown

- **White rims (r504 leaves, r221 wire; port-wide, old fault).** An alpha-tested soft edge blends with what is already drawn and writes
  depth. What is drawn later behind it cannot cover the rim, which keeps the clear colour. Proof: clear colour set to magenta, rims magenta.
  Two causes in `trans.cpp`:
  1. `ModelBatchAdd` reserved 8 lights per model, so the light buffer was full after 44 models and `nb_order` sorted the run in halves
     (r504: leaves before the sky). Now `nb_light_room`: 1 light for baked scenery, 4 otherwise; buffer 24 KB (r209 has more than 78 lit
     models in a run), `NB_M` 256.
  2. A model with solid and alpha-tested parts was drawn whole, by its box's nearest corner (r221: the wire door before the hall's
     floor). Now its solid parts go with the solid models and its alpha-tested parts later, far to near (`nr_part_phase`, `nb_ord` with a
     phase). Distant scenery (one packet per model) is not split. Sorting such models before the pure cut-outs was not enough.
- **Black trees (r504; SMX flag 0x80, also in r100, r101, r20e, r400, r500, r506, r51f).** PS2 0x27582c makes them model kind 5, and
  0x223ba0 gives kind 5 the lights with mask 0xFF alone. The port skipped those lights for everybody: ambient 32 28 27 only. Now
  `cObjScr::allLights`. The rule of the day before (type 5 lights turned with the piece) was wrong and is gone.
- **Leon grey instead of brown (r504 most, r10f, r22b, r229, r30f).** His light there is 190 186 161 x 1.64. The port clamped it to
  255 255 255 before the cut's factor (0.25), the PS2 clamps after. `GeLight.over` carries the part above 1; same for the billboards' colour.
- Ground redder than the PS2 (red / blue about 1.1 in 145 rooms): `PS2_BAKE_WARM`, chosen 2026-12-22, no fault.
- **Contrast light, correction:** p = 0.64 x the LIT value; the converter stores 0.32 x, so p = 2 x stored (PS2 0x20d8c8).
- **Line on the ground in front of Leon:** the hard switch between two mip levels. Blending between levels is on by default
  (`nomipblend.txt`: off).
- PS2 pictures at any spot: `build/run/ps2shot.py ROOM x y z yaw TAG` (PCSX2 over PINE).
- All rooms against the PS2 pictures (s103, 157 rooms): mean grid distance 8.41, before 8.84.

### 2026-12-24: the inventory's debug menus are on SELECT + L + R

- **SELECT alone could replace the player's inventory.** The developers' menus CASE MAKE (attache case, `ss_debug.cpp`) and ITEM MAKE
  (Keys / Treasures, `ss_item.cpp`) open on Z = SELECT, without text in the port (`gxdbg.txt` bit 0x100 shows it); left / right then swaps the items.
  Both open and close with SELECT + L + R now (`glue_debug_menu_combo`, `io.c`). Hold SELECT first: L and R pressed while it is down are hidden from
  the game, as L alone turns the inventory's page. SELECT alone still opens the map in the game. Checked in PPSSPP (r101), not on a PSP.

### 2026-12-24: The Mercenaries, title menu, save texts, the PS2's enemy waves

- **Title menu after a finished game was unusable.** `title.dat` is the PS2's: New Game, Load, Options, Extras; the GameCube code expected New
  Game, Ada, Mercenaries, Load, Options in it. `title.cpp` now follows the PS2 (SLUS 2798A0, 27A9C0): Extras is a page of its own (entry 16) with
  Assignment Ada and The Mercenaries. Separate Ways and the other extras are hidden: their code is not in the GameCube game. Language select is
  hidden as on the USA disc. Test: `title.txt` = `X` unlocks everything.
- **r404 (Mercenaries, 4th map): black picture, player at "not a number" on one of three starts.** `r404_initEmSet` found its angle table by the
  distance from another one on the GameCube's stack (0x28). Now indexed; no other code in `decomp/src` does this.
- **Name plates of HUNK, Krauser, Wesker** were one off: PS2 order 0x43 Krauser, 0x44 Wesker, 0x45 HUNK (SLUS 3B6A90).
- **Character and stage selection had black bars:** title state 6 was missing in the `glue_band_force` rule.
- **"Resident Evil 4" at New Game was cut off:** New Game goes through the debug room menu, which cleared the sound id `titleExit` waits for.
- **Save questions ran off the right edge:** positions were the GameCube's; `card.cpp` has the PS2's table (SLUS 2EFC08, -1 = centred). Message
  numbers differ from 45 on ("Now accessing" without a window is 47, not 45).
- **PlayStation 2 / memory card are PSP / Memory Stick now**, offline (`conv.py` `mes_psp`, only `etc/memcard.das`, English block).
- **PS2-only enemy waves.** The PS2's rooms have extra area events, waves and smaller opening groups. Whole functions follow the PS2 (never only
  the additions): r101, r104, r107 (three enemies, five fish), r10f, r11a, r11d, r208, r21a, r205, r411; r405 has the PS2's autosave.
  `SceThinOutGanado` is the PS2's crowd limit. Flag words: PS2 pG+456 = `Room_flg[0]`, +460 `[1]`, +464 `[2]` (area flags), +468 `[3]`.
  A `setEm` followed at once by `destroy` is a preload, not a spawn.
- **Scenery hidden by area** (`SmdHideSw`, `scroll.cpp`): the PS2's room scripts hide object groups by area flags; r107, r111, r113, r217, r400, r403,
  r404. Scene test starter `11:N` stands the player in every flag area and logs flags, objects drawn and enemies.

### 2026-12-24: save-menu music, prompts and skipped cutscenes

- **Freeze at a movie's end (PSP).** `kcall` runs the Media Engine's reset at a user address in kernel mode. The interrupt lock of the start-hang fix
  (below) ended inside that code: an interrupt that had waited came right there. The lock is now in `kcall` itself (`me-core-mapper/kernel/main.c`, a
  kernel address), from before the call until after it. Reading, not proven: starter `10:N` of the scene test swaps the ME's owner N times.
- **Doubled sounds after a pause (T23).** The game pauses a voice with AX state 0 and resumes with 1; our `voice_on` played the sample from its start.
  `glue_voice_pause` keeps the place (`__sceSasSetPause`; own mixer: pitch 0). Six pauses in r103: old 17 restarts, new 0, both mixers.
- **Lantern light (T21).** The PS2's r102 / r112 have two tasks the GameCube code lacks: lantern broken (etc flag 1 / 2) = `offKind` of its light
  and a new colour for the scenery around it. Ported as `r102_checkLantern`. `ps2calls.py --theirs` lists calls only the PS2's rooms have.
- **Leon's place after scenes (T6).** `evtEndPos` (event.cpp) holds the PS2's EvtPosSet values. Off in r31c, r310, r102, r330 and others only because
  the room's script moves him afterwards, as on the PS2. All of them end with control.
- **Ganados at fences and windows (T8, T9).** em10's skipped wall checks reset `HoseiCnt`, the count of frames against a wall that starts
  climbing. No check is skipped while it counts, and a check that pushes the Ganado back over the skipped way counts as standing still.
- **Memory card (T19).** `card.c` had 100 blocks and 64 KB of RAM per save; now 200, unchanged files stay in `save.bin`.
- **The save menu's music played on after leaving it (tester).** `cCard::MainLoop` asks for stream 0x1D again every 2700 frames and stores the
  result. The PS2 track loops, so it is still playing; `SndStrReq` returned 0, the handle was lost and `cCard::exit` stopped nothing.
  `SndStrReq` (`decomp/src/game/snd.cpp`) now returns the handle of the running stream. That covers the other callers that store it (rooms, bosses,
  Mercenaries). PPSSPP, about 100 s in the menu: old build plays on, new build logs `mus: closed str 29` at the exit. PSP: the same line.
- **Prompts, PPSSPP, all taken:** Krauser's last form (r31c, 16 of 16), the statue chase of r226 up to the climb, the lake boss's rope (r10b, taken
  and missed), r317 with each prompt missed once (game over, retry, control). Ada's ending (r40e with 5 samples) runs into the credits.
  Luis shot too often (r11cs20): game over, retry.
- **Movies `*c.pmf`** are the rest of a scene after START in a scene with a prompt (`EvtMovieOpenRest`), not costumes.
- **Leon meets Luis, end of 1-1 (r106), crash reported on a PSP, watched or skipped: not reproduced.** On the PSP over psplink, with the memory of a
  start from the menu: r106s00 watched and skipped, results, "Save?" Yes, saved (new file, then over it), r104s00, its prompt, r104s01, control in
  r104. Not covered: a start from the memory stick, and the published build (2026-12-22, without the fixes of 2026-12-23). The tester's version is
  unknown.
- **The chapter-end screen had the black bars of the 4:3 picture.** `main.cpp` filled the screen only while the game's bar frame (`IDC_CINESCO`)
  existed; the results screens remove it (`IdSys.roomInit`). `IDC_TITLE`, the class of all results pictures, now counts too. Seen: chapter end
  (PSP), game clear and The Mercenaries (PPSSPP).
- **Every story cutscene skipped with START** (43 rooms, PPSSPP with a PSP's memory, `build/testkit/skip.lst`): no freeze, no crash; prompts still
  come after the skip (r104, r11f, r215, r227, r31c, r10b), control returns. r317's knife fight ignores START. r331 and r333 lead into the jet-ski
  ride, which the test does not steer.
- **Leaves fell behind the save screen and inside houses (user, on the PSP).** They are the port's own (`gx/leaves.inl`, r100 and r103) and only looked
  at the room number. Now: none while the game hides the scenery (`Disp_flg` bit `DPF_SCR`: save screen, menus, results); indoors the rule of the
  game's rain, the room's effect areas with flag 1. They fade out while the player is in one (`STA_CAMERA_IN_ROOM`), and a leaf inside one is not
  drawn (`leaf_indoors` in `me_task.c`; the areas come from `re4_indoor_areas` in `esp_app.cpp`). PPSSPP, reachable spots in 7 areas: 13 to 56 leaf
  pixels before, 0 now; outdoors the same leaves as before.
- **Hang at the game's start (PSP, 1 of 3 runs that evening).** psplink showed a breakpoint exception, EPC in `meLibReset`'s wait loop, Status
  0x60088603. Reading: `kcall` runs it at a user address in kernel mode, an interrupt landed there and the kernel's handler stopped on a `break`.
  Interrupts are off now in `meLibInit` / `meLibReset` (`me-core-custom.c`). Proven on the PSP on 2026-12-24: 20 starts
  in a row without a hang (before: one in three runs hung). My `reset`
  after the hang then froze the PSP (rule added to STATE.md).
- **Hordes and window climbers stood still (testers T8, T9).** Our saving lets a Ganado beyond 12 m (4 m off screen) skip its wall check every
  second frame. The game starts climbing (fences, windows, ladders, doors, jumps down) when a wall has held the Ganado for 4 to 11 frames
  (`HoseiCnt`); each skipped frame counted that down again, so it never started. r104's horde stopped at the first fence on the hill. Now a
  Ganado held by a wall is checked every frame (`em10.cpp`). Found with `scenetest` starter E:N (logs every Ganado's place) against r2off 1000000.
- **The memory card was full at 12 saves (tester T19), and every save cost 64 KB of the game's memory.** `card.c` had 100 blocks and kept all card
  files in RAM. Now 200 blocks (20 slots need 161) and the files stay in `save.bin`; same format, old saves load. Tested on the Mac against the
  old code: 20 saves, overwrite, delete, failed writes and renames.
- **Leon stood in the wrong place after movie cutscenes (tester T6).** The GameCube's scenes move a body model and `Event::ExeEndEvt` puts
  Leon where that body ends. Our scenes are movies without a body, so he stayed where the scene had started and could start it again (r105:
  the chief's scene, then Ada's twice). The PS2 has the same movies and its room scripts call `EvtPosSet` after each. All 47 places are now a
  table in `event.cpp` (`evt_end_pos`, read from the PS2's modules with `port/tools/ps2evtpos.py`), used in `ExeEndEvt`, before Ashley is placed.
- **The church bell could not be shot (tester T7).** r108's script puts the hit box at scenery object 0x1C; in the PS2's data that is the whole
  church, at 0 0 0. Place and the choice of the Ganados that come now follow the PS2's code (`st1_1.rel` 0xfc28, 0xfdb0). PPSSPP: hit from two
  places before the church, 3 Ganados become 6. New tools: `port/tools/ps2rel.py` (disassembles the PS2's room modules with names) and
  `ps2calls.py` (compares the constants of our room scripts with the PS2's). Scene test `D:1..3` shoots at hit targets.
- Scene test: `B:1` answers the results' "Save?" with Yes and saves, `C:1` ends a Mercenaries round (`omake.txt`).
- Scene test: starter `A:1` presses START in every cutscene, `9` hides Krauser, fight mode waits until the scene before has ended. A scene
  forced from another room has no prompt handler and ends in its death scene: the fault of the test, not of the game.

### 2026-12-23: the PSP crash after the intro (r120), the r31c flicker, blotchy textures

- **r120 crashed on the PSP after its movies** (bus error in the texture code). r120 is the only room of 164 without scenery (no SMD).
  `SmdInit` (`decomp/src/game/scroll.cpp`) returned early and kept the last room's table; the memory was in use again, so
  `SmdSetTrans` wrote into Leon's model and its texture list (count 8 became 10). Now such a room gets an empty table. The scene test logs
  `scene: TPL BROKEN` when a texture list disagrees with its own size (`port/src/psp/scene_test.cpp`).
- **r31c flickered at the fort** (a dark rectangle at the top, every second frame). `sceGuScissor` of the SDK takes x, y, width, height; all
  of `port/glue/gx` passed the right and bottom edge. An area that starts at line 70 so ended at line 342, below the frame's 272 lines:
  the characters' shadow was drawn on into the other frame buffer, the one on display (or, from the second buffer, into the depth buffer).
  The `sceGuScissor` wrapper in `renderer_state.inl` now converts the corners. Every area not starting at 0, 0 was wrong: shadow, shadow
  map border, cleared copy rectangles, the game's letterbox outside gameplay. PPSSPP: 2 of 2 window recordings steady, menus pixel-identical.
  A `SHOT` in input.txt cannot show such a fault: it is taken before the next frame damages the picture. Record the window instead.
- r120 with the fix on the PSP: all three movies, control in r100, clean exit. The first try of the PSP series crashed in the test's own checker
  (it read Leon's model during a room change); it now runs in gameplay only.
- r31c's scenes in story order are S00, S02 (crest), S01 (tower). Called as S00, S01, S02 the end of S02 reads a Krauser that S01 removed
  (null pointer); the game never gets there in that order.
- **Blotchy textures (r11c's cabinet, port-wide):** textures over 128 pixels are halved, then cut to 16 colours without the grain the
  PS2 originals have, so soft shading became flat patches. `quant.py`: the palette splitter lost a colour (fixed), new error diffusion
  (`dither`); `ps2swap.py`: palette chosen in square-root space for dark tones; `texconv.py`: mip levels too. r11c looks like the PS2 now.
  All other rooms still have the old data.

### 2026-12-23: tester report, chapters 1 and 2 (crashes, stuck prompts, floors, shadows)

Work of the session "Chapter 1 & 2 game bugs", merged into the tree the same day. Tests: `scenetest.txt` (port/src/psp/scene_test.cpp:
starts a scene by its function, presses or misses every prompt, lets movies end, picks up every item of a room; offsets from
port/tools/device/scenes.py), `memhold.txt=5403` (PPSSPP with only the memory a PSP has).

- **`OSCreateThread: 80020190` at the playing manual (village, every radio call with a file).** The C heap went from 12.8 to 16 MB on
  12-23; the sub screen then swapped 3 MB of the game heap into pages taken from the partition, 0.6 MB stayed, and a thread stack no longer
  fitted. Now (io.c): pages of 64 KB in chunks of 256 KB, 1 MB of the partition stays free for thread stacks, movie modules and the save
  screen, the C heap is used before that reserve. PSP, same start, same pickup: old build fatal, new build opens the file screen and picks
  up all village items, never under 3.5 MB free.
- **Missed prompt left Leon held for good (r31c prison guard, r11f in chapter 2), Luis siege halted (`model.cpp(1907)`).** The PS2 archives
  of em39, pl14 and pl0a have other slot numbers than the GameCube code: em39 has one entry more at 0xE8, so every motion from 0xE9 on played
  the one before it. em39.h / em39.cpp +1, pl14.cpp and pl_klauser.cpp / wep07.cpp on the PS2 numbers. `ActionButton::set` now clears the
  old stop flag for enforced prompts. Checked in PPSSPP (miss in r31c: Leon is free and can retry; siege runs through), r11f on the PSP.
- **Floors and ground with holes (village, farm r103, r100 "grey polygons").** The guard band test allowed 14 half-screens in y. In
  gameplay the letterbox band fills the screen, so half of the 4:3 picture is 181 pixels and not 136: triangles left the GE's 4096 pixel
  range unclipped and were dropped. `GUARD_BAND_Y` 10.5 (box_view_test.inl). 28 rooms of stage 1 checked; stages 2 and 3 not yet.
- **Examined item shows another item's model or texture; r101 poster black.** Models and textures were found again by their address after a
  load had written something else there. Each entry keeps its content key now and compares it after a load wrote over it
  (model_renderer.inl `content` / `rewritten`, texture_binding.inl `tex_same`). `.bin` files (single models) are registered in dvd.c.
- **Windows fade while aiming:** the near fade of effects took panes too (esp_sub.cpp).
- **White edges on firs and grass (r105, r106):** cut-out parts were drawn before solid models behind them. Models with an alpha-tested
  part are drawn after the solid ones (trans.cpp `nb_order`, switch `orderoff.txt` for the old order). PSP cost not measured.
- **Character shadows on walls, ceilings and roofs.** The shadow volume has no depth compare; it took every surface not steeper than 60
  degrees, whichever way it faced. Now only triangles that face up (character_shadows.inl `csh_floor`). r100 house at 45069 -362 -10158: Leon's shape on the roof above him is gone; the PS2 has none there. Measured: r100 4507 triangles
  up, 53 down (roofs), r206 1091 / 109.
- **Trail at 20 to 21 fps (report):** not reproduced. PSP, frame trace, build with all of the above: r100 from the start to its exit (228 m)
  30.0 fps, no slow frame; r101 from its door to the village (47 m) 29.9 fps, 6 slow frames of 969. The released build could not be
  measured: its run did not leave (old `title.txt` in the snapshot folder, my mistake), the PSP needed a power cycle.

Second part, the same day. Everything below is checked in PPSSPP (PSP-size memory) unless it says PSP:

- **z-fighting after the cave's kick prompt and at the last houses.** Not the 16-bit depth, as noted here before. The reduced far geometry
  moves a surface by up to 170 mm, so the wall came through the dirt that lies on it. The converter now measures the gap between the
  surfaces of a room and keeps every position whose gap is smaller than the reduction may move (`gemodel.py` `layers()`, `LAYERED`). All
  rooms were converted again. r106 on the PSP: clean.
- **st5 rooms had no mip levels:** one entry was missing in conv.py. Converted again.
- **Weapons with a stock or scope, Ashley's other costume, Assignment Ada and the Mercenaries froze at the load.** Their files run another
  file's code module, and the converter wrote no module header for them ("BSS SIZE OVER", the game waits forever). `ps2body.py`
  `SHARED_MODULE`. All weapon items load and draw; the extra modes start at 29.9 fps.
- **The Ashley section halted ("not a model").** The PS2 archive has other slots than the GameCube code: body, skirt, hands (pl_ashley.cpp).
- **Quick prompts lost presses (softlock in chapter 2).** The pad was read once per game frame (33 to 50 ms); a tap between two reads was
  lost. io.c now also reads the pad's latch.
- **Menus take the d-pad.** In the game the d-pad stays the right stick (`Key_type_tbl`, pad.cpp).
- **The door's fade turned green and a clear-coloured edge crept in.** The screen copy is 32-bit now, and only the visible band is copied
  (filter09.cpp, `EFB_COPY_PSM`). Not compared with the PS2 yet.
- **Far trees grey:** the baked colours were ignored when the model before had switched them off (mesh_draw.inl `run_baked`).
- **The first frame showed the PSP menu's memory:** cleared at the start (ge_init.inl).
- **Chapter results: a changing digit beside "Enemies Killed".** The PS2 screen has a fourth digit that the GameCube code never sets
  (option.cpp `kills()`, PS2 program 0x155640).
- **Nests that seemed to be missing:** the "one broken window marks every breakable object" fault of 12-22. Now both nests of r105 and the one of
  r225 break, drop their item and it can be picked up.
- **The camera while pushing furniture:** steady in r101 and r20e, not reproduced.
- **Doors.** Every door of every room was taken, more than 260, no failure. The ones the story keeps shut were opened a second time the
  way a player does it: [locked_doors.md](locked_doors.md).
- **Cutscenes and prompts:** see `docs/bugs.md` for what is still untested. On the PSP r332's series stopped once at the start of r332s20:
  the PSP was back in psplink 4 s after the last log line. The repeat played all three scenes and left cleanly. Cause unknown.
- **An audit document from outside** was checked against the code. Right and fixed: an uninitialised pointer in dvd.c, a division by zero in
  snd.c, the garbage in the first frame. The other claims were wrong, or solved already.
- **Test switches** (files in the game's folder, scene_test.cpp / compat.cpp). `scenetest.txt`: `press`, `fail`, `only` (scenes), `kill` (scenes
  that wait for the enemies' death), `doors`, `fight`, `push`, `break`. `keys.txt`: doors and key items the story's way, `@OFFSET` runs a story
  step first. `omake.txt`: "CHARACTER STAGE" starts an extra mode.

### 2026-12-23: the village drops frames: card reads, enemy logic, statistics

Measured on the PSP with the frame trace along fixed routes (docs/performance.md, "Where the village's slow frames come from"). Village centre,
12 Ganados: 26.1 fps with 29 % slow frames (three vertical blanks) before, 29.6 fps with 2 % after. Whole village, 2000 frames: 29.7 fps, 2 %.

- **Reads from the memory card.** Geometry and textures were read one by one when the camera first saw them, 4.4 ms each from a card
  (0.5 ms over USB, so no test run showed it): up to 17 in one frame, worst frame 87 ms. `port/glue/ge_store.c` (moved out of dvd.c) now
  reads a room's rows of ge.pak ahead in 64 KB blocks while the room loads, as long as 3 MB of the C heap stay free. Reads during play in the
  centre: 1180 before, 0 to 3 after; worst frame 47 ms. The heap's peak is 12.1 of 16 MB (r100). Full heap: the read-ahead is given up until the next room.
- **Statistics.** The renderer's counters and their log lines every 120 frames cost a slow frame each time. They run only when `input.txt` exists or
  with `stats.txt` (0 = off). Without them the log gets one short block every 1200 frames. A thread of its own writes the log.
- **File opens.** `files.idx` now holds every file's size (`path<TAB>size`), so asking for a length no longer opens the file (17 to 34 ms on a card).
  A file whose size differs from the index stops the game with a message. An index without sizes still works.
- **Enemy logic.** Keys of characters whose pose is thrown away are not decoded; Ganados look for the player in turns as intended; line checks against
  the collision world use `lineBlocked` (first hit is enough) instead of `hitCheck` with unused outputs; body checks walk a compact array.
- **Drawing.** Box tests on the VFPU in drawing order (box_view_test.inl), near-pass test stops at the first hit, bone matrices on the VFPU.

- **A file open per sound.** `SndCall` (snd.cpp) looked for the test switch `selog.txt` on every sound request, from the game's thread: 17 to 34 ms on a card, at
  times 20 to 90 ms over USB (frames of 60 to 120 ms with an idle CPU). It is in every release since v20261222-c96579e. The switch is read once now, and
  `glue_switch_open` lists the `*.txt` files next to the EBOOT once instead of trying to open over a hundred names that are not there.
  After it: 4000 frames of the village on the PSP, no frame over 45 ms.
- **A hang while loading** (found on the way, PPSSPP, r107 to r108): a vertical blank between the creation and the start of the disc thread
  suspended a thread that did not run yet; the kernel refuses that, and the disc thread then waited for ever at a high priority. `suspend_other`
  (thread.c) leaves such a thread pending and `entry` stops it before its first instruction. The read-ahead and log threads now run above the disc
  thread, which waits busily. With the race forced, the old code hangs in the first room and the new one runs through 16.

Checked: 27,700 poses and all line queries identical to the old code; 19 rooms in one PPSSPP run with the read-ahead on and off, same pictures except
for the animation's phase; release state (`stats.txt=0`) on the PSP and across 10 rooms in PPSSPP.

### 2026-12-23: the draw distance follows the time a frame needs

Stage 1 was cut at 18 m under fog (r100 at 30 m by an exception for that room). Now `draw_distance_follow` (render_options.inl) moves the distance
between 18 and 40 m: down by up to 4 % a frame when the frame needs over 31.5 ms, up by up to 0.5 % below 28.5 ms. The work of a frame is all of it except
the wait for the vertical blank (`frame_busy_us`, profiler.inl). The fog ends at that distance, so what moves is haze. Rooms without a sky end at their
walls; bosses and the binoculars are never cut. `worldoff.txt` "0 DISTANCE" sets a fixed distance for tests.

PSP, whole village, 2000 frames:

| | fps | slow frames | render setup | triangles |
|---|--:|--:|--:|--:|
| 18 m | 29.5 | 2.9 % | 9.9 ms | 17,100 |
| 35 m | 29.2 | 5.0 % | 11.4 ms | 22,900 |
| follows (mean 30 m) | 29.6 | 2.6 % | 11.0 ms | 20,300 |

r103 29.8 fps at 52 m in the mean (0.9 % slow), r107 29.9 (0.5 %). PPSSPP pictures of 12 rooms: r103's yard, r106's house and r108's fence are visible now.

### 2026-12-23: the island rooms (st5) have textures without mip levels (cause found, data not changed yet)

r514 ran at 11 to 19 fps with the GE busy for 40 to 110 ms. Not the lights (`genolight.txt`: no change), not where the textures are (all from VRAM: no
change). With every texture bound as 16x16 the wait falls from 70.8 ms to 0: the GE's texture cache misses on far surfaces.

`conv.tpl` (port/tools/conv.py, `cap = TEX_CAP if ... in ("em", "st1", "st2", "st3", "st4")`) leaves out `st5`. That test also decides which
textures become T4 with mip levels, so all 35 rooms of the island kept DXT1 without levels. r514 converted with `st5` in the list (one room, in a scratch
folder; the same conversion without it gives the shipped file byte for byte), same walk on the PSP:

| r514 | fps | slow frames | GE wait |
|---|--:|--:|--:|
| shipped data | 14.9 | 97.8 % | 50.4 ms |
| with `st5` | 28.8 | 8.6 % | 3.5 ms |

The pictures match; the grating on the floor is a little softer in the distance. The sidecar grows by 107 KB of 5 MB. Open: the change to conv.py and the conversion of st5.

### 2026-12-23: inventory and HUD noise after a while in one room (palette leak); black bars in the title and save screens

User reports after the 12-22 release: inventory, HUD, blood and dust drawn as coloured noise again. The C heap filled up again, by another
way than in GitHub issue 1. The palettes of 16-colour textures were kept in 64 sets of 4. With five textures of one set in view, one palette
was thrown out and read again every frame. Recorded draw lists still pointed to the old copy, so it stayed until the next room: about 80
bytes a frame (a play session on the PSP: 10.8 MB in r100, 11.8 MB in r101 with the inventory open, of 12.8 MB). Every one of those reads
also went to the memory stick.

- `t4_tex` (texture_binding.inl) has 128 sets of 8 and a better hash. A palette that was thrown out is kept in `t4_old` and used again when its
  texture comes back. Same spot in r101 (-9505, 3494) before: 123 palettes read in 120 frames, 231 held and rising. After, on the PSP: 0 and 0,
  heap constant at 7864 KB.
- A `.ge` index that could not be loaded (memory, read error) was given up until the next start of the game, and a read error counted as "this texture
  has no palette". `glue_ge_find` (dvd.c) now tries three times, then again every 250 ms (`glue_ge_try_again`, before `glue_ge_no_memory`).
  Tested in PPSSPP with a build in which every index load fails twice and every ninth read fails.
- Log lines to watch: `gx: palettes read in 120 frames N, thrown out but still held N`, `gx: draw caches (...) emptied`.
- PSP check: rooms 101, 103, 105, 106 in a row with the memory of a start from the PSP's menu, inventory opened in each: clean.

Title, its menus and the save / load screen had black bars above and below on the PSP: the pictures are made for the middle of a 4:3 screen.
`Title_task` and `cCard::MainLoop` now ask for the same enlargement as the gameplay (`glue_band_force`). Title and options checked on a PSP, load and save screens in PPSSPP.

### 2026-12-23: C heap 16 MB; the officers' scene at the ravine (report, not reproduced)

Report from a player, build unknown: the scene of the officers in the ravine (r100, movie `r100s30`) has no sound and the game crashes when it
ends. (`r100s40` is the scene on entering the room.) A room jump to that place on the PSP ran clean: sound, end of the scene, game goes
on. The heap held only 7.1 MB there; the house and truck scenes before it were not part of the test. A likely cause, not proven: a movie
takes about 1.6 MB of the C heap, and the palette leak (next entry) had filled it to 10.8 MB of 12.8 in r100 on 12-22. Wanted: the `log.txt`
of a crash.
`RE4_HEAP_KB` is 16384 now (user's decision). The game needs 49,914 KB to start; with the memory of a start from the PSP's menu 2.6 MB
stay free in r100.

### 2026-12-23: sky, fog strength, rivers and closed rooms as on the PS2

- **Fog on the sky.** The PS2 fogs the finished picture by depth. The sky writes no depth, so it gets the farthest step, and the block the
  GameCube calls `MirrorFog` holds a colour and strength of its own for that step (SLUS 0x223954, 0x216860). `glue_sky_fog` (light.cpp, gx_pixel_state.inl).
  With the port's 18 m limit the sky stays in solid fog, except in the look view.
- **Fog strength.** The alpha of the fog colour scales the fog (0x216808): 0x80 is full, r106 has 0x5F, r51e 0.
- **Rivers.** Blend mode 3 is opaque in the PS2's table (SLUS 0x3C1108). The GameCube's formula left the rivers of r10c and r100 invisible.
- **Rooms without a sky** end at their walls, so they have no draw limit of the port's until one frame there passes 33,000 triangles
  (`CLOSED_ROOM_TRIS`); then the limit stays for the visit.
- **Not-a-number values** from zero-length vectors and from `acosf` / `asinf` just above 1 spread through the collisions and killed Leon (r205).
  They give 0 or the limit now, as the PS2's FPU does (sdkmath.c, me_pose_math.cpp).
- The late warm filter over the whole picture is off; the warm tone baked into the textures stays.

### 2026-12-25: heat haze, water refraction, line width
- Heat haze (`port/glue/gx/haze.inl`, `EspHazeTrans` in esp_sub.cpp; `nohaze.txt` turns it off): the picture so far at half size, drawn back on the
  original's 4 x 4 grid with the original's shifts. Colours, order and grid match a PS2 frame (r20b, GS dump): the PS2 halves the effect's colour,
  so the slightly dark box over r20b's fountains is the original's look. Exercised: types 1, 2 and 4 (r20a, r20b, r303, r50d, explosions of core.das
  ids 0x71 and 0x72, 0x10). Not exercised: the additive one (r311). Types 5 and 6 stand still, no effect on the disc uses them.
- Water refraction (`refraction.inl`; `refraction.txt` "0" off, "2" the bent background alone): GameCube only, no PS2 frame reads the picture back for
  water. `TexRenderModSet(..., refractFlag == 0, ...)` means 0 = on. Waves mark two stencil bits, the background is drawn four times by mark, moved up or
  down, then the water over it with `Refract_ratio` as fixed opacity (its vertex colours have none). The copy has 128 rows, so a lookup below
  the screen repeats the last row. Compared with a GameCube picture: r221. Seen working: r333 (the sea at the jet-ski), without a GameCube picture.
  r219 refracts obj 0x27, not seen from the two arrival points. r208: the PS2 disc has only a leftover piece of the pool's water sheet, 75 m away, so the
  pool stays as on the PS2. r403's sheet is not on the PS2 disc. Skinned models are left out (em2d's invisible insects).
- **Flat water (r333's sea, ripple rooms in general; old fault).** Water shows a small picture with ripples that the game draws each frame (64 x 64,
  `render_targets.inl`). Three causes:
  1. Its memory came from the VRAM texture arena; in rooms with many textures that is full, then the water kept its plain texture. Each picture has a
     fixed place behind the shadow maps now (8 x 8 KB, the geometry area is 1488 KB instead of 1552, 895 used).
  2. Parts that need no clipping got the picture only after they were drawn (`nr_part_call` binds it between state and triangles).
  3. Distant scenery cells (`nr_draw_cells`) used their own textures; a model that shows a picture is drawn part by part.
- **Sewer grating with bright outlines (r221).** Same fault as the wire fence, with the water behind it: the grating was drawn first and its soft edges kept
  the dry ground. The PS2 draws the water first (GS dump: 755, grating 986); `nb_back` puts water with a ripple picture before all cut-outs.
- Opacity of ripple water on the PS2: blend mode 3 (r100, r10c, r333) is opaque; mode 0 (r20a, r20b, r213, r221) uses the picture's own alpha, which
  is full in r20a and r20b, about 0.36 in r213 and 0.28 in r221. The port's picture has no alpha: r221 gets the GameCube's 0.19 from the refraction and looks
  right, but with `refraction.txt` "0" its water is too solid. r213 shows no difference from its door.
- **On the PSP (2026-12-25, merged with the rigid model runs, all effects on, standing at one spot):** r221, r333 and r20b 29.9 fps, r101 and r212 29.8; r333 and r20b held
  it over 3600 frames. Cost with `gebusy.txt`, one run each: refraction in r333 about 1.3 ms GE, haze in r20b about 0.3 ms (480 pieces in 120 frames).
  `gebusy.txt` makes CPU and GE take turns, so its fps are too low, and a frame below 33.3 ms in all shows GE 0: no number for r221, r101, r212.
  r333's ripples are softer than on the PS2, the refraction lies over them.
- Two sessions on one PSP: `lockf` without `-k` deletes `build/locks/psp.lock` at its end and lets two runs in at once. Always `lockf -k`.
- Line width (`ge_imm_line_strip`): esp03 and esp09 set a width on the GameCube (sixths of a pixel, distance counted by the game); the PS2 and the GE have
  1 px. Lines of 9 sixths and more are quads now. Explosion sparks reach 23 sixths = 3 px. Pistol sparks are below that and unchanged.
- Self-shadows: none to bring back. Every shadow light (Id 4) on both discs has `SelfShadowLevel` 0 (295 PS2 files, 142 GameCube rooms), no code sets it.
  Not looked at: lights inside event files (.evd).
- Test ways: an effect's id is looked up in its file's list (core.das index 80 = id 0x70). A grenade by script: `ARM 1`, `R`, `R+A`.
  GameCube pictures of any room: Dolphin with a Gecko door jump from a save state.

### 2026-12-25: the shine and the light on held guns as on the GameCube (newer than the 2026-12-23 entry below)
- Formula (GameCube, trans.cpp specularSetup / ShaderSetup): highlight picture x the part's lit colour (stops at 1) x the shine's colour, added to the part,
  the whole x 1, 2 or 4. `specular_draw` now draws the shine under the same GE lights as the part itself, limit included, so it follows the part in every room.
  Slots 2 and 3 make the picture's coordinates; lights 3 and 4 of a part count at the highlight's middle (`specular_light`).
- Leather patches: one draw marks the low stencil bit from the bump picture (made in the conversion), two highlight draws use it.
  `port/tools/shine.tsv` (made once by `shinetable.py` from both discs) holds the numbers of 36 parts the PS2 models lost; builds need the PS2 disc only.
- Held gun: the PS2 rooms light Leon and the gun with one light, so its sides went dark and had no shine. No fixed ratio fits (r105, r106, r20f are as bright
  on both discs, r101, r11d are not). `port/tools/gunlight.py` made `port/glue/gunlight_table.h` once from both discs: the GameCube's room-wide lights,
  ambient and colour scale per room and light set (152 rooms, 184 sets, 31 KB source). `natLightWeapon` (trans_lit.cpp) gives them to the player's weapon alone;
  lamps and torches stay the game's. Copies among the extra chapters' rooms use the main room's set where the PS2's set is unchanged. Relit ones (r334 r503
  r512 r513 r514 r516 r51b r51e r51f r531..r534, single sets of others) and events: a side light at 0.3 of the strongest, the others at 0.75.
- Colour scale 4: the GE doubles once, so its limit is 2.0. 55 of the 75 sets with x 4 never get there: the table has them as x 2 with twice the light.
  The other 20 (21 rooms, among them r212, r217, r300, r308) draw the weapon a second time on top (mesh_draw.inl, about 450 triangles). r212's slide 111 -> 168.
- Normals are stored 126 / 64 long: that counts for the shine's picture only, the GameCube's hardware normalises them for lights (x 1.97 made r100 1.5 x too bright).
- Slide, GameCube / port (PPSSPP): r101 129 / 115 down, 131 / 104 up; r100 126 / 122 down, 101 / 94 up. No value was fitted to these.
- PPSSPP, shine off against on: r212, inventory, r101 only brighter pixels, r20d the same. r111 / r504 / r51b off 33 / 40 / 34, on 33 / 40 / 35, PS2 33 / 40 / 34.
- PSP, before the x 4 draw: aiming down and up in r101, 28.58 fps off, 28.60 on. The sky was brighter in the run with the shine (79 -> 116): not the shine's
  state but the adaptive draw distance (60 m without, 47 m with it), whose fog covers the village's sky. PPSSPP, shine off, `worldoff.txt` "0 DISTANCE": sky
  red 87 at the full distance, 107 at 77 m, 136 at 60 m, 149 at 47 m. So the village sky's brightness follows the GE's load; not changed here.
- PSP, final build, r101, `gebusy.txt=1` (CPU and GE in turns), draw distance fixed at 60 m, one run each. Normal view (pitch -8): GE 16.4 ms off, 19.8 on
  (+3.4), CPU 37.8 in both. Aiming down both are at the 30 fps cap, no cost readable. The PSP hung in another run after that: r212 (x 4) and the repeats are
  still to do (build/link/dev_spec4).
- Open: Ashley's belt against a GameCube picture (no save state with her).

### 2026-12-23: the shine (specular) is back; not yet run on a PSP
- `port/glue/gx/specular.inl`: parts with flag 0x13 are drawn a second time, added, with an equal depth test and one of the five
  highlight pictures of core.das, looked up by the normal (GE shade mapping, directions in lights 2 and 3). No reconversion:
  the PS2 files carry the GameCube's material bytes (Leon 13 of 13 parts, pistol 3 of 3, shotgun 3 of 3).
- GameCube (trans.cpp specularSetup): uv = 0.5 +- normal x decay, x lit colour x specular colour. PS2 (GS dump of
  2026-12-22 13:02, 9 of 9 materials fit): half that range, u mirrored
  (0.5 - normal x: left edge u 0.6, right edge 0.35 on 7 of 8 parts), x the specular colour alone, unlit.
- `specular.txt`: 0 off, 1 GameCube (default), 2 PS2, 3 test (bare highlights in white). stats.txt logs "specular: per frame".
- Bug found on the way: black hair fringes in the inventory, black floor in r212. The pass left GU_BLEND off, but model blend
  mode 0 IS alpha blending and stayed cached. It now sends mode 0 again.
- PPSSPP, off against on: r101 (aim, combat), r204, r212, r226, r20d (Ashley), inventory: only brighter pixels, none darker.
  r30a differs between two runs with the shine off as well, so that comparison says nothing.
- Against the GameCube (Dolphin, save state 4, r101 at -35222 0 10837, pistol raised, same pose in the port): a soft sheen on gun
  and gloves there too, no strong glint; the shine adds up to 21 of 255 on 90 pixels. Highlight places on the GameCube come from
  trans.cpp, not from a picture with and without the shine.
- Ashley's belt (333333, decay 50): from the front in r212 up to +51 of 255 beside the buckle; from behind in r20d at most +3.
- Open: the PSP. (1) Does the GE apply the texture offset in shade mode? If not, highlights sit wrong on parts with a decay
  other than 50. (2) CPU and GE ms, specular.txt 0 against 1.
- Limits: none on parts without normals (baked rooms), under orthographic projection or beyond the LOD distance; no bump (0x80);
  lights 3 and 4 do not light the shine. Ashley: the PS2 merged some GameCube parts away (feb2b2 decay 70, 60 + 78 triangles at
  x 580..598, y 1384..1440: by position not her belt), so those have no shine.

### 2026-12-23: the data build converts only what changed

`ps2build.sh` made a finished folder never again and a new one always completely; after an update people had to delete everything. Now each
converted file has a version (`OUT/.converted`), each other step too (`OUT/.done_STEP`), and `CHANGES` in `port/tools/dataver.py` lists which
files a change of a converter touches. A folder made by the release of 12-22, 21:08 counts as version 1. `gedup`, `cliptab` and `shadows` run again
when any file was converted. A stopped conversion goes on from the finished files. `dataver.py diff OLD NEW` compares two folders entry by
entry; `dataver.sum` is the checksum of the converters `CHANGES` is right for, and `release.sh` stops when it does not match.
Checked: a copy of the data taken as version 1 converted 458 of the 1,016 files (item models, r333) in 2.5 minutes, and all 2,372 files were then equal to a complete new conversion.
With nothing to do it takes a second.

`build.sh` could report "missing: ffmpeg with the libx264 encoder" although it is there (user report): `grep -q` stops at the first match, ffmpeg
then fails on the closed pipe and `pipefail` makes that the result. It depends on timing. The check reads the whole list now.

### 2026-12-22, night: every place that reads a number at the wrong size or half (audit)

Asked for after the ladders, done incompletely then; the key items (next entry) were missed. This time four independent searches:
all casts and raw offsets in the code by grep; every `// 0xNN` member comment (7,762) against the PSP compiler's `offsetof`; every table of
all 126 rooms and enemy files, GameCube disc against the converted PS2 data, field by field (892 files); the effect scripts the same way
(23,387 records); and the list of container entries the converter drops.

- **r333, the jet-ski's course was missing** (`PTH`, 1,000 points; the converter had no function for it and blanked it). The ride started,
  then Leon fell to y -100000: the game could not be finished. `conv.ENTRY["PTH"]` = `esp_path`. An existing disc needs
  `conv.py ps2 --only st3/r333.das --strip` and asset_index.py. em36 also has four PTH entries; no code reads them.
- **"Discard all the items outside the case?" could not be answered**: the game stood in the inventory for good. ss_pzzl.cpp read the
  message's state and answer at the GameCube's byte offsets in `cMes`; GCC puts the virtual table pointer first, so everything is 4 to 8
  bytes further. It uses `GetMesStatus` / `GetSelectMessage` now. Raw offsets into the other classes with virtual functions: none left.
- **Lights hung on the wrong object** (`cLight::parent`): object and part number were swapped. 53 lights in 16 rooms have
  different numbers there, e.g. the lamps of r303, r31b, r227, r301, and all that scripts attach to a model. Logged: they find their object.
- em39 (Krauser), the choice of the next position, compared the wrong two bytes. Not reached in a test.
- Harmless: `debugMode` low byte (ss_pzzl), movie frame number (sofdec, never read).
- Agree or never read: all other room tables, the empty FSE blocks of 18 rooms, core.dat's two SAT entries (big-endian on the PS2 disc too,
  no code reads them). Some SMX light masks are byte-reversed on the PS2 disc itself against the GameCube's: kept as the PS2 has them.
  Not compared: values inside EFF / MDT / FCV that differ between the versions, sound tables.
- PSP: r333 rides at 29.92 fps, the inventory question closes, both runs left cleanly.

### 2026-12-22, night: key items do nothing at their door (user report)

r104, Hexagonal Emblem: "Use" had no effect. An item-use area (type 0x11) names the item that becomes usable while the player stands in
it. The PS2 stores the number as a 32-bit value; `SCE_AT_DATA_USE` read its low half at the GameCube's big-endian place (offset 2), which is
always 0 here, so `cItemMgr::use` refused every key item. The struct now has `use_id` first. All 49 such areas of the disc (r101 to r51c)
store the number the same way. No new conversion needed.

### 2026-12-22, night: windows that do not break, items that cannot be examined (user report)

- **Windows.** `ETS_DATA::type` is the low byte of the u16 slot number. An old literal patch in prep.py put it at the little-endian place,
  the later general rule for byte views (`BYTE_VIEW`) swapped it again: every window, crate, barrel, door, torch and rack of a room
  had slot 0 and so one common "broken" word in the room's save data. After the first break, `ChkStatus() & 1` was set for all: Ganados take
  the climb instead of the smash, `ExeWindowEvent` skips `SetBreakAll`, and on the next visit everything is broken. The literal patch is
  removed. No other byte view is swapped twice (checked in build/tree). r101: slots 0, 8, 10, 19, 34. In an old save the room's slot 0
  stays broken, the other objects are whole again.
- **Examine.** The game reads `SS/item/idmNNN.bin` / `capNN.bin`, and `SS/cmn/itmNN.bin` for the zoom when an item is picked up. The
  PS2 disc has all 228, ps2body.Ps2Disc mapped only their textures, and a failed read closes the examine screen at once. They go through
  `bin_be` and `conv.lone_model` now, stripped: the largest model with its texture takes 157 KB of the game's 256 KB buffer (unstripped
  338 KB). The disc grows by 28 MB. An existing disc needs only: `conv.py ps2 --only 'ss/item/*,ss/cmn/itm*' --strip`, gedup.py,
  asset_index.py.
- PSP (disc with the new files): both windows smash, the pistol turns on the examine screen at 29.9 fps, both runs left cleanly.

### 2026-12-22, night: the frame's clear let the GE run into unwritten commands, Leon's elbows, shadows on, falling leaves

- **PSP hang (GE never finishes; picture stands, sound goes on).** Seen in r100 right after a jump from r101 (frame 360).
  The GE stood in vertex data, called from inside the vertices of the frame's clear. libgu's `sceGuClear` takes its
  memory from libgu's own `sceGuGetMemory`, which moves the list's stall address at once, also while the port holds the
  kicks. The list words were still in the CPU's cache, so the GE read what the previous frame had left there: mostly
  the same words, until the scene changed. `list_mem` had replaced the call in the port's code only. Now `ge_clear`
  (renderer_state.inl) writes the same strips without the early release; `sceGuClear` and `sceGuGetMemory` are no longer
  linked. PPSSPP: 6 of 6 pictures byte-identical. PSP: three r100 runs and room jumps r101/r100/r103 without a GE timeout. Other unexplained GE hangs may have had this
  cause.
- **Spikes at Leon's elbows (PSP only).** Bone matrices called from eDRAM are loaded while the GE still skins the draw before
  them. NOPs between a draw and the next matrices: 0 = spike, 4, 8 and 16 = clean (8 of 8 pictures each for 8 and 16). NOPs after the
  matrices do not help. From main RAM the slower read hides it. `BONE_GAP` 16 in skin_packets.h; draws outside the
  packets read their bones from RAM. Bones in eDRAM: village 34.0 ms against 34.7 ms from RAM.
- **Character shadows are on by default** (`charshadow.txt` "0": off). PSP: village 34.6 against 33.9 ms, tower r227 39.5
  against 38.7 ms.
- **Falling leaves** (gx/leaves.inl; `leaves.txt` "0" off, "2" every room). The GameCube version has them, the PS2 data
  has no emitter for them, so shape, colour and motion are the port's own. The ME moves 96 leaves in a box ahead of the
  camera and writes their triangles (`ME_JOB_LEAVES`, two buffers); the CPU submits the job and makes one draw call. Rooms: r100
  and r103. PPSSPP: drawn, in front of and behind scenery. PSP (r100, 24,122 triangles): drawn, 34.3 ms with and 34.2 ms without.
- **Shorter PSP runs.** Scripted runs skip the opening radio call in r101; `AT=330 END=720` of `spot.sh` takes about 40 s
  instead of 100. END must be a multiple of 120.
- `usbhostfs_pc` on the Mac crashes in libusb (`darwin_reenumerate_device`) now and then: "PSP does not answer" can
  mean that. Run it in a loop.

### 2026-12-22, night: garbled inventory and HUD, missing Ganado bodies (GitHub issue 1, PSP-3000 and Go)

Both logs from the issue: the C heap was full (12.5 of 12.8 MB), first line `dvd: GE sidecar read failed (17408 bytes, out of memory)`.
A start from the menu left under 1 MB of partition memory, so three 1 MB ARAM pages went into the C heap (`aram_get`), next to the draw
caches, whose budget (`DL_CACHE_BUDGET`, 11 MB) counts on the whole heap. Then:
- T8 / T4 textures have their palette in the sidecar. Without memory for it `tex_bind_native` drew the block as DXT1: noise (inventory
  background, health dial, Leon's hair colour). `t4_find` also remembered the miss, so it stayed until the next room.
- Models without memory for their sidecar entry were marked bad: Ganados with only hands, no gun in the hand.

Fix: `glue_ge_find` tells "no memory" from "no entry" (`glue_ge_no_memory`). Such a miss is not remembered and the texture is not drawn.
`glue_gx_out_of_memory` asks for the draw caches to be emptied after the frame, the way a room change does (log line
`gx: C heap full, draw caches (N KB) emptied`). The request stays pending, the pause between two flushes grows from 1 s to 1 min. A first
version dropped requests within 2 s of a flush: on the PSP the case, the gun and Leon's hair were missing in the menu. The memory cut below removes the usual trigger.

Reproduce: `RE4_HEAP_KB` 7296 in heap_kb.h, `450 ROOM 101 -6416 0 -12026 0.68`, `900 Y 4`. PPSSPP without the fix: the same picture as in the
issue; with it: clean.

### 2026-12-22, night: invisible ground in r100 (user report, x 68781 z 3462)

Full C heap again. The players' logs have rigid scenery models with `nrbad ... why -1` (np 48, 22, 17): the draw list's own `memalign`
in mesh_build.inl failed. The model was marked bad and nothing asked for the cache flush (only a failed sidecar read did), so it stayed
invisible until the next room. Every failed allocation while a model is built now calls `glue_gx_out_of_memory`: mesh_build.inl,
mesh_cache.inl, model_geometry.inl, model_renderer.inl.

Reproduce: let that `memalign` fail 60 times in r100 for rigid models with np >= 4; `450 ROOM 100 68781 -1685 3462 1.45`, `620 START 4`
(skips the movie), `860 TP` to the same place. PPSSPP: 12,023 triangles without the calls, 19,194 with them. PSP-2000 with them:
19,194 too, 29.9 fps (run ground).

### 2026-12-22, night: "dammy" on the save screen (GitHub issue 1)

The same full C heap. `CARDCreateAsync` (card.c) could not allocate the new save file (64 KB) and returned an I/O error. The game then
shows its message "save failed", which on the PS2 disc is the placeholder "dammy" (etc/memcard.das; the PS2 has other error
screens). The screen looks frozen (START changes nothing visible) and nothing was saved. Fix: `file_alloc` takes a partition block when the C heap is full, for new
files and for loading save.bin.

Reproduce: make `calloc` in `file_alloc` fail; `830 SAVE`, `960 A 4`, `1010 UP 4`, `1040 A 4`. PPSSPP without the fallback: the issue's
picture; with it: "Save Successful", and the file loads after a restart. PSP-2000: saved the same way (run savefix). Open: a real write error (card full) still shows "dammy".

### 2026-12-22, late: eDRAM layout, one-frame artifacts and freezes on the PSP, typewriter

**eDRAM layout (4 MB).** Effect targets 344 -> 160 KB, textures 1,072 -> 960 KB (the 2D ring 448 -> 256), geometry 1,320 -> 1,616 KB. The
contrast filter's half-size copies use the depth buffer's memory. Ground, clipped walls and occluder walls are in the eDRAM too
(`vram_vertices`). PSP village: 36.4 -> 34.6 ms a frame (run wh0).

**One-frame artifacts and freezes at a room's first scene (PSP only).** With the frame rate display on, GXCopyDisp opens a short list of its
own while the GE still draws the frame's main list: 119 of 120 frames. `frame_begin` then moved geometry, patched draw lists and, after a
room change, freed all draw lists under the drawing GE. Garbage for a frame, or the GE ran freed memory and the PSP froze (3 of 6
runs; 7 of 7 clean after the fix, village 34.4 ms a frame, run wm0). Geometry now only moves with the GE idle, and the list flush waits for the GE. PPSSPP's GE is always done, it never showed there.
The log line `lists begun with the GE busy` counts the case.

**GE block transfers for geometry: removed.** At the list's start they hung the GE (run wi1): it runs past the stall address after a
transfer, as already seen on 2026-12-21. `sceGuTexSync` does not hold back the commands that follow (`port/devtest/gelist`).

**Media Engine memory to eDRAM** (`port/devtest/medma`, PSP-2000): the DMACplus channel moves 65,520 bytes in 138 us, 0 wrong words, to
the lower and the upper 2 MB. The CPU reading 1 MB meanwhile takes 4.05 ms instead of 3.55 (to main memory: 6.08). A store by the ME
into the eDRAM does not arrive. Next use: the bone palettes, 100-210 KB of GE reads a village frame.

**Save screen.** `CardID::save` read the curve's key count as its big-endian low byte (always 0): the entry was not typed, no typing sounds.

### 2026-12-22, night: memory (start from the PSP's menu), etc/core.das overran its buffer, geometry in eDRAM

**Not enough memory from the menu.** A start from the PSP's menu leaves 51,857 KB; after a psplink reset it is 55,953 KB, which hid
the problem in every device run. The game asked for 53,940 KB. It now asks for 46,305 KB:

| Cut | KB | How |
|---|---|---|
| room read buffer | 6,016 | the room file is read straight into its own allocation (`read.cpp` readRoomInPlace) |
| memory card buffer | 896 | held one 82 KB file in 1 MB |
| exception tables | 437 | `-fno-asynchronous-unwind-tables -fno-exceptions` |
| `etc/core.das` buffer | 256 | 2,304 KB, see below |

**`etc/core.das` was larger than its buffer.** 3,830 KB in 2,560 KB: the game logs `CORE_DATA IS TOO LARGE` and goes on, so the end of
the file was overwritten by the memory card file, the command lists and each room. Now `glue_fatal`. A build from this day on
needs newly converted data; with older data it stops with that message.

**Palettes instead of 32-bit texels.** The converter wrote the PS2's soft-alpha textures (4 or 8 bit with a palette) as RGBA8.
`ps2swap.pal_block` keeps up to 256 colours as CLUT + swizzled T8 / T4 (TPL formats 7 and 10, `tex_bind_palette`). Every texture
of core, r100, r101, r103, r205, r208 and r31c decodes to the same pixels as before. Not for `em/` (conv.tpl halves those).

**`conv.py --strip` is on in ps2build.sh.** Together with the palettes: core.das 4,047 -> 2,411 KB, r101 5,580 -> 2,912, r31c 6,228 -> 3,503,
r103 3,916 -> 2,015, r208 3,899 -> 1,833, r100 4,756 -> 2,132, r205 4,293 -> 1,798 (bytes / 1000). Game heap peak in the village 11,898 -> 9,829 KB.

PSP, village with enemies, only the memory of a menu start (`HOLD=1 spot.sh`, `port/devtest/holdmem`): runs, 3,456 KB free. Not
done: a full conversion with these settings, the heap peak of every room, then smaller heaps (game heap 15.2 MB, C heap 12.8 MB).

**Geometry in eDRAM** (`gx/geometry_residency.inl`): what was drawn lately is copied to the upper 2 MB, at most 16 KB a frame while the
GE is idle. Vertices per village frame on the PSP: 686-794 KB from eDRAM, 325-414 KB still over the shared bus. PSP: RENDER SETUP 17.1 -> 15.3 ms, 25.9 -> 27.3 fps
(with the fogged cells left out, below).

**The PSP froze between test runs.** `spot.sh` reset psplink while the game and the Media Engine were still running. The script
command `QUIT` (io.c) now lets the game leave by itself first; five runs in a row ended cleanly.

### 2026-12-22, evening: character shape shadows, movies that are needed, r11f

**Character shadows** (`gx/character_shadows.inl`, `shadow.cpp` CharacterShadowTrans; `charshadow.txt` "1 N", off by default until the
PSP numbers of the last version are in). No room is named in the code.
- Light: the room's own Id 4 light. The PS2 data keeps the GameCube's shadow lights in 145 of 165 rooms (142 as kind 5, "foot blob";
  r120 r229 r531 only other kinds). None: r10b r10e r215 r224 r22b r313 r314 r322 r323 r324 r328 r330 r333 r515 r51a r51d r51f r532-r534.
  Corrects older notes that say the PS2 has no shadow light.
- Strength: 0.72 x Col.r. Measured on r100c00.sfd: the blinds keep 35 % of their brightness in the shadow.
- r100 blinds scene: the shape falls on the blinds as on the PS2, but only with a test light (`shadowlight.txt` "-86000 2700 -36500"). The
  room's own light points down at the floor. The GameCube's light for the scene is not on the PS2 disc.
- First design (one map per character, scenery chosen and clipped again for each): PSP village fight, frames 960-1440: 26.0 / 25.2 fps off
  (two runs), 21.4 to 22.7 on. Tower r227 fight (frames 1200-1320) 22.7 to 19.2 fps.
- Now: one map for all characters under the same light. While the scenery is drawn, the GE commands of the parts inside the volume are
  noted; after each run of models they run again with the map as texture. Nothing is chosen, culled or clipped twice, and the depth is
  the same. Village: 12 model setups a frame instead of 45. PSP, tower fight: 20.9 fps against 19.8 (first design) and 22.7 (off);
  render setup +0.8 ms (was +3.1). One run each, and the fights differ. That run still used the full character meshes.
- Shadow meshes (`port/tools/shadowmesh.py`, a step of ps2build.sh, 17 s, 4.6 MB): one mesh per character model, its parts welded and
  simplified (Leon about 4000 to 700 triangles, a villager 1200 to 370). Large models keep 80 % of their outline. Bone blends at joints
  take a neighbour's matrix, but only within 90 mm of the border: merging by area had cut off the forearms.
- Soft edges: the map is averaged to half its size (four blended copies). The whole soft map must be filled, because scenery beside the
  map reads it too: leftovers in VRAM made black floor pieces in r208.
- Later the same day, less work again: a box test before the exact one; each character has its own volume, so scenery between two characters
  is not drawn again (village 13.7 to 10.8 models a frame); the shading is limited to the part of the screen the volumes cover;
  characters whose volume is off the screen are not cast; models too small for a shadow mesh (eyes, fingers) cast nothing.
  Pictures: r100 identical, r101 at most 60 pixels different.
- In the village the shape is fainter than the round blob it replaces and hard to read as a person. The map itself is right (drawn on the
  screen as a test: whole bodies, small meshes the same as the full models). The room's light stands about 57 degrees high and behind the
  camera there, so the shadow is short and lies behind the legs. Strength still to be decided.
- Checked in PPSSPP: r100, r101, r208, r227, r305, no errors. **Not on the PSP yet:** shadow meshes and soft edges.
- Not done: weapons and helmets cast nothing; characters behind walls still cost; characters under different lights, or more than 9 m
  apart, keep the foot blob.
- psplink: after a reset the old game's memory is in use for a moment, and the boot stub says "memory too small". spot.sh waits 4 s now.

**Fog**: the same solid fog for everything (r101, 2026-12-22, PPSSPP only)
- Characters and objects past the solid fog were still drawn: the test in trans.cpp runs while the fog is off (GXSetFog 0 after the scene)
  and got "no fog". glue_fog_solid now returns the last scene's value, and the test also runs in rooms without occlusion.
- Effects that test depth but do not write it (pictures on house walls, smoke, fire) used the game's weak fog and floated in front of fogged
  houses. Now every depth-tested draw has the fog that ends at the draw distance (apply_state_slow, ge_imm).

- Scenery cells (cliptab.py) past the solid fog are left out: large parts that start near the camera and reach into the fog were drawn whole.
  Clipped parts: one more plane in nr_cell_class. Other large parts: nr_occl_cells, when a quarter or more of the part is fogged (cells are
  triangle lists, the whole part is mostly strips). r101 frame 1284: 23,706 to 21,011 triangles; r103: 13,878 to 12,662. Pictures the same.
  Not on the PSP yet. Far detail levels have no cells: an estimated 3,800 more fogged triangles in that r101 frame.
- Why it should count twice on the PSP: the GE's reads from main RAM make the CPU's cache misses 2 to 3 times as dear (docs/performance.md, r208).

**Movies**: only what the game starts is converted. r221s00, r332s30, r332s40, r332s41 are never started (no name in the code) and are left
out; the six "...c" movies (rest of a scene after a skip) are in. r100c00, r213c00, r21dc00, r226c00, r228c10 and r229_ev2 run in the engine.
The PS2's event files hold camera, subtitles and end only, no character animation, so the other scenes stay movies.

**r11f**: a hit button skipped to the engine's empty scene because `EvtMovieOpenRest` was missing; now r11fs00c plays. PSP: both paths pass.
The decoder stall below came only from psplink's scrshot during a movie. Never take one while a movie plays.

**Boss arenas**, PSP: r119, r11e, r109, r224 all 29.9 fps (23743 / 11160 / 5285 / 16874 triangles).

### 2026-12-22: lake water, movie quality, cost of the near pass, the movie decoder hangs in r11f

- Water (effect id 08): one sheet with a repeating texture, cut to the screen (`ge_imm_sheet`), instead of up to 730 quads a layer.
  The GE dropped the quads that reach far off screen, so only the lake bed was visible. PSP: 29.5 to 29.9 fps at the lake.
- Near pass (walls between 0.1 and 0.4 m), r102 well on the PSP, on / off twice each (nearoff.txt): +0.24 ms CPU, +0.21 ms GE. The
  commit message of c96579e says 4 m; 0.4 m is right.
- Movies: crf 16 with weaker deblocking in avconv.py. r100s03 2.9 -> 10.1 MB, r120s99 4.4 -> 11.2 MB, r333s20 13.4 -> 33.6 MB. Not run
  on the PSP: decoder load and memory stick rate are open.
- r11f (`ROOM 11f 39000 -8000 -46500 3.14` starts the scene): on the PSP the decoder stopped in `sceMpegAvcDecode` at picture 257
  (mov.c step 3). PPSSPP plays it to the end. That run took psplink screenshots during the movie. Three runs without
  screenshots passed picture 1198 without a stall (the logs end before the movie does). The movrun.sh runs of the opening also took
  screenshots, so psplink's scrshot may cause the stall: not proven. Next: the same scene with and without scrshot, to its end.

### 2026-12-22: characters, effects, fog and near walls against the PS2; bosses; movie safeguard

Data must be converted again for Leon's textures, the window effect and the missing models.

- Leon too bright: lamps with mask 0xFF belong to one kind of scenery (kind 5) on the PS2; the GameCube code gives them to everybody.
  light.cpp skips them for characters (9 rooms: r100 r101 r105 r20e r400 r500 r504 r506 r530).
- Character light is texture x factor x (ambient / 2 + lamps) / 128 without a cap (read from the PS2 while it ran). This replaces the
  strength cap and the unscaled ambient of 2026-12-20/21. In r208 the enemies' lamps and brightness match the PS2.
- Leon's textures were halved by the DXT1 path of the converter; full size now (conv.py, ps2body.py). Enemies are still halved.
- Effect sprites use the PS2's colour rule (0x1eef60, esp_sub.cpp EspGeColor). Flames (flag 0x8000) get a gain of 1.5 because the
  glow filter behind them (esp46, a screen copy) is off.
- The house window was not drawn: the PS2 starts effect set 9 for window type 0 (emwindow.cpp).
- Dog, bear traps and the medallion's popup are back (missing models and records in the conversion).
- Fog: solid at the draw distance and fitted to the PS2 curve between 0.4 m and there, so nothing is cut off in plain view.
- Holes in walls close to the camera (the well in r102): the world's near plane is 0.4 m (16-bit depth). Scenery that reaches the zone between
  0.1 m and 0.4 m is drawn a second time with a nearer projection, as the characters already were (`nr_near_reach`).
- Bosses: while one is alive the draw limit and its fog wall go away (game.cpp `bossAliveUpdate`, render_options.inl `boss_limit`,
  3 % a frame in both directions); the haze is fitted up to 250 m, compared with the PS2 at the lake.
- Movies: once in five runs the firmware's decoder stopped at a picture without an error. After 3 s the movie is given up and the
  game goes on (mov.c).
- PSP, before and after: bonfire 27.26 -> 27.30 fps, village house 27.28 -> 27.14, r109 29.90 both. Bosses with the 18 m limit and
  with a first rule of 40 m: r119 29.90 both, lake 29.84 -> 29.80, r11e 29.90 both. The final rule without a limit was not run
  on the PSP yet.
- The PS2 executable holds a table of 4,890 function names (at 0x38a4f0, 12 bytes: name, address, hash). The lake's water on the PS2 is
  six id 08 effect sprites; the simulated grid of Espgen42 is not drawn there (Espgen42_Trans is empty). Tile seams: open.
- Sharpness starts at 5 of 10 when there is no sharp.txt.

### 2026-12-22: Linux conversion read wrong data ("unpack_from requires a buffer of at least ...", "not a container body at 0x400")

Cause: since 8ea3b92 conv.py converts in a process pool. Python 3.13 on Linux forks the workers, so they inherit the
parent's open BIO4DAT.AFS and share its file position; seek + read of one worker moved the others. macOS starts workers
fresh, so it never showed there. Reproduced on the Mac with the fork start method, 8 workers, 235 files: 79 wrong or
missing. Fix: `os.pread` in ps2swap.Afs.get and ps2iso.Afs.read; 0 differences to the normal macOS run. These errors also
did not stop the build; now every file that is not written fails it, except st5/r531.das (never converted). ps2build.sh
prints its dates with LC_ALL=C: the progress bar did not recognise year-first locales and reported "The build stopped".
Not run on a real Linux machine. Data made on Linux with 8ea3b92 must be converted again (delete build/disc_act).

### 2026-12-22: look view (binoculars): whole valley, far scenery in GE lists

- The stage-1 fog cut (18 m) hid everything the "look" view is for. While STA_BINOCULAR is set (`re4_look_view`, trans.cpp) the cut
  is 130 m and the game's own fog is used. 130 m because r101's sky dome is a scenery model of 13 pieces up to 113 m away: at
  90 m half of it was cut (hard edge in the sky), with no cut at all the sky was dark.
- The right-stick prompt of that view cycled through the languages: its texture frame is the language (`tex_flag |= 2; texNo = 0`
  in cam_extra.cpp and three places of cockpit.cpp).
- Cost: CPU, not GE (GE wait 0.2 ms). PC samples: 36 % of 41 ms in scenery drawing, spread over per-model and per-part work.
  Fewer triangles in the far lists would not help: the lists are built once and only called.
- Far path (mesh_draw.inl `nr_far_level`, `nr_draw_far`): a static model with baked colours that is wholly past the detail
  distance and inside the guard band is one matrix and one call of a list of all its parts.
- Cell groups (mesh_build.inl `nr_group_parts`, `nr_draw_group`): parts of a model are ordered by 24 m cell, solid parts before
  alpha-tested ones; a far cell is one box test and one call. Meshes with a DXT part carry the DXT -> CLUT reset
  (`ge_clut_reset`) as a call of its own before every state list; without them the 12 biggest models (374 of 634 parts a frame)
  stayed outside the path. `nofar.txt` = old way; PPSSPP picture: 83 pixels differ by more than 8 of 255.
- PSP, same build, look view: 42.1 ms CPU / 23.6 fps with nofar.txt, 39.1 / 25.4 without it. Not 30 fps yet. With `nostatic.txt` 1
  (scenery loop without drawing) it is 33.2 ms.
- The triangle budget (48,000) shrank the detail distance to a tenth when this view passed it by 181 triangles. 60,000 there.

### 2026-12-22: fire and smoke, fog distance (PSP)

- Village fight facing the bonfire, 18 m cut: 41.5 ms CPU with effects, 41.6 without (`fxoff.txt` 80), 40.2 facing away. Fire and smoke
  are not what costs there; enemy logic, characters and scenery are. In the look view effects are about 5 ms.
- A quarter of the effects' drawing time was one memcpy: frames of animated sheets copied into the eDRAM ring and never used again
  (3 a frame, 35 KB). `vram_imm_warm`: a texture is copied in its 4th frame of use, one copy a frame at most; until then the GE reads
  it from RAM. PSP: look view 25.58 -> 26.70 fps (38.78 -> 37.14 ms CPU), bonfire 24.42 -> 24.90 fps (43.40 -> 42.54 ms).
- Fog cut, same village view: 18 m 42.0 ms, 30 m 43.1, 40 m 44.1. Left at 18 m.
- Data: build/disc_r2 is a full reconvert now (1,922 files); the set before it is build/disc_r2_before_full.

### 2026-12-22: item pickup screen squashed, screen info entry

- The pickup screen kept the game's letterbox mapping after its bars: main.cpp calls `glue_band_force` each frame the bars are up
  outside menus. It fills the screen in the right proportions (PPSSPP). The same call fixes the fade after a codec call.
- Options, Screen Adjust: SCREEN INFO ON / OFF switches the numbers on the screen (kept as noosd.txt). It is the PS2 layout's
  WIDESCREEN row; the label is cut from the game's own letters (ps2body.py `option_label`). Needs ss/eng/option.dat converted
  again; older data shows WIDESCREEN there.

### 2026-12-22: converter: thin parts, codec colours, headset

- The far lists and the 25 % reduction of enemies removed thin parts first: pitchfork handles lost 27 % of their triangles, chains
  51 %, gun tubes 66 %. gemodel.py `_keep_thin` keeps pieces thin against their length (THIN_NEAR 0.9, THIN_FAR 0.8; decim.c
  `pieces`). Enemy triangles +13 %.
- Banding behind the codec portraits: DXT1 of a smooth glow. ss_term.dat and core.dat glow textures stay 256 colours (T8, sidecar;
  `KEEP_T8`). Other 256-colour menu pictures are still DXT1.
- Codec video lines: the noise texture is drawn over the portraits through the PS2's mask (`glue_copy_mask`). PSP checked.
- White rim at Hunnigan's headset: ps2body.py `headset_cut`.

### 2026-12-22: rock event, grenades, record layouts

- The boulder event failed at once: RTP_POINT is larger on the PS2, so every route point after the first was wrong (route_ck.h,
  conv.py `rtp`). The other records were compared too: SMX entries read their rotate flag from the wrong place (obj02.cpp), scene
  records of type 21 (Separate Ways) have no handler and are skipped (sce_at.cpp). ESE / DSE / STB entries
  (ambient sound emitters, door sounds, reverb tables) are still dropped by ps2body.py: see bugs.md.
- Flash grenade: esp45.cpp reads 12-entry tables past their end and GCC dropped the loop's exit test. Index % 12 now, and the
  game code is built with
  `-fno-aggressive-loop-optimizations`. Item ids 0x0E, 1, 2 and 8 thrown in PPSSPP without a crash; not on the PSP.
- Test scripts: `ARM` gives and equips a weapon (io.c, compat.cpp).
- With 2 MB of eDRAM (PSP-1000, PPSSPP) the texture arena's size wrapped below zero and textures overwrote each other; textures
  stay in RAM there now (ge_init.inl). Occlusion culling: character boxes are only tested when the scenery pass costs less than
  3 ms (occl.c `scenery_tests_update`); outdoors the culling still costs about 0.8 ms when nothing is hidden.

### 2026-12-22: codec Leon like a vampire: faces as T4 with mip levels

Black eyes, nostrils and lips in the codec portraits (big boss). The 256 x 256 face is drawn ~60 pixels wide; files under ss/ got
no T4 and no mip levels, so the PSP skipped texels (thin dark lines stay black), and DXT1 turned the darkest colours greenish
(red / green 1.18 -> 1.08). The same shrink simulated on the Mac shows it; with averaging the face is soft. Now conv.tpl gives
the ss/cmn/ss_oc* files the PS2's own 16 colours as T4 with t4_mips (textures without a PS2 palette stay as they were). All 82
textures of 256 x 256 and up hold the exact PS2 texels; +117 KB over all 24 files. Put into build/disc_r2 (sidecar data appended
to ge.pak; old files in build/disc_r2_bak_codec). Not judged on the PSP yet. The skin itself is pale on the PS2 disc too.

### 2026-12-22: warmer baked room colours

GameCube version looks warm, the port grey (big boss). The model lights are warmed (lwarm 276 256 226), the PS2 baked room
colours were not; the PS2's near-neutral base light (AmbientScr / 2) also cancels part of their warmth (red / blue r202
1.08 -> 0.95, r214 1.31 -> 1.00). ps2swap.py `PS2_BAKE_WARM="R G B"` (x / 256, default 276 256 226 for every room, so build.sh too; 256 256 256 = off) scales the baked
colours in the conversion. r101 and r202 converted with 276 256 226 and put into build/disc_r2 (their sidecar data appended to
ge.pak); old files and the undo steps in build/disc_r2_bak_warm. With 256 256 256 both rooms convert
byte-identical to the old ones. PSP, big boss: closer to the GameCube. The other rooms in disc_r2 and the memory card still have
the old colours until they are converted again.

### 2026-12-22: data conversion 12.4 min, progress bar
- Full ps2build.sh run on the 8-core Mac: 12.4 min (conv 5.9, bgm 1.6, movies 4.6, cliptab 0.3). All 1,922 output files are
  byte-identical to the scripts of ac84aa7.
- Profile first: the simplifier's nearest-sample search (decim.c) was the largest part, then `_split`. The search now looks
  in the point's own grid cell first, skips cells out of reach and keeps a cell's points together; `near_ok` tries the last
  hit first. A triangle without area still counts as "near" everywhere, as in the Python version.
- In C: `_split`, `fnv`. In numpy: `t4_mips`, `_cmpr_encode`, `_resize_rgba` (whole ratios), quant.py's nearest colour.
  `gs_unswizzle` keeps its texel order per texture size. cliptab.py uses every core; pvs + occl r101 run beside conv.
- buildbar.py: build.sh shows the current step's progress; time left comes from that step's own speed. Text: build/data.log.

### 2026-12-22: mesh simplifier in C (decim.c)

- Profile of one room (r101, 520 s single process): 87 % in gemodel._decimate (edge collapses, near_ok, faces_ok), plus
  24 s in the far-list gate _surf_err (scipy cKDTree).
- `port/tools/decim.c` (built on first use into build/bin/libdecim, `-ffp-contract=off`, ctypes): the collapse loop for
  tol=None / not loose / not sym (the _far and near paths), and the gate as a threshold check (grid search). Integer parts
  exact as Python's ints (int128), Python int/int division correctly rounded. `RE4_DECIM_PY=1` = the old Python path.
- Checks: r102 477 of 477 calls identical to Python; r101 output folder byte-identical. r101 520 s -> 54 s.
- Full player flow (release zip, venv, build.sh with the ISO, 10 cores): 19.6 min (conv 11.8 min), was 69 min; package
  1920 files, 2.1 GB.

### 2026-12-21 (night): CI release, player README, docs check

- `.github/workflows/build.yml`: every push to main builds in the `pspdev/pspdev` image (build.py, link.py, edram4 + mefw prx),
  runs `release.sh` and publishes the zip as GitHub release `vYYYYMMDD-<sha>`. A fresh clone built the same way locally (35 s).
- README: the player part is now five numbered steps (tools, download, convert, copy, play) with a Python venv for numpy/scipy;
  the developer part sits under "For developers", which `release.sh` strips from the zip's README.
- Docs check: me.md opening said MIST was the default (it is the worker; `mist.txt` = MIST). ps2_assets.md: the staged r100
  importer and placement matcher were removed with the GC disc; marked superseded. Historical docs got a pointer to the
  gx.c rename map. bugs.md: today's open bugs and the PSP-checked fixes.

### 2026-12-21 (night): faster conversion (conv.py -j work queue)

ps2build.sh 2026-12-17: conv 63 of 69 min; the other steps are short or already parallel (bgm, movies, lod_export pools; pvsrast
threads; pvs 41 s, gedup 3 s, cliptab / roominfo / index under 20 s; prep.py 3.6 s). conv -j split the files into 8 fixed lists by
size up front, so cores idled while the longest list ran. Now every file is a task in a ProcessPoolExecutor (largest first, the
next free worker takes the next file; per-file gemodel counters summed in the parent; a failing file fails the run at the end).
Subset st1/r10[0-2]*, em/em1[0-3]*, ss/eng/*, etc/*, font/* (144 files): -j 1 948 s, pool 401 s, outputs byte-identical (180 files).
Not measured: a full run, and the old fixed lists on the same subset.

### 2026-12-21 (night): opening shot without fog, black sky; warm lights

- Opening shot of r101 (event r101s00, before the codec): almost no fog, black sky, pale Leon (big boss). The game's fog is on
  (type 2, -8..178 m; `fogcall` probe: three type-2 calls, one type 0 at the frame end). Cause: W1 (the stage-1 18 m cut that ramps
  the fog to full at the cut and fogs the no-depth-write sky) was off in events (trans.cpp `!STA_EVENT`), so the sky dome drew
  unfogged (black on the PSP) and the scene got the game's thin fog. Fix: W1 in stage-1 events too. PSP dev_open4: fog-coloured
  sky and fogged trees in the opening shot. Risk: stage-1 cutscenes with views past 18 m now end in fog. Why the unfogged sky
  draws black is not known (the PS2 shows the sky texture there).
- `fogprobe.txt` also logs `fogf: frame N` with the fog state every 10 frames up to frame 900.
- Warm model lights: glue_lights_native multiplies the game's light colours by 276 256 226 / 256 (`lwarm.txt` "R G B", 256 = x1).
  PSP codec Leon: lights only reads warm without tinting the UI. Default chosen by big boss: warm lights on, screen tint off
  (`warm.txt` still turns the tint on; no tint pass at sharpness 10).

### 2026-12-21 (night): warm output tint

The PS2 picture reads pale and cold on the PSP LCD (big boss). The output pass (`glue_soften`, framebuffer_copy.inl) now modulates
the frame by a tint with colour doubling: default R 140 G 126 B 112 (128 = x1; first 134 127 120, big boss: warmer); `warm.txt` "R G B" in the game folder overrides it,
"128 128 128" turns it off. In gameplay it rides the existing blur pass (no extra GE pass while sharpness < 10). Frames filter00
skips (codec, menus) get a tint-only pass at GXCopyDisp (`glue_warm_late`, nearest sampling, HUD included). PSP dev_warm3, codec:
whole frame 43 39 36 -> 44 39 33. Not measured: GE cost of the tint-only pass at sharpness 10; the pause-menu background may be
tinted twice if it is a copy of a tinted frame.

### 2026-12-21 (late): codec copy pass vs PS2, warp, gsdump ST fix

- gsdump.py read ST/UV only in PACKED mode: A+D (reg 0xE) writes of ST (0x02), UV (0x03) and Q (RGBAQ high word) were
  dropped, so every A+D-fed vertex had the last packed ST. Fixed in setreg.
- PS2 codec (2026-12-17 snap): the portrait pass is a half-size 32-bit copy (fbp 0x188 = tbp 0x3100, 256x224) drawn as an
  11x10 strip grid. UVs are a plain linear map of XY (max deviation 0.2 texel over both portraits, two frames): **no
  refraction warp in the codec**. Passes: lerp (127,127,127,3) and add (Cs-0)*As+Cd (22,22,22,127). PS2 IdShimmerTrans
  (ELF 0x21f5e0, names table at file 0x293560) halves the unit's float col[] to the vertex colour.
- PSP probe (idq log, removed): units 02/03 blend 1 col 45/255 alpha 255 = the PS2 add pass (22/128); unit 1b blend 0
  col 255 alpha 0/255 and unit 2d col 14 alpha fading are the fade-in (the PS2 frame is after it: lerp alpha 3 only).
- Measurements before frame ~400 are mid-fade (same build, same patch: 119 vs 87). Measure after the fade.
- Cause of the pale codec Leon (fixed, id_sys.cpp IdShimmerTrans): the PS2 clears the copy's alpha (draw 1034, FBMSK
  00ffffff) and paints the unit's own texture alpha into it (1035, tex 3f60, DECAL), then the add/lerp passes use that
  alpha (TCC 1). The PSP's 5650 copy has no alpha, so the +17.6 % glow covered the whole portrait (halo, flat pale
  face). Now: the unit texture's alpha x material alpha goes into the frame's alpha (GE_NOCOL | GE_AW), the copy blends
  by DST_ALPHA (blend types 0/1). PSP dev_play13 after the fade, bright half of Leon's skin: 127 109 97 sat 0.246
  (before 141 121 106 / 0.253; PS2 129 110 99 / 0.234). Hunnigan 160 129 111 (PS2 171 142 127).
- PS2 shimmer warp (ELF 0x21f5e0..0x220220): 11x11 grid over the unit quad, corners clamped to +-301 x +-224, strength
  f21 = (1 + pow/32) x alpha/255 x 0.04 x 1000 / max(depth, 1500); class 0x11 sine rows, class 14 a shift alternating
  by frame, other classes random jitter. Codec ~0.2 texel. Not ported yet.

### 2026-12-21 (evening): codec Leon pale (fixed, PSP), bell-event freeze (not reproduced), test hooks

- Codec / inventory Leon unlit (pale flat skin, dark hair, black eyes; user). NOT the colour-factor rule, the screen filter or
  the light directions (all tested on the PSP, no change). Data: ss_cmmn LIT entry 17 (codec, SS_ARC_PTR 0x15) = 2 type-5
  lights, front 0x50 x 0.5 and top-back 0x64 x 0.7, flag 0; the GE got exactly these. Cause: the brightness scale. PCSX2 GS dump
  of the codec (snap 20261217233229): Leon's vertex colours floor 32 / 128 (= ambient 15 x 2.1), median ~110, many at 255 (2.0).
  The port drew the sub-screen heads (TEV scale 4, f 2) without the GE doubling: floor 0.12, cap 1.0. Now skinned models with
  f > 1 draw with the doubling (mesh_draw.inl): floor 0.24, cap 2.0. PSP dev_play8 frame 360: hair, fur collar, coat and eyes as
  the PS2 frame. In-game characters (f <= 1) unchanged. Inventory not compared with a PS2 frame yet.
  Side finding: ss_cmmn LIT entry 14's type-5 lights read Flag = 0x3F800000 (a float where the flag word should be): the PS2
  type-5 block may be repacked one word off for that table (PS2 0x27f420 reads the flag at +0x10 of its block). Not checked.
- `litprobe.txt` 3 now also logs prelit ("pv") and constant-colour ("c0") meshes.
- Freeze after r101s30 (the church bell, "bingo"): the user's dump shows re4_game suspended in TaskSleep and one re4_task
  READY at prio 39 for 8 s while ScePowerBattery (prio 64) was READY too: something at prio <= 39 held the CPU (likely that
  task spinning). Not reproduced: dev_play4 with `bell.txt` (sce_com.cpp DebugTrg(0) = 1: r101 rings the bell as soon as
  the village fight runs), movie to frame 1329, codec call, no hang. The hang dump now lists the game's task table
  (status, function, current task) to name the spinning task next time.
- `selog.txt`: snd.cpp SndCall logs every SE request (block, number, caller, room), for the r106 looping sounds.
- User after the bell run: fog gone and sky broken right after the cutscene (back by the time of the next shot). Open.

### 2026-12-21: Screen Adjust = picture sharpness, widescreen row hidden

Big boss: brightness out of the options, the soft-picture strength in. Screen Adjust's slider (option.cpp
brightness_menu, PSP only) now sets `glue_sharpness` 0..10 (gx/on_screen_display.inl, saved in `sharp.txt`; 0 = the full
half-pixel output blur of glue_soften, 10 = no blur; the old blur.txt / "Up changes" label are gone). Brightness stays at
the saved value. The label "BRIGHTNESS ADJUST" (option.dat pack 4 texture 4) is rebuilt offline as "SHARPNESS" from the
label's own letters (ps2body.sharpness_label, P from "CONTROLLER SETUP"); the help line (core MDT, English) is rewritten
offline (conv.MES_REPLACE; codes: a-z ASCII + 0x60, A-Z + 0x66, space 0x80, '.' 0x95, newline 3, end 8 1). The PS2's
WIDESCREEN ON / OFF row (layout unit 0x0E and its children; the GC code never read it, CFG_WIDE_MODE only moves debug
bars) is hidden (option.cpp hideWideRow). disc_r2: etc/core.das and ss/eng/option.dat reconverted and installed (old ones
in build/disc_r2_bak_1221), gedup + cliptab rerun. PPSSPP: label, help text, slider 0 -> 3 -> 6, row gone (build/run/opt9s).
Leon's textures: PS2 pl00 is at most 256 x 256 and PL_CAP is 256 (2026-12-19). Wrong conclusion at the time: they were still
halved on the DXT1 path, see 2026-12-22 (characters).

### 2026-12-21: Ganado cap off, occlusion culling on (big boss's order)

Defaults: the 6-Ganado cap is off (`enemyoff.txt` 10 = on). Character occlusion culling was switched on, measured, and
switched off again the same day (big boss; `occl.txt` = on, its hang fix stays).
Occlusion on first hung the PSP's GE with garbage triangles at the first village frame; fixed by moving its pass
(two block transfers) to the end of the frame's list. PSP-2000 fast village route: 12 Ganados active instead of 6,
EmMgr.move 5.4 -> 8.9 ms, about 27 fps with the cap off alone and about 25 fps with occlusion on (it costs 3-4 ms and
hides 1-3 characters a frame). PSP screenshot build/run/psp_occ3.jpg: picture whole. Table and the hang analysis:
docs/performance.md "Ganado cap off, occlusion culling on".

### 2026-12-21: enemy poses on the Media Engine (`mepose.txt`, off by default)

The ME runs a second, VFPU-free compile of the game's pose code (build.py `me_pose`, functions renamed `me_X`,
src/psp/me_pose_math.cpp for the math) on part of the deferred enemies (r2off 0x10000000) while the CPU poses the rest
(motion.cpp MotionPoseFlush, me.c me_pose_*, me_task.c ME_JOB_POSE). PSP-2000, fast village route: 6 runs clean, 0 bad
jobs, no gain (EmMgr.move 5.33 -> 5.43-5.57 ms): only ~5.5 deferred poses a frame, the ME is slower at this code, and
the cache hand-over costs more than the poses given away. Numbers and protocol: docs/performance.md "Enemy poses on the
Media Engine". Also corrected docs/me.md: VAG music is decoded by the ME mixer, not on the CPU thread.

### 2026-12-21: dynamic sun shadows (prototype), characters too bright, soft screen filter

1. Dynamic sun shadows (port/glue/gx/sun_shadows.inl, `sunshadow.txt`, r100 only, sun from shadowbake.wall_sun). nr_draw
   records the rigid models; at the first foot-shadow flush the non-flat parts of them mark the stencil (alpha) byte of a
   256 x 256 8888 target (VRAM after the EFB copy target, 256 KB off the texture arena) seen along the sun, 40 m around
   Leon; the flat parts are drawn again, z test without write, multiply, the target as a T32 texture (CLUT shift 24 = the
   stencil byte) through the texture matrix. Two traps: GE clear mode takes its colour from the vertex (sceGuColor did
   nothing: black map), and the parts' lists set their own texture function and blending (casters drew textured, a logic
   op did not help): the stencil marks them whatever their colour. PPSSPP does not show the target (reads raw VRAM).
   PSP (dev_sun2, r100 frame 1480): 11.6 % of the screen x0.55, bands across the path. Cost, frames 1440-1800 with
   gebusy: render setup 24.0 -> 29.5 ms CPU, GE busy 14.0 -> 18.4 ms. Open: the CPU cost (move to the ME, cache the map
   per area), casters are only the models on screen, characters do not cast, sun per room.
2. Characters 2x too bright, no shading (user: "Leon is not shaded"). Lit skinned models drew with the GE's colour
   doubling: Leon's coat 101 / 54 (PSP and PPSSPP) against the PS2's 49 / 35, without the doubling 46 / 25. Lit colours
   saturated, so the lights did not show. Skinned models now draw without it (mesh_draw.inl); rigid lit scenery still
   doubles, not compared with the PS2 yet. The ME is not involved (nome.txt: same picture). The PSP draws Leon's hair
   brighter than PPSSPP (157 / 68 with the doubling): not looked at yet. Tested and dropped: the camera-space key light's
   y / x signs (trans_lit.cpp natLightCompute) changed nothing visible.
3. Soft screen filter (framebuffer_copy.inl draw_contrast_filter; old pass: r2off 0x40000000). filter00's contrast and
   glow come from a half-size frame copy on the GC; the port applied the contrast curve to the full-resolution frame,
   which sharpened texture detail ("too contrasty"). Now: frame filtered to 240 x 136 (the sun target's VRAM), curve per
   channel through the CLUT into a second half-size copy, added back stretched with bilinear filtering in one pass. PSP,
   r100 frames 1560-1800, gebusy: GE busy 12.2 -> 13.4 ms (3 full-size blended passes: 15.5; the half-size passes as one
   240-wide sprite: 18.2, texture cache: 16-pixel strips). Frame 1480: detail (mean |dx|) 10.5 -> 8.9 (PS2 3.5), mean
   58 -> 52 (PS2 46). VRAM: SUN_MAP_BYTES 0x44000 is shared with the shadow target.

### 2026-12-20 (afternoon): fades, r100 sky corner, tower walls; r100 blocks are not used on the PS2

Fades: every fade colour is written as one GameCube word (`*(u32*) &col = 0xFF` = opaque black, 28 callers in u32 locals,
unions and FadeSetW). On the little-endian PSP that is r = 0xFF, a = 0: every fade to black drew as an invisible red quad.
FadeSet (fade.cpp) swaps both words under RE4_PSP. Probe: fades now ramp 00 00 00 00..ff. dbmodule's debug draws use
GXCOLOR_U32 (gx.h) for the same reason.

r100 sky: a white wedge top left (x 10..137, y 0..57) when looking up. TexRender (CopyTexRenderMgr) draws effect particles
(core.das 128 x 128 textures, espEmit / Esp08Quad) into a 128 x 128 corner of the frame and copies it with clear = 1; the
port makes no colour copies, so the corner stayed on screen. GXCopyTex now clears the source rectangle when the copy is not
made (framebuffer_copy.inl), as GX does. PSP dev_sky21: 0 white pixels (was 2932). Open: the texture the copy should have made
(probably the sky's clouds) is still missing; r10c / r404 corner patches are likely the same and not checked.

Tower walls (r101, user): streaks. r101's room TPL serves 5 lit and ~170 baked models; the 2026-12-18 rule transposed a PS2
texture back per TPL (lit wins), but baked models sample transposed textures as stored. smd_be now decides per texture: back
to GC order only if a lit part uses it. r101 reconverted into disc_r2 (plain v3 sidecar: 19331 triangles at the tower top
against 14033 with the full pipeline; gedup / cliptab / bbbake not run). PSP dev_lad2: stone walls, 30 fps there.
Other rooms with lit room BINs (r100 r20e r22b r400 r500 r504 r506) not reconverted yet.

r100 blocks: the PS2 r100.dat BLK keeps 5 blocks at byte 6 and 0 at nBlock; r100_00..04.dat are on the disc (r100_01 is even a
GameCube big-endian leftover), but 153 of 155 block objects are already in the PS2 room SMD and the room has no common SMD
(GetDataExt "SMD" 1), which the blocks need. The PS2 build merged the blocks into the room. Loading them (tried) halts in
model.cpp. Not the pop-in cause.

Ladder (below) checked on the PSP: dev_lad1, y 0 -> 9000. Opening movie: PPSSPP only.

r100 pop-in (user: trees, distance): new probe `popl.txt` logs every instance that appears or vanishes near the picture
centre, with its depth (moving models show as in + out pairs: drop those). PSP dev_popl1, r100 walk: nothing nearer than
17.5 m pops, 0 missing lists; the pops are at 16-18 m, the W1 cut, where fog-coloured trees appeared against the bright
sky. r100 now draws to 30 m (render_options.inl, room 0x100 only; the game's fog ends at 41.5 m): PSP dev_popl4 19-28k
tris, 30 fps, 1 frame over 34 ms in 360; pops now at 28-30 m. Cut off entirely (dev_popl2): 33k tris, 6 late frames in 240.
The 8 rooms with lit room BINs reconverted with the per-texture rule (build/run/reconv8.sh: conv, install into disc_r2,
r101 pvs + occl, gedup, cliptab): r101 tower top 14023 tris again. Only r101 checked by eye; r100 r20e r22b r400 r500
r504 r506 not yet. ge.pak 518 MB: disc_r2 was already that size before (r100 backup: same 3131 rows).
Black tree trunks (r100_139 and every lit scenery model, since the first port commit): trans.cpp / trans_lit.cpp read
`extern "C" int glue_scenelight_ambient` (1 = scenery takes the room ambient only), which nothing defined. link.py
stubbed the name as a FUNCTION (build/stubbed.txt) and the game read the stub's first instruction word: non-zero, so all
kindid 2 models skipped LightMgr.setModel2 and drew with the black slot-0 light x the ambient (r100: 10 2 1). Found by
litprobe 1 (white: textured) then the light list (mask 1, colour 0 = lightObjBlack). Fix: the variable in
renderer_state.inl (0); `scenelight.txt` = the old behaviour (A/B). PPSSPP: trunk mean 20 -> 41, bark visible. PSP
village combat (input_village_rapid, 2 x 2 runs): late frames and RENDER SETUP the same either way. It was the only data
name among the 49 stubbed ones.

Same class, audit (2026-12-20):
- link.py now refuses to stub a name the code reads or writes as a variable (GPREL16, or LO16 on a load / store; a
  jal = function, addiu = address taken, e.g. the AXFX callbacks). Checked by removing the definition: link stops.
  Cached in build/link/.stubcheck by object contents (psp_main.o by size: it holds the build time); link 4.5 s cached.
- fabsf_libm was stubbed: types.h renames libm's fabsf, and libc/math.h's inline fmodf (LIMIT_ANGLE, SINF, COSF) called
  it; the stub left $f0 stale, so fmodf's |m| > |x| test read garbage (angles possibly not wrapped). Real one in
  sdkmath.c. C_MTXFrustum (sofdec setCamera) was stubbed too (matrix unwritten): the SDK version added. 46 stubs left,
  all void / int audio and movie functions.
- extern variables game vs glue: 31 shared names, no type mismatch.
- Bitfield: ss_shop.cpp TuneLevel (cItem::lv as nibbles) was written through a bitfield in GameCube order while every
  reader shifts (fire = lv >> 12): on the PSP a firepower tune went into the "ex" nibble. Fields reversed under RE4_PSP
  (host check: fire 3, ex 5 -> lv 3005). lv8[1] & 0xF (the ex nibble on GC) is the mag nibble on the PSP: ITEM_LV_EX
  (item.h) = lv & 0xF. Shop not run yet.
- Colour words: no other constant u32 written into a colour (fades fixed earlier); the u8[4] casts are fine.

Tree shadows (user, GameCube r100): the GameCube draws RE4's projected shadows (shadow.cpp: Id 4 lights, SHD receivers,
the casters rendered into an I8 texture). The PS2 r100 has no SHD and no shadow light for the trees, and the PS2 frame
(build/refsweep/ps2/r100.png) shows none. The port has no projected shadows at all (no colour copy).
GE headroom for them (PSP, gebusy.txt, 2026-12-20): r100 walk 22-27k tris GE 11-14 ms, CPU 20-23 ms; village combat
20-28k tris GE 3-14 ms, CPU 26-31 ms (dev_geb1 / dev_geb2). The GE has ~19 ms a frame spare; the CPU is the limit in combat.
ShadowTrans (the game's shadow logic) costs < 0.1 ms.

Tree shadows, part 1: baked (2026-12-20, port/tools/shadowbake.py, PSP-checked):
- Vertex colours cannot carry them: r100's ground triangles are 1-6 m (world mm, under the 19 bin-139 trees).
- Offline decal instead: the room's triangles in world space; receivers = opaque, |normal y| >= 0.35 (PS2 strips: ~1/3 of
  the ground in the other winding); occluders = the rest (trunks, walls, leaf cards alpha-tested), rasterised into a depth
  map along the sun (LIT 0 cut 59 light 0, directional, to (-0.50, 0.71, 0.50)), 8 cm. Per 20 m cell near the SAT floor
  (20 m) a CI4 texture of the lit fraction (3x3 PCF, full shadow x0.4, <= 128 px, 16-20 cm a texel) and copies of the
  shadowed receiver triangles 2 cm up; one model a 40 m block (18 for r100: 8270 triangles, 59 textures, 458 KB).
- ps2body.smd_be adds the works (WorkNo 0x80..), body_be the SMX records: OtType 1, flag 0x40 (z test, no write), colour
  white, blend 5. Port: blend 5 = multiply (src x dst colour), fog colour white for it (ge_state.inl); trans.cpp passes
  blend 5. sbakeoff.txt: blend 5 leaves the picture alone (A/B).
- r100.das +790 KB (the TPL keeps CMPR copies for the GC container; the GE draws the T4 from the sidecar).
- PPSSPP A/B at the r100 start: 6 % of the pixels darker (median x0.84, p10 x0.66), none brighter.
- PSP (popwalk, frames 1680-1800): 30 fps locked, 0 late frames in 240 (the 30 m run before: 1). gebusy: +3.2k triangles,
  GE 12.8 -> 14.1 ms, CPU 20.6 -> 21.2 ms at the start. PSP screenshot: trunk shadows on the ground, no z-fighting.
- Superseded the same day (part 1b below): the sun of cut 59 was wrong (no camera area loads cut 59), and so was the
  one-room list.

Tree shadows, DROPPED (2026-12-20, user): the baked decals were faint on the PSP (1-6 % of the screen darker, x0.8;
build/run/shadow_check.jpg, PSP pairs r100 / r101) and the sun direction is a guess (the PS2 has no shadow light).
ps2body no longer calls shadowbake.py; the room files go back to no decals with the next reconvert. Kept for the
dynamic shadows (GE / ME, next): shadowbake.py's sun finding (area_suns: world-space parallel light of the camera
area's cut; wall_sun: the PS2 bake's wall shading) and floor rule (near_floor), blend 5 = multiply (texture only,
TFX_REPLACE; the first version drew decals x0.46 through the room colour factor), white fog for it.
Notes from the bake that still hold:
- Which LIT cut plays: cam_ctrl.cpp LightMgr.update(area->No): the cut is the camera area's No (CAM CUT_INFO -> AREA_DATA,
  attr 0x80 = no update). PPSSPP probe in cLightMgr::update (removed): r100 play loads cuts 6 and 2, r101 24, all area Nos.
- The "suns" of most cuts are no suns: type 5 (parallel) with Flag bit 0 is a camera-space direction (trans_lit.cpp: it
  turns with the view; r100 (-0.32, 0.55, 0.78), r101 (0.01, 0.5, 0.87) are such key lights). World-space parallel lights
  (Flag 0, no position) from above exist only in a few rooms (r101 / r400 / r500 / r504: (-0.04, 0.85, 0.53)).
- Rule now: (1) the world-space parallel light from above of the cut of the camera area that holds the receiver;
  (2) else the direction the PS2 bake lit the walls from: area-weighted fit of baked wall brightness ~ c0 + g . (nx, nz),
  at 55 degrees elevation, only when |g| / c0 >= 0.15 (r101 / r400 / r504: the fit's azimuth matches their world light);
  (3) neither: no decals. r100 now: (-0.30, 0.82, 0.49) from its walls.
- Darkening follows the PS2 bake, no indoor list: occluded texels go to ref x 0.4 (ref = 75th percentile of the baked
  brightness of sunlit receiver texels), never below x0.4, never brighter; ground the PS2 baked dark stays. Rooms whose
  sunlit ground is baked dark (ref < 48 of 128: night, interiors) and rooms with < 5 % of the ground sunlit get none.
- Runtime: the cells are parts of as few models as possible (<= 120 parts each, part boxes culled): r100 1 model instead
  of 18 (each model instance ~90 us CPU a frame on the PSP, merge_works note), so the CPU cost is ~1 model; the GE draws
  the decal pass (multiply).
- All 165 rooms: 39 get decals (41k triangles, 6 MB CI4 textures in total; r100 7253 tris 458 KB, r101 3517, r400 3991);
  r313 / r314 (no TPL table) and r532 / r534 (no receivers) handled. Check: shadowbake.py rNNN [out.png].
- PPSSPP r100 A/B (sbakeoff.txt): soft shadow patches on the path and slopes, none brighter.
- Fix after the user saw "completely broken" shadows on the PSP (r101): every decal triangle darkened the ground to x0.46
  (on/off luma ratio flat 0.46 with hard triangle edges, also where the bake says unshadowed). Cause: the decal drew
  texture x vertex colour x the room's colour factor. mesh_draw.inl: blend 5 (decal) draws the texture alone
  (TFX_REPLACE, lights off, colour white). After: 13 % of the ground changes at the village spot (x0.5-0.93), none
  brighter. PSP (dev_sb2, rapid route): screenshots right, 30 fps outside combat; combat 29 late frames in 120
  (frames 1321-1441; late frames there were already 31-38 before the bake).
- Depth of field idea: reading the depth buffer as a texture through the +6 MB VRAM mirror (CI16, palette = depth high
  byte) froze the PSP at the first frame every time (dev_zp1; the same build with the pass off ran at 30 fps). Probe
  removed. Not usable as built.
- snap_tpl/disc -> disc_r2 now (the program's file index comes from disc_r2; a snapshot on disc_ps2only hangs at start).

Character shadows, part 2 (2026-12-20): built, then dropped at the user's request the same day (planar caster replay); no
code left. Probe in ShadowTrans (PPSSPP, removed): r100 and the village combat route have one active Id-4 light, Kind 5,
type 1 = the foot-blob light (DrawFootShadow). ShadowTrans skips Kind 5, so with the PS2 data the game builds no ShadowMng
and no light matrices there: the PS2 draws blobs only, as the port does.

### 2026-12-20: ladders went down, no opening movie

Ladders: the PS2 ladder record (AEV type 16) is pos x y z w (w = 1.0), then the angle, then height (s8: > 0 up, < 0 down), type,
pos_set, three camera bytes. The GameCube layout has the angle at 0x0C and height at 0x10. ps2body.aev_be copied the payload as it
was, so the game read w as the angle and the angle's low byte as the height: r101's tower (height 9) became -21, "climb down 23
sections", and Leon went into the ground. Every ladder of the game was wrong (129 records in 59 rooms). Fix: aev_be drops w for type
16. disc_r2 and build/psp_card were patched in place with `port/tools/debug/ladderfix.py DISC --write` (byte-identical to a reconvert
of r101; only the ladder bytes change). Other disc folders need the same. PPSSPP: r101 tower, Leon climbs y 0 -> 9000.

Opening movie: r120.cpp opened movie/opening.sfd, a GameCube name; the PS2 disc calls it r120s99 (2278 pictures, the same length), so
New Game skipped it. r120.cpp opens r120s99 now (converted already with the event movies). PPSSPP: New Game plays it to frame 2277,
then the r120s00 / s01 events.

### 2026-12-20: "not enough memory" when started from the PSP's menu

From the menu the PSP keeps 4 MB for itself (partition 11) and the game gets 51 MB; it needs 52.4 MB. All psplink runs after a
`reset` had 55 MB, so no test showed it. The stub (stub_main.c `relaunch`) now starts itself once more with
`sctrlKernelLoadExecVSHMs2`; a program started that way has no partition 11 and gets 55 MB. Measured on the PSP-2000 with the same
call on psplink: 51 to 55 MB. The game starts from the menu (checked 2026-12-20). To test the menu's state over USB: start psplink from the menu and do not `reset`.

### 2026-12-20: H.264 movies

The movies were 3.5 of the port's 5.2 GB: `.mvd` was DXT1 + zlib, about twice the PS2's MPEG per minute. Now `NAME.pmf`:
x264 main profile, CRF 22, no B pictures (`avconv.py`), in our own PMF writer (`pmf.py`; its output for `r104s00` is the same,
byte for byte, as the file a PSP-2000 played in the trial). The sound stays `NAME.vgs`. `.mvd`, `mvconv.c` and `conv.py --av` are
gone. All 117 movies: 282 MB of
pictures and 204 MB of sound, before 3.5 GB.

The decoder is the firmware's program on the Media Engine, which our worker replaces. `me.c` hands the ME over and takes it
back (`me_request_firmware`): sound mix to the CPU, worker stopped, then the kernel helper `mefw.prx` (`port/devtest/mefw`)
clears me_wrapper's "program running" variable and calls `sceMeBootStart`, which reloads the program from flash. It rewrites
the boot code from 0xBFC00040 on only; the worker library had overwritten 0xBFC00000 too, so the ME did not start. The helper
saves those bytes before the first worker boot and puts them back.

PSP-2000: hand-over 0.38 s, way back 25 ms; decoding 4.5 ms per picture (max 5.6). Drawing the linear 16-bit picture as one
quad took 19 ms of GE time; it is drawn in strips now. Not tested: sleep mode while a movie plays, PSP-3000 / Go.

### 2026-12-20: crash at the end of a cutscene (r100, the house)

Black screen with music. `SndEventEnd` read the volume of the room's sequenced BGM (sound block 3 / 4), which the port never
loads (prep.py SOUND_NOMUS): null read, a bus error on the PSP, silent in PPSSPP. psplink's `exprint` shows such a crash although
the game's own log says "hang". Fix (snd.cpp): only if the block is loaded. Behind it a second one: `setMotionBaseMatPtr` wrote
through the camera motion pointer, which is null at the end of r100s40. Both are old faults, not from the new movies. Checked on
the PSP: r100s40 to its end and skipped, the game goes on both times.

### 2026-12-20: freeze at room changes (loading task paused inside a glue lock)

The PSP froze twice going from r40c to r40d, last log line `DVD: Read Ok` as in five of the six earlier freezes. The game
pauses the loading task at every vblank (`iTaskSuspend`) and the main thread resumes it in the next frame. `suspend_other`
already waited for a task inside newlib or waiting for the big lock, but not for one inside the glue's own locks. Paused
inside `glue_log_flush` (lock `re4_log`), the task blocked the main thread's next log line, so nobody resumed it. The file
handle lock (`re4_files`) and the sound and music locks had the same gap. Fix: `glue_defer_suspend_begin` / `_end` around
all four. `glue_log_flush` calls `glue_stress`, so `gxdbg.txt` = `0x011000` with `logsync.txt` reproduces it in PPSSPP:
without the fix the second room change froze, with it 18 changes (r40c / r40d) ran. On the PSP the old build froze at
change 7, the fixed one ran all 40.

The goal: native PSP end to end, locked
30 fps on real hardware, playable start to finish, no graphical defects. Any code/data may be rewritten;
historical cuts are outstanding work, not completion exemptions. Older dated notes below are history.

- 2026-12-17 (PS2-only build, item 6). Goal (maintainer): the game builds from the PS2 disc alone. Runtime never opens
  `re4.gcm` when `disc/files.idx` exists (dvd.c installed-assets path); setup.sh, snap.sh, devpair.sh, pppair.sh no
  longer link or copy `re4.gcm` / `re4_2.gcm` (links removed from the PPSSPP folder and snap_tpl). `RE4_NO_GC=1` makes
  `conv.Disc` raise, so hidden GameCube reads fail. `port/tools/ps2iso.py` reads the PS2 ISO in place (`RE4_PS2_ISO`,
  default `../Resident Evil 4 (USA).iso`): `events` = the 156 LE evd unchanged (3 BE real-time ones skipped),
  `movies` = the movies game code opens, via avconv (r214_ev r229_ev r333_ev adaend_m demo1 r333s20). ps2swap.Afs reads
  BIO4DAT.AFS from the ISO when build/ps2/iso is absent. Game code: demo0 -> demo1, adaend_c -> adaend_m, ending.sfd ->
  r333s20.sfd (PS2 ending, 243 s; the 4 names are not on the PS2 disc).
  New PS2 sources (ps2body.Ps2Disc): `op/opNN.das` (Hunnigan-call "Playing Manual", user report: GC pad shown) with
  `ope_seq_be` (PS2 codec SEQ is the 16-byte record layout; seq_be read it as motion keys and the call stalled at its
  first line: `Message::init() Msg[..] Address Error`); `ss/eng/fNNx.tpl` manual pages (DualShock) at full size
  (`gc_tpl(cap=GE_MAX)`; the 128 cap is for 3D). Both installed in disc_act (GC backups build/run/op_gc_bak,
  ss_eng_gc_bak); checked in PPSSPP: call plays, pages show the PS2 pad.
  Menus, fonts, etc, roominfo now PS2 too (installed in disc_act; GC backups build/run/ss_gc_bak, font_gc_bak,
  etc_gc_bak, ri/roominfo_gc.dat). Causes and fixes: the menu hang (`Message [0]: Overflow!`) was dropped FNT
  entries (new `fnt_be`: PS2 FNT -> GC FNT, C4 8x8 tiles + RGB5A3 palette) and dropped single-block MDTs (`MDT at
  0x0: 2203584835 languages`; new `mdt_be` wraps them in a 6-language table). Standalone font/*.fnt came out
  garbled: their texels are stored linear even at page size (`ps2_textures(linear=True)` for fonts); moji8.tpl is a
  short 0x20 record, linear. etc/*.esl: symmetric swap; memcard.das <- PS2 memcard.dat. debug/roominfo.dat: new
  `port/tools/ps2roominfo.py` from the converted rooms' AEV doors (352 records, 144 rooms); rooms.py, tour.py,
  suite.py, doors.py read it. dvd.cpp SizeTableRead skipped on PSP (sizetbl.dat is dead data). snd/*.vag: no file
  under snd/ is opened (sound comes from the PS2 nests). Checked in PPSSPP: call subtitles, manual and Files menu
  read correctly with PS2 fonts; tour trace (r100..r20f) opened 203 files, all PS2-sourced or generated.
  Bake inputs: `lod_export.py ps2 build/lod_ps2 "st*/r*.das"` (18076 meshes); bbbake.py and pvs.py / occl.py read
  build/lod_ps2 only (the GC exports ../LOD-tool/meshes and build/lod_disc2 are no longer read). Billboards rebaked
  from it: 8238 models (34 without a drawable surface left as meshes; the GC-mesh set is kept in
  build/billboards_gcmesh). r101 pvs/occl regenerated. ps2room.py's `write_smd` moved into ps2body; conv's PS2ROOM
  hook removed. One script for the whole disc: `port/tools/ps2build.sh [OUT]` (conv ps2, bgm, events, movies,
  roominfo, pvs/occl r101, gedup, cliptab, index; RE4_NO_GC=1). GC-only research tools left unused (verify_disc,
  t4q, t8q, ps2room, r100_ps2_pilot, room_work_matches). Test helpers: `<frame> SHOTF` pad command (shot by
  presented frame), dvd.c test log `dvd: open PATH` (once per file).
- 2026-12-17 (fresh PS2-only disc: codec, textures). Fresh build_ps2only crashed at the first Hunnigan call. Causes, fixes:
  1. `IDSystem::set() work full`: PS2 ss_term UWF5 has 78 units (GC 46), pool 0x80 in codec mode. The PS2 code skips
     the PESETA / MAIN_MENU / ETC / BACK_GROUND sets when open_flag == 0x20 (SLUS 0x751d8); sscrn.cpp does the same.
  2. Codec heads are a second PS2 model layout (header word 1 = 0x40; ss_term BIN 8, ss_ocNNN BIN 5): the GC ModelData
     in LE with reordered words, s16 normals holding the s8 values, colours 0x80 = 1.0, weight pad 0xCD, shape deltas
     (dx, dy, dz, vertex), 0x10 part header, u16 display lists. `ps2body.idx_mesh`; equal to GC for ss_term / ss_oc101.
  3. Leon's codec face textures are ss_ocNNN entry 12 on the PS2 (ss_term has no TPL there; its motion moved 14 -> 13):
     ss_model.cpp tel00ModelInit uses `SS_ARC_PTR(pTelDat, 16)`, ss_term.cpp termMotionCancel `pTermDat, 13`.
  4. title.snd (title.cpp) built as an empty GC nest + the PS2 snd (ps2body .snd path; conv keeps the nest).
  TPL swizzle: record byte 6 bit 1 = texels GS-swizzled (bit 0 = transposed, known). The old rule "one GS page or more"
  scrambled every big texture with bit 1 clear (r100-r102: 219 of 2121; fonts, codec faces; em / pl / r30b / r500
  samples all decode clean linear). ps2swap.ps2_textures: swizzled only if >= 1 page AND bit 1. Whole disc, lod_ps2
  and billboards rebuilt (build/run/ps2rebuild.sh). Hunnigan not visible in the codec: fixed 2026-12-19.
- 2026-12-17 (reference sweep vs PS2). `port/tools/debug/refsweep.py`: the tour's room spawns shot on the port (PPSSPP)
  and on the PS2 original (PCSX2 over PINE, `port/tools/debug/pine.py`: load savestate slot 1 in r100, door jump by memory
  writes, window capture). PS2 GLOBAL_WK (found with PINE): pG = *(u32*)0x325308, Rno0..3 +0x18, RoomNo_next +0x20,
  Part_next +0x22, NextPos +0x30, NextY +0x3C, room_id +0x7EB8; pPL = *(u32*)0x4203d0 (pos +0x40). Needs
  EnablePINE = true in PCSX2.ini (restored to false after the run; backup build/pcsx2/PCSX2.ini.orig).
  `refstats.py`: luma numbers per pair. Result on the rebuilt disc_ps2only (163 rooms): port darker in 121, much
  darker (mean -15+) in 62, mostly stages 2-3 (r202, r214, r30b, r307, r329, r50c); dark tones crushed (p10 median
  PS2 16, port 3). Island rooms (r51e, r513, r530, r532-r534, r322, r331) too bright: white fog / sky. r404 black
  screen, player position 2147483647. r313 / r314 HALT (`SmdSet() OLD version 00`): PS2 dummy rooms (empty grey on
  the PS2 too). No PS2 frame for r500 / r506 / r50e / r512 / r518 (chapter card waits for a button). tour.watch now
  stops on a game HALT (osd lines keep coming).
- 2026-12-19 (boat engine never stopped in r10d; most sounds shared one voice; crashes in r10c and r120). PPSSPP only, PSP run due.
  1. Sound: the PS2 sound tables (SIT) keep the GameCube layout but not its meaning: byte 8 (aux_b) is a sound group, byte 2 (voice_start) the
     most sounds of that group at once (PS2 SndCall, SLUS 0x16e4a0-0x16e584, hands both to its driver), flag 0x4000 (may cut an equal) is never
     set. The driver read byte 2 as a fixed slot: 24570 sounds, nearly all in slot 0 or 10, one voice each; a busy slot dropped the new
     sound. The boat's "engine off" (group 20, at most 1) could not cut "engine on". Now snd_sub1.cpp Snd_voice_work_open_ck: group limit,
     oldest of the group ends, else any free slot of 1 to 24. Group limit counted per bank (the PS2 driver's own code was not read).
     r10d after landing, mix level: 1600 -> 35; sounds started per 5 s there: 4.5 -> 11.
  2. r10c bus error on the PSP (R10cInit): the room scripts set up scroll objects the PS2 room files do not have (checked in the AFS): r10c
     0x48, r20d 0x19, r300 and r405 0xE, r321 0, r403 0x16. Now skipped when missing. PPSSPP lets the null read pass.
  3. r120 bus error on the PSP (EmCapMove, our enemy cap): its log line read the room flags, r120 has no save record. Now guarded.
- 2026-12-19 (alpha release build). `build.sh DISC.iso` in the repo root builds everything: game, billboards, converted disc, package.
  Needed for a fresh checkout: the Media Engine libraries are now in port/third_party (link.py builds them; same code as the installed
  ones), the billboard baker of the LOD tool is port/tools/billboards.py (113 models identical), viewpaths.py no longer needs a
  converted disc and skips the model conversion, ps2build.sh bakes the billboards and skips finished steps. Dead GameCube tools removed
  (verify_disc, t4q, t8q, t4merge, r100_ps2_pilot, room_work_matches, test_ps2_t4, ps2room).
  Far versions on the PSP (disc_lod against disc_cell0, same views): r219 19.5 -> 21.5 fps (50k -> 42k triangles), r209 21.1 -> 22.5,
  r31c 24.5 -> 25.6, r224 20.4 -> 20.9, r10d 18.5 -> 18.7. r219 still waits 16 ms for the GE.
- 2026-12-19 (r30a: black scenery, no clouds; both are general faults). Checked on the PSP in r30a only.
  1. Base light missing. The PS2 draws a baked room colour as factor x (colour + AmbientScr / 2); the port left the second term out, so
     corners with colour 0 were black (r30a, r40a, r511, dark tones in most rooms). Found by matching 24,688 corners of the r202 GS dump;
     models with the flag 0x40000000 get none. ps2body.lit_amb, ps2swap.BAKE_AMB. NEEDS A FULL RECONVERT (billboards too: new keys).
     31 rooms change the base light between cuts by more than 8; the most common value is baked.
  2. Sky in solid fog colour. SMX flag 0x40 (PS2 only, SLUS 0x275814) = no depth write; the PS2 fog works on the depth, so the sky stays
     clear. scroll.cpp SmxSetFlag sets z_mode 1, with flag 2 z_mode 3 (gx.c nr_model_state: no fog). Stage 1 W1 rooms keep the fogged sky.
  3. disc_lod showed a smeared tower and no pipe in r30a; gone in disc_amb (same code, new billboards). Cause not looked into.
  4. sweep.py: a = spawn, b / c = walking 1 s / 5 s along the longest straight stretch of viewpaths.py's path (155 of 157 rooms).
     First finds: r20b walk, right side is flat grey (hedge / wall missing); r30c c, camera inside a wall.
  5. idp_count read the 8888 frame as 5650: every `tvis` was 0 since the 8888 change.
- 2026-12-19 (r227 tower: barrel, railing, enemy load): **EMI** (routes, hide and wait points, 58 rooms) was swapped as GameCube
  entries; the PS2 layout is {n, pad to 0x10; 0x40 each: Vec4 pos, angle, type bytes at 0x14}, so every type read 0 and the
  rolling barrel removed itself. `ps2body.emi_be` converts it. **Get_poly_attr** joined two u16 halves in big-endian order, so
  every collision attribute was half-swapped (119,776 of 125,045 room polygons): edge flag 0x60000000 read as 0x6000 = "climb
  down" + enemies pass. It offered CLIMB DOWN at plain railings (pl_R1_LevelDown without a motion = arms stretched). Now reads
  m_Status whole. Also em10.cpp hit effect part number (high byte read). `act: prompt` in the log names each action prompt.
  Enemy load: up to 12 Ganados active, 19-25 fps, CPU up to 50 ms (RENDER SETUP ~25, EmMgr.move ~9); without the port's cap of
  6 about the same. Test: input script `ROOM 227 x y z rot 80000000`, TP to the trigger areas at floor height.
- 2026-12-19, release download (user: an EBOOT people can use without the PSP toolchain; only code ships, no game asset, built or not).
  port/tools/release.sh VERSION packs build/release/re4-psp-VERSION.zip (3 MB): EBOOT.PBP, re4.prx, edram4.prx and the converters. The
  player runs build.sh with the own PS2 disc image; with prebuilt/ present it skips the compile step. release.sh stops when a file that
  is not code is in the folder or the EBOOT has an icon / picture / sound. From ps2snd.py's source the zip holds one volume table only.
  SELECT + circle writes shot_rNNN_NN.png (io.c, gx.c shot_png; stored PNG, no memory needed; checked in PPSSPP and on the PSP, r101).
  SELECT alone (map) therefore counts on release. The stats text stays on in the alpha (reports need the room number).
  lod_export.py "all" runs 16 rooms a process: 5.5 min, not 18; 18,080 models identical. dvd.c needed a header that only existed in old
  build folders (resources.h, unused: include removed); link.py uses relative paths (a space in the repository path broke make).
- 2026-12-19, later (buttons, Options crash, shared messages, far scenery). 1-3 checked on the PSP unless noted.
  1. Buttons (user): cross = A (fire / select), square = B (run / back), circle = X (Ashley), triangle = Y (inventory), START options,
     SELECT = Z (map) (io.c). The prompts showed wrong icons: the PS2 executable picks other icon groups from core.dat than the GC code
     (cockpit.cpp ps2_id, from SLUS_211.34 0x1AF100). Ashley's prompt uses the PS2 layout 2 icon (circle; the PSP has no R2).
  2. START in play crashed in every room: option.dat is 602 KB on the PS2, its slot held 256 KB and the file ran into pl00.drs. Slot now
     0xA0000 (psp_prelude.h RE4_OPT_EXTRA, os.c, read.cpp with a size check; checks/menu_fit.py tests it).
  3. Shared messages were 15 off (Options help said "ZOOM"; also locked doors, partner and Luis lines): the PS2 file has 15 more action
     prompts. mes.h MES_CORE() moves every fixed number past 0x57. Room-supplied numbers are PS2 numbers already. Options text checked in
     PPSSPP; the others not seen on screen.
  4. Far scenery had almost no reduced version in many rooms (r219: 42148 -> 42082 triangles). gemodel._decimate took repeated PS2 strip
     corners (same place and texcoord, other colour / normal) for texture seams, and never touched pieces of 24 triangles or fewer
     (fences, chandeliers). Now corners merge for the collapse and get their own colour / normal back; far lists may shrink small pieces.
- 2026-12-19 (cutscenes, cut-off scenery in r222 / r228, squashed r219, d-pad, sweep rooms). PPSSPP only, PSP sweep running.
  1. Cutscenes were a bare camera move: a PS2 event file holds only camera, subtitles and the end; picture and sound are movie/NAME.sfd.
     Now event.cpp plays movie/NAME.mvd + .vgs over the event and steps the event by the movie's frame (at most 4 steps a frame); the 3D
     scene is not drawn meanwhile. The PS2's 512x336 picture is the 16:9 view and fills the screen. 115 movies converted into
     build/disc_wp/movie (ps2iso.py `movies` does them all now). r215's broken room centre was this cutscene's set without its movie.
  2. r222 (scenery missing in its cutscene) and r228 (black doorway): the port's 18 m draw limit (W1) ran in every fogged room. Now only in
     stage 1, outside events (trans.cpp re4_w1_on). Triangles: r222 14k -> 35k, r228 12k -> 27k. PSP speed not measured yet.
  3. r219, r108, r118, r300 squashed with side bars: they switch the scissor off, and the band mapping (gx.c) hung on it. Kept on now.
  4. D-pad = right analog stick only (io.c), no longer the game's d-pad as well; menus use the analog nub. Pad scripts (input.txt) keep both.
  5. r334 bus error: room without a save record (sce_at.cpp sceAtSetItem, also the waiting-item update). Now guarded.
  5b. r405 exception on the PSP: division by zero in Message::code0a (number text with no number set). Guarded; loads on the PSP.
     Full PSP sweep of the new build (sweep_psp_1219c): 159 of 159 rooms load, no crash, no hang. sweep.py now boots every 60 rooms
     (io.c reads 8 KB of input.txt).
  5c. r50d: the candle's glow was a solid square in wrong colours, PSP only: the DXT -> CLUT reset (ge_clut_pre) was recorded into a draw
     list only if a DXT texture happened to be bound then. Now nr.h nr_state_call does it while drawing. Checked on the PSP.
     PSP, new build (sweep_psp_1219c), lowest fps: r222 28, r228 28, r219 19, r10d 19, r206 28; r10c r120 r20d r300 r321 r330 r334 r403 load.
  6. Not defects: r217, the machine in front of the camera at the top door is the same on the PS2. r313, r314, r322, r323, r324, r328, r534 are unused
     room files (no way in; the first five hang), tour.py skips them (DEAD). r333: the r331 door's arrival point lies outside the level; the game
     enters at -646166 -12718 -588290 (r331.cpp), tour.py uses that (ENTRY). r330's crash: the sweep jumped out of r329's cutscene.
- 2026-12-19 (r102 at 14 fps, film grain, codec portraits). All three checked on the PSP.
  1. r102 14.8 -> 29.9 fps, GE wait 17.4 -> 0.0 ms, same camera. The stall bug (item 3 below) had hidden that the GE waits for the Media
     Engine's clip jobs. Cells and triangles were only tested against the GE guard band, not the visible screen: 2954 clipped triangles a
     frame. Now cells outside the screen (2 % margin) are skipped (nr.h nr_cell_class, nr_sp) and the Media Engine drops triangles outside
     one screen plane (me_task.c): 26. Picture unchanged (PPSSPP, differences = the grain below). Off: r2off bit 0x80000000.
  2. Noise over the whole picture: the game's own film grain. Rooms place effect id 0x08, texture 0x72, on the screen; it jumps by 0.3 of
     its size every frame. Not created any more (esp.cpp EspFxGate: id 0x08 on a screen part, 0.1 or more a frame), on the user's wish; the
     PS2 has it. Two frames of a still scene on the PSP: wall difference 2.5 -> 0.0. Back on: fxoff.txt 10000.
  3. Codec: the brightened, tinted copy over the two portraits was gone since the screen copies went off. Copies are on again there only
     (id_sys.cpp IdShimmerTrans, glue_codec_copy). PSP: two runs, about 2500 copies each, no freeze, 30 fps (the old freeze came at the
     79th copy; copy_make calls sceGuGetMemory twice, so the stall bug explains it, not proven).
- 2026-12-19 (enemy weapons invisible; village fire strobed: both fixed, PPSSPP only so far).
  1. Weapons: ps2swap.ps2_mesh took every BIN without flags 0x200 / 0x10000000 for a baked one (V1 = STQ, V2 = colour). 535 models in
     118 files have neither flag and are lit (V1 = normal, V2 = UV): enemy weapons, wep*.drs, pl*.drs pieces, EFMs of 15 rooms. Their
     UVs became vertex colours with alpha 0: drawn, but invisible. Now the data decides: baked only if V1.z is 1 on every vertex.
     Reconverted: those 118 files, into build/disc_wp (a clone of disc_hz; gedup, cliptab, index, menu_fit done). Any other disc folder needs
     the same reconvert. Checked: axe, sickles in r101, and r103 r105 r107 r11e r204 r225 r226 r31c r400 r500 r504 r505 r50a load.
  2. Fire: F1 (2026-12-14) made every second emission of the room's emitters only. A fire emits a one-frame sprite each frame, so it was
     there every other frame: 31 % brightness change a frame in r101, 2 % at full density. The halving of room emitters is removed (feathers
     and ash, id 0x05, keep it) and the sprite cap is 160 instead of 80. Cost: 24 -> 36 sprites drawn a frame there; all of F1 was worth
     ~0.5 ms on the device. Device cost of this change not measured.
  3. PSP lock-up in r102 (4 of 4 runs at pad read 1812, the first frame with the "OPEN" prompt; the last line of the picture repeated over
     the screen). Cause, from a gestep.txt "N t" trace with the GE's own registers: libgu's sceGuGetMemory moves the GE's stall address past
     its block at once, also while kick() holds it back. The GE ran into unfinished Media Engine sublists and commands still in the CPU
     cache; the next kick() then moved the stall BACK behind the GE, which ran on past it. filter_contrast calls it every frame; the screen
     copies (map freeze, below) called it too. Fix: list_mem (gx.c) takes the same block without touching the stall; also in occl.c.
     PPSSPP ok. PSP: r102 passed in 5 of 5 runs after it. A wait before the CPU's VRAM copies was tried first: no help, removed.
  4. Checker pattern over every PSP picture ("still looks like screen copies"; copies were 0): the GE dithers the 8888 frame too, and the
     contrast doubled it. 4x4 pattern of 27-36 levels in the r100-r102 PSP shots. Dither matrix now zero at 8888 (gx.c gu_init). PPSSPP
     never showed it. PSP: 31 -> 0.5.
- 2026-12-19 (PSP: map freeze, soft picture, scrambled HUD, inventory footer). Checked on the PSP (dev_foot, dev_chk1..3: codec, manual,
  inventory, key items, map, merchant menu; ~29.9 fps). Not run on the PSP: the merchant's Buy list, files, options.
  1. Map freeze: the console died right after the 79th screen copy (GXCopyTex -> copy_make) in every run with copies, Media Engine on or off.
     Four runs without copies passed. Copies are off by default (`efbcopy.txt` turns them on). In the menus they only drew the unwarped copy back
     over itself. r10b, r11c, r203, r204, r332: copies on / off pixel-identical (PPSSPP). The exact cause is NOT proven: the hang dump shows
     the GE ~2.2 KB past the stall address we released, in commands still being written. Likely the same for the codec hang and dev_b_nome.
  2. Soft picture: filter_contrast blended a half-size copy over the frame. Now a colour curve on the frame itself (frame bound as a 32-bit
     CLUT texture, one pass per channel, no copy). Village (dev_conold / dev_connew,
     gebusy.txt, so CPU and GE in turn): GE wait 8-10 -> 4.5-6.4 ms, CPU +0.5..0.8 ms (item 3). Without gebusy the same route gives
     22.4-24.5 fps, CPU 41-44 ms (dev_chk3); no old-build run without gebusy, so no fps gain is claimed.
  3. HUD, menu marks and map legend scrambled (PSP only): sceGuCopyImage into the 2D texture ring (gx_tex.h vram_imm). Now a CPU copy; why
     the GE transfer fails is not known. OPEN: the village copies 7 textures (~84 KB) every frame, the ring is too small for what is on
     screen; keeping them resident gets the CPU time back. occl.c reads its result back with sceGuCopyImage too: suspect.
  4. Footer text invisible (PPSSPP too): PS2 fades end at 256, as a byte 0. idSysMove02 limits to 0..255: 132 curves in 24 files (title,
     core.das, save, chapter, codec, option). Effect and light colours were limited already.
  5. Tools: `port/tools/device/sweep.py SNAPSHOT OUTDIR` (every room on the PSP, two pictures each, sheets), `logsync.txt` (every log line written at once), GE registers and call stack in the hang dump.
- 2026-12-19 (inventory, map, merchant: crashes fixed). PPSSPP, r101 and r20f.
  1. Inventory HALT (`IdDataLoad():EffData Invalid`, model.cpp 1907): the PS2 ss_pzzl.dat / omk_pzzl.dat hold 0xC8 items, GC 0xD0, so the
     entries behind them sit 0x10 lower. `PZZL_TAIL_PTR` (ss_pzzl.h), also used by the shop.
  2. Map and merchant crash: fixed areas in the 3 MB menu buffer (sscrn.cpp) too small, the file ran into heap 12 (sprites). Now
     `SS_SWITCH_SIZE` 0x100000 (was 0xE4000), `SS_SHOP_SIZE` 0xB0000 (was 0x50000). Check after a reconvert:
     `port/tools/checks/menu_fit.py DISC`.
  3. Map drawn but covered: PS2 sprite group 0xFD (opaque panels) is for room 0x22C only (sscrn.rel 0x1593c); ss_map.cpp hides it.
- 2026-12-19 (characters: the game's real lights are the default again). The baked single light (ps2body `bake_cut`) has no zone lights
  (the "built-in flashlight": type 5, direction in camera space, e.g. r11c, r202, r204, r101) and no camera x mirror: gun black in
  r202 / r204 / r216. Now like the PS2 there (PPSSPP). Old light: r2off bit 0x20000000. PSP, village fast route: same fps for both
  (30.0; 25.4 against 25.6 in the one slow view), also for the old and new billboard distance (25.4 / 25.4).
  r307 while turning: 27.1 fps on the PSP, 26.6 with the old light. Open: r11c camera 0.8 m too far back, hut walls cover the heads.
- 2026-12-19 (codec: Hunnigan back, sharp background). PPSSPP, first call in r101, next to the PS2 picture: same.
  1. Hunnigan hidden: the PS2 ss_term.dat has three more picture groups on her panel (0x15, 0x16, 0x17). The PS2 code hides them
     (sscrn.rel in BIO4DAT.AFS, SsTermMain::init at file offset 0x326a4), ours did not. ss_term.cpp now does, and switches the
     disturbed picture on in calls 13 / 14 / 15 / 17 at frames 600 / 5 / 1215 / 444 (`termPanelSwitch`; those calls not run yet).
  2. Blurred background, labels as grey blocks: ps2swap.gc_tpl cut every menu texture to 128 texels (the 3D cap; codec 512x256 ->
     128x64). ss/ files now keep up to 512 (ps2body `DEFAULT_CAP`): ss/eng 26 -> 36 MB on disc. Only build/disc_hz has it so far.
- 2026-12-19 (billboards: transparency, switch distance, the r40b / r307 cable).
  1. Alpha was on / off, so thin things became broken 1-texel lines and leaves got hard holes. bbbake.py keeps the coverage as alpha
     (`soft_alpha`, palette clustered in RGBA); nr_bb_draw2 alpha test 0x80 -> 0x14. All 8237 models rebaked (78 MB).
  2. Swapped in too close: nr.h BB_PX 160 -> 64, BB_MIN 3.6 m -> 10 m, so a 64-texel picture is never magnified.
- 2026-12-19 (r40b / r307 "completely broken": five causes, all against the PS2 executable). Checked in PPSSPP on r40b, r307,
  r30b, r105, r202, r101, r204, r216:
  1. Haze missing. PS2 `set_parameter__8FILTER0` (0x216510): fog type 4 = 1.1 - 0.11 / (x + 0.1), x = (z - start) / (end - start);
     every other type linear. The port drew 10..80 % of start..end, so r40b's haze began at 50 m. `GXSetFog` now puts the GE's line
     through the curve at 400 and at the draw distance; additive parts fade to black. 59 rooms use type 4.
  2. Leon and all lit models twice too bright: the GameCube colour scale was used. Now the PS2 factor (`re4_cs_fac`, light.cpp
     setEnv; group 1 from LIT pad 0x4E, written by ps2body.lit_be).
  3. Leon lit from the wrong side: the PS2 camera's up is (0, -1, 0), so the x of camera-space lights (type 5, flag 1) is mirrored
     (trans_lit.cpp `natLightCompute`, `lightSetParallel`).
  4. White door frame: every point light went to the GE as directional (`lit_dir_thr` 1e9 since 2026-11-20), so the whole door got the
     light of its centre. Now a real point light when the light is inside the model's bound (`lit_dir_thr` 1.0; litdir.txt 1e9 = old).
  5. Wall lamp blown out, walls clipped: baked colours were multiplied by the largest factor of all cuts, spare cuts 59+ included
     (110 rooms). ps2body now leaves those out. NEEDS A RECONVERT: only r40b and r307 have it, in build/disc_hz (clone of
     disc_ps2only, pad 0x4E patched into all 164 rooms). Without it group 1 falls back to half the GameCube scale.
  Open: gun a little too bright in r40b.
- 2026-12-18: **Leon torn open close to the camera** (r30b, r307: head, jacket, gun). Cause: gameplay frames clip at 400 units
  (`dl_near_min`, needed by big ground triangles), the game at 100. Fix (`gx.c` `near_on`, `nr.h` `nr_draw`): when a character is
  that close, it and small rigid models (weapon) are drawn a second time for 100..400 into a reserved depth slice
  (57344..65535); the world keeps its 400 clip and 7/8 of its depth steps. One depth curve from 100 for everything was tried
  first: r307's coplanar walls speckled on the PSP. Real PSP, both rooms: Leon and gun whole, no speckle, 29.9 fps on and off,
  RENDER SETUP 13.1-13.2 vs 13.2 ms, +3868 triangles; GE time not measured. Known: the mode starts one frame late (a hard cut
  into a close-up can show one torn frame); one stray light pixel group on the r30b gun. `nearoff.txt` turns it off.
  PPSSPP, all 11 rooms the sweep showed torn (r204 r20c r212 r214 r216 r218 r21a r307 r30b r40b r50f): head whole in each;
  r212's jacket still has a jagged lower edge. Open, also seen without a close camera (r30c, r40f): a dark hole in the nape
  of Leon's neck.
- 2026-12-18 (dark rooms: PS2 colour factor on baked rooms, fixed). Same-view check: the PS2 door jump faces Leon
  the other way from the port's tour spawn (port shots with yaw + pi match the PCSX2 frames; refsweep pairs before
  this were different views). Port r30b / r214 / r202 luma 27 / 23 / 10 vs PS2 72 / 69 / 66; PS2 forced to x0.5
  gave 20 / 18 / 28: the port drew baked rooms at the PS2's x0.5 (GE 255 = 1.0, GS 128 = 1.0) and ignored the cut's
  factor. Fix: ps2body.PS2_FACTOR / lit_fmax: room colours x the room LIT's largest factor offline (ps2swap.BAKE_GAIN,
  set in room_file; billboards via lod_export get it too), LIT cut pad 0x4C / 0x4D = this cut's / the largest's
  tev_scale value + 1; light.cpp setEnv -> re4_bake_l (gx.c) = ratio; nr.h draws col & 2 doubled (frag_2x) with the
  ambient x re4_bake_l (lighting only when < 1 or a material colour: no GE cost added otherwise). After (3 rooms
  reconverted): r30b 55, r214 46, r202 24 (PS2 72 / 69 / 66). r202 still dark: Leon and the wall are lit by the
  torch on the PS2 (point light, dropped by bake_cut; the flashlight question). Lit models were already mapped
  (PS2_TEV, 2 x factor; 4 / 5 approximated as x2).
- 2026-12-18 (r214 smeared door, wrong wall panel: fixed, two causes). Probe: trisdump.txt frame now also writes the ID
  frame as shot_00000.tga (gx.c); the whole view was one SMD model (BIN 18). 1) gemodel._decimate (ST_KEEP / far lists)
  collapsed positions without looking at texcoords: the door's mirrored UVs (two leaves, t = -3 at the centre) lost the
  centre column and drew as streaks (plane quadrics see no error on a flat face). Now a collapse is refused when a moved
  triangle leaves its original texture mapping by more than GEMODEL_UV_TOL (0.03 of the texture); r214 +2.3 % near
  triangles. 2) PS2 TPL record byte 6 bit 0 (stored transposed) was undone for every TPL; baked room models sample the
  texture as stored (their parts carry flag 0x40 exactly on those textures: BIN 18 7 of 7). ps2body.smd_be: transposed
  back only for TPLs a lit model uses (Leon's hair fix of 2026-12-05 stays). Shots: door studded, ornate panel back.
  Also: the yaw that matches the PS2 view is not a constant (r202 +45, r214 about -90 from the tour yaw + pi).
- 2026-12-18 (r202 torch flame missing; placed room effects gone in 6 rooms: fixed). Cause: ps2body's EFF converter
  raised IndexError in ps2swap.ps2_mesh on an EFM model (r202: cannon debris) whose weight palette uses slots 11-16 with
  only 7 bones, so the whole EFF entry was dropped: SstSet found no table (owner d2, list 0) and no ambient effects
  (torch flames, smoke) started. The torch's own cEmTorch effect (kind 0x32) still ran but drew nothing. Fix:
  out-of-range slots map to the part's first bone (STATS bad_slot). Hit r119, r11e, r202, r31c, r50a, r518
  (grep "EFF:" in build/run/ps2rebuild.log; now none). The ME effect queue was ruled out (r2off bit 4: same).
  Leon by the torch was a silhouette: see the next entry (not a torch light).
- 2026-12-18 (r202 Leon a silhouette under baked room lights: fixed). Cause: bake_cut leaves out type 5 / 7 lights with
  0 < radius < ZONE_R (50000) as zones; r202's moon (type 5, radius 48174, EnableMask 0x41) is the only light on Leon's
  bit 0, so he got ambient only. The torch has no light in r202 (LIT: no point light; no esp11 light effect): the glow is
  in the baked wall colours. Fix (maintainer: characters only): kindid 0 models keep lightSetEm's per-model pick
  (setModel2) and natLightCompute's game light path (zones, point lights); scenery keeps the baked light.
  r2off bit 0x20000000: old (baked for characters too). Checked r202 / r101 / r30b vs PCSX2 (r101 Leon not white).
  Device A/B (village script, frames 2640-3240, dev_chl_on / dev_chl_off): frame 41.74 vs 41.78 ms, objTrans 2.58 vs
  2.22 ms (the per-character setModel2: +0.36 ms), render setup 18.10 vs 18.46 (noise). Device snapshots read
  build/disc_act until today: stale (ss_oc112.dat of Nov 26 crashed in calcTplAddr at the opening); snap_tpl/disc now
  -> disc_ps2only.
- 2026-12-18 (PS2 vs port sweep: the pairs before this were different views, every conclusion from them is void, also
  the 2026-12-17 "darker in 121 rooms" and the per-room luma lists). Causes, all in the sweep: (1) refsweep wrote the
  PS2 spawn angle to pG+0x3C; PS2 Vecs are 16 bytes, NextY is +0x40, so Leon faced yaw 0 in every room. (2) The port
  side was turned by pi to make up for it. (3) The port tour carried Ashley, lost life and story flags from room to
  room. (4) After a restart shots were saved under other rooms' names; an opening event can swallow the next jump
  (r207 -> r214). Fixes: +0x40, no pi; compat.cpp re4_test_fresh loads a copy of the new game's save image at every
  scripted ROOM jump; each shot logs room + pose ("pad: shot"), PS2 side pose.txt (PS2: pPL pos +0xC0, yaw +0xD4; pG
  camera position +0x180, target +0x190); the sheet pairs only shots whose cameras are within 300 units. r202 camera:
  PS2 -6184 1750 2, port -6184 1750 1.
  Full run (build before the near-camera fix): 162 of 164 rooms shot, 80 pairs with the same camera
  (build/refsweep/sheet_00..09.jpg), 82 rooms with another view (events), r313 / r314 no shot. By eye, port vs PS2:
  (a) Leon and the gun too bright, lit side washed out, in most rooms; in some the gun is black (r204, r216); (b) scenery darker
  with more contrast, PS2 haze missing (r109, r315, r511, r40a); (c) flames and lamps blown out to white discs (r208, r312,
  r506, r307's door window); (d) far scenery missing (r103 / r505 house, r504 village, r21b, r322 / r328 sky); (e) r108 and
  r219 in a letterbox with black bars. Leon torn in r204 r20c r212 r214 r216 r218 r21a r307 r30b r40b r50f (near-camera fix).
  r314 halts in model.cpp(1907) "SmdSet() OLD version 00" (ROOM_ARC_PTR 0xffffffff); r313 stalls after the room line; r330
  stalled in pass 1, shot in pass 2. r51e..r534: at the origin, test rooms by the look, not judged.
- 2026-12-17 (GS dump r202 / PS2 colour scale). `port/tools/debug/gsdump.py` now keeps per-vertex ST/UV. PS2 dumps
  build/pcsx2/r202.gs.zst, r101.gs.zst (single frame, Tools > Save Single Frame GS Dump). The SLUS has a name table at
  file 0x2925c0 (entries hash, name ptr, address; 974 names). Findings:
  1. PS2 calc_src_col (0x25c490) turns the cut's tev_scale into a colour factor: groups 0 / 1 take gxCsScale
     (0x32ab58): 0 x1.0, 1 x2.0, 2 x4.0, 3 x0.5, 4 x0.75, 5 x1.5; groups 2-4 x0.5, 5 x1.0, 6 x2.0. The PS2 LITs use
     4 and 5 (r202 [5,4], r503 [5,5]); the port's cLit::versionUp clamps them to 2 (x4) and NatModelRender knows only
     0..2. Baked room models (group 0) ignore the scale in nr.h. PCSX2 A/B in r202 (forcing gxCsScale): luma 27.8 /
     49.1 / 69.6 / 85.6 for x0.5 / x1 / x1.5 / x2: the factor matters on the PS2. Not fixed yet: the PS2 group table
     runs at half the GC one (g4 0.5 vs x1, g5 1.0 vs x2), so the port mapping needs a same-view check first.
  2. Not the cause of the dark rooms: r22b and r30b both run x2.0 live, r22b matches, r30b is 7x darker. The sweep
     pairs do not show the same view (r30b PS2 at the door, port down the corridor; r22b port at 0,0,0), so the
     per-room luma numbers above are confounded by camera. Next: shoot the port at the PS2's player position / yaw.
  3. PS2 contrast filter (contrast__8FILTER00, 0x20d8c8) is off in r202 (filter level 0 live): not the cause.
     PS2 cLight objects live in a 0x130-byte pool (r202: 0x17022e8 + k x 0x130, vtable 0x3bdeb8); live env copy at
     0x425aa8 (PS2 env layout, AmbientScr +0). Ambient forced to 0: luma 64 -> 49; light intensities 0: dark tones
     64 -> 59, p10 19 -> 2.
- 2026-12-17 (PS2 events). Correction: the PS2 disc HAS the events: BIO4MOV.AFS 121 + BIO4MOV2.AFS 38 `.evd`, each
  with an `.sfd` of the same name (movinfo.dat). 156 are little-endian "movie events" in the GC EvtHeader / EvtPacket
  layout (packet ids 0 BeginEvt, 6 Cam, 15 Str, 17 Mes, 26 EndEvt, 27 EndPac, 32 SetMdt; cams .fcv + .mdt inside,
  no models: the picture is the sfd); 3 are big-endian real-time events with models (r100s99, r117s90, r317s15).
  Size chains check on all 159. Test: PS2 r300s00.evd copied unchanged to disc_act/evd, prep.py no longer refuses
  .evd, event.cpp SetEvt tag check made endian-free (memcmp "event"): r300's event runs (cameras, `EvtSndStrPlay
  (1)-(103)`), models missing (`GetMod … evm4000`, expected), the next room jump works. Open: play the event's sfd
  (PS2 shows the movie over the event). Movie size in the current .mvd format (~0.57 MB/s): main game BIO4MOV 77 min
  = ~2.6 GB; BIO4MOV2 (r5xx Separate Ways, adaend_m, demo1, 2 r4) 37 min = ~1.3 GB.
- 2026-12-17 (iTask hang). r21a (from r219, reproducible), r300 / r318 (sweep stalls since 2026-12-06): the room went
  blank (letterbox, 0 tri), later jumps ignored, Rno0 2. Cause: prep.py's TaskExit fix stored the exiting task in the
  global pCTask (`pCTask = t`). An iTask (slot 4, the em2a load) can exit while the main thread schedules (pCTask MAIN);
  the stale pCTask = &Task[4] made the next task's TaskSleep write TASK_SLEEP into slot 4 (thread already moribund), so
  slot 4 stayed busy, every iTaskExec failed ("TASK DON'T EXEC : level 4") and the load never finished. FIXED: TaskExit
  uses the task locally, never writes pCTask. Also: iTaskExec resets iTask_exec_flg when the slot is busy (a flag left
  at 1 blocks every later load; dvd Watcher retries) and read.cpp retries iTaskExec(decodeData). r214-r21d chain clean
  in PPSSPP. compat.cpp logs `pad: room jump state pl … rno …` per test jump.
- 2026-12-17 (r207 crash). PPSSPP segfault (JIT) 1 s into r207; IR core: read at 0x7b030008 in MemCheckHeapEnd,
  called by the port's 120-frame `mem:` report (gx.c glue_gx_present) walking a heap a load task was changing. Would be a
  bus error on the PSP. FIXED: the report uses re4_mem_heap_end_safe (main_mem.cpp, cells checked against the heap
  range, 20000-cell cap).
- 2026-12-17 (tour r206-r411 after both fixes, PPSSPP). r207, r21a, r300, r318 pass. Left: rooms whose opening event
  has no evd (cutscenes cut, STATE.md item 5) stay in a half-run event: r300 (r300s00: Leon not drawn, walk ignored;
  the next test jump then spun a task thread with the game thread suspended), r31b (r31bs00: heap 11 current, heap 4
  suspended at the next jump, so r31c's em39 (3.9 MB) did not fit, r31d's room alloc failed, HALT read.cpp(82)).
  Test jumps over a stuck event cause the follow-on hangs; the root is the missing events. r333 movie room 0 tri.
- 2026-12-17 (room sweeps). Device sweep (one boot, debug ROOM jumps, scratchpad driver; r100-r106 all 29.9 fps,
  CPU 33.3 ms, no enemies checked) stopped twice: r103 (whole log silent after walking, no exception, no hang dump;
  unexplained, possibly USB host) and r107 (bus error in ShdInit). r107 FIXED: the PS2 SHD of r107 r10c r10d r10e r118
  is an older LE layout (version 0x10 / 0x20), ps2body KEEP passed it through, conv swapped it, ShdInit followed a
  0x50000000 table offset. ps2body now drops a SHD that is not in GC form (SHD feeds only projected shadows, which
  need the A8 copy the port lacks); the 5 converted rooms in build/disc_act had the SHD tag blanked in place.
  PPSSPP sweep after the fix (120 rooms, 3 shots each, build/run/ppsweep, sheets build/run/ppsweep_stage1-4.jpg):
  117 ran. Stalls: r300 and r318 (re4_game ready, spinning, since 2026-12-06), r207 (game alive at 28.8 fps, 14 draws,
  no osd: line: a screen, not a freeze). Jump never happened: r20a, r402 (osd still r101, 0 tris). Visual defects to
  check: white blocky patches (r100 / r10c sky corner, r404 top right, r40a window), r228 light-blue slabs, r331 white
  jagged streaks by Ashley's hair / light shafts, r333 brown rectangle (in-game movie not drawn), r10e dark wedges at
  the left edge, r10b Leon overbright. Log: 37 rooms "DC.setData failed [evd/...]" (cutscenes, STATE.md item 5).
- 2026-12-17 (PSP only, crash entering r30c: "Address load" in R30cInit): seven game files read the room id as
  `*(u16*) &pG->stage_no`; prep.py makes G_ROOM_ID `pG->room_id` and on the little-endian PSP stage_no is the odd byte
  (0x4F9D), so the halfword load faults on the PSP and gives a byte-swapped id in PPSSPP (r300, r317, r30c, r206,
  r209, r213, t_esp/db_port). All now use G_ROOM_ID (decomp/ edited). In PPSSPP those rooms had read the RSF room
  flags of a wrong room id (stage and room swapped): their room / event flags behave differently from now on. PSP run maps2: r204 then r30c by door jump, no
  exception, to frame 2160.
- 2026-12-17 (PSP 2D tour, clean build + codec fix, run tour1): codec, aim, inventory, village map, options drawn, no
  HALT; HUD ammo digits / health ring / "Leon" plate clean in the aim shot (no ghost strokes, no squares). Map screen
  after a door jump to r204 / r30c shows the village map: by design (ss_map.cpp getStageNo follows the Scenario_flg
  chapter bits, which a door jump does not set); castle / island maps still unchecked (need SCF_ST2_IN / SCF_ST3_IN).
- 2026-12-17 (FIXED, PSP only: codec ghost band): cause: on the PSP a CLUT loaded after a DXT texture was bound is
  sampled as entry (index | 2) by the next T4 / T8 draws (old palette shots: red 0->64, 32->96, 64->64: OR, not +2).
  The codec's glow (T4 c06ce7e8) is bound after the DXT1 background and three 5650 EFB-copy binds; entry 1 (alpha 2)
  became entry 3 (the bright core). Fix (gx.c `ge_clut_pre` / `ge_tex_mode`): a DXT bind marks the state and drops
  the cached CLUT; before the next CLUT load a T8 texture set (mode, image, flush, sync) clears it. `staticoff.txt` 8 =
  old path. PSP runs (codec script, frame 300 SHOT, mean of rows 120-130 x<170; PPSSPP 29.2): base 88.8, fix 29.1,
  fix + staticoff 8 88.8. PPSSPP: frames identical, CPU +0.00 ms (pppair dxtreset2). Device CPU cost not measured (one
  extra CLUT load + 4 commands per DXT->CLUT switch). Device tests on the way, all band 88.8 unless noted: one mip level
  (gxdbg 1000), TexFlush + TexSync after the bind, nearest filter, the T4 unswizzled from RAM, CLUT reloaded twice, CLUT
  from a new address, a dummy CLUT load first; band gone: the glow as 8888 (no CLUT), no DXT1 binds at all, a T8 set
  before the CLUT load. No-ops (sent the same command as base, glow tfx is 8): doubling off, TCC RGBA. A reset placed
  after the CLUT load or cleared by the 5650 binds did not work. Other T4 / T8 draws after DXT ones (world, HUD) may
  have had the same fault (not observed: the off run tour1off frame 720 was a black fade). No raw TFMT writes outside
  ge_tex_mode (grep 0xC3). Device cost to measure: staticoff 8 vs default, rapid route.
- 2026-12-16 (FIXED 2026-12-17, entry above; PSP only: codec ghost band): a pale wavy band in the top-left
  240 x 136 of the codec screen on the real PSP, absent in PPSSPP. Found so far (all on the PSP with frame-exact
  `SHOT` captures at frame 300, script: 120 START, then codec): the band is ONE draw, the 17th textured 2D bind of the
  frame = the codec's glow quad (`bat_flush`, gx_imm.h): texture key c06ce7e8, 128x128 4-bit + 16-entry palette
  (`tex_bind_native` T4 path), blend SRC_ALPHA + ONE (GeMode src 2 dst 11), colour 61c3e1ff, quad from screen
  (-79,-87) to (270,134), drawn right after the 512x360 DXT1 background and three EFB-copy binds. With a colour-coded
  test palette the PSP shows palette entry (index OR 2) over most of that quad (1->3, 4->6, 5->7, 8->a, 9->b, c->e,
  d->f; entry 3 is the bright core colour, entry 1 is alpha 2 = invisible: hence the band); PPSSPP shows the true
  index. The same texture drawn earlier in the frame with SRC_ALPHA / INV_SRC_ALPHA (bind 2) looks right.
  Ruled out on the PSP: texture bytes (CPU view = physical RAM = VRAM copy, 0 of 8192 differ), palette words
  (identical to PPSSPP), palette not flushed / not reloaded (forced `sceGuClutLoad` per bind: band stays), EFB copy
  (`noefbcopy.txt`), VRAM textures (`novram.txt`), blending off (`gxdbg.txt` 2: stays), stale address-keyed texture
  caches (below), today's staticoff items (`staticoff.txt` 7). The list of 2D binds of the frame is identical on
  both. Not tried: (a) `sceGuTexFlush` / a dummy bind between the DXT1 background and the T4 glow; (b) the glow as
  T8 or 8888 (one texture, to see if it is the 4-bit path); (c) `sceGuClutMode` sent on every T4 bind (it is only
  sent with a palette change; an EFB-copy bind sets `ge_clut = 0` but something else may change the CLUT mode on
  hardware: check every `sceGuClutMode` in the glue for shift/mask != 0, 0xff); (d) the three EFB-copy binds before
  it (5650 texture in VRAM with TexScale 240/256) skipped via a bind limit; (e) the draw without the off-screen
  part. Method that works: a per-frame limit on `imm_bind` calls from a switch file plus `SHOT` at frame 300.
- 2026-12-16 (texture caches keyed by address, kept, not the ghost's cause): `glue_tex_range_written` (gx.c; called
  by dvd.c `read_entry` and io.c `ARQPostRequest` after data lands in memory) queues the range; `tex_written_apply`
  (gx_tex.h, at `frame_begin`) drops the VRAM / palette / mip / side / pair cache entries whose source lies in it.
  Its CPU cost is not measured on the PSP (runs only on frames with a read; expected near 0).
- 2026-12-16 (lessons): psplink `scrshot` is NOT frame-synchronised (half-drawn frames looked like a missing Leon):
  use the input script's `<frame> SHOT` (writes `shot_NNNNN.tga` next to the EBOOT, log "captured presented
  frame"). `nome.txt` and `noposeskip.txt` each hang the PSP after frame 481 of the codec script (black screen with
  HUD; log build/run/dev_b_nops_hang.log: "ge list state 2 drawsync 2, me stall"); the default configuration
  passes. Not investigated. conv.py / ps2body.py now know the tags MAP (nested body) and MHT (as SAT).
- 2026-12-16 (map screen empty; user: "the map is not being rendered"): two causes. (1) `DVDCancelAsync` (dvd.c)
  returned 0 without the callback for a block with no read in flight. The file screen cancels its page texture read
  (`SS/eng/f03a.tpl`) between two pieces; the request then waited in `readCancelWait` for ever and held the DVD queue,
  so every later background read never started (the map's `SS/cmn/map_objN.dat`). Fix: callback at once, as the SDK
  does for an ended block. (2) the rooms inside `map_obj*.dat` are bodies of their own (PS2 tag `MAP`: BIN.. MHT MHT)
  and no converter went into them (`HALT model.cpp(1907)`, "not a model"). Fix: `ps2body.py` serves
  `ss/cmn/map_obj*.dat` from the PS2 disc (tags `MAP` = nested body, `MHT` = SAT layout), `conv.py` `ENTRY["MAP"]` /
  `ENTRY["MHT"]`; reconvert: `conv.py ps2 --out build/disc_act --only "ss/cmn/map_obj*"` (25 files; the old GC-derived
  files are in `build/ss_cmn_bak1216`). Checked: village map with rooms, doors, markers in PPSSPP and on the PSP.
  Other areas' maps not looked at. The same queue stall may have held other background reads; none identified.
- 2026-12-16 (PSP only, crash on opening the inventory): `seCtrlPauseOn_sub` (snd_iss2.cpp) and snd_str2.cpp read the
  voice address pair as `*(u32*) &currentAddressHi`, an unaligned load (offset 0x1AE): address exception in thread
  `re4_ax` on the device, silent in PPSSPP. Fix: the two u16 halves joined. Checked on the PSP (inventory opens).
- 2026-12-16 (white sky behind the fog wall; user: "distant fog has so many artifacts"): past the W1 draw distance the
  background was pure white, with the fogged houses and tree crowns as beige cut-outs on it. Cause: the game clears
  black and adds the fog colour as a full-screen quad (the sky fill). With a fog ramp or cut the port clears to the fog
  colour already (gx.c frame_begin), and ge_imm_fill folded the sky fill into that clear by adding it: 2 x fog colour
  (5a6c71 -> white after the filter). The skip for this case sat after the fold and never ran. Since W1 (2026-12-14) the
  ramp is on in every fogged room. Fix (gx_imm.h ge_imm_fill): the fold leaves a fog-coloured clear as it is; the skip
  also covers fog_cut_on. PPSSPP rapid route frame 700: band x 85-315 y 65-100 was 255 255 250, now the fog colour.
- 2026-12-16 (HUD name "K/Leonr"): the PS2 life meter table (core.dat, 54 units) has six name plates, ids 0x40..0x45;
  the GameCube table had three. LifeMeter::roomInit hid 0x40..0x42 only, so 0x43..0x45 drew over "Leon". Fix
  (cockpit.cpp): all six hidden, the one for pl_type shown (3..5 -> 0x43..0x45 is assumed, not checked against the
  PS2 code). The earlier guess (STATE glitch triage: core.dat conversion, texture cells) was wrong. The life meter on
  the inventory / files screens is the game's own behaviour (sscrn.cpp clears DPF_COCKPIT there).
- 2026-12-16 (staticoff.txt, three code-read items from a second session, bit set = old path): 1 = L1, GE light
  registers kept between draws (ge_lit_set compares the draw's bound too; all infos of one model share the first
  info's bound); 2 = M1, 4x3 matrix words written inline (ge_matrix43) instead of sceGuSetMatrix; 4 = P1, the world
  pass before the IK covers only the IK chains and their ancestors (model.cpp re4PartsWorldCalcIK). Also atan2f in the
  aim code (pl_handgun, pl_grenade, wep14, wep17, pl_wep, em10: the double atan2 was soft-float) and gemodel.py
  GEMODEL_NOSPLIT_SPLIT (off, untested). Device (dev_st1, rapid route, enemyoff 4): on 40.979 / 40.983 ms, off
  (staticoff 7) 41.008 / 41.001: -0.02 ms. PPSSPP frame-exact shots (5 frames): P1 alone identical to old; all on
  differs in 440-1374 px by up to 18 levels (L1's shared bound is the suspect; L1 / M1 not yet isolated).
- 2026-12-16 (effects, round 5): grouping effect sprites by texture with an overlap check was 0.11 ms (rapid) and
  0.18 ms (shooting) slower on the device; reverted. No exact grouping left to build.
- 2026-12-14 (concession plan, maintainer lifted the exact-PS2-look rule). Device dev_a2: 56.7 ms a
  frame, GE busy only 8.7 ms (gebusy), so the CPU is the whole gap. Ranked levers: enemy cap (-6 to -8), world render
  (ME clip fallback, draw distance, prebuilt cell lists; -7 to -10), effects budget (-3 to -4), fibers, small items.
- 2026-12-14 (frame plan A2 / A4): A2 built: a Ganado beyond 12 m, not attacking, on the ground, in no special move
  runs EmAtCheck + SatMgr.check every other frame, staggered by id (em10.cpp cEm10::move, em.cpp em_far_phase; r2off
  0x1000000 = every frame; log `em: far half X of Y`). PPSSPP rapid route: 480 of 1320 passes skipped per 120 frames,
  no crash, 29.9 fps. Device dev_a2 (rapid route 840-1200, twice each): 56.71 / 56.65 ms on, 57.69 / 57.67 ms off
  (r2off.txt 1000091) = -1.0 ms; player checkpoints identical. Off vs dev_oc 58.18 ms: -0.5 ms from the 8-room reconvert. A4 not built: enemies past 8 m already draw 30 % far lists and the GE waits 0 ms, so a lighter mesh saves
  at most ~0.2 ms CPU.
- 2026-12-11 (CPU clipping on PS2 data, device dev_gd / dev_ck / dev_oc, rapid route 840-1200, PROFMOD=none, each twice):
  CPU clipping was the top hotspot (cpusamp: me_clip_run 9.0 %, cv_put 3.1 %, ~15 % with helpers). Three changes, each kept:
  guard planes at the GE window (nr.h NR_GUARD_X 8 / NR_GUARD_Y 14, was 5 x both; r2off 0x8 = old): -0.2 ms;
  clip cells (`port/tools/cliptab.py` after gedup.py: big parts' clip index lists reordered into cells of <= 96
  triangles by median split, a box per cell at the entry's end, GeHead `small` bit 1; nr.h draws inside cells straight
  from idx, skips outside cells, clips only straddling runs; r2off 0x400000 = whole part): -0.7 ms, idx tested 4.4 M ->
  1.1 M / 120 frames, same image (7 OSD pixels); inline outcodes for cell jobs (me_task.c ME_OC, pd was 1.4 %): -0.1 ms.
  Village 58.97 -> 58.17 ms. Note: older device snapshots (dev_lt2, dev_gd) read `small` as a whole byte: run them on
  the backup pak only (build/ge_bak1211). cliptab also dropped 0.9 GB of unreferenced entries from ge.pak (2.4 GB disc).
- 2026-12-11 (red / green tree trunks, r101 and 7 more rooms): 136 PS2 room BINs with flag 0x10000000 (r100 r101 r20e
  r22b r400 r500 r504 r506; r101's dead trees r101_45..49) use the lit layout (V1 normal + adc, V2 s t 1 flag, a weight
  palette first) without flag 0x200. ps2swap.ps2_mesh read them as baked: UVs from the normals, colours from the STQ
  (blue 1, alpha ~0), so the near meshes were wrong and the baked billboards came out red / green. Fix: `baked = not
  flags & 0x10000200`. Done 2026-12-14: viewpaths, lod_export (build/lod_ps2_fix), bbbake (450 models), reconvert of
  the 8 rooms, gedup (ge.pak 688 MB, 111539 unique), cliptab (883 parts chunked, 5168 cells); backup build/ge_bak1211b.
  PPSSPP r101 start (frame 620): no red / green left. Open: r101_48 draws as a flat dark banded block (STATE.md 6.12);
  r533 (148 BINs) and r100_00..04 (72) use a 4-lane vertex (pos, normal, STQ, RGBA) that ps2_parts reads as 3 lanes.
  Tools need `/opt/homebrew/bin/python3` (numpy): `python3` on PATH is now /usr/bin/python3 3.9.
- 2026-12-11 (GameCube build removed, maintainer): `build/disc_act` (PS2 assets) is the only disc. PPSSPP `GAME/RE4PSP/disc`
  and `build/run/snap_tpl/disc` point at it; its 49 links into disc_snd were replaced by APFS clones. Deleted:
  `build/disc_snd` (GC-asset disc), the GC device snapshots, `build/{ref,cmp,cal,disc_cal,disc_diag,disc_ps2room,psp_1129}`,
  the GC viewpaths (`build/viewpaths` is now the PS2 set), PPSSPP `GAME/RE4Cloth`, and the Dolphin / GC-hybrid tools
  (compare.py, sweep.py, lightcal.py + its light_tune gains, r100_ps2_import.py, mac/dol_scene.sh, hidkey, sbs,
  `suite.py refs`). Tool defaults now write/read build/disc_act. The PS2 look is the reference (PCSX2). Still needed:
  the GC disc images (`re4.gcm`, `re4_2.gcm`): dvd.c reads them at boot and they are the source of the GC-only files.
  First device numbers on PS2 data (dev_lt2, r101 start, PROFMOD=none): 18-21 fps, CPU 48-54 ms, GE wait 0.

- 2026-12-05 (sprite deletion by owner): a two-level bitmap maps owners to candidate sprite slots. Ganado cleanup
  skips irrelevant live slots and applies the same filters and order when it finds a matching owner. `r2off.txt`
  bit `0x08000000` restores the live-pool scan for comparison.

- 2026-12-05 (exact SAT query reuse): floor rays and nearest visible waypoints reuse results for identical positions
  and collision filters while the scenario collision revision matches. Moving, enabling, disabling or replacing a SAT
  piece invalidates the answers. Effect collision is independent. PSP-2000 averaged 16.93 ms with the caches off and
  16.90 ms with them on, so they remain opt-in with `satcache.txt`.

- 2026-12-05 (wall sweeps and route visibility): the wall solver skips its second sphere sweep when the first
  finds neither a face hit nor an edge candidate. Boolean route probes stop at the first blocker closer than the
  endpoint. On PSP-2000, the saved pre-change build averaged 17.8 ms in EmMgr.move, the previous collision
  build 17.4 ms, and the latest build 16.9 ms on both rapid-route runs (frames 840-1200). Total frame intervals
  averaged about 44 ms on both latest runs. Player checkpoints and draw counts matched, with varying clip output.

- 2026-12-05 (enemy collision candidates): sphere SAT skips leaf blocks without the requested polygon class and
  reuses its sweep bounds between contacts. Cylinder pairs outside the combined radius skip the square root.
  PSP timings and the Media Engine batch remain pending.

- 2026-12-05 (enemy movement SAT): swept-sphere queries compute the attribute reject mask once and reuse signed
  plane distances for segment crossings. The triangle test loads the remaining vertices after the attribute and
  back-face checks. The rapid village PPSSPP comparison matched the frame-1000 combat image below the timing overlay.
  PSP timing is pending.

- 2026-12-04 (PS2 rooms: cut-out parts refused, nrbad why 27, trees missing over r10a's walls): PS2 room textures keep
  their alpha in the colour texture; the part's alpha_tex index names an unrelated texture (r101: mt 12 -> at 16, 32x32 vs
  64x32), so tex_bind_pair failed. Fix in nr.h: without a colour + mask pair the colour texture is bound alone, alpha
  tested. why 27 0 in r10a, +1063 tris.
- 2026-12-04 (PS2 data: Leon's hair like tentacles): pl_cloth.cpp drove the GC cloth joints (hair 65-85, jacket 86-109) on
  the PS2 skeleton, where hair is 5 joints (64-68) and the jacket tail 7 (69-75). Fix: Leon's hair / jacket tables and
  parameters from SLUS_211.34 (fn_00249938 hair, fn_00249a68 jacket, fn_00249b98 holster = GC); PS2 CLOTH_AT_SET is 0x30
  bytes (Ofs1 at +0x10, Ofs2 at +0x20). Bundle_num stays 4 (PS2 writes 0). Not yet ported: Leon costume 4 cloth (fn_0024a960).
- 2026-12-05 (PS2 data: Ashley / Luis / Ada cloth): pl_cloth.cpp uses the PS2 tables. Ashley hair 5 links (fn_00249ce8),
  costume 2 one link (fn_00249e20, then no skirt), skirt ring of 12 (fn_00249f28), no sweater on the PS2; ribbon and all
  At sets equal GC. Luis hair 8 links (PS2 stores Num 26 but fills 8). Ada: dress only, a 12-link chain 78..89 with 6
  volumes (fn_0024a850), no hair cloth. Checked: build + r208 boot at 29.9 fps; Ashley hair looks right in a run (user).
- 2026-12-05 (PS2 data: Leon's hair a dome/onion over a dark blocky head, fixed): the PS2 part bone lists name body
  joints (head parts_no), the GC weights index the model's own heads. Same for the body (parts_no = index), wrong for every
  multi-joint attachment: Leon's hair / head (16 heads, bones up to 68), hands (2 heads, bones 9 / 10), weapons, enemy
  heads, some room objects. Fix: ps2swap.ps2_mesh maps bones -> head index when a bone id >= head count and every id is
  a unique parts_no (models with duplicate parts_no are left alone). ~116 disc files reconverted (em, pl, wep, rooms).
  Also: conv.py no longer halves the colour + mask pairs of em/pl* (128 x 64 hair kept). Not the cause: cloth, pair bind,
  brightness, decimation (BASE_KEEP 1: same dome).
- 2026-12-05 (PS2 data: Leon's hair a lumpy dome, face sideways): fixed. Found with a PCSX2 single-frame GS dump of the
  PS2 game start (Tools > Save Single Frame GS Dump; parsed offline: GIF packets, uploads, per-draw TEX0/ALPHA/TEST).
  (1) The PS2 stores some textures transposed (TPL record byte 6 bit 0; 392 of 392 against the GC dims, hair, jackets,
  many Ganado textures) and the VU swaps the model's s / t: every GS hair UV equals the decoded (t, s). The decoded UVs
  are in GC order, so ps2_textures transposes flagged textures back. Leon's hair (GC 64 x 128, PS2 128 x 64) had its
  texture sampled sideways. The PS2 draws the hair with tex 0 alone (own alpha, bilinear, alpha test > 0, blend).
  (2) PS2 part bone lists and GC weight ids are both joint numbers (GC pl08 hair weights up to 83 with 33 heads; face
  {3, 4, 27, 28} = the PS2 face part's bones). An earlier same-day remap to head indices put Leon's face on wrong joints
  (turned sideways); removed. Leon near white at the game start (r101; hair 250, jacket 192; PCSX2 94 / 50): (1) the PS2 cLightEnv tev_scale takes 0..5, setEnv rejects > 2 and keeps gxCsScale {2, 2} = x4 (r101: 3). lit_be maps it to the GC value most paired cuts carry (ps2body.PS2_TEV: 0->1, 1->2, 2->2, 3->0, 4->1, 5->1; all rooms, PS2 vs GC LIT). Now hair 152, jacket 96. (2) bake_cut summed zone lights (parallel / ambient with 0 < radius < 50000; light.cpp: on a model only within Size.x + Radius) and folded the other parallel group into the ambient at 0.5: both out (PS2 vertex colours: Leon's floor 21/128 = AmbientEm, peak = the camera light alone); type 7 local ambient only without a parallel light. Probe: litprobe 3 (sk f 2.00 dbl 1 = x4).
- 2026-12-06 (device OSD 150-225k tris = counter bug, fixed): `me_cursor` (ME-side static in me_task.c, u32[2]) shared a 64-byte cache line with CPU globals (`me_st_tris`, `me_mode`, `me_worker`). The ME's write-back put stale values back, so `me_st_tris` was never reset and the OSD tri count grew by ~2k a frame; the CPU's write-back could also rewind the ME's arena cursor (possible cause of the intermittent device crash, not proven). Fix: `me_cursor[16]` aligned(64). Device dev_mecur: OSD 38k tris (nr 32k + ME clip 6k), matches PPSSPP. Real triangle load never changed; CPU 57 ms/frame (RENDER SETUP 26.9 ms) is the problem, GE wait 0. OSD log line now ends with `tri nr N me M`.
- 2026-12-07: codec heads (and the inventory models) ~3x too dark. Cause: two PS2-room lighting cuts also hit the sub
  screen's models: the baked room light (trans_lit.cpp LightBakedEnv) and the scenery ambient (kindid 2, sceneNoLights).
  Fix: both off while STA_SUB_SCRN is set; the models use their own lights (sscrnLightCreate). Codec face mean 27 -> 80,
  equal to the GX light path (gxdbg 80000000).
- 2026-12-07: enemy foot shadows only within 2.5 m of Leon. Cause: prep.py's "25 m" shadow limit compared against 6250000
  (2.5 m squared; units are mm). Fix: 625000000. Blob positions, depth and draw order were fine (probes, depth-always A/B).
- 2026-12-07: framebuffer 8888 (framebuffer.h RE4_FB32): filter00 glow/contrast banded on 5650 ("low quality video stream").
  Device dev_fb32b vs dev_fb16: +0.6 ms CPU (VT_EXTRA rebalanced so the village geometry stays in VRAM; first try +1.0 ms).
- 2026-12-07: enemy IK off by default (Leon and partner keep it; r2off 0x40000000 = on). Device ABBA: EmMgr.move -0.65 ms, frame CPU -0.4 ms. docs/performance.md.
- 2026-12-11: CPU clip fallback (nr.h nr_clip_part, used when the ME ring is full, ~9 parts a frame on the device) kept a 3000-vertex reservation (~60 KB) per part and never gave the unused tail back: the 256 KB vertex pool filled (device peak 255 KB), later parts drew unclipped and immediate sprites were dropped ("ge_imm: no room"). Fix: trim to the written vertices (r2off 0x800 = old). PPSSPP with nome.txt: pool 255 -> 85 KB, clipped parts 5 -> 10 a frame, warnings gone. D-cache writebacks over 16 KB now use WritebackAll (glue.h glue_wb, r2off 0x1000 = old). Device not measured (PSP off USB). Other survey items dropped with data: docs/frame-plan.md "Results".
- 2026-12-07 (later): enemy IK off broke enemy legs (pointing up; leg angles exist only as IK output). Fix: IK runs for all, enemies skip only the floor query (ik.cpp; r2off 0x40000000 = floor queries on). PPSSPP probe: 94 of 4800 bad poses before, 0 after. Device cost not measured. A4 enemy bone LOD added (motion.cpp, em15 > 8 m skips 10 face/spur bones; r2off 0x04000000 = off), not measured. STATE.md "RESUME HERE".
- 2026-12-06 (see-through village women): not the effects pass. ps2swap.gc_tpl collects the alpha_tex mask ids once per file, so in em15 (and ~40 other em/pl files) a colour texture at a mask's index in another TPL became I8 (alpha = brightness) and drew half transparent under blend mode 0. Found with skinned-only TCC_RGB (opaque) and a per-part bind log (fmt 1 as colour). Fix: a mask must be pure grey (PS2 masks have chroma 0; the misread colour textures 1.8-26). em/* reconverted.
- 2026-12-06: world part loop plane mask + packed part boxes (nr.h pbox): device RENDER SETUP -1.2 ms (part loop -0.95 ms), frame CPU unchanged within noise. C heap 12800 KB: the PS2 reconvert had 4 sidecar reads out of memory on device (missing models); now 0. docs/performance.md.
- 2026-12-06 (PS2 rooms 81 -> 56 ms on device, r101 rapid route): far billboards baked for PS2 rooms (lod_export.py ps2,
  viewpaths.py / bbbake.py PS2=1) and big PS2 room parts split into 2 m cells (ps2swap._cells, PS2_CELL). Cause of most
  of the gap: ~36 large parts a frame crossed the guard planes, overflowed the ME clip ring and were clipped on the CPU.

- 2026-12-06 (first device run on PS2 assets): PSP-2000 rapid route 840-1200, same binary: PS2 disc 81 ms a frame,
  GC disc 48 ms (RENDER SETUP 33.3 vs 10.8, EmMgr.move 25.4 vs 14.5). PS2 rooms have no far billboards, 7x CPU clip
  work, 32-bit / unmipped textures, LOD budget 1.00. Details: docs/performance.md "First device run on PS2-only assets".

- 2026-12-06 (PS2 data: scenery x2 too bright at r101): nr.h no longer doubles PS2 baked room colours (col 2). r101 near ground
  151 -> 78 (Dolphin 79, PCSX2 64 with its depth fog lifting it). PS2 textures (GS CLUT uploads) and stored colours (median 54 vs
  GS 63) match, so the doubling the GS modulate implies is already in the converted data somewhere (not found). r208 did
  not change and stays far darker than Dolphin (baked colours median 18 of 128; torches not drawn in the shot): open.
- 2026-12-05 (PS2 data: lights and torch fire, r208): three causes.
  (1) Hard white arcs over the arches: PS2 baked room meshes ignored the model colour (SMX MaterialColor, 0x11..0x3c on
  the light overlays). nr.h now multiplies it in (GE: no lights, ambient = colour, vertex colour as ambient material).
  (2) Hard-edged discs around lights: the ps2swap T4 registry was read only under --ps2, never in `conv.py ps2` image mode,
  so PS2 textures went DXT1 with 1-bit alpha. conv.py PS2_T4 turns it on. Soft-alpha textures up to 64 x 64 go RGBA8;
  larger ones in effect packs (ps2body.eff_be, gc_tpl soft_t4=True: the 128 x 128 glows) quantize with alpha
  (ps2swap.quantize_rgba) and go T4 on any path (T4_FX, conv.ps2_fx). core.das 4.04 MB. Tried: small soft effect
  textures as T4 too (core 2.36 MB): r208's torch stands, their flames and the aim laser were not drawn (cause not found).
  (3) (Replaced 2026-12-22 by the PS2 colour rule.) Pink, thin, gappy torch flames: the PS2 effect colours are GS values (128 = 1.0). esp_sub.cpp EspGeColor sets
  GE_DBL for every effect draw and doubles the alpha (torch: dark gaps gone, B < G). EspGeChanCol keeps colour x 1
  (untextured trails: GS has no x 2 there). Whole PS2 disc reconverted with the live T4 registry.
- 2026-12-05 (PS2 data: partner Ashley HALT in model.cpp(1907), "EspDataLoad():EffData [PL01] Invalid", then
  "MotSeqCtrl Invalid Seq. Frame" / "MotionMoveCore() Invalid parts" and a stop ~frame 720): em/pl11.drs is the PS2
  pl11.dat (125 slots) but the code read GC slots. Fix: decomp/src/pl11/pl11.cpp follows the PS2 pl11.rel (SNR2): body 4/5,
  head 9 + texture 8 (be_flag 0x40 except r20a/r20b), ot_type 7, hands 12..16 with texture 17, effects 20, face shapes
  111/112, m_pFace left unset as on the PS2. cSubChar (pl_npc.cpp SUB_MOT, pl_fall_ok) and emdoor.cpp subDoorKick read
  every partner motion slot GC + 3 (PS2 cSubChar::init loads 21/113 for GC 0x12/0x6E; fall_ok 65/107; door kick 45/46).
  Checked: r208 with Ashley forced in, no motion errors, frame 1800 at 29.8 fps. Not checked: pl14 (own SUB_ARC slots).
- 2026-12-04 (PS2 data: "AREA_HIT_DATA : AREA_TYPE[0] invalid." ~30,000 a run, from sceAtHitCheck): PS2 AEV records are
  0xA0 (GC 0x9C): 4 zero bytes at 0x5C, payload at 0x60; hide (18) has pos first. ps2body.aev_be repacks them (all 2,643
  records give area type 1-3). Six st3 rooms (r313 r314 r322 r323 r324 r328) were missing: their ITM is an empty
  big-endian one; itm_be passes it through.
- 2026-12-04 (PS2 sound: SE 63 / 127 / 191 looping, no music, no codec voice): (1) PS2 SEQ keys are {u8 Free, u8 Se,
  u16 Frame} LE (PS2 cPlayer::seqSeCtrl fn_002474e0 reads Se at +1, Free & 7 at +0); GC is {u16 Frame, u8 Se, u8 Free}.
  The frame's fraction byte was read as Se. Fix: ps2body.seq_be (Leon's keys live in em/pl0a.drs, not pl00). (2) The PS2
  disc runs from files.idx (no GC FST), so bgm/bio4{bgm,evt}.sbb had no entry and Snd_str_req stopped at "SND: File Not
  Found": no stream started (music and the codec voice, evt 152 = comm1_tsuika2.adx). Fix: ps2bgm.py writes 2 KB
  placeholders (mus.c does the reads). Also new: ps2body.etm_be (ETM archives), uwf_be (PS2 UWF 0xA0 units), empty EFF id
  tables. Music: PS2 ADX 48 kHz stereo -> 44.1 kHz VAG .vgs (ps2bgm.py).
- 2026-12-04 (Leon's arm missing, ammo HUD cycling, r10a grey; PS2 room data): r101's PS2 archive has no obj00 model
  pair, so R101Init's SetObj00 got a non-model and gameRoomInit spun in notBinData (arm never posed, HUD never set up).
  Fix: room code indices from the PS2 rels (r101, r100, r30c, r206, r30f, objBull.cpp; STATE.md has the list),
  `port/tools/debug/arccheck.py` finds sites whose PS2 entry tag does not fit. r10a grey = NaN camera: PS2 CAM keys are Vec4,
  repacked to Vec3 in ps2body.cam_vec3. ITM converted (ps2body.itm_be).
- 2026-12-04 (PS2 actor alpha parts refused, nrbad why 27): `ps2body.body_be` built TPLs without the alpha_tex mask set, so
  masks stayed CMPR and nr's colour + mask pair failed. body_be now collects masks from its BINs like `ps2swap.build_body`.
- 2026-12-04 (PS2 room ground garbled + world dark, fixed in the PS2 path): PS2 room/SMD BINs (header flags without
  0x200) carry V1 = (s, t, 1, adc) and V2 = baked RGBA vertex colour (128 = 1.0), no normals; ps2swap read V2 as UVs.
  Fix: ps2swap.ps2_mesh reads that layout, normals from faces, colours into the BIN colour array, BIN flag 0x08000000;
  gemodel writes GeHead col 2; nr.h draws col-2 meshes with lighting off and colour doubling (NR_VCOL). Also: PS2 ITA
  records are 0xB0 (Vec4 positions), repacked to GC 0x9C in ps2body.ita_be (the plain swap hung the r103 load).
  Mishap: build/disc_snd/st1/r103.das(.ge) was overwritten through a symlink in build/disc_diag; restored by a GC
  reconvert of that file (rm symlinks before cp into test folders).
- 2026-11-28 (r102 full-screen ghost, fixed): the whole frame showed a shifted double while walking (device and PPSSPP).
  Cause: all game effects share one temp buffer (TmpBuf.cpp GetDrawTmpBufAddr). IdShimmerTrans made a colour copy there
  (glue target cp_owner), then Filter03GetEFB copied depth (fmt 0x27, not made on the PSP) to the same address; imm_bind
  matched the address to the colour copy, so filter03's five offset blur passes drew the frame back over itself.
  Fix: gx.c GXCopyTex clears cp_owner when a copy to it is not made (filter03 draws are skipped again, as before the
  shimmer). Check: PPSSPP r102 frame 1760 equals the noefbcopy.txt frame bit for bit (mean diff 4.36 -> 0.00).
  Also reverted: t4_find takes vram_tex again (not vram_tex_any; the mip-in-VRAM change is the dev_mip103 freeze suspect).
- 2026-11-28 (perf round 5): T4 mip levels were never used: the sidecar blob puts them at +68 (never 16-byte aligned) and
  vram_tex refuses unaligned sources, so t4_find dropped every level (counter "T4 without levels: VRAM full"). Fix: gx_tex.h
  vram_tex_any(src, size, 1) copies them to VRAM anyway (PPSSPP r100: 29 -> 0 textures without levels, no-mip verts 116k -> 86k).
  Colour + mask pairs can convert to swizzled T8 + 8888 CLUT (texconv.pair_t8, conv.py PAIR_T8=1, glue psm 5): device r100
  -0.6 ms with half the pairs. r100 profiler-off is 67 ms and GE bound (the 47.4 ms round-4 run did not reproduce).
  Device: the mip fix froze dev_mip103 at the r102 load (cause unproven; suspect t4_find on the immediate path, now guarded
  with !vt_imm, untested). PAIR_T8 defaults to 1. Round paused; disc_snd is still the pre-round-5 disc.
- 2026-11-28 (perf round 4): GX-mipmapped 3D CMPR textures now also convert to swizzled T4 (conv.py `T4_GCMIP`, default on;
  cause of the r100 DXT1 load: only single-level CMPR took the T4 path). Device r100 GE time 62 -> 37 ms. build/disc_snd is
  not reconverted yet. Device frame A/Bs need `PROFMOD=none`: cpusamp adds ~20 ms to r100.

- 2026-11-28 perf round 3b (docs/performance.md "Perf round 3b"): gx.c `gewait:` log (wait per site, GE FINISH tail,
  list state at phase marks). r103 and r100 are GE bound: the r103 frame list is drawing at 92-100 % of the phase marks;
  the 5-9 ms swap wait is GE load, not serialization (kick_flush at the marks: neutral, kept). Next lever: static room
  geometry on the GE. The title GXCopyTex GE hang came back once (dev_b100, frame 159); after the copy clear-sprite vertex fix
  (12 -> 10 bytes) 5 of 5 device title runs passed (link to the hang not proven).
- 2026-11-28 perf round 3 (docs/performance.md "Perf round 3"): kept EspTrans reorder, setModel2 light-hit copies (device swap
  -0.32 ms, CPU 0.00), 64-byte getPos cache entries. Rejected and removed: light pre-selection (+0.95 ms), natLightCompute hot
  copies (+0.38 ms). Next: Hermite keys offline, EmMgr / objTrans trees, r100 GE fill.
- 2026-11-27 r100 CPU halved (device dev_sq2s_1127 vs dev_r100s_1127; docs/performance.md "Render step 3"): every game `sqrtf`
  (libc/math.h inline) ran double Newton steps, all soft-float (35 % of r100's samples, clothTrans the biggest caller); now
  `sqrt.s` for normal finite x (prep.py PATCHES); denormal / inf inputs keep the original double steps. Device GE hangs (game thread on the draw-sync event flag 00c8a17d): the ones with gesig.txt
  were gesig's own GE SIGNALs (two a few commands apart lost an interrupt; gesig now samples NOP markers, 2026-11-27 late).
  Title hangs right after a GXCopyTex (dev_sqrt1 runs): likely cause found 2026-11-28 (copy target in the upper 2 MB eDRAM, moved; see the 2026-11-28 entry); on a hang
  glue_ge_hang_dump logs both list buffers' states ("hang:" lines). frame_begin now also waits for a list buffer still
  on the GE before reusing it (a guard; 0 waits seen). setModel2's per-frame light
  table now covers rooms with more than 64 light works (r100-r103 have 100; setModel2_full was 7.3 % of r103), ltabv check 0
  mismatches. r100: CPU 78.8 -> 38.8 ms, 8.6 -> 10.2 fps, now GE bound (GE wait 58.6 ms).
- 2026-11-27 late: the in-game movies r214_ev (213 frames), r229_ev (141), r333_ev (217) play to the end in PPSSPP
  (decoder never late; mid-movie captures non-black). Test hook: movsub.txt in the game folder (a movie name) plays that
  movie in place of any other, e.g. the New Game opening route (port/glue/mov.c). ending / adaend not run (6476 / 2699 frames).
- 2026-11-28 Title GE hang fixed (gx.c gu_init, gx_tex.h VT_BASE): the GXCopyTex target (240x136 5650) sat at the texture
  arena's end, eDRAM 0x24E000 with the 4 MB enabled, so the GE rendered into the upper 2 MB. Device dev_mf100t_1128 hung in
  the GE at title frame 159 right after a copied GXCopyTex (fmt 6); the bounded waits logged it and the PSP stayed alive
  (list drawing, not at a stall). Same place as the dev_sqrt1 title hangs and the dev_g7103_1127 freeze. Now the target is
  right after the depth buffer (RE4_FB_END) and the arena starts CP_BYTES later (same size and end); every GE render
  target is in the low 2 MB. Device title passes with the fix: 4 of 4 (dev_cp100_1128, dev_cpt1..3_1128), 0 GE timeouts,
  the frame-159 copy made each time. Before the fix some runs passed too (dev_lq_1127), so good evidence, not proof.
- 2026-11-28 r100 with the mip filter (dev_cp100_1128, title route of dev_lq_1127, frames 6240-6600): swap 98.5 -> 67.4 ms
  (10.1 -> 15.0 fps), CPU 39.5, GE wait 26.9. r103 same build (dev_cp103_1128): 76.7 ms, CPU 67.3, GE wait 8.3.
- 2026-11-28 Mip filter on by default (gx.c mipf_on; nomipf.txt = off): textures that carry mip levels sample them
  (GU_LINEAR_MIPMAP_NEAREST), as on the GameCube. Device r103 (dev_mfd103_1128 vs dev_nmf103_1128): swap 96.5 -> 73.6 ms
  (10.5 -> 13.7 fps), GE wait 37.1 -> 6.1; picture mean |diff| 0.8 / 255. r103 is now CPU bound (66.6 ms).
- 2026-11-28 Hang safety (after two device hard freezes, dev_g7103_1127 and dev_g6103_1127: psplink dead, power cycle;
  both ran a gecycle probe + the gesig sampler on the ME worker; cause not proven). Every GE wait is bounded (gx.c ge_wait,
  1 s, polls the list state; on a timeout an error line + hang dump, then the frame goes on; no sceGeBreak: it spins in the
  kernel). me_lock waits 300 ms; me_dead stops the ME worker (quit, 50 ms for the ack) before it rewrites pending
  sublists; quit is written in ctl's cached copy too (a dirty-line eviction undid the uncached store); the ME skips and
  counts jobs whose output lies outside VRAM / user RAM ("ME bad jobs"). Tests: getimeout.txt / medead.txt (frame) force
  the fallbacks (PPSSPP: game runs on). Rules and sources: docs/me.md "ME and GE safety rules". Device dev_safe103_1128:
  clean, 0 timeouts. Device A/B dev_nl103_1128 (genolight.txt): GE lighting off changes nothing in r103 (96.6 vs 96.5 ms
  swap): the static GE cost is fill / texture or fetch, not lighting. gecycle and gesig stay off on the device.
  Sleep: the ME library's default suspend handler (unbounded spins) is replaced by bounded own handlers in
  me_worker.cpp (stop the loop, bounded ack wait, ME held in reset; wake = cold boot into the loop). Untested on the
  device: needs the stick test (sleep / resume).
- 2026-11-27 late GE split (device, sampled gesig; docs/performance.md "GE split"): r100 GE busy 95 ms a frame, r103 ~92;
  static room geometry 69 / 67 ms of it, particles 14 / 9, skinned < 0.1. Both rooms are GE bound on statics; the vertex vs
  fill split is not measured: both gecycle runs froze the PSP (2026-11-28 entry; gecycle 6 = 1-pixel scissor, 7 = untextured
  statics, labels were swapped before).
- 2026-11-27 Movies play (route b, no firmware codec; works with the ME worker and in PPSSPP): avconv.py converts every
  movie/NAME.sfd offline to NAME.mvd (port/tools/mvconv.c: GE DXT1 512x272 frames, conditional block replenishment, zlib of
  frame XOR previous) + NAME.vgs (VAG 44.1 kHz on mus.c's movie slot 4); port/glue/mov.c inflates and XORs on a thread into a
  ring of 4 textures, paces by the audio clock and draws one GE-native DXT1 quad from RAM (TexObj desc bit 30). sofdec.cpp
  calls it (prep.py). build/disc_snd/movie 355 MB (demo0 = demo1 on the disc). New Game now starts in r120 (the retail start:
  opening movie, then r100; was a jump to r100). PPSSPP: title demo and opening play to the last frame and return; device
  (dev_mov1_1127, title demo over host0): 1840/1840 frames, 60 fps, 0 audio underruns. Fixes on the way: mov.c's TexObj was
  0x1C but GXInitTexObj writes 0x20 (clobbered the file handle); the existence check used the FST name (.sfd), which the
  installed asset tree does not have (now re4_mov_exists checks the .mvd); audio can end one frame before the video (the
  opening waited for ever on frame 2278).
- 2026-11-27 ROOM 102 "hang" fixed: it was a crash. GXGetTexObjData returned the RAM pointer, Espgen42/45 add 0x80000000
  (GameCube physical -> cached), giving 0x8A..., a kernel address: address-load exception in Espgen45_Move00 on the PSP
  (PPSSPP does not enforce user/kernel). It now returns img - 0x80000000. psplink parks a faulting thread (sleep wait) and
  prints only to its own shell, so crashes looked like hangs: devrun.sh now saves `exprint` to build/run/NAME.exception.txt.
  Device rooms route now passes r101 -> r102 -> r103. Found: r103 runs ~10 fps on the device (RENDER SETUP 60 ms; 6.3 Mpx 3D
  fill, 52 particle quads over 1/4 screen; 26 % of samples in kernel = GE wait): GE fill-bound, next for the Render work.
- 2026-11-27 ME worker is the default, music without ATRAC (docs/me.md, docs/performance.md step 14): music converted offline to VAG at
  44.1 kHz (sndconv.py --vgs -> bgm/*.vgs, 450 MB, shipped by package.sh with disc/), mus.c only decodes it; no AV modules
  in worker mode. Device default-flip A/B with music: Render 19.70 -> 14.75 ms, swap -3.94 ms, 0 underruns. mist.txt = old path,
  atrac.txt = .at3 music under MIST. Fixed: sndconv.py bgm_streams had the loop flag inverted (shd_flag 0x4 = loop; index.tsv only).
  Untested on the device: sleep/resume, HOME exit (psplink runs end with a reset). Movies: see the movie entry above.
  Found: the rooms route (ROOM 102 teleport after the rapid route) parks re4_game in TaskSleep (status 8) after the r102 load
  under MIST too, device only (PPSSPP passes r101 -> r102 -> r103 + pause): a pre-existing progression bug, not the worker.
- 2026-11-27 ME worker (meworker.txt, opt-in; docs/me.md, docs/performance.md step 13): the ME runs our own loop from the reset
  vector (psp-media-engine-custom-core, port/glue/me_worker.cpp, me_task.c me_worker_loop) and polls the job ring and the mixer
  request; the CPU only publishes and polls (no MIST trigger, re4_me thread, sema wakes or me_lock). Device A/B vs MIST + own
  mixer (both nomusic.txt): Render 18.25 -> 14.40 ms, swap -3.14 ms; device framebuffer shots at reads 960 / 1150 identical
  except the stats text. Limits: no sceSasCore / sceAtrac in this mode (own mixer forced, music off), no movie player exists
  (H.264 / ATRAC3 hardware decode needs the firmware ME), sleep and HOME exit not tested on the device. Default stays MIST +
  sceSasCore until music streams as offline ADPCM through the own mixer. link.py now also compiles port/glue/*.cpp.
- 2026-11-27 ESP: two-pass sprite runs (espPrep for the run, then espEmit in order; -0.15 Render, r2off 0x100000 = old) and the
  effect-light sum once per run (-0.10, r2off 0x200000 = old). ESP is ~2.0 ms (cpusamp), was 2.9; the rest is D-misses on
  the scattered cEsp objects.
- 2026-11-27 Render() <= 10 ms programme (device, rapid route 840-1200; table in docs/performance.md): Render 24.65 -> 19.95 ms measured on the
  current binary (dev_lit_1127; dev_cl 19.35; the kept steps sum to -5.7, the rest is layout drift between binaries). Frame
  cadence on the rapid route windows 61.5 / 55.9 / 46.1 ms (dev_lit) vs 63.7 / 57.7 / 47.2 (dev_rcc, start of the session); target 33.3.
  Kept: foot shadows batched (nr_shadow_flush, -1.75), ge_cap one reciprocal per corner, skin packets evicted after 4 unused frames
  when the budget is full (skin_packets.h, -1.60: the budget had filled with dead packets, 24-32 slow fallbacks a frame), box_test
  in centre/half-extent form, sceGuEnable/Disable with a constant state written inline (gx.c GE_ONOFF; libgu's are 1 KB jump
  tables, -1.7 with the rec removal, I-miss -3950/frame), cached GE command writer on by default (-0.2), model lights of a batch in one loop before pass D (trans.cpp
  nb_lights_all, -0.2; r2off 0x8000 = old). Fix 2026-11-27: nr.h wrote TFUNC+2x to register 199 (TWRAP) instead of 201 (TFUNC); billboards lost their u CLAMP; now 201. 2026-11-27 later: billboard queue (-0.10 Render, r2off 0x20000 = old), nr_model_state skips unchanged depth/fog/blend (ge_ext_gen; -0.80, r2off 0x40000), projection once per pass-D run (-0.05, r2off 0x80000): Render 19.85 ms (dev_prj), cadence 59.9/55.9/45.8 ms. Static-placement CALL path not built: statics already get MODEL + CALL per part in split view, far ones are billboards, the rest cross a frustum plane (CPU clip) or an LOD band (rec/replay found ~6 eligible a frame); lights are world space when the view is split (glue_lights_native). Characters already CALL prebuilt skin packets per part. Rejected and removed:
  per-model light-selection cache (+0.75), record/replay of static models as one CALL (PPSSPP-exact but only ~6 models a frame
  eligible: +1.55), glue at -Os (RE4_GLUE_OPT knob in link.py; +2.8, I-miss +5880), hot_order.txt grouped by render pass (+1.5).
  Render is ~70 % memory stall (pc line: ~30k I-miss, ~17k D-miss a frame); code placement moves it by +-1 ms, so A/B new
  speedups by r2off marker in one binary and gate on the I-miss/D-miss deltas.
- 2026-11-27 own VAG mixer tried and rejected (device A/B, rapid route; docs/performance.md): snd.c can mix the voices
  itself (VAG decode, pitch, envelope, pan) on the Media Engine (`ownmix.txt`, me_task.c `me_mix_run`) or on the audio
  thread (`mixcpu.txt`); `nomix.txt` = silence floor. Floor vs SAS is only 0.2-0.4 ms a frame, own-ME +0.3-0.9 ms
  (dispatcher wakes), own-CPU +1.7 ms. SAS stays the default; the "~1.4 ms per call" note above is wrong. Also: io.c
  ARAM copies now write back the dcache (the ME reads ARAM samples). GC geometry strip probe (`stripprobe.txt`, gx_dl.h
  `glue_model_probe`): 153 of 156 route models never read their GC vertex/normal/uv arrays or list bodies after
  getBoundingBox at create time, ~2.5 MB; the offline strip (conv.py) and heap shrink are not done.
- 2026-11-27 kernel bucket is mostly audio (device, rapid route; docs/performance.md): the hot PC 0x88025e78 is the
  sampler alarm firing at sceInterruptManager's interrupt re-enable, so it counts time with interrupts off. With
  nosound.txt the kernel share fell from 15.0 % to 7.4 % and cadence from 61.5 to 57.2 ms. `__sceSasCore` costs the CPU
  about 0.5 ms per call whatever the voice count. Fixes: SAS grain 256 -> 1024 (-2.3 ms cadence, -3.2 ms logged CPU;
  sas.txt "NV GRAIN" overrides), music mixed into the SAS buffer on one audio channel with a Q15 gain ramp
  (musthread.txt = old feeder thread), big-lock hold timing only with locktime.txt. Rapid route 62.5 -> 59.2 ms cadence.
  Our own syscalls are few (~25 timer, ~15 stall updates, ~10 range writebacks of 25 KB, 1 whole-cache writeback a
  frame). The audio stutter is not verified fixed: it does not reproduce on psplink, and grain 1024 adds latency
  (sounds start in 23 ms steps). Left: own VAG mixer to replace `__sceSasCore` (~1.4 ms per 1024-sample call).
- 2026-11-27 PS2 off-screen pose skip (`motion.cpp` MotionMove, PS2 0x230270): enemies with `Mot_flag` 0x02000000 (set in the
  R0_Init of em10..em20 (shared em10.cpp), em21, em23, em24, em26-em29, as on PS2) skip partsMatCalc/blend/IK/world/hokan/double
  joints when camera distance >= 3000 and the frustum misses the sphere pos+(0,1000,0) r 1000; keyframe time still advances.
  Port additions: 0x00800000 = posed once (no skip before the first pose); ModelTrans returns for a still-off-screen stale model
  and poses it late (`MotionPoseNow`) if the camera moved it on screen; shadowModelTrans poses a stale caster first. Toggle
  `noposeskip.txt`. Log line `pose skip: N skipped, N full poses, N posed late, N stale drawn` (stale drawn must stay 0).
  Rapid route: ~1300 of ~2040 poses per 120 frames skipped, 0-10 late. Device A/B (dev_p7_1127 vs dev_p7c_1127 with
  noposeskip.txt, disc_stamp, heap 12544): OSD CPU 64.2/64.0/72.8/55.8 vs 68.2/68.3/77.0/58.7 ms (-3.6 ms), EmMgr.move
  16.5/15.4 vs 19.1/17.8 ms. Free mem on the rapid route with heap 12544: 606 KB. Not done: the PS2 0x00200000/0x00400000
  depth flag (rooms 0x400-0x404) and the PS2 byte +0x2FF reset.
- 2026-11-27 items after the pose skip (device dev_p8_1127 vs dev_p8c_1127 with lightpart.txt, rapid route, disc_stamp):
  - VFPU list (PS2 VU0): partsWorldCalc (concatScaledPart / C_MTXConcat), MakeWeightPalette and PSMTXConcat were already
    VFPU. EspCommonTrans: the 4 x ge_xf + uv loop replaced by `ge_unit_quad` (ge_imm.h, corner adds; host check vs the
    scalar loop max rel error 4.8e-7; old loop under `RE4_ESP_QUAD_REF`): 642 -> 580 samples. At_poly_line_ck_dir: the
    hot PCs are the poly / vertex / normal loads (cache misses), not arithmetic; no VFPU version. InverseKinematics 0.2 %,
    matBlend 0.2 %, MotionHokan 0.1 % after the pose skip: not done.
  - Lights once per model (gx.c lights_select_at, toggle lightpart.txt): no device change (OSD CPU 63.7/63.7/72.6/55.3 both);
    the cache already held per model for <= 4 lights. lights_select_new itself is 1.6 % (once per model: 8 lights,
    sqrt, divides). Gate 1 r100/r101 metrics unchanged.
  - em10SomebodyDamageNowCk: Ganado slots listed once per frame (em10.cpp): 142 -> 63 samples.
  - box_test: 45 of ~560 parts culled per frame on the device; the same test gives the LOD depth, so it was not dropped.
  - Kernel bucket 14.8 %: 2390 of 4850 kernel samples at one PC, 0x88025e78 (sceInterruptManager), as before. The sampler
    reads EPC in an alarm handler, so this is most likely time in other interrupt handlers (GE, vblank, USB/psplink),
    not syscalls from game code. Not resolved.

2026-11-26, Phase 0 (clock + native audit) and the GE-native immediate path:
- Clock: the CFW runs the CPU at ~390 MHz (COP0 cycle counter 388-397 MHz; timed dependent-add loop ~387 MHz), while
  scePowerGetCpuClockFrequency reports 333. The old boot check (set 222, restore the getter value) could lower a CFW
  overclock; it is replaced by a read-only timed loop (psp_main.c). gx.c logs `clock: measured N MHz` every 120 frames.
- Immediate path GE-native (port/glue/ge_imm.h): game 2D / HUD / text / effects / filters emit GE vertices with a per-site
  GeMode; the GX vertex decoder, the runtime TEV reduction and the Re4WgPort byte reversal are deleted. GXBegin is a
  logging stub. trans.cpp ClearZbuf is a GE depth fill. EspCommonTrans sprites are drawn for the first time. GX calls per
  frame on the rapid route: 3592 -> ~700 (left: model-path state setters, translated by apply_state).
  2026-11-27: EFB colour copies (codec windows, shimmer, negative) drawn again (GE render to texture, gx.c copy_make).
  Lost vs GameCube: indirect warps, screen-copy passes (negative, shimmer, blur), esp08 destination alpha, cloth second
  texture stage, shadow light-texture alpha inversion.
- Fixes: C heap 11264 -> 12032 KB (heap_kb.h): 5 sidecar reads (61-134 KB) failed with out of memory on the rapid route
  (device too), so 4-5 village models were not drawn. Effect texture ring VI_SIZE 192 -> 448 KB (no RAM-textured draws),
  and its uploads are GE copies (sceGuCopyImage + TexSync) instead of a CPU memcpy to uncached VRAM (memcpy was 2 % of
  device samples).
- Device, rapid route frames 840-1200, OSD CPU ms per 120 frames: control dev_ctl1126 70.8 / 76.1 / 59.5 / 54.7;
  dev_p2_1126 69.4 / 76.8 / 58.6 (+ more triangles drawn: the missing models). GE wait 0.4 ms. CPU-bound at ~13-18 fps.

2026-11-21, short device CPU benchmark:
- Early polygon-attribute rejection brought the measured short-route
  gain to 4.20 ms of logged CPU and 4.00 ms of mean swap. Both audio
  paths stayed active with zero underruns or late reports. The
  profiler-free full route saved 3.81 ms in mean swap. The latest
  default build saved 3.90 ms of logged CPU on the 74-second route.
- The rapid combat script reaches the same measured workload in
  74 seconds per PSP run, down from 84 seconds on the quick script.
- The latest combined build saved 3.45 ms of logged CPU and 3.26 ms
  of mean swap time against the pinned short combat control. Render
  data misses fell by 2,144 per frame. Music and SFX stayed active
  with zero underruns or late reports. The profiler-free full route
  saved 3.17 ms of mean swap time with zero late SFX reports.
- The combined billboard lighting, camera upload and ME clip-input trial
  saved 1.20 ms of logged CPU time in matched short PSP combat. The
  profiler-free full route saved 0.53 ms of mean swap time. The short
  run covered music and SFX without underruns or late reports.
- Adding the fused pose transform and coalesced ME wakes brought the
  measured short-route gain to 2.05 ms of logged CPU per frame.
  The camera and combat workload matched. The profiler-free full route
  saved 1.87 ms in mean swap time with zero late SFX callbacks. The
  short candidate reported one late SFX interval and zero music underruns.
  The shorter paired route takes about 85 seconds per PSP run.
- The later transform combination saved 2.65 ms of logged CPU per
  frame in matched short combat and 1.19 ms of full-route mean swap.
  Both short audio paths ran without late reports or underruns.
- The default short run now stops at frame 1800 in about 100 seconds.
  Repeat runs can reuse a snapshot and archive their captures with `RUN_LABEL`.
- The guard-band support-point culler saved 0.20 ms in render CPU against a
  repeat control. Direct VFPU vector loads and stores saved 48 µs per 612
  operations in the isolated PSP test. 
- The ME queue now honors clip fences behind independent occlusion jobs.
  Publishing clip inputs at their producers saved 0.15 ms in render CPU
  in one matched PSP A/B. The switch and offload graph are documented in
  [Media Engine notes](me.md).
- Fast village input reaches the same combat teleport sooner. Recorded device frame time to the
  closing benchmark boundary fell from 164.6 s (dev_178, frame 3240) to 100.6 s (cpu_control,
  frame 1920). Sample windows differ from the long route; use the short route for paired runs.
- With frozen assets and matched draw counts, removing the immediate/HUD timers changed mean swap
  time by -0.01 ms. A GE kick interval of 18 vs 6 gave -0.18 ms overall: render setup fell about 1 ms,
  while enemy update grew about 0.8 ms. Both defaults are unchanged.
- Skeleton identity/translation fast path improved swap time by 0.19 ms against both scoped
  controls. Scoped counters put native model draws at around 250–300 I-cache misses per sampled
  call. A SAT height bounds experiment gave no gain and was removed.
- Runner, counter capture, and comparison commands: [docs/performance.md](docs/performance.md#short-device-iteration-route-2026-11-21).

2026-11-21, two-pass render and far-list gate:
- Two-pass model render (trans.cpp ModelBatchAdd / ModelBatchDraw, ExecOt batches ModelRender runs; tp0.txt off, tpv.txt
  verifies records vs the one-pass walk: 0 mismatches in 147,456). Device dev_173 (on) vs dev_174 (tp0): heavy village
  frames, 10 matched positions, CPU 72.7 vs 73.3 ms mean, 8 of 10 better: ~0.6 ms. Kept on.
- Light filter byte order: `*(u32*)&GXColor & 0xFFFFFF00` tested g/b/a on little-endian; now r|g|b (light.cpp, db_light.cpp).
- build.py stamps each object with its compile command (.cmd): flag changes (RE4_MOD_O2 ...) rebuild.
- Billboards: BB_PX 192 -> 160, BB_MIN 3000 -> 3600 (user: swapped in too early); bbbake CELL 32 -> 64 (59 MB, 6771 models).
- Far-list quality gate (gemodel._far_gated, _surf_err): far / far2 must stay within 2 px (two-sided sampled surface
  distance, scipy cKDTree) of the near list at their switch depth (8 m / 20 m). On failure the share doubles; past the cap
  far keeps the near list, far2 uses the far list. r103: far 40 retried 0 failed, far2 227 retried 33 -> far. Cause: the
  far2 tree (r103 #59) lost branches and grew a detached chunk; it now keeps 2780 tris at every level. conv.py prints the
  gate counts. Near list = 70 % of the original (BASE_KEEP); the 100 % GameCube asset is never drawn.
- meshview LOD view: original | near | far | far2 | billboard, built as gemodel.build does; "game" mode switches the
  levels by camera view depth like nr.h (per-part nearest box corner, billboard rule incl. the 30 degree view check).
- Decimator fix (same day, user: "far and far2 identical??"): the gate sent the r103 tree's far and far2 back to near
  because the decimator itself broke it: near (70 %) was already 678 mm off the original, 5 % fewer triangles 214 mm.
  Cause: area-weighted plane quadrics make thin pointed twig tips almost free to collapse (tips slide down the twig;
  long thin faces end up spanning air). A point quadric (vertex-movement term) did not help at any weight (area weight:
  tips still free; uniform weight: favours short edges, i.e. twigs). Fix: `_decimate(hmax=)` refuses a collapse when an
  original surface point (vertices + samples every hmax over each face, carried by the position that absorbed them,
  checked for the whole one-ring) ends up farther than hmax from the new faces, or a moved face leaves the original
  surface (KD-tree of samples every hmax / 2: no bridges). hmax = 2 px at the level's switch depth: near 3 m (26 mm at
  frac 0), far 8 m, far2 20 m; the gate allows 1.4x for sampling. Tree #59: near 2782 (34 mm), far 1512 (79 mm), far2
  990 (206 mm); before: 2780 / 2780 / 2780 after the gate, and the near list itself 678 mm off.

2026-11-21, hybrid far level (prototype, meshview only; `port/tools/hybrid.py`): edge collapse cannot thin a twiggy
tree (it floors at ~550 tris even at 8 px). Split by local thickness instead (ray from each triangle's centroid along
the inward normal to the far wall): thinner than 2 px at 8 m -> baked into a "crown" billboard (LOD tool
billboards.build on those triangles only, 64-texel cells); the rest is mesh, decimated with hmax 2 px at 8 m. Tree #59:
2925 of 3976 triangles are twigs; hybrid far = 699 tris + 1 quad vs far 1739. meshview LOD mode shows it as column
"far hybrid". Also 2026-11-21: ME_ARENA 64 -> 128 KB (me.h) and gx.c logs `vpool peak` in the GE main-RAM line;
both built, not yet run on the device.
Wired in (2026-11-21): bbbake.py also writes `build/billboards/crown_K2.bin` for twiggy models (hybrid.thin_parts: >= 25 %
and >= 100 thin triangles at 8 m; r101: 19 models); gemodel.model() puts it under (CROWN_K1 0xB111B0A3, k2) and build()
makes far / far2 of the thick triangles only (decimated within 2 px at 8 m / 20 m; a part of only twigs gets one
degenerate triangle). nr.h: one level for the whole crown model (by its nearest corner), the crown quad drawn after
the parts; no baked view within 30 degrees -> the near lists (twigs as mesh). Log: `crowns N draws, M far as full
mesh`. `GEMODEL_HYBRID=0` converts without crowns (gxdbg 2000000 alone would leave the twigs missing).

2026-11-22, matched PSP village combat: the current build saves 4.35 ms of logged CPU
per frame against the pinned control, including 2.40 ms in render setup and 1.20 ms in
enemy update. The full route saved 4.15 ms per swap with profiling disabled. The short
hardware run now takes 72 seconds. See the CPU plan for phase
counters, audio checks and trial results.

2026-11-21, immediate path costs: memcmp -> eqw word compares in gx.c (newlib's is bytewise), decode_verts attribute
table and imm_material TEV result cached; `imm:` us no longer counts the frame's swap wait. Device dev_177 / dev_178: memcmp,
imm_material off the profile, CPU equal within noise (37.0-37.4 ms).

2026-11-21, renderer review and tests:
- Billboards were never visible: nr_bb_load multiplied the float corners by 2^frac only, but GU_MODEL is M x 32768 / 2^frac
  (dl_matrices, made for s16 positions read as s / 32768), so every quad came out 32768x too big. Now x 2^frac / 32768.
  Self-check: `nr: bbchk ratio` (quad size through the GE matrix / model size, once per 120 frames) = 0.84-1.00 in the village.
- dl_free_all (heap-budget flush without a room change) now also resets the eDRAM geometry arena (vg_head); before, the
  arena stayed full of copies of freed entries and later models streamed from RAM.
- Skinned geometry goes to eDRAM at its first draw (sk_promote), not at load (every em10 entry filled the arena);
  VT_EXTRA 1 MB -> 384 KB, geometry arena 1664 KB. dev_155: GE vertex reads from RAM 2545 -> 1346 KB per frame, eDRAM
  93 -> 207-494 KB, GE wait ~0.4 ms; fps unchanged vs dev_152 (12.2-15.2): the frame is CPU-bound.
- Tests: `check.py run R1-billboards` (bbchk ratio near 1, billboards drawn), `R2-gelint` (gedump.txt; new gedump lint line:
  GE vertex / index / texture addresses outside RAM and eDRAM, empty prims, CALL overflow: all 0), host
  `port/tools/checks/check_billboards.py` (6771 blobs vs what nr_bb_* reads; 1 bad: e7803edc quad 87 mm for a 2604 mm model).
  check.py JSON takes `"files": {name: content}` for extra switch files.
- Village rooms GC vs PS2: GC r101 130 models 75,322 tris (LOD tool export), PS2 r101.dat 173 models 45,495 tris (-40 %).
- r101 sidecar swapped for the lighter conversion (BASE_KEEP 0.5, LOD_KEEP 0.25; disc_lite): 41.7k -> 35.5k tris/frame at
  the village entry in PPSSPP, 29.9 fps, G1.1 and R1 pass. Backup of the old v4 index: build/run/r101.das.ge.v4_backup.
  Device dev_156 (this + billboard fix): 12.4-15.5 fps vs dev_155 12.1-15.2; OSD tris -12 %, CPU 65.4 -> 63.9 ms,
  RENDER SETUP 30.7 -> 29.6 ms, EmMgr.move 18.5 ms unchanged; bbchk 0.99, GE lint 0 on the device. Geometry is not the
  wall: enemy logic (EmMgr.move) and render setup CPU are.

2026-11-21, EmMgr.move split (dev_156 cpusamp, phase tag 14 = enemy move, 7612 samples; % of the phase, ~18.4 ms):
bone / matrix work 32 % (partsWorldCalc, C_MTXConcat, C_MTXMultVec, RotMatrix family, sin/cos), world collision vs SAT 16 %
(At_poly_line_ck, lineOverlap, blkPolyLineCk, hitCheck2/Sphere), animation sampling 11 % (Hermite, Fcc_get_data, IK),
enemy-vs-enemy / damage checks 9 % (EmAtCheck, em10SomebodyDamageNowCk, At_em_sphere_rect_ck, cDmgMgr::hitCheck), kernel/lib 8.5 %,
AI logic itself ~2 % (cEm10::move, emMove). Flat PC samples: no call tree.
Work counts (PPSSPP, same pad script, frames 2640-3240; TEMP glue_cnt counters, `prof cnt` line): 17 animated models,
partsWorldCalc 105 calls / 1790 parts a frame (~6 full skeleton passes per model: MotionMove does 2-3 (unscaled pass for IK,
then again; again after a blend), matUpdate, em10 callers), C_MTXConcat 7200, C_MTXMultVec 6200 a frame. ~5.9 ms / 1790 parts
= ~1100 cycles per part pass: memory (linked cParts, matrices loaded and stored per call) and call overhead, not FLOPs
(Concat / MultVec are already VFPU). Collision: hitCheck2 ~100 rays a frame, each walks all ~5.3 SAT pieces (3 MultVec + a
polyBit clear each), a block tree that ignores height, ~23 exact poly tests: ~29 us per ray.
2026-11-21, fixes (same results: PPSSPP player positions identical at every checkpoint, same leaf blocks / polys tested):
- model.cpp partsWorldCalc, non-uniform parent scale (85 % of parts): parent x diag(1/s) and x diag(s) done as column
  scales, 1 Concat instead of 2 Scale + 3 Concat. Concat 7200 -> 4060 a frame.
- motion.cpp MotionMove: the unscaled pass + InverseKinematics only when a part has IK flag 4 without 0x80; otherwise
  just clear addRot flag 0x40000000 (pass 1's only lasting effect). Saves 5 of 17 passes in the village.
- atari.cpp / atari.h: cSat gets a piece-space vertex box (bmin/bmax in the old pad at 0x34, set in operator=);
  hitCheck2 and the sphere check skip pieces whose box the segment (+10 mm, sphere +2r+10 mm) misses before the polyBit
  clear and the block walk. SAT pieces walked 540 -> 108 a frame. Exact poly tests unchanged (~2500): they are in the
  big room piece the ray really crosses.
Device dev_157 vs dev_156 (village 2640-3240): EmMgr.move 19.1 -> 18.8 ms, Player 4.3 -> 4.1, OSD CPU -0.3..0.5 ms.
Small: the removed Concats were ~50 cycles each; the bulk is per-part memory traffic and the 3rd/4th passes (em10 neck/waist,
matUpdate) that still run.
Fx (dev_157 cpusamp): phase EspTrans 2.3 ms also holds IDSystem (id_sys), AddOt*, collision_sphere_hexahedron / re4_cull and
the port's own OSD/prof snprintf (~0.16 ms/frame); phase EspMove 2.0 ms = EspMove loop 18 %, cEsp::CommonMove 16 %,
cEsp48::move 10 %, AnmMove, ColorUpdate, sinf.

2026-11-21, cache layout batch: nr_draw and the light / state helpers split hot / cold
(`NR_COLD`; nr_draw 17 208 -> 6 400 B), link.py places `.text.unlikely.*` together and the functions of
`port/tools/hot_order.txt` (port/tools/hotorder.py, from a fnprof table) contiguous at the start of .text,
setModel2 scans a per-frame light table (`ltabv.txt` = check against the full scan; PPSSPP village run: no mismatch),
effect slot walk keeps its position, MTXConcat / MTXMultVec use lv.q when aligned. PPSSPP: same player positions as
before. Device result: dev_172 vs dev_171 (village, frames 2520-3240, same triangles per window): OSD CPU 63.6 vs 64.4 ms
(-0.8, ~1 %, within run-to-run noise); RENDER SETUP 33.7 vs 33.9 ms, I-miss 58.8 k vs 59.5 k, D-miss 22.3 k vs 22.8 k:
the cold split and link order did not move the render I-misses. EmMgr.move 23.0 vs 21.6, EspTrans 3.1 vs 2.6 (worse
or noise; needs the control again).

2026-11-21, per-function hardware profiler (fnprof): build with `RE4_FNPROF=1` (build.py + link.py, every unit gets
-finstrument-functions), put `fnprof.txt` ("F0 F1") and `nosound.txt` into build/link/dev_N, run
`FNPROF=1 port/tools/device/devrun.sh build/link/dev_N` (cpusamp.prx loads at boot, enables the Allegrex counters
with 0xBC000030 bits 8-9 = 3 and writes 'PRF1' into the game's flag word whose address the game keeps at scratchpad
0x13FF8; devrun stops once fnprof.bin exists and prints `port/tools/debug/fnprof.py`). Calibration loops with exact counts
(fnprof_calib_* rows in every profile) showed the PSP-2000's counter layout is yapspd 8.4's list shifted by one row from
word 3: w2 cpu, w3 stall internal, w4 stall memory, w5 COPz, w6 VFPU, w8 bus, w9 uncached load, w11 cached load,
w12 cached store, w13 I-miss, w14 D-miss, w15 D-writeback (D-miss costs ~53 cycles of memory stall, an uncached load
~36). The hooks leak 287 cycles + 12 uncached loads per call; fnprof.py subtracts that (fnprof_calib_empty). Caveats:
the hooks force inlined helpers out of line and their tables evict cache lines, so misses and stall shares are
inflated; use ratios and miss-per-call patterns, confirm sizes with uninstrumented cpusamp runs. SAMP0/SAMP1 in normal
devrun runs must be multiples of 120.
2026-11-27, fnprof now records every thread (own call stack and counter snapshot per thread, thread table at the end of fnprof.bin, 64-bit inclusive
cycles; the game logic runs in task threads and was invisible before). `port/tools/debug/fnprof_tree.py` prints inclusive trees. The instrumented frame takes ~900 ms
(2000 cycles per hook), so use shares and call counts, scale to the prof marks. The fnprof image is 3 MB bigger than the boot stub's
memory check allows (need 56024 KB, free 55954): patch the REQUIRED_KB `ori` at stub offset 0x784 in the snapshot's re4stub.prx (see the doc).
dev_170 (village, frames 2400-2520): memory stall 45 % of the game thread's cycles. Render path is memory/I-cache
bound: NatModelRender 90 % memory stall, nr_draw 81 % (8971 I-miss/frame), apply_state 82 %, ExecOt 82 %,
ge_lit_set_impl 7625 I-miss/frame. cLightMgr::setModel2 42 D-miss per call (light list walk, 152 calls/frame).
(Corrected the same day: the me_clip_run / cv_put / cv_copy / pd rows were the Media Engine running instrumented
code, not the CPU; me_task.c is now built without hooks. The normal build logs `ring full 0`.) glue_unlock 49 ms/frame = other threads' time after
OSWakeupThread (counters are not per-thread).

2026-11-21, memory congestion measured (dev_152 normal vs dev_153 gebusy.txt, village frames 2640-3240): the OSD CPU
is the same (avg 70.0 vs 68.9 ms), but the cost moves with the GE. Normal: the GE draws during render setup, RENDER SETUP
avg 28.6 ms, EmMgr.move 19.8. gebusy (GE starts at frame end, so it draws during the next frame's game logic): RENDER
SETUP 23.7 (-4.9), EmMgr.move 24.6 (+4.8). So whichever CPU phase overlaps the GE loses ~5 ms a frame (~7 %) to bus
contention on main RAM. Levers: less GE traffic from main RAM (more textures / geometry in VRAM, smaller vertices),
fewer CPU cache misses. (The "counters read zero" note that stood here is obsolete: the block needs 0xBC000030 bits 8-9
= 3 for user-mode access; see the fnprof entry above.)

2026-11-20, device CPU 60-89 ms in the village (dev_149/150, frames 2640-3240, 11-16 fps, GE wait 0.4 ms):
- cpusamp split: render (tags 1xx) ~50 % (model instances tag 111 ~15 ms: ~150 instances, ~100 us each, spread over
  nr_draw, ModelRender, the light chain ~3 ms, box_test; effects tag 117 ~7 ms), EmMgr.move ~24 % (~16-18 ms:
  partsWorldCalc, matrix calls (already VFPU), SAT line checks, Hermite motion, EmAtCheck), kernel 14 % in every phase.
- Frame time vs dev_145 (13.8 fps, CPU 48.6 + GE wait 23.7) is about the same: the GE wait went, the CPU number took it;
  the real CPU growth is EmMgr.move (far enemies every frame) and more instances.
- Tried, no gain, reverted: nr cull at the game's own far plane (VIEW::setFarPlane, village 70 m instead of fog end
  175 m): 1 instance a frame fewer, the village really has ~150 within 70 m. FPU flush-to-zero (FCSR FS) against the
  kernel share: dev_150 kernel 14.3 % vs 14.4 %, same fps. The kernel share is not a denormal trap.
- Light merge (2026-11-21): trans_lit.cpp natLightSetModel writes the 8 lights straight into the glue's nat_l
  (glue_nat_lights), no copy per model; selection stays lazy at the first nr_draw. PPSSPP: per-window hash of every
  ge_lit_set input identical to the old build. Device dev_151 vs dev_150: CPU -0.5..-0.7 ms in every window.
- ME for lighting not done: an ME task took ~2.3 ms trigger to done on the device (dev_149, max 3.9 ms; sceSas shares
  the ME); only ~1 ms of light math (ranking, directional / colour math) could move, and it needs a two-pass model draw.

2026-11-20, runtime character occlusion (PPSSPP dry runs; not on the device yet). **Off by default**: `occl.txt` in the
game folder switches it on, `occldry.txt` computes without skipping, `occldump.txt FRAME` writes the map as
`occl_FRAME.pgm` (eye, far, ty and view rotation in the header).
- Pipeline works: `port/tools/occl.py rNNN` writes disc/occl/rNNN.occ. Each frame the GE draws it from the
  extrapolated eye into 128x64 fog-depth (`port/glue/occl.c`). The ME builds a max pyramid (`ME_JOB_OCCL`). ModelTrans
  tests characters (bone bounds + 350 mm) against it the next frame.
- r101 export: 8911 tris = opaque parts' triangles >= 1 m2 + floor triangles of masked ground layers + the scenario
  collision floor (176 tris, 300 mm lower). The render terrain is fine meshes (all triangles < 1 m2). Cutout masks are
  decoded offline (`viewpaths.cut_fractions`): the ground layers cut 12-16 % (blend maps), so masked parts only
  give their floor triangles (shortcut, noted in pvs.py).
- Result at the village spot: 0 hidden. Steady state per frame: 25 characters behind the camera, 24 beside the view
  (`AddOtModelPosRadius` already culls both), 1 reaches the map.
- Ceiling test (ray cast of the 5 characters truly hidden in td3 against **all** render triangles): 2 of 5 would
  pass at level 0, 1 at level 1. The margins (box pad, 1 px ring, 25 cm depth codes at 64 m) are the limit, not
  the occluder set. Not worth the GE pass for characters.
- The bigger target is scenery: 132 of 166 draws (25.4k tris) are occluded in the ID frame (below). That needs a
  precomputed scenery PVS, not this pass.

2026-11-20, billboards, dedup, collision (PPSSPP-checked; device dev_147):
- Billboards: `viewpaths.py` (view directions per room model, all 127 rooms; r333 fix: floor triangles over 300 m skipped)
  -> `bbbake.py` (LOD tool `lod/billboards.py`, T4 32-texel cells) -> sidecar key (BB_K1, k2) -> nr.h `nr_bb_*`. Drawn
  when the model is under 192 px, past 3 m, and a baked view lies within 30 degrees (else the mesh: the village tower
  vanished, its 4 baked views did not cover the camera). Village window 54k -> 46k tris; the `nr:` line counts the
  replaced tris (far2 lower bound).
- Dedup: `gedup.py` puts every sidecar entry once into `disc/ge.pak` (version-4 index-only `.ge`): 1189 -> 895 MB.
- C heap 10240 -> 11264 KB (`heap_kb.h`): the village peak hit 10225 KB and 8 sidecar reads failed (out of memory).
- Far enemies: the 100 m quarter-rate logic throttle (prep.py em.cpp) removed.
- Enemies inside Leon: at_mod.cpp's collision cache (2026-11-13) added a `be_flag` filter the original lacks; removed,
  and the cache is rebuilt on any list link / head change. PPSSPP: the nearest villager stops at the r2 sum (450 mm) in
  the old walk and the cache alike. Keeping every active unit in the cache cost 6.5 ms on the device (dev_147): not kept.
- Device dev_147 (village, frames 2640-3240): 12 fps, CPU 81.6 ms, GE wait 0.4 ms (dev_145: 13.8 fps, CPU 48.6, GE
  23.7). EmMgr.move 9.8 -> 24.9 ms (far enemies every frame + the collision cache above), more instances (nr_draw,
  lights, ModelRender +6 ms).
- r101 ID frame (trisdump, `tvis`): 132 of 166 draws (25.4k of 53k tris) have no visible pixel: occluded.
- Probes: `trisdump.txt` (frame number) logs every draw (`tdump`: key, position, tris, skinned, billboard, LOD parts)
  and culled instance (`tcull`); `port/tools/debug/tdmap.py LOG rNNN OUT.svg` draws them over the room. r101 after the codec
  (53k tris): skinned 25.6k (6 villagers 40-64 m away at full detail, Leon 8k), far2 13.5k, near 12.6k.
- OSD line 2: player x y z, camera yaw / pitch.
- Enemies never grabbed (they stopped in front of Leon, pointed and shouted): `EmRoutineSetW` (include/em.h) wrote the
  four routine bytes as one big-endian word, so on the PSP r_no_0 got r3. EmRoutineSetW(em, 1, 0x34, 0, 0) (em10
  br_Catch -> NeckHang) left r_no_0 0 and the Ganado restarted into Find (0x0D). Little-endian variant under __psp__;
  also fixes the other 42 uses (em2d, em32, em35, em36, em38, em39, r30c). Done: the user saw grabs in PPSSPP (2026-11-20).

2026-11-20, sweep + PS2 assets:
- `port/tools/sweep.py port|dolphin|sheet`: every room, spawn, walk 5 s, shots at 1 s and 4 s ->
  build/screenshots/{reference,gc_assets,ps2_assets}/rNNN_{a,b}.png; `sheet` = contact_sheet*.jpg. tour.py has a stall
  watchdog (no `osd:` line for 30 s -> kill, log to build/run/tour_failures.txt, new boot from the next room).
- Dolphin debug menu: 0 steps = no presses (r100); right+left lands on ROOM 01, not 00 (dol_scene.sh).
- r206 chapter-end "Save?": tour script answers RIGHT, A (No); jumping under the prompt corrupted the heap.
- r227 hang: evd spare-unit wait spun without yielding (glue_spin_yield; RE4_SPARE_NO_DATA). r214 stop unexplained.
- Darkness / wash-out: fog_fit shifted the fog start; then the e = far clamp steepened the single GE ramp (r101 s -7075
  e 175030 far 13629: 82 % fog at 10 m instead of 9 %). gx.c: fog ramp off by default (`fogramp.txt` turns it on).
- PS2 models/textures: `port/tools/ps2swap.py` + `conv.py --ps2 [--only GLOB]` -> build/disc_ps2 (staging; copy into
  build/disc_snd after backing up the GC files). Rebuilds each .das/.drs container from the PS2 BIO4DAT.AFS file of the
  same name: PS2 VIF batches -> meshbin Mesh (GC skeleton/heads kept; weight ids are bone numbers = Head.parts_no;
  weight-0 palette slots are junk), PS2 PSMT4/8 -> GE T4 in CMPR slots (palette via the T4 registry), TEX_CAP pre-scale.
  Sound nests kept (sndconv.load_map). Swap only when every GC BIN/TPL has the same tag at the same PS2 index and all
  weighted bones exist in the GC skeleton. em/: 112 files swapped, 7 kept (em39 pl01 pl05 pl0a pl11 pl14 pl15: layouts
  differ), 1725 models, 2300 T4 textures. Rooms (SMD works indexed by room scripts) not swapped yet.
- PS2 textures are GS-swizzled in the files (stripes on Leon's coat): from one GS page (8 KB) up they were uploaded as a
  PSMCT32 rect w/2 wide; ps2swap.gs_unswizzle maps them back offline (CT32 write, PSMT4/8 read, odd columns x^4).
  Under one page they are stored linear (gloves). The PSP gets plain GE T4/T8, swizzled the PSP way by texconv.
- PS2 skeletons differ from GC in places (pl00 bones 64+: 5 hair bones instead of 22, jacket bones under bone 2). The
  GC heads and cloth tables (pl_cloth.cpp) stay; ps2swap.rebind moves weights on mismatched PS2 bones to the nearest GC
  bone segment (6067 vertices over em/). PS2 hair lands on GC bones 64-66 only (less sway than GC).
- r214 stop: Esp1b_SpTrans read div from pad_EC (0xFC under gcc) instead of m_Free (0xF8): div^2 vertices past imm_cap
  overran .bss. Fixed in esp_sub.cpp; Re4WgPort drops stores past the capture, GXBegin logs oversize draws.
- ppdbg.py --ignore LO-HI: a write watch resumes on hits from those PCs (skip legitimate writers).

2026-11-20, room tour: `python3 port/tools/tour.py` walks all 121 rooms in one PPSSPP boot (pad command `ROOM`,
io.c + compat.cpp `re4_test_room` = SceAtExecRoomJump); the OSD shows the room code. Stage-0 rooms r002-r015 draw nothing.
`port/tools/compare.py all` = port spawn shots + Dolphin spawn refs + flagged pair sheets (build/cmp/report); untested end to end.

2026-11-20, device results and repository cleanup:
- dev_145 (point lights only where the light set needs them, directional otherwise; 2D path native): 13.8 fps, CPU 45-47 ms,
  GE wait 25-27 ms (dev_144: 13.1 fps, CPU 46-48, GE wait 28-30). Light slots point 77 -> 12. Census: list RAM 34375 /
  eDRAM 19918 vertices, indexed RAM 1554. prof RENDER SETUP 430 vs 361; EmMgr.move ~100 and Player ~50 appear (0 in
  dev_143/144), not yet explained.
- dev_146 (gesig, ms/frame under the probe): list 11 kind 0 (unlabelled) 40.7, 11/1 28.4, 19/4 10.0, 11/2 8.1, 13/3 6.1,
  11/3 5.1, 16/2 3.3, 18/4 2.3. List 11 kind 0 is the next lead.
- Cleanup: deleted the dormant PSPA pipeline (port/native, psp*.py, native checks, NATIVE_PLAN.md, model.h/model.cpp
  native fields), the standalone ME worker (port/me; MIST stays), port/third_party, old probes and tools (vlm.py,
  gxcalls.py and the GXC_TABLE caller table, cpuprof, sndtest, rebatch_skin, holes_sweep, hairstudy, ...), ad-hoc checks,
  dead glue functions (gc-sections list: sdkmath C_MTX44/QUAT/VEC, unused GX/VI/OS calls), the nr.h census probe.
  Docs moved to docs/ (target.md, performance.md, me.md). build/ pruned 7.5 -> 5.4 GB (disc_perf_* gone). Removed
  sources are in ~/.Trash/re4_cleanup_2026-11-20. Village PPSSPP run after it: 29.9 fps, no crash.

2026-11-20, 2D path native + causes in lists 11/13/19 (PPSSPP-checked; device: see above):
- Static world GE cost: PPSSPP census (nr.h, one frame in 120: `census static verts`) = 58k unindexed + 2.4k indexed
  vertices a frame, so dev_143's 14.2 ms static GE time was ~233 ns/vertex against 40 ns for an unlit unindexed vertex
  (gebench). dev_144 sent ~2 point lights per light set (77 point slots / 41 sets, ~60 ns each); the rest is fill and
  texels. Main suspect: point lights. Fix (same day): every non-spot light goes to the GE as directional (gx.c `lit_dir_thr`;
  `litdir.txt 0.25` = old). Strips: already used (nr_part draws the strip when shorter than the list); most static parts
  draw the unindexed streams (dl_trim). Geometry eDRAM (1 MB) is full on the device; the rest stays in main RAM.
- Immediate VRAM ring bug (gx.c `vram_imm`): after a miss the head stayed put, so one small in-use entry after it sent
  a 32 KB HUD texture to main RAM every frame (log: `imm ring ... in use 2-3`, dev_143 too). Fix: skip past in-use
  entries to the next free gap. Now 0 misses. Candidate cause of list 19's 9.3 ms GE time (device to confirm).
- ID units (HUD, menus, codec) native: IdGeneralTrans skips common units with material alpha <= 1 (alpha test GREATER 1:
  invisible; ~half the units); IdCommonTrans without a mask texture goes to `glue_id_quad` (CPU transform of 4
  vertices, GX blend / alpha / Z setters, texture map 0, one sceGuDrawArray): no TEV evaluation, vertex decode or 16
  GX vertex calls. PPSSPP: 26 units 659 -> 318 us. Same pixels as the GX path in the village and the manual; the codec
  frame now draws (the GX path's particle cap dropped it). gxdbg 800 = the old GX path (A/B).
- Guard-band planes cached per model matrix (nr_guard_planes ran per part; same clip output).
- gesig: immediate and ID draws now set kind 4 (they kept the last kind, so list 19 showed as "kind 6").
- Removed the TEMP effect / ID survey (esp.cpp EspTransProbe, id_sys.cpp, gx.c espsurvey) and gx.c dbgup.
- Not done: light setup on the ME (the frame is GE-bound, GE 44.7 vs CPU 30.4 ms; decide after dev_145/146).

2026-11-20, where the frame goes (village spot, 42697 tris). GE per label (dev_143, gesig + gebusy): GE busy ~44.7 ms
(the 22.8 ms "type 11 kind 0" label is the GE idle until the frame-end kick, = the CPU frame, not work). World list 11
21.1 (static 14.2, skinned 4.3, clipped 2.0), list 19 (IdSys HUD / 2D + what follows it) 9.3, characters 13 6.8,
Filter00 1.5, all effects ~1.0 (fire 0x48 0.5, overlay 04 0.4). CPU in RENDER SETUP by OT type (dev_144 cpusamp
`--tag 100+type`, 46.5 ms frame): GE wait 13.9, list 11 5.4, 13 3.6, 16 4.0, 17 2.3, 18 1.4, 19 4.5 (GX immediate
emulation: decode_verts / imm_draw / tev_eval). 25-31 % of list 11/13 samples are kernel calls. cpusamp failed since
edram4.prx (0x800200D9, kernel memory): buffer halved to 256 KB. Math (dev_143/144 builds): PS* wrappers are aliases,
small Vec ops inline (vec.h), C_MTXInverse on the VFPU (self-check 1e-6).

2026-11-20, effect fill cut (dev_141, same spots as dev_140):
- Colour buffers 5650 with ordered dither (`framebuffer.h` RE4_FB_PSM): half the bytes per blended pixel, 544 KB more
  VRAM (texture arena 2256 KB on 4 MB). No destination-alpha blend factor in the village or the manual (probe).
- The game's frame-start full-screen quads (additive sky fill, depth reset) fold into the frame clear (`clear_absorb`,
  gameplay frames only: codec/manual/menus draw full-screen quads in a scissor box). 2D fill 522k -> 261k px/frame.
- Particle cap: blended 3D quads (<= 4 verts, no z write) over 1/4 screen fade out, gone at 60 % (gameplay frames).
- Device: village spot (42697 tris) 19.0 -> 21.9 fps, CPU 29.2 -> 29.6 ms, GE wait 23.2 -> 15.8 ms; title 18.0 -> 24.0 fps,
  GE wait 36.2 -> 22.2 ms. Village A/Bs drift with fps (the script's camera is elsewhere at a lower fps): compare the
  steady 42697-triangle spot only. User reported codec/manual glitches before the gameplay-only limit; not seen after in
  PPSSPP, codec screen not re-checked.

2026-11-20, 4 MB eDRAM in the normal launch:
- The boot stub loads `edram4.prx` (port/devtest/edram4, kernel module) from the game folder before re4.prx; boot.txt logs
  `edram4.prx load .. start ..`. package.sh and snap.sh copy it. Missing or refused: 2 MB as before. Loading works from
  the stub on ARK (dev_140, no PREMOD).
- On 4 MB the texture arena grows by 1 MB (688 -> 1712 KB, `VT_EXTRA`); geometry gets the last 1 MB (was 2 MB; full).
- dev_140 vs dev_134 (village, frames 2640-3240): 17.6 -> 19.0 fps, CPU 37.9 -> 29.2 ms, GE wait 18.8 -> 23.2 ms;
  resident textures 1518 KB, full 0 (was 67 misses/frame). Title 16.8 -> 18.0 fps, GE wait 39.5 -> 36.2 ms. Main-RAM
  texel reads were slowing the CPU's cache misses. The GE is now the limit: effects fill 1.31 M px 3D + 0.52 M px 2D per
  frame (~14 screens).
- Effect textures: swizzled (PPSSPP village count per frame: ~10 swizzled, 2 DXT, ~1 linear where the height is not a
  multiple of 8). Not a cause.
- SM64-port ideas checked: GE stall updates are already batched (16 per frame, KICK_EVERY 6); vertices already come from a
  per-list pool and offline CALL fragments, and the GE transforms (no CPU triangle loop). No gain expected.

2026-11-20, effects back on (fire, smoke, screen filters):
- Converter: `conv.py` `eff_scripts` / `esp_seq` / `esp_path` / `ear` swap the EFF script tables (est/sst/path, cEspSeqHead
  0x30 + cEspSeqTbl 0x12C records, PATH_UNIT 0x28, EAR area tables). `esp.h` / `espgen.h` unions reordered to match.
  The eff_sys.cpp estRegist cut in prep.py is gone. Disc: `build/disc_snd` (device snapshots now link it, snap_tpl).
- Device hang at the title (dev_124..132, black screen, 0 tris): the effect code ran on the old unconverted
  `build/disc_snd` data. Fixed by the disc_snd link (dev_133 passes). `glue_memmap("heap switch")` (gx.c) removed too:
  it was where the hung thread sat (memmap.c stack scan); memmap now skips stacks outside user RAM.
- Device cost (dev_133, village frames 2640-3240): 14.7 fps, GE wait 26.9 ms. Cause: full-screen 2D passes, 7.5
  screens of fill per frame. Three sample GXCopyTex destinations (blur/glow from an EFB copy, never made: stale
  memory); now skipped in `imm_texture`. Also skipped: draws that write nothing, alpha-0 fades. The `imm:` line now
  logs fill (bounding box px, 2D/3D) and skipped draws. Left: the game's sky fill (fog colour, z ALWAYS) and a
  depth-only clear quad, both full screen.
- Device A/B (village script): no immediate draws (gxdbg 10, dev_135) title 29.9 fps / GE wait 0, village 24.5 / 8.8;
  effects on (dev_134) 16.8 / 39 and 17.5 / 18.8. gecycle 6 (no fill, dev_136): GE wait 0 everywhere, so the effect
  cost is pixel fill. texprobe (dev_137): title GE 39 -> 21 ms (texel reads from main RAM); the VRAM texture arena is
  full (688 KB). Added a 192 KB VRAM ring for immediate-path textures (`vram_imm`): no gain at the title (dev_138,
  38.7 ms). Per-draw GE timing with sceGeListSync(id, 1) polling does not work on the device (never reports the stall:
  100 ms per draw, dev_139 killed). Next: time draw groups with a GE signal/finish instead.

2026-11-19, ground holes and missing tower in the village: the triangle budget (`nr_budget_frame`, nr.h) scaled
`dl_far` and `dl_far_prop` down to 0.10, which culled ground parts, buildings and the tower. Fix: the budget now moves
only `dl_lod_dist` (floor 2000). Ground, buildings and villagers are back (PPSSPP vil3), but the village is still
52-57k triangles at the LOD floor, over the 48k budget. Audio: game-side `mus`/`snd` show 0 underruns and 0 late; the
underruns heard in PPSSPP come from host speed (63-79 %) under that load.

2026-11-19, GE immediate path restored (gx.c, "immediate path"): `GXBegin` batches are captured again
(psp_prelude.h `re4_wg` writes big-endian to `re4_gxw`), decoded on the CPU (per-batch attribute table), TEV reduced
to texture x one colour, drawn with VIEW/MODEL identity. GXEnd is inline, so the next GX call (GXC macro) draws the
pending batch. Textures only from offline data (`tex_bind_pair`, `tex_bind_native`, `tex_bind_side`); a miss skips the
batch and counts in the `imm:` line. Native entries call `imm_leave()` to restore their state once per run. Memory:
nr.h `dl_trim` frees the unused paths of plain meshes at their first draw (village 4.9 MB, heap in use 12.8 -> 8.6 MB,
`RE4_HEAP_KB` 10240).

2026-11-19, memory with sound on: the village crashed with `OSCreateThread: 80020190` (no memory for a 128 KB task
stack; 90 KB of the user partition was free). Cause: sound on holds 9 ARAM pages instead of 3 (pages 0-5 = ~5 MB of SFX
banks; 13-15 = the game's 3 MB heap swap), 5 of them in the user partition. `port/glue/memmap.c` now logs the user
partition map at every heap switch and on a fatal error (blocks, free holes, C heap use, stack peak per thread, ARAM
fill). Fixes (PPSSPP, village: partition free late 90 KB -> 5.8 MB, 30 fps, SFX + music playing):
- C heap 12 MB -> 9 MB (`port/pspsys/heap_kb.h`; peak malloc arena 7.4 MB in the village; other rooms not measured).
- Stacks (measured peaks: game 4 KB, tasks 3 KB, audio 1 KB): game 1 MB -> 256 KB, re4_task 128 -> 32 KB, re4_snd /
  re4_ax 64 -> 16 KB, re4_dvd 64 -> 32 KB, main 256 -> 64 KB. memmap warns past half use.
- Image 8104 -> 7515 KB: `-ffunction-sections -fdata-sections` + `--gc-sections` (build/link/linkfile_gc.prx = the
  SDK script with KEEP on the import/export tables), -240 KB; REL modules at `-Os` (build.py `mod_opt`, env
  `RE4_MOD_O2=prefix,...` keeps chosen modules at -O2), -336 KB. Device CPU effect of -Os not measured yet.
- mus.c frees a player's 64 KB of buffers when its stream closes.
The ME clipper (me.c) arena is now the tail 64 KB of each vertex pool (no extra memory); ME_RING 32.

2026-11-19, dark scenery fixed: r101 ground was lit at half brightness (17.4 vs ~40). Cause: `nr_plain` (nr.h)
switched lit coloured meshes to the offline unindexed streams (UV16/XYZ16, no normals) and cleared the normal bit
in VTYPE, so the GE lit them with no normals. Fix: meshes with normals (flags 1) keep `vb_plain`. Unindexed streams
stay in use only for unlit meshes. The device cost of the indexed path is not measured.

2026-11-19, device frame budget (village script, frames 2640-3240): dev_98 (lighting fix) 15.2 fps vs dev_97 18.9.
The profiler kept only 12 names and dropped the game-logic marks; `NPROF` in gx.c is now 24. dev_99 (same code + NPROF)
14.6 fps = 68 ms/frame: Render() OT execution 21.4 ms CPU + 12.8 ms GE wait, EmMgr.move 11.4, objTrans 6.9,
Player 6.5, CameraMove 2.7, IdSys + effects 2.4, scenario/objects/rest 3.3. dev_100 (`gebusy.txt`): GE busy 53 ms/frame.
CPU (~55 ms) and GE (~53 ms) are each over the 33 ms budget. New since dev_97: the guard-band clipper (`nr_clip_part`
+ `nr_pd`, ~11 % of CPU samples, ~1000 parts / 120 frames). Not split yet: how much of the GE rise comes from the
lighting fix's indexed path.

2026-11-19, enemy and draw-submit fixes (device, same script/frames). cpusamp now tags samples by phase (scratchpad word
0x00013FFC: 1 + last ProcessTickGet index, 100 + OT type inside ExecOt; `cpusamp.py --tags`, `--tag N`).
dev_102: effect deletes (`EspDelete`, called per enemy per frame) walk a sorted live-slot list (esp.cpp
`EspLiveEach`) instead of every 0x150-byte slot; `RotMatrix` uses one VFPU sin/cos (`glue_sincos3`). EmMgr.move
11.3 -> 10.3 ms, fps unchanged (14.6). dev_103: `nr_clip_part` computes one outcode per vertex instead of 5 plane
tests per triangle corner (identical clip counts in PPSSPP): draw submit 35.5 -> 31.3 ms, 14.6 -> 15.5 fps.
dev_103 draw submit (31.3 ms): GE wait 13.6, per-part GE commands 4.5, guard-band clipper 4.3, lighting 2.5,
model walk/cull 2.1, skinned characters 0.8, other 3.5. Enemy animation math (Hermite, bone matrices) is ~2.5 ms.

2026-11-19, GE time per draw kind (`gesig.txt` + `gebusy.txt`: a GE SIGNAL at each change of OT type / ExecOt
function / draw kind, stamped by the signal interrupt; gx.c `gsig_*`, kinds set in nr.h). dev_104: GE busy 54 ms/frame
(46k tris). dev_105 adds `gecycle.txt` = 6 (1-pixel scissor, no fill) -> 35.5 ms, so vertex/setup 35.5, fill 18.5.
All game draws go through `ModelRender`. Per kind (total / of it vertex): room static models (list 11) 23.5 / 10.2;
skinned characters (list 13) 12.5 / 12.3; room skinned (11) 7.3 / 5.9; list 16 static 3.8 / 1.0; list 13 static
2.3 / 2.2; near-plane clipped parts (11) 2.3 / 2.1; list 17 skinned 2.1 / 1.8; rest < 0.5. Skinned = 22k tris,
1.17 MB GE fetch/frame, drawn as indexed triangle lists (3 vertex transforms per triangle, the GE has no post-
transform cache). PPSSPP cannot time this (signals land out of order there); device only. The `frame start` label
(~34 ms) is GE idle before the frame's list is kicked, not work. ot_type 7 models are queued twice (lists 17 and 11)
but draw disjoint parts (be_flag 0x08000000 / info 0x40): no double draw.

2026-11-19, GE per-vertex costs measured on the PSP-2000 (`port/devtest/gebench`, `ldstart host0:/gebench.prx`, output
`build/run/gebench.txt`; copies `gebench_1/2.txt`). Port vertex format (u16 uv, s8 normal, s16 xyz, u8 weights), 333 MHz:
indexed list from main RAM 191 ns/vertex, indexed from VRAM 99, **unindexed 40** (strip or list); +~50 ns per bone weight
(unindexed 1/2/4/8 weights: 65/115/215/416); point lights ~60 ns each (unindexed 2/4 point: 165/275), directional
lights ~free (4 directional: 60); draw overhead ~0.3 us; 8 bone matrices ~1 us. Indexed fetch and point lighting are
each a ~190-280 ns floor and hide one another: the table predicts the frame's 35.5 ms vertex time (124.8k verts x ~277)
and dev_107/108 (-5 / -8 ms). GE point-light attenuation clamps at 1 on hardware (k0 < 1 does not brighten): the
overbright copies stay. Probes dev_106 (blend off): 0 ms; dev_107 (no light copies): -5 ms; dev_108 (GE lighting off):
-8 ms; dev_109 (gxdbg 40) void (no effect on the native path). `gedump.txt` logs a GE list walk every 120 frames
(gedump.h); `genolight.txt` / `nocopy.txt` are the lighting probes. Fixes: (1) point lights far from the draw's
bounding sphere (radius / distance < `lit_dir_thr` 0.25, `litdir.txt` overrides, 0 = off) go to the GE as directional
lights with the falloff at the centre (gx.c `lit_bound`): village point-light vertex work 323k -> ~170k, image unchanged
(PPSSPP diff 0.04/255). (2) Rigid unindexed streams keep the normals (14 bytes, stride in the header's prim words) so
lit meshes use them (`nr_plain`); before, 99.8 % of the verts were drawn indexed. (3) Skin batches unindexed (vertices
in draw order, SkHead word 2 = 1; `GEMODEL_SKIN_UNINDEXED=0` = old).
Device dev_110 (all three, village frames 2640-3240): **18.2-19.4 fps** (dev_104 11.3), GE busy 54 -> 3-6 ms/frame,
47k tris. Now CPU-bound: the osd CPU figure rose 33 -> 46-52 ms.
2026-11-19, the CPU rise explained (device, same script/frames; the game is deterministic per frame: same tris at the
same frame across runs). (1) ~5 ms: draw distance. dev_104 sat at far scale 0.35, dev_110 at 0.68 (14k vs 9k nr
instances per 120 frames): with the old geometry more frames went over 48k tris, each shrinking the scale; now one 60k
peak shrinks 1.0 -> 0.68 and the tris then stay under budget. dev_112 (`farscale.txt` 0.35 pins it): CPU 49 -> 44,
21.4 fps. (2) ~4 ms: no idle time in the frame. dev_113 (`fdelay.txt` 40000: a 40 ms idle sleep at the frame end,
counted as ge wait): CPU 44 -> 40 at the same frames (cause not isolated; cpusamp shows no other thread's code).
(3) ~1 ms: the new light code (`ge_lit_set_impl` + `lit_bound`). Not GE bus contention (dev_111 `gesync.txt`: no
change). Change kept: the far scale grows only while the frame makes 30 fps (`swap_dt_us`, nr_budget_frame); dev_114
shows it does not lower the village's 0.68 (that is the start value after the shrink).
2026-11-19, draw distance capped at 25000 units (user: no growth; re4dc's "Full" distance; nr.h `NR_FAR_CAP`, small
parts 18750; the triangle budget can still shrink below it). Village fog is -7075..175030, so the game's own fog barely
fades at 25 m, but the PPSSPP shots with the cap look like the uncapped ones (village enclosed, backdrop kept).
dev_115 (gebusy): **21.2 fps** (dev_110 18.5), CPU 49 -> 43.5 ms, 9.5k instances/120 frames (was 14k). A fog ramp that
reaches 100 % at the cull distance (re4dc's trick, gx.c `fog_fit`) exists as `fogramp.txt` but is off: the sky dome is
an ordinary depth-writing room object inside 25 m and turns solid fog colour. Not checked yet: the lake rooms (r10b,
r11a, r11b; re4dc exempts them) and other open rooms for pop-in at 25 m. No distance-based update-rate reduction is used
(user rule); the `Frame_cnt & 1` alternations in doors / racks / effect generators are the original game's.

2026-11-19, CPU shaves (device, same script/frames, gebusy). dev_117: `nr_clip_part` outcodes branch-free (sign bits of
the five plane distances, k-scaled planes in locals; same clip counts), CPU 43.5 -> 42.4 ms, 21.7 fps. dev_118:
`MakeWeightPalette` blends on the VFPU (trans.cpp `__psp__`; 2530 -> 1832 samples, the rest is the store stall into
the uncached-to-be palette), ~42.3 ms. dev_119: `ObjHitCheck` (camera rays, flag 1 = box bodies only) walked ~250
ObjMgr works 5 times a frame for ~3 box bodies (1.1 ms, cache misses); now the box bodies are collected once per frame
(key: `Frame_cnt`, list head, `re4_unit_link_gen` bumped by `cUnit::setNext`) and rechecked on use; a side-by-side
self-check gave 0 mismatches in 5400 calls. Leon's "elbow to the screen edge" after a hit: a palette probe (bad
bone words, out-of-range matrix indices) found nothing over the hit and death; not reproduced since (user: looks good).
More scans removed (each with a temporary side-by-side check in PPSSPP, 0 mismatches): dev_120 `EspMove` / `EspTrans`
walk the live-slot list (`esp_next_slot`) instead of all 1024 slots, and `eprintf_main` skips formatting with
`debug_mode` 0; dev_121 `IDSystem::unitTrans` (HUD, O(n^2) child search) uses per-pass child lists built in `trans()`;
dev_122 `EfmDelete` keeps the list of id 4/5/9 slots (rebuilt when `re4_unit_link_gen` changes; ~2 calls a frame over
309 slots) and `sqrtf` / `__ieee754_sqrtf` are `sqrt.s` (newlib's was a bit loop; bit-identical). Device osd CPU
dev_118 -> dev_122 per window: 43.9 -> 41.3, 42.3 -> 40.2, 44.3 -> 42.2, 43.2 -> 40.6 ms (~-2.3 ms), fps 21.3 -> 21.8.
dev_123: `SINF` / `COSF` (game) and libm `sinf` / `cosf` on the VFPU (`vsin.s`; within 3e-6 of double sin/cos to
+-32 rad, 7e-7 to 1000 rad with a two-part 2 pi reduction; the pad script follows the same path, same triangle counts),
`cRoomData::getRoomSavePtr` memoised per room (constant table). Device dev_123 vs dev_122: 41.3 -> 40.7, 40.2 -> 38.9, 42.2 -> 41.0,
40.6 -> 37.2 ms; fps 21.8 -> 21.9-22.2. dev_118 -> dev_123: about -3 to -6 ms CPU per window. Keep each run's samples: `cp build/cpusamp.bin
build/run/dev_N.samp` (the next run clears it).

Native offline batch coalescing preserves all628Leon/enemy parts while reducing draw records23–24%;
both resulting packages pass the real PSP reader. Game integration/performance remains pending.

**Not achieved.** The expanded native room/enemy branch measured **18.90 fps** on hardware (dev_97; native VRAM residency),
with no detected allocation/draw faults; the older partial-native dev_93 measured21.08fps. CPU/GE costs
increased with migration and remain optimization work;
the older dev_90 baseline was 23.12 fps with different assets/targets. Selective image prefetch removed
heap exhaustion and reduced peak heap to 9,542 KiB. [docs/performance.md](performance.md)
records exact experiments. Runtime GX FIFO capture is removed, but legacy model/TPL metadata and hashed
sidecar lookup remain and must be replaced. Native model/material/texture packages and a bounded C reader exist. The standalone reader passed
on real PSP for 278 models, 191 texture sets and 661 images; 34 host tests pass. Archive-scoped model IDs are embedded in all three sample CPU files. Game model infos now acquire shared
native records and release them on destruction; package registration and Leon record acquisition passed
PPSSPP smoke checks. Native texture-set IDs are embedded in all three samples; model infos now acquire/release shared sets.
Pixel/CLUT prefetch now runs at model texture registration with shared record ownership and tested
failure cleanup. Supported native model/material records now draw through the game-integrated consumer (static room
mesh smoke has nonzero drawn parts). Advanced materials still use the old consumer during migration.
Full-room memory budgets, complete material parity, visual validation and hardware timing remain incomplete. Direct native mesh submission passed four real PSP rigid/skinned near/far pixel checks; this is still a standalone component. Native layered alpha/tiled mip handling
also remains work. This is not a new game FPS result. Audio is deferred to custom ME ownership.

## Build

```sh
port/tools/setup.sh                    # toolchain / data checks, build/bin helpers, PPSSPP GAME/RE4PSP links
python3 port/tools/build.py -j 10      # prep + manifest + compile + module links + build/obj/game_all.o
python3 port/tools/link.py             # PSP link -> build/link/re4.prx + EBOOT.PBP (64 MB mode)
port/tools/run.sh -l 120 NAME          # install in PPSSPP, run 120 s, log build/run/NAME.log, screenshot build/run/shot.png
port/tools/package.sh                  # asset-only memory-stick package: build/psp + files.sha1
```

The memory-stick package loads directly from its `disc/` folder. The
packager writes `disc/files.idx` and small headers for the game's
statically linked modules. The GameCube image path is available for
existing development setups.


Needs the pspdev toolchain in `~/pspdev` (GCC 15), PPSSPPSDL.app, Xcode command line tools (Swift helpers in
`port/tools/mac`), optionally PCSX2 for reference screenshots, and your own PS2 disc image (SLUS-21134, `RE4_PS2_ISO=`, default
`../Resident Evil 4 (USA).iso`). Converted data: `port/tools/ps2build.sh` (build/disc_ps2only).

## How the decomp becomes PSP code

- `port/tools/prep.py` copies `decomp/src` + `decomp/include` to `build/tree` with mechanical rewrites:
  register pins (`asm("r31")`) dropped, `fabs`/`frsqrte` asm -> builtins, empty `asm("")` scheduling hints -> no-ops,
  `.section` asm removed, GQR setup removed, paired-single single-value loads/stores (`psq_l`/`psq_st`, qr2 u8, qr5 s16)
  -> casts, the locked-cache address 0xE0000000 -> `re4_lc`, GCC 2.95 asm-label names -> GCC 15 names, the decomp's
  libc headers wrapped in `extern "C"`; plus small literal patches (`PATCHES`) and whole-function replacements
  (`port/tools/func_patches.py`: SQRTF / SINF / COSF / LIMIT_ANGLE, the skinning loops CalcSk1_x / _x2 + GQR6,
  DLL_Link / DLL_Unlink). `port/src/` and `port/include/` override or add files (e.g. the yz2 decoder in C).
- `port/tools/manifest.py` takes the unit lists from the decomp's own config: 349 main units, 105 REL modules
  (338 units, each compiled with `-DREL_MODULE=<mod>`). Left out: `src/lib` (SDK, CRI, C runtime), the game's bundled
  C library (`game/*.c`, the PSP newlib replaces it), the debug editors (Tools, t_*).
- REL modules are linked into the program: each module is one relocatable with its own private copies of shared
  objects; symbols another module or the program uses stay global in the first module defining them; entry points are
  renamed `<mod>__prolog` etc. `port/src/psp/rel.cpp` + the generated `build/gen/rel_table.c` replace OSLink: the game
  still reads the REL image out of its archive, DLL_Link finds the linked module by the header's id.

## GameCube memory map on the PSP

- No GameCube RAM image (2026-11-13; before, `re4_gcram`, a 21.7 MB array for 0x80350000..0x81800000). Two blocks are
  taken from the user partition at start (`port/glue/os.c` `re4_bufs_init`):
  `re4_m_low` (640 KB) = DVD buffers 0x80350000 / 0x80360000 and sound data 0x80370000;
  `re4_m_main` (18.8 MB) = option 0x807AC000, player 0x807EC000, weapon 0x80904000 and the main heap 0x80974000..
  0x817F4000 + `RE4_HEAP_EXTRA` (2 MB more heap than the GameCube), with the IPL font addresses (0x816D3100 /
  0x817D3EE0) inside it. prep.py still turns the constants into `RE4_GC(addr)` (psp_prelude.h), which now picks the
  block. The GX FIFO (0x803F0000), the XFBs (0x80460000) and the GameCube core window (0x80578000) do not exist on
  the PSP: those addresses map to `re4_m_low` and are only passed around (GXInit, VISetNextFrameBuffer ignore them);
  the core archive has its own buffer (`re4_core_buf`). PRX image bss: 24.5 MB -> 2.8 MB. Device (dev_58): boots and
  plays the village, heap 15.5 MB (peak 12.7), 8.4 MB of user RAM free.
- `re4_gc_lowmem` stands for the OS low memory at 0x80000000 (bus clock 162 MHz at +0xF8).
- Pointer tests: `0x82FFFFFF` -> `RE4_PTR_HI`, comparisons against `0x80000000` -> `RE4_PTR_LO` (PSP user RAM
  0x08000000..0x0BFFFFFF), `VALID_PTR` likewise; `(s32) x < 0` style tests -> `re4_s32(x)`, an overload that keeps
  the meaning for numbers and answers "a real address?" for pointers (psp_prelude.h).
- Ordering tables (PS1-style AddPrim lists in libgpu.cpp, act_btn, block, sce_sys, sce_at): the GameCube marked an
  entry by its address' bit 31 and decoded with `| 0x80000000`; the port sets the mark explicitly in AddPrim and
  decodes with `& 0x7FFFFFFF`.
- For the glue: OSGetArenaLo/Hi return the bounds of `re4_m_main`; the game itself puts heap 0 at RE4_GC(0x80974000)..
  RE4_GC(0x817F4000) and expects OSInitFont to write the font at RE4_GC(0x816D3100) (or 0x817D3EE0).

## How port/glue was first built (2026-11; today: port/glue/README.md)

`link.py` builds `port/glue/*.c` into the program unless `--glue DIR` is given. OS (lock = recursive LwMutex for
OSDisableInterrupts, reports, arena, time at the 40.5 MHz GameCube timebase, stopwatches, caches), threads (OSThread on
PSP threads, priority 0x18 + p, own suspend counts; the game's coroutine scheduler relies on strict priorities),
semaphores, DVD (reads the .gcm through its FST on a worker thread: `ms0:/PSP/GAME/RE4PSP/re4.gcm`, in PPSSPP a symlink
to the disc image), VI (vblank thread runs the retrace callbacks), PAD (PSP buttons -> GC pad 0), ARAM (16 MB address
space like the GameCube, backed by 1 MB pages allocated on first write; DMA = memcpy), memory card (`card.c`), audio (`snd.c` SAS effects, `mus.c` VAG music) and movies (`mov.c`), the SDK math (C versions extracted from decomp/src/lib),
OSAlloc = the SDK source itself (`port/src/psp/osalloc.c`, the game walks its heap cells), GX on sceGu (`gx.c`, below).
The glue also fills the SDK structures the game reads back: ARQRequest, OSThread.state / suspend, the 0xDEADBABE
stack guard. Thread handover: the GameCube runs a resumed / woken higher-priority thread until it sleeps, suspends,
waits or exits, even with interrupts off; the task scheduler (pCTask) depends on it. OSResumeThread / OSWakeupThread
therefore release the lock completely and wait for one of those states (glue_itask_wait); OSWaitSemaphore marks the
thread waiting; semaphores wake in priority order. `input.txt` next to the EBOOT scripts pad presses for unattended runs (`<read no> <buttons> [frames]`).

Disc: G4BE08, the Nov 25 2004 review build the decomp is made from (two discs; `port/tools/verify_disc.py IMAGE...`
checks the disc id and main.dol / RELs against config/G4BE08/build.sha1). Disc 1 is the base; disc 2 (the island stages st3/, evd, 4 RELs, movies) is read through
`re4_2.gcm` (optional, see "Disc 2" below). The enemy / weapon / player RELs sit inside em/*.drs; the port links all module code into the program.

Sound is cut by default (RE4 Lite; sound.txt turns the effects on, see "Sound on SAS"): prep.py `sound_off` guards the 58 sound entry points (port/tools/sound_api.txt) with the
"done / nothing" answers their callers wait for, and the archive reader skips sound blocks (re4_sound_off = 1).
Effects are cut too: EspDataLoad registers an effect pack's textures and effect models (breakable boxes and other
props take their textures from them) but not its effect scripts (est / sst / path stay big-endian). Radio calls and
cutscenes are cut: r100's opening call is skipped, cDataCtrl refuses .evd files.

Three decomp functions had no return statement (GCC 15 turns that into endless loops): dvd.cpp ReadCheck,
cItemMgr::available, cEmWindow::SetBreakEsp - patched. `port/tools/debug/ppdbg.py` = PPSSPP debugger thread dump (the
debugger: run it outside a sandboxed shell, PPSSPP cannot open its port inside one; `--samples N` repeats the running
threads' backtraces with registers).

Endianness: `port/tools/conv.py IMAGE.gcm` writes little-endian copies of the files the game parses to `build/disc_snd/`
(PPSSPP memstick `GAME/RE4PSP/disc` symlink); `dvd.c` reads a converted file when one exists (and its own length).
Converted: TPL headers, fonts, the archive containers (1 KB part headers; sound parts set to skip), container bodies
and the REL module header after them, MDT messages, SMD, BIN models (header, parts, vertex / normal / texcoord arrays,
weights, shapes; the display lists stay big-endian), FCV / SEQ motions, SAT / EAT collision, SHD, CNS, ITM, UWF (2D
layouts), LIT, CAM, TEX, EFF (textures + effect models), BLK (scenery block streaming), SMX (scenery object
parameters), AEV / ITA (scene areas and items), ETM / ETS (room props), RTP (enemy routes), SAR, EMI, FSE (areas only),
sizetbl, roomInfo. Texture data: converted to the GE's own layout in place (`port/tools/texconv.py`: CMPR -> DXT1,
CI4/CI8 -> T4/T8 with converted CLUTs, I4/I8/IA4 -> T4/T8 with fixed CLUTs, IA8 / RGB5A3 -> 4444, RGB565 -> 5650,
RGBA8 -> 8888; untiled, swizzled where the size allows), so the GE samples the game's own copy. Still blanked: EAR,
ESE / DSE / STB (sound), EVS / DRA / MAP and a few small ones; OSD is kept as is (never read). Rooms ship decompressed ("RAW" body, the
patched Yz2Decode copies it). A container entry whose tag has no converter gets its tag blanked, so GetDataExt reports
it missing instead of the game parsing big-endian data (`conv.py --tags` lists the tags seen); an entry a converter
rejects is reported and blanked the same way. Rule for GX: data in the command stream (display lists, captured
immediate vertices) is big-endian, data reached through GXSetArray is native.

prep.py rewrites for the CPU differences: big-endian byte views (`union { u16 w; struct { u8 a, b; }; }`) reversed
(not in motion.cpp, whose byte readers read the converted little-endian keys); `(s32) p < 0` "is a pointer" tests ->
re4_s32 (re4_s32p for the u32 "offset or relocated pointer" in MotionSetCore); local copies of the GameCube RAM range
test (`p - 0x80000000 <= 0x02FFFFFF`) -> PSP RAM; `new (p) T()` -> `new (p) T` (C++98 did not zero-fill; GCC wipes
fields set before the constructor, e.g. cEm::subArc); unaligned data: re4_u16u (byte loads) for the motion kind words
and key frame lists, cCtrl::work 4-aligned. The PSP faults on unaligned halfword / word loads, the GameCube did not:
more of these will turn up (PPSSPP's IR core reports them as "Alignment").

## Sound on SAS (2026-11-08)

> Historical. Since 2026-11-27: VAG music (no .at3 shipped) and an own ME worker; current state in STATE.md section 0.

Switch: `sound.txt` next to the EBOOT (nothing else; no second build). `glue_snd_init` (snd.c, called from main) then clears
`re4_sound_off`; without the file the 58 sound entry points stay stubbed as before (STATE.md section 6).

- **Data (one version).** `conv.py IMAGE1 IMAGE2 --snd` is the only converter run now: `build/disc_snd` holds the `--snd`
  `.das`/`.drs` (kept nests, little-endian tables) and `snd/*.vag|idx|alias.tsv`. The PCM part (record type 2) of every
  kept pair holds the VAG bytes, appended to the file (sndconv.py `nest_in_place`); the game's unchanged archive reader
  loads them to ARAM at `pcm_adrs`. Cause of the old `HALT main.cpp(548)`: not the nests but the port's room-buffer check
  (read.cpp patch, `fi_.length > 0x5E0000`): room files grew by their appended nests, so `glue_fatal` fired while the
  main loop waited (thread dump: `re4_task` in `glue_fatal` from `ReadAreaData`). The check now measures the body
  (header record 0). Without sound.txt `re4_sound_off` skips every sound record (`*ph += 2`). Checks with the `--snd` data
  and no sound.txt: G1.1-village-entry, G3.4-death-continue, G3.5-new-game, rooms/G3.1-4-05 all PASS.
- **Runtime (port/glue/snd.c).** AX/MIX subset of the game's ISS driver on 32 SAS voices: AXAcquireVoice/FreeVoice/
  SetVoiceAddr/Src/SrcRatio/State, MIXInitChannel/SetInput/SetPan (constant-power pan); the rest (Adpcm, Lpf, Aux, SPan)
  are no-ops. VAG frame start = (AX current address - 2) / 2; pitch = ratio * 32000 / 44100 * 0x1000; a sample that
  crosses a 1 MB ARAM page is copied. The audio thread (prio 0x13) loops `__sceSasCore` + `sceAudioOutputBlocking`
  (256 samples), reads the SAS end flags into `pb.state` (the game polls it to free voices) and runs the game's AX frame
  callback 200 times a second under the big lock. prep.py: `SOUND_NOMUS` (music, streams, door-SE file, `SndStatDisp`)
  stay stubbed (`re4_snd_nomus = 1`); `SndInit` has an SE-only variant (no stream / BGM / door tables).
- **Audible, measured (PPSSPP, 423 MHz).** PPSSPP's own audio dump (`DumpAudio = True` in ppsspp.ini, written to
  `~/.config/ppsspp/PSP/AUDIO/*.wav`; 40 MB per 4 min, delete it) of the G3.4-kill-pickup script, 235 s: total rms 2598,
  peak 32768 (932 clipped samples of 20 M before the 3/4 volume scale), rms per 5 s window up to 7061 during the fight,
  0 in the silent stretches; the game log's own mix meter agrees (`mix rms 3766 peak 32424`). 541 key-ons, 529 voice ends,
  0 `nofree`, 0 `unmapped`. Menu sounds, handgun shots, footsteps and enemy hits all start voices. Not judged by ear.
  G2.1-village-fps (same frames, village with enemies): 27.7 / 27.5 / 27.1 / 27.0 fps without sound.txt, 26.6 / 26.5 /
  26.3 / 26.3 with it (about -1 fps). Audio thread: 190-750 us per 5.8 ms round (mix + AX callback + lock waits),
  max 10 ms at room loads. PPSSPP numbers are relative; the ME benefit of sceSasCore is unmeasured (device only).
- **Device risks (not run on a PSP).** sascore is loaded with `sceUtilityLoadAvModule` (PPSSPP does not need it); the game
  heap holds ~160 KB more in a room with sound; ARAM pages 0..5 (sound region) now take the volatile partition first, the
  sub-screen pages move to the C heap (+4 MB at most); the audio thread takes the big lock 200 times a second.
- **Rebuilding build/disc_snd.** Whole-disc `conv.py disc1.gcm` first (about 10 min; it cuts the nests), then
  `conv.py disc1.gcm disc2.gcm --snd` (about 13 min; rewrites the 236 sound-bearing `.das`/`.drs` and writes `snd/`). A
  default run after `--snd` undoes the sound (the game still works, silent). The random-SE table (block word 1,
  `seRandomCheck`) is swapped by `sndconv.le_random`: left big-endian it was a wild pointer, which killed PPSSPP's JIT
  (this build has no exception handler, so any bad emulated access is a host SIGSEGV; the IR core reports it).
- **Log.** Every 5 s: `snd: 5s: keyon N end N cb N active N nofree N unmapped N | mix rms R peak P | thread us avg A max M`,
  and `snd: on VOICE from ARAM frames ... ratio cB pan` for the first 200 voices.

## Real-PSP audio test: SAS + ATRAC3 (2026-11-11, PSP-2000, ARK 6.61, PSPLink, 333 MHz)

> Historical: ATRAC3 music was replaced by VAG on 2026-11-27.

History: the test program (`port/devtest/sndtest.c`) was deleted in the 2026-11-20 cleanup; SAS + ATRAC3 now run in the game
(`port/glue/snd.c`, `mus.c`). The user listened: "music and sound sounds perfect".

Measured on the device (all from the log, not by ear):
- Modules: `sceUtilityLoadAvModule` AVCODEC, ATRAC3PLUS, SASCORE all return 0; `__sceSasInit(grain 256, 32 voices, stereo, 44100)` 0;
  `sceAudioChReserve` twice (256-sample and 1024-sample stereo channels) fine.
- SAS: `__sceSasCore` per 256-sample grain (5.8 ms): 163-260 us typical (avg 185-255), max 310 (1.9 ms once with 8 voices + ATRAC
  running). That is 3-4.6 % of a grain on the calling thread, rest on the ME. `sceAudioOutputBlocking` period 5803 us (exact
  256/44100), range 4.35-5.9 ms. 8 simultaneous voices: avg 268 us, max 874 us.
- SAS pitch = rate * 0x1000 / 44100 is right: end flag came 4713 ms after key-on for a 4710 ms sample (rate 32000, pitch 0xB9C), 267 vs
  261 ms and 151 vs 145 ms for short samples, 16 kHz sample correct too. Loop voice (VAG flags, `SetVoice(...,loop=1)`) ran past its
  7.3 s length for 12 s. `SetSimpleADSR(0x80FF, 0x1FEE)` as in snd.c works. VAG samples loaded from host0 aligned 64 are accepted.
- ATRAC3 (the converter's LP2 132 kbit/s .at3): `sceAtracDecodeData` 1024 samples per call, 654-1008 us (avg 770-820 us) = 3.4 % of
  the 23.2 ms frame time on the calling thread; the whole process measured 1.7-2.9 % busy (idle-thread counter, 5 s windows), because
  the call mostly waits for the ME. `sceAudioOutputBlocking` of 1024 samples every 23.22 ms (22.4-23.3). 30 s of music + one SAS effect
  per second: 1293 frames, no error, no underrun, total CPU 2.9-6.6 %. Music alone: 1.7-1.8 %.
- ATRAC loop: `sceAtracGetBufferInfoForReseting(id, S)` + memcpy of `uiWritableByteFirstBuf` bytes from the file at
  `uiReadPositionFirstBuf` + `sceAtracResetPlayPosition(id, S, bytes, 0)` returns 0 and `sceAtracGetNextDecodePosition` is then exactly S
  (88200 tested), 3 wraps. Cut the last frame at the loop end (keep = loop_end - pos) and refill from the reset frame: no gap in the
  decoded sample count. (Clicks at the wraps not judged separately; the user heard no fault.) The whole-track wrap (0..end) was not
  reached in this run: the clamped end (379822) is below the index loop end (379981); clamp loop_end to the fact count.

Lessons (each cost a run):
1. **Fact count.** The PSP returns 0x80630008 (BAD_DATA) from `sceAtracSetDataAndGetID` when the RIFF `fact` sample count is above
   frames*1024 - 1105 (frames = data bytes / 384). The converter writes frames*1024 (e.g. 380928 for 372 frames: rejected; 379823: accepted;
   378880 accepted). Fix in the converter (write fact = frames*1024 - 1105; bytes 0x3c..0x3f of these files), or patch the in-memory copy as
   the deleted sndtest did (`run_at`). fmt coding-mode bytes must stay as written (0, 0, with [10-11] = 1): setting joint-stereo flags gives 0x80630006.
2. **Streaming refill.** Refill on every frame with whatever `sceAtracGetStreamDataInfo` offers (even less than 384 bytes at the ring end:
   308 was seen), `memcpy(writePtr, file + readOffset, n)`, `sceAtracAddStreamData(n)`. A threshold (8192, then 384) starves the ring at the
   wrap and `DecodeData` fails with 0x80630023 after about 2 buffers (338 frames). Buffer 65536 for a 384-byte block worked.
3. **Modules first.** Load AVCODEC, ATRAC3PLUS and SASCORE with `sceUtilityLoadAvModule` before the first call; the imports (libpspsascore,
   libpspatrac3) bind afterwards without trouble. Link `-lpspsascore -lpspatrac3 -lpspaudio`.
4. **Alignment.** 64-byte aligned buffers (`memalign(64,...)`) for VAG data, `SceSasCore`, the SAS output buffer and the ATRAC buffer.
5. **Threads.** The ATRAC decode thread at priority 0x18 and the mixer on the main thread (0x20) kept 5.8 ms / 23.2 ms periods with no jitter.
   Mix and key SAS voices on the same thread (no lock needed); sceSas calls are not meant to be made from two threads at once.
6. **Latency.** Output period = grain (5.8 ms); sceAudioOutputBlocking keeps about two blocks queued, so voice-to-ear delay is about
   2 grains (~12 ms) plus the SAS envelope attack. Not measured acoustically.
7. **Stale instance.** Starting a second `ld` while the first still runs fails with 0x80020190; PSPLink `ld` of a user PRX works with host0 paths.
   Returning from `main` leaves PSPLink alive; `sceKernelExitGame` is only used off host0.

Path B (own ME mixer, kernel call, native DSP-ADPCM): not needed. Path A met every number above with large margins (SAS < 5 %, ATRAC ~2 %).

Comparison for the record (B not built): latency same class as A (set by the output block); CPU: A already below 5 %; ME time A: not
visible (firmware); quality: A re-encodes DSP to VAG (lossy, median SNR 32 dB, user: sounds perfect) while B would keep the DSP data bit-exact;
effort: A done, B several runs plus kernel risk (kubridge, sleep, ME owner gone for ATRAC/SAS); AX features SAS lacks (ITD, aux reverb
sends, exact SrcRatio filtering) are cut already and not missed. Recommendation: keep A.

Suggested changes (only suggested; snd.c and the music player belong to others):
- snd.c: the SAS path is validated as is. `glue_snd_init` already loads SASCORE before `__sceSasInit` (good). Keep GRAIN 256. Move the AX frame
  callback or not as is; its 200 Hz cadence costs nothing measurable. Add AVCODEC + ATRAC3PLUS loads next to SASCORE for the music player.
- Music player: use `sceAtracSetDataAndGetID(buf, 65536)` with the file head, decode on its own thread at priority 0x18 into
  `sceAudioOutputBlocking` (1024-sample channel), refill each frame as in lesson 2. Read the file from the stick in the same thread in
  64 KB chunks only when `avail` allows (the old sndtest read from RAM: stick latency not tested). Loop with GetBufferInfoForReseting +
  ResetPlayPosition as above, scaled loop points (rate 32000 -> 44100). Fix the `fact` count (lesson 1) in the converter first.
- Converter (`sndconv.py` convert_bgm, `avconv.py`): write fact = frames*1024 - 1105 and clamp the index.tsv loop_end to it.


## For the SDK glue layer

- `build/stubbed.txt`: the names currently stubbed (SDK, CRI, debugger host calls `PC*`). `link.py --glue` links real
  ones instead.
- Locked cache: the game's 0xE0000000 scratch is `unsigned char re4_lc[16384]` (`port/src/psp/lc.cpp`); LC* calls
  must work on it.
- OSLink / OSUnlink are not called any more (static modules, see above). Module constructors run at program start.
- Data: the game parses little-endian copies made by `port/tools/conv.py` (see above); the glue's DVD layer must keep
  reading `disc/<path>` first (and report that file's length).
- 2026-12-14 ME load (device, rapid route, probe build, reverted): the ME's CP0 Count and the 0xBC600000 system timer both
  read 0 on the ME, so the probe counted idle-loop passes instead. Idle passes/s: 61.8k with no jobs (sound mix only),
  54.9k in combat (16 clip jobs/frame, ring full ~1300 per 120 frames). The ME is busy at most ~11 % of the time in combat (~6 ms of a
  56 ms frame) plus the sound mix. The "ring full" CPU clip fallback is ring capacity, not ME load (world agent W0 raises
  the caps). A faster audio decoder on the VME would free ME time nobody needs: no gain.
- 2026-12-15 merged build (A2, E1 cap, W0/W1, P2/P3/P5; main): device rapid route, enemyoff.txt 4 (new measurement
  switch, em10CatchPLRtnCk returns 0: no grab), frames 841-1201: 43.24 / 43.32 ms (dev_mrg2_a/b). Without the switch the
  cap lets a grab happen near frame 1000 and windows 1081/1201 drop to ~34 ms (camera at a wall): do not use those.
  Partition free 2028 KB (1876 largest).
- 2026-12-15 round 2 merged into main: kern (kernoff.txt; K-src SRC audio channel -0.91 ms, K-mus decoder semaphore
  -0.33 ms, K-libc/K-prio syscall cuts; all on 41.97 ms vs 42.87 / 42.29 ms per item off; SRC output rate 44099-44100 Hz,
  0 underruns) and meoff (meoff.txt; mix served between ME jobs, ME idle counter `me: idle`, batched clip/palette
  writebacks -0.06 ms; measurement-only knockout bits 0x100-0x2000). ME load in combat 16-21 %. Game-side RENDER SETUP
  ~4.4 ms (foot shadow ceiling -0.66 ms), glue side ~14.6 ms.

## 2026-12-20: gx.c split, clear names

- `gx.c` (5,600 lines) and `nr.h` (2,800 lines) are now 31 parts in `port/glue/gx/`, by topic. Still one compilation unit, so
  nothing is lost to missing inlining. Map and naming rules: port/glue/README.md. `gx_tex.h` is `gx/texture_binding.inl`,
  `gx_dl.h` `gx/model_geometry.inl`, `gx_imm.h` `gx/immediate_draw.inl`, `gedump.h` `gx/ge_list_dump.inl`; `nr.h` became
  `gx/model_renderer.inl` and the `mesh_*`, `billboards`, `guard_band_clipper`, `foot_shadows` parts.
- About 560 short names in port/glue renamed. Older entries use the old ones; the most frequent:
  `nr_mesh` = `nr_find_mesh`, `nr_bbq` = `nr_billboard_queue`, `nr_shq` = `nr_shadow_queue`, `nr_part` = `nr_record_part`, `nr_frag` = `nr_record_fragments`, `nr_why` = `nr_reject_counts`, `nr_cm` = `nr_color_material_on`, `nr_sp` = `nr_clip_planes`, `dl_tab` = `geometry_table`, `dl_k2` = `dl_model_key`, `DlEnt` = `GeometryEntry`, `GeHead` = `GeometryHeader`, `SkHead` = `SkinHeader`, `sk_draw` = `skin_draw`, `vt_head` = `vram_tex_head`, `vg_head` = `vram_geometry_head`, `vp_used` = `vpool_used`, `gelist` = `ge_command_lists`, `posmtx` = `position_matrices`, `gview` = `camera_matrix`, `gmodel` = `model_matrix`, `sel_l` = `selected_lights`, `ge_l` = `ge_active_lights`, `ge_lit_set` = `ge_set_lights`, `nms_blend` = `model_state_blend`, `st_frames` = `stat_frames`, `st_tris` = `stat_tris`, `gem` = `ge_probe_mode`, `near_on` = `near_pass_on`, `band_now` = `letterbox_now`, `cp_off` = `efb_copy_vram_offset`, `gs_before` = `ge_step_before`, `gsig_emit` = `ge_mark_emit`, `gw_add` = `ge_wait_add`.
- Checks: after the split the module was byte-identical; after the renames the code compiled without optimisation (-O0) is
  identical in all files. With -O2 GCC breaks ties by name, so some registers differ in 15 of 228 functions of gx.c (same
  length within one instruction).
- Removed about 40 counters that nothing increased any more, and the switches `fpguard.txt` and `nofast.txt` without effect. The
  log lines `gx: lists`, `gx: frame`, `prof (`, `prof skin`, `prof calls` are shorter; `prof hits` is gone.
- r202 in PPSSPP: the scenery is the same, the pictures are not pixel-identical (the commit message of 0e336d4 says so by
  mistake: that test ran one build twice). The shorter log changes the timing, so the codec subtitle is a frame further on and
  the triangle number differs. The old build shifts as much with only `logsync.txt` added. Not measured on a PSP.

## 2026-12-19 (evening): strips, saves, prompts, converter

- **r202 (and any room with scaled-up models): stretched wall textures, ledges flattened next to the player.** Two faults in
  `gemodel._decimate` / `build`. (1) `uv_ok` skipped corners that had moved before, so a texture could slide without limit. (2) The allowed
  shape error was in model units (`1 << frac`) and ignored the scale the room places the model with; now `unit = limit / SPLIT`. r202: near
  45,218 -> 48,323 triangles, far 23,088 -> 30,356; r205: 54,161 -> 55,663 and 24,139 -> 27,721. The smaller tolerance made the old sampled
  distance test about 30 times slower; `near_ok` measures exact point-to-triangle distances and cheap tests run first. Seen in PPSSPP only
  (with the first version of the test); PSP speed not measured yet.
- **Freeze at a room change**: with `logsync.txt` the PSP froze twice (r315 -> r316, r31c -> r31d) right after `DVD: Read Ok` of the room's
  .das, before the next frame's list was closed. The next step is the room copy in `Yz2DecodeExec`; it now logs its start and end.
- **Code cleanup** (port/glue, port/src, port/pspsys, port/devtest): `port/tools/format.sh` runs clang-format with `port/.clang-format`; long
  trailing comments moved above their line; dates and work-log notes removed from the port's comments, also in decomp/. The module was
  byte-identical after that step except for the build time and one `__LINE__` in a log message. Then about 90 copies of the code that reads a
  switch file became `glue_switch_open / _present / _text` (os.c, start-up only): r202 is pixel-identical in PPSSPP, defaults unchanged.
- r205 is slow on the CPU: 43 ms, of which render setup 20, enemies 8, EspMove 6.4 (167 live effects, 12 created per frame).
- The release zip builds everything from the PS2 image in 1 h 40 min; same file list and `ge.pak` size as the development data.

- Scenery and skinned meshes as sequential separate strips, made offline (`strips.py`, called by `cliptab.py`): r208 43.9 -> 33.5 ms on the
  PSP. Numbers and format: docs/performance.md, last section.
- Saves: PS2 `memcard.dat` has one entry, the message table. `card.cpp` took entry 0 as the icon TPL and entry 1 as the messages, so
  every save / load screen ran off a wild text pointer (`Message::WidthCk` never ended). Found by booting the package from the title;
  the sweeps start in a room and never open these screens. Test inputs: "<read> SAVE" opens the typewriter screen, SU moves the cursor.
- `Message::code08`: the GameCube prompts stand side by side (left / right), the PS2 texts are stacked. Both directions work now.
- `gemodel.py` lost the lines that append the strip section (an edit of this day), flags 0x40 stayed set: PPSSPP crashed on the data.
  Put back; `strips.py` asserts on such an entry.
- T4 palette sidecar key: hash of texels + palette (`texture_clut`); flat textures of different colour shared a palette (r205 white haze,
  4 keys in 54 files). Check: `port/tools/checks/texkeys.py DISC`.
- r103 fog holes: objects without depth write got the long fog ramp (`gx.c` nr_model_state).
- Effect files with several models: only the last was converted (`conv.py` efm_tables): barrel debris was invisible.
- The palette keys need the TPL header's stamp. 14 places (effects, HUD, cloth, specular maps) built their GXTexObj from the header's
  fields only, so the glue hashed the texels, found no palette and drew the T4 block as DXT1 (coloured blocks in r102, r10d, r200, r208,
  r219). They now pass the stamp with GXInitTexObjLOD, as texture.cpp does. A new GXInitTexObj of a TPL header must do the same.
- Saves on the PSP: `sceUtilitySavedata` returned 80110388 and nothing was written, while the game said "Save Successful" (PPSSPP accepts
  the call). `card.c` writes the virtual card to `save.bin` in the game folder (save.tmp, then rename) and reports a failed write to the
  game. Checked on the PSP: save, restart, load. The volatile-memory swap to vol.tmp and the dialog frames are gone.
- Billboards and crowns are off (`GEMODEL_BB=1` brings them back after baking). PSP, 10 rooms with / without: average fps equal or better
  without, except r208 25.7 / 24.8 and r31c 26.9 / 26.2. The halos, smears and visible edges came from them.
- `walkpaths.py`: sweep routes from the spawn point; viewpaths.json had no doors for 136 of 164 rooms.
- `port/tools/device/stick.py PACKAGE`: copies a package over psplink to the PSP's memory card and checks every file's CRC
  (4.6 GB in 37 min; unchanged files are kept). `package.sh` SKIPMOV leaves movies out when the card is too small.

### 2026-12-21: r100 fog missing nearer than 25 m; characters too dark where the PS2 colour factor is below 1

Checked with `port/tools/device/quickshot.py SNAPSHOT rNNN.. [--sw name.txt=value]` (new): one PSP boot per room, debug-menu
spawn at the PS2 sweep pose, shots with the sun shadows off and on, `build/run/qs_ROOM.jpg` = PS2 | off | on, 37 s a room.
- Fog: r100's fog is the PS2 curve (type 4). GXSetFog fits it to a line, but `fog_original_start` kept the old 10 % rule
  (25.3 m), and `fog_fit` then ramped from there to full fog at the 30 m cut: no haze nearer than 25 m. Now the fitted line
  is kept for type 4, without the ramp to the cut. r100 spawn, PSP vs PS2: mean 34.5 -> 46.4 (PS2 47.6), std 24.4 -> 20.6
  (21.2), p10 7 -> 21 (20). Distant objects now appear about 60 % fogged at the cut (r100 30 m, r102 18 m). `fogprobe.txt`
  logs the game's fog and the GE's; `fogvar.txt` 9 = the old ramp, 2 = no ramp in every room (test only).
- Characters: the PS2 colour factor (PS2_FACTOR 0.5 / 0.75) is not applied to them on the PS2. Leon's back at the spawns
  r103 / r100 / r102 (factor 0.5 / 0.75 / 1.5): PS2 48 / 53 / 42, PSP before 21 / 43 / 42, now 38 / 48 / 42.
- Open: r103 draws no houses beyond the 18 m cut where the PS2 shows them: bright fog wall, frame std 30 vs 22.
- The r100 shadow light (Id 4) has kind 5 = the foot-blob light; no shadow light for the Ganado behind the blinds there.
- Sun shadows (sunshadow.txt, still off by default): no flicker with them held on (two consecutive PSP frames differ only
  on Leon; the flicker seen during quickshot runs was its test mode "3", on in even seconds). Cost at the r100 spawn (PSP,
  frames 840-1200, each twice): render setup +1.1 ms -> +0.4 ms after the per-mesh caster / receiver part lists
  (`sun_parts`; the per-frame flat test over every part was ~0.7 ms). What is left (~0.26 ms command building) was not
  moved to the ME (user: stop there).
- Village (r103) fog wall, measured: the PS2 fog there is linear -7.7..113 m (about 20 % at the 18 m cut); the port's
  ramp to the cut makes a wall. A 40 m cut with the PS2 line (`worldoff.txt` "0 40000", `fogvar.txt` 2) matches the PS2
  frame (mean 55.8 / 55.4, p10 31 / 32), but costs village combat (rapid route) render setup +1.2..+3.2 ms (heaviest
  window 17.4 -> 20.6 ms, 28.8 -> 27.0 fps): not taken. Open, as is the user's report of sky and fog breaking apart when
  a Ganado grabs Leon and the camera looks at the sky (not reproduced yet).

### 2026-12-23: test routes went through walls; collision checked

The user saw Leon walk through a wall during a PSP run. The game's collision is intact; the test route was wrong.
- `route.py` planned over `viewpaths.floor_graph`, which let steps slip through walls (16 of 141 steps in r101) and used the flat
  safety floor at height 0 that lies under the hill in r101. Leon got stuck at the wall, and `re4_test_walk` then put him on the next
  point behind it. A wall stops only who comes from its front (`At_poly_sphere_ck2`, also in the original), so he walked back through.
- Now `walkpaths.walkable()` drops every step that crosses a wall or the ground, from either side; `route.py`, `walkspot.py` and
  `walkpaths.py` use it. A stuck walk ends with a log line. `route.py --check ROOM FILE` lists steps through walls.
- Checked against the PS2 collision, position by position: PPSSPP r101, r103, r208 and the PSP village route: 0 crossings; r107 only up
  to its 7th point, where an object stopped him (the runs before the change stopped there too).
  The runs from before the collision height levels crossed at the same three spots of r101, all behind a wall.
- PSP numbers of r101, r103, r107, r208 and r227 routes from before this fix do not compare with later ones.

### 2026-12-24: weapons, attachments, infrared scope, jagged scope outline

Tested with `ARM id [part]` (new pad script line, `port/glue/io.c`, `compat.cpp`: arms the weapon and puts the part on it and into the case).
All of Leon's weapons with their parts were fired and shown in the case in PPSSPP and on the PSP: about 28 fps, worst CPU 47 ms, no error.
- Missing pictures of attachments in the case were the test's fault (parts not placed in the case are hidden by the game). The
  silencer 0x3F has no picture in the PS2's `ss_pzzl.dat` for Leon either.
- Infrared scope: `filter07.cpp` drew nothing useful on the GE. Now `glue_thermal` (`framebuffer_copy.inl`) does what the PS2 does (0x211e18): half-size
  copy, two quarter-size copies at 3/8 shifted 2 % left and right, then the green channel as index into the 256-colour heat palette.
  Enemies stand out because `setThermo` loads light cut 11 and turns the fog off. The PS2 does not repaint models, only the GameCube does.
  The Regenerador's parasites (r307) show red on the PSP. Not done: the second palette of hot rooms (PS2 only, STA_55).
- Jagged scope outline: `conv.tpl` halves every texture of `em/` files that are not the player's, and did it through DXT1, which has one
  alpha bit. The scope mask (128 x 128, 16 alpha steps on the PS2) became 64 x 64 on / off, the dimmed surroundings became black.
  Effect and 2D pictures (`ps2swap.T4_FX`) are not halved any more and stay T4 with soft alpha. It hit every enemy and weapon file with such pictures.
  Sidecars after the clean-up passes: +500 KB over all files, at most +70 KB in one (em36). The scoped rifles are files of their own
  (wep21, wep24, wep31, wep32). Data: `build/disc_r9` = disc_r8 with all of `em/` converted again; dataver line added, not sealed.
- Matilda: burst timing and reload frame, TMP and Typewriter shot start point follow the PS2 (`wep17.cpp`, `objVp70.cpp`, `pl_machine.cpp`).
  Held trigger: 15, 12, 9, 6, 3, 0 in PPSSPP.
- Not proven: a parasite killed by a rifle shot (the script never held the crosshair on one; `em36.cpp` is the original's code).
- Test switches: the scene trace and `AIM` know enemy ids 0x10-0x3F (0x36 was left out; crates are no longer aimed at).

### 2026-12-24: breakables, traps and torches against shots and blasts (T26, T27)
Test: `scenetest.txt` = `hits WEAPON [1|2|3]` (scene_test.cpp; 2 pistol, 13 grenade blast; 1 one of each kind with pictures, 2 only what is within 4 m of Leon,
3 the grenade on the floor 2.5 m away). `build/testkit/hits.sh PIN WEAPON "ROOMS" TAG` runs rooms in 4 PPSSPPs. Result over all rooms with Leon in reach: boxes, barrels,
  torches, bars, beetle targets and traps all break; a blast also breaks every free window, wooden doors and shields. Wooden doors lose their panels one by one, then break.
- Windows of type 1 (`et0701`: r101, r107, r11c, r11d, r500, r504, r509) ignored every bullet. `WindowData[1].hpType` was 3 (GameCube); the PS2's table (0x3220F0, 96 bytes a row) has 0:
  one shot breaks it. All other rows are the same. Checked in PPSSPP: r107, r11d, r500, one pistol shot each.
- Never break, and need not: iron doors, racks, trees, rocks, gates, shields (parts only), invisible hit sensors (0x4D type 1), windows the room script
  protects (`SetEnableDamage`: r101, r105). Hit target type 2 is a beetle that flies off.
- Lantern (torch type 5): bursts, then burning oil drops and spreads. PSP pictures r102.
- Hanging lamps (torch types 1 and 4) vanish with a sound only. Same on the PS2: `emTorchSetBreak` at 0x1e4a00 is the same code, and `et10.eff` / `et0b.eff`
  hold only the flame in all 13 rooms on the disc, so effect 2 does not exist (`EST_ID Invalid` in the log is harmless).
- Torch types 0, 2, 3 (standing, falling) are in the code but in no room on the disc.
- Tripwire bombs go off from blasts; bear traps ignore them, as on the PS2.
- Type 05 sprites (feathers: crow, chicken, r22c) were halved for speed; the halving is removed.
- r313, r314 are empty rooms: a jump there ends a test run. Leave them out of room lists.

### 2026-12-24: gameplay follows the PS2: Typewriter, Ashley's call, dynamite, hunters (T10, T11, T13, T15, T16)
- Typewriter (T15): the PS2 marks an endless magazine with charge 0x8000 (`INFINITE_CHARGE`, `isInfinite()` in item.h). It reloads with its animation, counts nothing down
  and shows `---` on the HUD, in the case, the shop and the examine screen. PSP: fires, reloads, no countdown. The case dashes: PPSSPP picture. Old saves get the values on load.
- Yellow herb (T16): the mixing rules are the PS2's (0x11F268): yellow mixes only with a single green, a single red or green + red. Not a fault. New from the PS2: a mixed item of
  type 5 that Leon already owns joins its stack.
- r118 at night (T13): Ashley calls only the first time through the area, only while Ganados live, and stops when she dies, is carried off or caught. The seventh Ganado comes once, with fewer
  than 6 left, after Leon crossed the flag area. PPSSPP: both seen once.
- Dynamite (T10, T11): noticing and throwing are the PS2's rules (15 m ahead, 3.5 m around, 5 m for steps, 25 m for shots). On the PSP r107's two throwers do not light up while Leon is in the
  house area. The hold at a wall that let the fuse run out is T8, fixed. Holding Leon from the front lights a 150-frame fuse (was 120). PPSSPP, r106 and r108: they light, throw, the stick
  flies and bounces for 50 to 80 frames. A thrower who runs after his own stick dies in its 5 m blast, by the original's rule.
- Hunters (`EM10_HUNTER`, Character 2, 6, 7): come for Leon without having seen him, keep closer, as on the PS2. PPSSPP: r208 from 20 m.
- scene_test: `E:N` also logs sticks, kept room flags and living Ganados; `12:N` sets story flag N with Ashley there, then `5` enters the room again. "only" runs no starters except `E`.
  Id 0x18 is the Merchant with a class of his own: calling Ganado functions on him crashed the PSP (r112), not PPSSPP. The trace now asks the class.

### 2026-12-24: near haze (dark shadows) and blurry near walls

- **Near haze:** the PS2 fogs the whole picture by depth, also close to the camera (r103: fog from -7679). `fog_fit` starts the GE's ramp
  later, so near blacks stayed black. `glue_near_haze()` (`gx_pixel_state.inl`) gives the missing share; `bio4_NearHaze` (`gx_sub.cpp`)
  draws it as one blended full-screen fill between the world (order table 17) and the screen effects (18). Called from
  `bio4_AddBgColor` it was drawn before the models. Type 4 (curved) fogs take the curve's value at 1.5 m; 16 rooms at 1.5 / 2.2 / 3 / 4 m:
  sum of |black level - PS2| 25 / 28 / 34 / 47, without 23; 3x3 pattern error 55 / 57 / 58 / 61, without 63.
  All rooms, linear fogs plus curves at 4 m: mean 43 (PS2 45), blacks 14 (PS2 16). Not swept again at 1.5 m.
  `nearhaze.txt`: 0 = off, above 100 = that depth. PSP cost of the fill: not measured.
- **Blurry near walls:** not the mip choice (`nomipf.txt`, and `mipbias.txt` -10 / -20: no change). Cause: `TEX_CAP` 128 in conv.py / ps2swap.py;
  the PS2's textures are 256. Converted with `TEX_CAP=256` the walls of r30c, r31b, r117 look like the PS2's. The cap is from 2026-11-12, before
  textures had mip levels. Room files grow by 108 KB (r20b) to 766 KB (r31c). Not in the default: needs a PSP run first.
- **Both on the PSP** (GE busy, 128 / 256 textures, fog fill on): r103 15.3 / 15.3 ms, r31c 15.7 / 16.2, r30c 17.4 / 16.8; free memory
  0.07 to 0.18 MB less. The fill itself: +0.2 to 0.3 ms. So rooms convert at 256 now (`conv.ROOM_CAP`); enemies stay at half size.
- **Mist blinked on the ground (r118 at night, seen by the user on the PSP):** `ge_cap` (`immediate_draw.inl`) faded out blended sprites over a
  quarter of the screen; one with a corner behind the camera counted as the whole screen and vanished for that frame (brightness 39, 46,
  38 in three frames). Off now; `fillcap.txt` = the old way. PSP bursts: smooth. GE cost of the full mist: not measured yet.
- The door emblem in r118 z-fights while walking to it (PSP frames). Open.
- r118 at night (T13) on the PSP: the view scene plays and ends, Ashley's call once, no crash.
- conv.py `mdt`: 29 rooms failed, their six languages share one empty text block. Fixed, all rooms converted (`build/disc_r10`).
- `usbhostfs_pc` crashes now and then while the PSP resets (libusb): `port/tools/device/hostfs.sh` restarts it.
- **Grainy trunks and pillars are PPSSPP's, not ours:** its software renderer picks no smaller mip level where a texture's u runs down the
  screen (r103 and r504 trunks, r118 pillars: same grain at `mipbias.txt` 30 and with one level). Same pose on the PSP (r118, frame
  725, r9 or r10 textures): pillar grain 0.08, PPSSPP 0.33. About half of all wall area has u upright, so never judge texture grain in
  PPSSPP. To confirm on the PSP with bias 30.
- **Ground shimmer while walking (user, "looks like anisotropic filtering"; PSP, r118, 12 frames in a row at 5 places):** `mipbias` 5 (half a
  level softer) is the default now: what motion does not explain falls by 12 to 18 % at the three places without mist, fine grain by 13 to
  28 %, no GE cost. Blending between levels (`mipblend.txt`) alone changes nothing, about +0.4 ms.
- **Full mist (`ge_cap` off), PSP, same places at night:** no measurable GE cost.
- **r118's door emblem flickered (PSP only):** it is a scenery model 1.1 mm off the door. The GE's 16-bit depth steps by 1.0 mm at 5 m and
  6 mm at 12 m. `gemodel.layers()` now moves layers closer than `LIFT_MM` (12) out along their normal, every vertex at one place alike; models with
  bones, shapes or baked billboards stay. 2,900 to 5,400 vertices a room (r118, r101, r204, r31c), size unchanged. PSP: 12 of 12 frames solid,
  before 5 of 12. Doors and other objects (ETM) get `layers()` too (`conv.model_bin`). All rooms since 2026-12-25:
  `build/disc_r13`, 165 files in 7 minutes, same size; `disc_r10` is the state before.
- **Gameplay fixes on the PSP (2026-12-25, `build/testkit/pspgame.sh`):** type 1 windows break with one shot (r107, r11d); r106's throwers light and
  throw three sticks that fly and land; r208's hunters notice Leon and come from 10 m to 2 m. No exception, clean exits. r208 with them
  runs at 25 to 29 fps (57,000 triangles).
- (Wrong and removed the same day, see "white rims" above: these trees lacked their own light.) **r504's white tree** (work 87 / 91, lit by the game, texture 83): one directional light from +x -z falls on the side that faces the camera; on the
  PS2 only the left edge is lit. Fixed (`trans_lit.cpp` natLightCompute, type 5): the PS2 lights scenery with the normals as stored, without the
  piece's own rotation; the GE turns them, so the light is turned with the piece. r504's difference to the PS2 (6 x 4 grid) 2.8 -> 2.5.
- **The spread glow (effect 0x45, `Esp45_Trans` -> `Filter00SetAddSpread`) was dropped** in `Filter00Render`. PS2 (0x20d520, 0x2932e4): last frame's
  half-size copy, taken before the contrast, x colour / 128, added (type 1, GS ALPHA 0x68) or blended (type 0, 0x64) with alpha / 256: the effect halves its
  alpha first. The copy holds the earlier spreads, so on a still picture it is a gain per channel that grows frame by frame (`glue_spread`), and it goes into the
  contrast pass's colour table without a pass of its own. PSP, r308: GE 26.5 ms with it, 26.6 without. Lost: movement between two frames, the zoom adding up.
- **Contrast strength** (PS2 0x20d8c8): level 1 min(p, 128) / 512, level 2 min(p, 128) / 256, level 3 min(p + 128, 255) / 256. The converter's p x 0.32 is
  only right for p = 200 at level 1; `contrast_gain` takes the stored value back to p, the room data stay. r308's difference to the PS2 21.8 -> 7.5 with both.
- **Filter03** (effect 0x46): its screen copies are skipped, so it draws nothing. r101 and r308 ask for level 0, colour 30 19 10. Open.
- **r50e crashed on load (2026-12-25; in the release of 2026-12-23 too):** its second ambient emitter repeats with `interval` 0 and `rnd_interval` 0, and
  `SeAtCheck` divided by it: psp-gcc puts a `break 7` behind every division. The PS2 waits `rnd_base + Rnd()` then (0x276190); ported. The
  GameCube does not trap on x / 0, so the game code is built with `-mno-check-zero-division` now. PSP: r50e, r51e, r512, r204 load and run.
  Earlier sweeps never reached r50e, r512, r516, r51a, r51e and r100: 420 s were too short. Check the "no rNNN" lines of `sweep.sh`.
- Sweep of all 151 rooms with `disc_r10`: all load, no memory errors, mean brightness 43.5 (PS2 44.7).
- Tools: `build/testkit/sweep.sh`, `swcmp.py`, `pairb.sh` (every room at the PS2 reference's pose against the PS2 picture).
  Not faults, other scene in the reference: r200, r217, r334, r403, r500, r506, r518.

### 2026-12-24: free memory against crowds: little to gain

A crowd's steady cost is spread thin (top entry of the CPU sampler 2.8 %), so no table in memory replaces it. The slow frames come when a crowd
turns into view (r103 route, frames 1165-1176). One part of that is one-off work: the ready GE command lists per mesh, pose buffer and detail level
(`port/glue/skin_packets.h`). A list whose mesh is already built for another pose buffer is now copied and only its bone addresses are rewritten;
the budget grew from 512 KB to 1.5 MB. `gxdbg.txt=40000000` builds every list from the mesh again. PSP, same route, one run each:

| | from the mesh | copied |
|---|--:|--:|
| list building in frames with over 0.3 ms of it, sum | 20.6 ms (19 frames) | 16.4 ms (15 frames) |
| worst frame's list building | 5.0 ms | 4.9 ms |
| busy, mean of all frames | 25.1 ms | 25.4 ms |
| slow frames | 1.3 % | 1.3 % |

So 4 ms less over the whole route, and no measurable change of the frame rate. Pictures of a 12-Ganado fight are identical in PPSSPP. Kept.
Tried and taken out again: coarser character meshes past 12 m (three of four villager parts have no far list; the guard for thin limbs refuses
them). The GE never keeps the CPU waiting in these frames, so fewer triangles save next to nothing (see 2026-12-14, A4).

### 2026-12-24: the view ends between 18 and 110 m, why the village is rough, hole in Leon's nape

**View distance.** `draw_distance_follow` may now go to 110 m instead of 40 m (`SKY_FAR`). From 40 m on (`FOG_SHIFTED`) the fog start moves back to the
game's own, and the distance shrinks twice as fast. Through the binoculars all is drawn to 130 m and still holds 30 fps, because the zoomed slice is narrow
and Leon stands still. The limit in normal play is the CPU (game logic and render setup), not the GE: a still scene of 52,000 triangles ran at 29.9 fps.
PSP, village route r101, 2089 frames:

| view | fps | busy mean | slow frames (missed 30 fps) |
|---|--:|--:|--:|
| fixed 18 m | - | 24.2 ms | 0.4 % |
| fixed 40 m | - | 26.4 ms | 1.6 % |
| fixed 70 m | - | 26.9 ms | 3.4 % |
| fixed 110 m | - | 26.9 ms | 3.6 % |
| follows, up to 40 m (old) | 29.5 | 25.5 ms | 0.6 % |
| follows, up to 110 m (new) | 29.5 | 25.6 ms | 0.6 % (4 frames after loading) |

With the new rule 34 % of the frames see past 40 m, at most 98 m. A fight with 12 Ganados in r101: 29.5 fps, same as before.

**Roughness.** The published version has neither the following distance nor the geometry read-ahead. In the current build what is left is turning towards a
crowd (r103): 46,000 to 62,000 triangles, 44 to 79 skinned parts, render setup 18 to 26 ms, about 6 slow frames. Simpler far models do not help: `farscale.txt`
0, 0.5 and 0.25 on the r103 route gave 25.8, 25.6 and 25.5 ms and 6 to 7 slow frames each. The switch
removed only 6 % of the triangles, so this says little about simpler models as such; the cost per part is the suspect. Not solved.

**Hole in Leon's nape** (seen since r30c / r40f). Two causes, both in the converter, for every character with colour + mask parts (part flag 0x04):
1. `ps2swap.gc_tpl` took the opacity from the mask picture's brightness. The PS2 draws with the alpha, whose strands reach further. Now the mask
   picture's own alpha is used, unless it is solid (minimum over 200). Do not take the neighbouring colour picture's alpha: em10, em14, em1e, ema0, ema4 and emae
   have a cloth picture under another model's mask number, which would turn into a cut-out.
2. `strips.py` kept all triangles but drew them in another order. In half-transparent layers an outer card then writes depth first and hides the one below.
   `gemodel.py` marks such parts (skin header word 3 = 2) and `strips_in_order` keeps their order. +1,442 vertices over all 1841 entries.
Checked: Leon against the PS2 picture of r103 (PPSSPP) and on the PSP (r103, r101, and a Ganado fight in r101 with the final data: 29.3 fps). Ashley, Ada, HUNK, Wesker
and Ganados old against new in PPSSPP, from behind: no holes, no change for the worse. Not looked at closely: Krauser, Luis, bosses, faces.
Data: `build/disc_r9`.
Open:
- `_skin_batches` groups triangles by bone set before `strips.py`, so the order holds only inside a group (Leon 69 groups, 100 in true order; Ada 202 and 1889).
  Look here first if hair still shows a hole.
- Room files use the same code: characters stored there (r332, r500, r51e, r510, r532) and scenery masks change with the next room conversion. Prove one or two
  rooms with such masks first. Scenery with masks is still reordered by `strips.py` and `cliptab.py`; not checked for holes.

**Tools.** `quickshot.py` leaves the game by QUIT and waits for the ME to stop instead of resetting a running game (not run yet). "PSP does not answer" can
also mean that `usbhostfs_pc` crashed on the Mac: check that process first.
