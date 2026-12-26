# Known bugs

The single list of open defects. A line goes away only after a check on a real PSP. "devlog" in an entry: the maintainer's own notes, not in the repo.

## Picture

- Leon's armor was see-through, with holes in everything behind it (user, 2026-12-26). Fixed in the converter, solid in PPSSPP (`em/pl09`, `st1/r100` converted again); PSP check open.
- r31c: a dark rectangle flickered at the fort. Fixed 2026-12-23 (PPSSPP): every drawing area not starting at the top left corner reached too
  far, into the picture on display. It may also explain other one-frame artifacts and r208's flicker. On the PSP r31c runs at 29.9 fps with it;
  the picture there still to be looked at.
- Blotchy textures (seen on r11c's cabinet, all rooms): fixed in the converters 2026-12-23, all rooms converted; to be confirmed by eye.
- PSP only: artifacts for one frame at a time, and now and then a freeze with garbage on the screen at a room's first scene (user, 2026-12-22). Fixed: 7 of 7 PSP runs without a freeze. The artifacts: to be confirmed by eye.
- PSP only: the picture stands and the sound goes on after a scene change (r100, 2026-12-22). Fixed (`ge_clear`); room jumps on the PSP ran clean. Watch for it in normal play.
- PSP only: spikes at Leon's elbows (2026-12-22). Fixed, clean in 8 of 8 PSP pictures; to be confirmed by eye.
- Save screen: a failed write showed the disc's placeholder "dammy", then hung on "Now accessing". Fixed 2026-12-25 (PPSSPP); PSP and a failed load not checked.
- Save screen: the typewriter does not move (user, 2026-12-22). Fixed in PPSSPP: `CardID::save` read the key count of the carriage's curve from the big-endian low byte, always 0 on the PSP, so the entry was not typed and the typing sounds never played. Check on the PSP.
- r100 sky: no clouds (TexRender copy not made; the white corner patch is fixed). r333 and r404: no usable PS2 picture to compare.
- The glow over the picture (effect 0x45, over 60 rooms, mostly short flashes such as lightning) was missing; r308 was dark and without its blue. Fixed 2026-12-25 in
  `filter00` (devlog.md), against the PS2 picture. The strength of the contrast light was wrong everywhere except level 1; fixed too.
- White rims around leaves and wire (r504, r221; any room), black trees (r504 and 7 rooms), Leon grey instead of brown (r504, r10f, r22b, r229,
  r30f): fixed 2026-12-25 (devlog.md), seen in PPSSPP; to be looked at on the PSP. Tree outlines in r100, white edges in r105 / r106: maybe the same cause.
- A line on the ground in front of Leon where the texture detail changes: fixed 2026-12-25 (blending); to be confirmed by eye.
- Seams in ceilings and walls shimmered (r308, any room). Fixed in the converter 2026-12-25, PPSSPP; all rooms converted (`build/disc_r14`). PSP check open.
- PSP only: strands of Leon's hair vanished for single frames. Fixed 2026-12-25; PSP: 0 bad of 1,561 frames.
- PSP: one run hung on leaving the game after about 800 screenshots in a row (2026-12-25). Not seen again.
- The second colour glow (effect 0x46, `filter03`) is still not drawn (r101, r308 and others; weak and warm).
- A hole in Leon's nape: fixed 2026-12-24 (hair opacity and draw order, devlog.md), seen fixed on the PSP. Characters stored in room files need the room conversion.
- r10b (lake): the water was missing on the PSP (its bed showed as seams). Fixed in the code, seen right on a PSP-2000 2026-12-22 at one
  place; r214 and other water not checked.
- r117: the rain's streaks are stronger than on the PS2. r100: the light pool in front of the house.
- Scopes: jagged outline, black surroundings; infrared scope without heat colours. Fixed 2026-12-24 in code and converter, seen right on the PSP.
  The new enemy and weapon files (`build/disc_r9`) are in the release of 2026-12-25. Open: hot rooms use a second heat palette on the PS2.
- r208: textures flicker. r102 well: the rock is blurry. Enemies' textures are half the PS2's size.
- Movies look coarse. avconv.py encodes them better now (convert the movies again); the new files have not run on a PSP yet.
- Character shape shadows: on since 2026-12-22 (PSP: +0.7 ms village, +0.8 ms tower r227). Faint on dark ground.
  In r100's blinds scene the shadow needs a near-horizontal light that the PS2 disc does not have.
  Scenery sun shadows: GE prototype in r100 behind sunshadow.txt (2026-12-21, PSP: visible, +5.5 ms CPU / +4.4 ms GE:
  too slow for default). Sun per room and the ME move still open. The PS2 disc has no shadow light for them.
- Lit scenery may be 2x too bright like the characters were (GE colour doubling; characters fixed 2026-12-21).
- Shadows painted into the ground were too dark (r103 at -38647 -511): the PS2's fog near the camera was missing. Fixed in code 2026-12-24
  (devlog.md "near haze"), seen in PPSSPP at 151 rooms; PSP: +0.2 to 0.3 ms.
- r51e: the PS2 has rain, the port none.
- Rooms whose base light changes with the camera use one value (31 rooms, `ps2body.py` lit_amb).
- Enemies' textures are 128 pixels at most (half the PS2's). Rooms have the PS2's 256 since 2026-12-24.
- Ground shimmers while walking (r118, user, PSP). Weaker since 2026-12-25 (`mipbias` 5); to be confirmed by eye.
- r504: the big tree by the start was far whiter than on the PS2. Fixed 2026-12-25 (scenery light direction, devlog.md; r100, r101, r20e, r22b, r400, r500, r506, r533 use it too).
- Thin layers flicker on their surface (PSP; r118 door emblem). Fixed in the converter 2026-12-25, PSP: r118. All rooms converted 2026-12-25.
- r105, r106: white outlines around firs and grass. Fixed in PPSSPP 2026-12-23 (cut-out models drawn after the solid ones); PSP cost and
  hair not checked.
- z-fighting after the cave's kick prompt (r106) and at the last houses (r104, r106): fixed with the rooms converted on 2026-12-23. r106 checked
  on a PSP; the inside of its last house not looked at.
- Doors: the effect no longer turns green (PPSSPP); not compared with the PS2, the loading screen is open. The camera jump while Leon pushes
  furniture is not reproduced (r101, r20e steady). Grenades show their model in the hand and in the close look.
- Codec and inventory portraits: less zoomed than on the PS2; the refraction warp of the screen copy (heat shimmer) is not ported.
- Codec: Leon was reported unlit once (2026-12-22), not reproduced.
- Title, chapter ends, results, The Mercenaries' menus, item icons: drawn with 16 colours (the title lost its colours). Fixed in the converter 2026-12-25
  (`build/disc_r15`), PPSSPP with a PSP's memory; PSP not checked. Still 16: r51f's pages (`id51f.dat`).

## Speed (target: 33.3 ms of CPU per frame, 30 fps)

Measured on a PSP-2000, 2026-12-19:

- r101 look view (binoculars) 25 fps, 39 ms. r31c 24 to 28; r10d 24 to 30.
- Island rooms (st5) had textures without mip levels (r514 11 to 19 fps). Fixed and converted again 2026-12-23; not measured on the PSP yet.
- Short dips after a room has loaded.

Village walk 2026-12-25, without the port's fog: 29.87 fps, 12 slow frames of 1689 (0.7 %); two standing views need 30.7 and 33.4 ms. With the shine
(`specular.txt`), as released: 29.6 fps, 38 to 47 slow frames; without it 29.82 and 17. Next lever: the shine's cost, then the villagers.

Measured again 2026-12-23, walks of 800 to 2000 frames, share of frames over two vertical blanks: village 29.6 fps (3 %), village centre with 12
Ganados 29.6 (2 %), r103 29.8 (1 %), r107 29.9 (0.5 %), r208 with enemies 29.0 (6 %), r205 30.0 (0 %, a 10 m walk only), r227 tower with enemies 28.5 (10 %).

## Game, sound, memory

- r30f froze on the bulldozer at the second truck (user, 2026-12-26): enemies jumping off it played the room's route table as a motion. Fixed in the code,
  the ride goes on in PPSSPP; PSP check open.
- Not played from start to end in one go. Each door was taken by itself (PPSSPP), cutscenes and prompts one by one.
- The PSP restarted by itself once at the start of r332's scene r332s20 (2026-12-23). Not repeated in the next run. Cause unknown.
- The PSP crashed after the intro's movies (r120). Fixed 2026-12-23; PSP: three movies, then control in r100, clean exit.
- The PSP freezes and switches off at the scene where Leon meets Luis (r106, end of 1-1), watched or skipped (tester, 2026-12-24, version unknown).
  Not repeated in PPSSPP nor on a PSP over psplink (2026-12-24: scene, results, save, r104, control). Open: a start from the memory stick, the
  published build.
- The chapter-end screen had black bars above and below (user, 2026-12-24). Fixed (`main.cpp`), seen on a PSP.
- Leaves fell behind the save screen and inside houses in r100 and r103 (user, 2026-12-24). Fixed (`gx/leaves.inl`), PPSSPP; PSP run queued.
- The save menu's music played on after more than 90 s in the menu (tester, 2026-12-24). Fixed (`SndStrReq`), PPSSPP and PSP (log).
- **The PSP freezes at the end of a movie**, about 2 in 100: r215s00 (2026-12-23), r320s00 (2026-12-24), both within the last pictures or right
  after them. Then the Media Engine goes back to our worker. Likely cause fixed 2026-12-24 (`kcall`, see devlog); test on a PSP open.
- Room code only the PS2 has (`port/tools/ps2calls.py --theirs`): r102 / r112 done. To check: r203 (door 5 locked behind Leon), r111, r113 (more
  enemies), r329, r400, r40a (`setDoor`), r20b, r119, r11e.
- Separate Ways: the rooms load, the story code is missing.
- Freeze of the PSP while it changes rooms (about 1 in 50 room changes; r40c to r40d froze twice on 2026-12-20). Cause found: the
  loading task was paused at vblank while it wrote a log line and held the log's lock, the main thread then waited for that lock and
  never resumed the task. Fixed in the code (`glue_defer_suspend_begin`), 40 of 40 room changes
  ran on the PSP. The freeze in r11e
  happened outside a load and may be another one.
- "Not enough memory" when started from the PSP's menu: fixed in the code and tested on the PSP with that amount of memory held back;
  needs newly converted data and a check with a real start from the menu.
- About 1 MB of the PSP's memory is free in the worst rooms (r101, r201, r227, r31c) with the old data; to measure again with the new.
- Freeze after the r101 bell cutscene (once, 2026-12-21): the game thread stayed suspended. Not reproduced since; the freeze
  dump now names the stuck task.
- r103: shooting a medallion showed no popup. Fixed in the code, not checked on a PSP yet.
- r101 house at x -5878 z -13142: 24 fps, 42 ms CPU in a simple view.
- r10d: the boat's sound after getting off has a fix that nobody has listened to yet.
- Partner prompts, quick-time prompts and the merchant's buy list need a check.
- Floors with holes (village, farm, r100): cause found and fixed 2026-12-23 (guard band, devlog.md). 28 rooms of stage 1 checked in PPSSPP;
  stages 2 and 3 and the PSP not yet.
- "The run up the trail dips to 20 or 21 fps" (tester, 2026-12-23, released build): not reproduced with the current code on the PSP (r100
  whole way 30.0 fps, r101 door to village 29.9). Needs the tester's log or a new run with the next build.
- r100, officers in the ravine (movie r100s30): no sound, then a crash when the scene ends (user report 2026-12-23, version unknown). Not
  reproduced by a room jump on the PSP. The C heap is larger now (16 MB). Ask for `log.txt`.
- One undrawn display list of 2,048 bytes (key f77c3bc3), source file unknown.
- PPSSPP itself crashed once in 4 runs of the village pickup test (PSP-size memory, 2026-12-23), at an "ITEM GET" right after the pickup's task
  thread was created. The other 3 runs picked up all 73 item areas. Cause unknown; not seen on the PSP.

## Tester report 2026-12-23 / 24 (.milk, PSP-2000 and PSP-3000)

Build unknown. The fixes are in the release of 2026-12-25: "fixed" means test again with that build. Nothing here
was reproduced by us. "Suspects" is the tester's guess, not a cause. Many weapons came from the hidden attache case swap (see the end of this
section): repeat weapon defects with a weapon bought or found the normal way.

Crashes and freezes:

- T1. Weapons with a stock or scope (TMP stock named): black screen on leaving the inventory, no error text. The mine thrower without its
  scope works. Fixed (`SHARED_MODULE`). Every weapon with every part works on the PSP (2026-12-24).
- T2. Red9: showed the Blacktail's model, black screen on use. Not repeatable with the current code (2026-12-24, PPSSPP and PSP): the Red9 and the Matilda show
  their own model in the case, the portrait and the hand, and fire. Not checked: the Examine view.
- T3. r11c (the siege with Luis): crash, the PSP switches off. With the current code it runs to its end on a PSP (2026-12-24, 28.8 fps).
  Fixed.
- T4. The first transition at a merchant froze once; fine after loading the save. Perhaps the known freeze at room changes (above).
- T5. Leaving through the HOME menu sometimes crashes. Open; HOME exit was never tested on a PSP (devlog.md).

Story, enemies, spawns:

- T6. The scene with the village chief, then Ada: Leon was still in the room afterwards. Port-wide: a cutscene is a movie and has no body to take the
  end place from. Fixed 2026-12-24 for all 47 scenes (`event.cpp`, the PS2's own places); PPSSPP.
- T7. The church bell cannot be shot, so its hordes do not come (about four are expected). Fixed 2026-12-24 (r108), PPSSPP; not on a PSP yet.
- T8. Groups of Ganados got stuck at windows and fences. Fixed 2026-12-24 (`em10.cpp`), PPSSPP: r104's three come down the hill.
- T9. Upper half of the hexagonal emblem's area: the horde stood at the top. Same cause and fix as T8.
- T10. Just after the hexagonal emblem's door, the dynamite Ganados blew themselves up before Leon was through the windows. Probably T8's cause; not
  checked.
  Causes on our side fixed 2026-12-24: T8 and a fuse 30 frames short. Rules now match the PS2; PSP r107: they do not light up early. PSP r106 2026-12-25: they light, throw, the sticks land. The tester has to confirm.
- T11. Enemies seem to notice and chase Leon too early. An impression; compare the distance with the PS2. May explain T9 and T10.
  Checked 2026-12-24: distances are the PS2's, also in play on the PSP (r107).
- T12. From there down to the fish well: no enemies and no fish. Fixed 2026-12-24: the PS2's room script of r107 has three area events the GameCube
  code lacks; they bring three enemies and the five fish. PPSSPP.
- T13. 2-1 at night, going back past the church before Ashley is rescued: her "shoot the barrels" line plays. Compare with the PS2.
  Fixed 2026-12-24 (`r118.cpp`, as on the PS2: once per game, only with Ganados alive). PSP.

Weapons, items, menus:

- T26 (big boss, 2026-12-24). Grenade blasts stop thrown weapons, but do not set off or destroy traps (bear traps, tripwire mines). Checked 2026-12-24 on the
  PSP: tripwire bombs go off (all 8 in r10a, r106; also with the grenade on the floor 2.5 m away, tried on 2). Bear traps ignore the blast, as on the PS2 (`em2a.rel` leaves
  out kinds 0x13, 0x29, 0x2D on purpose). Making them react would be a change to the original: big boss's decision.
  Bullets: one kind of window (r101, r107, r11c, r11d, r500, r504, r509) ignored them. Fixed 2026-12-24; PSP 2026-12-25 (r107, r11d).
- T27 (big boss, 2026-12-24). Shots at things that can normally be broken do little or nothing. Torches on stands should break in one or two
  steps, each with its own animation. Not reproduced 2026-12-24: see the devlog of that day (every breakable shot, room by room). No effect was cut for
  speed except half of the feathers, which are back. Need from the tester: which object, where, which version.
- T14. Matilda: burst fire is wrong, its view in the inventory is partly broken. Burst and reload timing fixed 2026-12-24 (three shots a burst with the
  trigger held, PPSSPP); its case picture is right.
- T15. Chicago Typewriter: no reload animation, but it has an ammo count. Compare with the PS2.
  Fixed 2026-12-24 (endless magazine as on the PS2). PSP.
- T16. The yellow herb could not be combined for a while; it worked after green and yellow had been combined. Seen once.
  Checked 2026-12-24: the PS2 has the same mixing rules; not a fault.
- T17. "Update panel doesn't show update, has closed appearance but is accessible." Unclear which panel; perhaps the merchant's tune-up. Ask.
- T18. Magnums "might be bugged". No symptom given. Ask.
- T19. Saving failed at about 11 saves: the port's memory card had half the PS2's room. Fixed 2026-12-24 (`card.c`): 20 saves; old saves load.

Picture:

- T20. Floors, walls and moss flicker and are corrupted after a while; the floor vanishes under feet and bodies. Floors with holes and z-fighting are
  fixed; the flicker under feet and the later corruption may be something else. Suspects: distances of the detail levels, culling.
- T21. The lantern's light stayed after the lantern was destroyed. Fixed 2026-12-24 for r102, r112 (the only rooms with such lights) and the flicker of
  broken torches; PPSSPP.
- T22. The fog is too thick, thicker than the original's. Fixed: the port's own fog and draw limit are gone (2026-12-25), only the game's
  fog is left.

Sound and speed:

- T23. Opening the inventory or the pause menu doubled sound effects: every paused sound started again from its beginning. Fixed 2026-12-24
  (`snd.c`), PPSSPP.
- T24. The siege at the hexagonal emblem's gate (PSP-2000) is slow until the last enemy dies, then about 30 fps. Suspects: the sound's CPU load.
- T25. The lake merchant's cave: 20 to 23 fps. Open.

To check, not defects: in the inventory, SELECT and then d-pad left swaps the whole attache case for a preset. Does the retail game have it?
The tester wants it kept as a hidden test feature. The tester also likes the idea of native PSP saves, but `save.bin` is easier to back up while testing.

## Fixed 2026-12-25

- Light shafts and other large effects vanished while walking or turning (seen in r310). Checked in PPSSPP, not on the PSP yet.
- Merchant: "Tune up" was covered by a blank plate in every save. Checked in PPSSPP with the save of the report.
- "Save failed" although the save was there: one of three writes had failed. Tried again now before the message. The failure itself only happens on
  the PSP and was not reproduced.
- Bottle cap close-up: name, height and zoom as on the PS2. Checked in PPSSPP.
- Damage, health, prices, drops and enemies now follow the PS2 version on Easy, Normal and Professional. Easy was missing: the GameCube
  version the code comes from does not have it. Not played through on any level; not on the PSP yet.
- r50e crashed on load, also in the release of 2026-12-23 (ambient emitter, division by zero). PSP: loads and runs.

## Fixed 2026-12-23 (tester report, chapters 1 and 2)

- Crash `OSCreateThread: 80020190` at the playing manual and other file pickups. Checked on a PSP: old build fatal, new build fine.
- A missed prompt held Leon for good (r31c, r11f); the Luis siege (r11c) halted. Wrong animation slots for em39, pl14, pl0a. r11f checked on
  a PSP, the others in PPSSPP.
- Examined items showed another model or texture; the black poster in r101. PPSSPP.
- Windows faded while aiming. PPSSPP.
- Character shadows crept up walls and lay on ceilings and roofs. PPSSPP, against the PS2 picture.

Second part, PPSSPP unless noted (causes in devlog.md): quick prompts that lost presses; weapons with a stock or scope, Assignment Ada and the
Mercenaries froze at the load; the Ashley section halted; menus did not take the d-pad; a stray digit on the chapter results; nests without
their items; grey far trees.

## Fixed 2026-12-22

- The jet-ski ride at the end (r333): Leon fell out of the world because the converter left out the course. Checked on a PSP: he rides; the
  whole course to the end has not been ridden. An existing disc needs r333 converted again.
- "Discard all the items outside the case?" froze the inventory for good. Checked on a PSP: it answers and closes.
- Lamps and other lights on moving or placed objects hung on the wrong object (16 rooms). Checked by numbers in PPSSPP.
- Krauser's (em39) choice of the next position compared the wrong data. Not tested.
- Key items could not be used on doors and locks (user report, Hexagonal Emblem in r104): "Use" did nothing at any of the 49 places of
  the game that take an item. Checked on a PSP: the emblem opens the door to r107.
- Only the first window in a room could be smashed (user report): Ganados climbed through the others and Leon hopped over them. All
  breakable objects of a room shared one "broken" flag. Checked on a PSP: Leon smashes two windows of r101 one after the other.
- Items and treasures could not be examined (user report): the converter left out their models. Checked on a PSP with the pistol.
  Needs newly converted `ss/item` and `ss/cmn/itm*` files.
- Invisible ground in r100 (user report): no memory for a model's draw lists hid it until the next room. It is now built again.
- Save screen shows "dammy" and does not save (GitHub issue 1): no memory for the save file. It now has a second source of memory.
- Inventory, HUD, blood and dust drawn as coloured noise after a longer stay in one room (user reports after the release): a texture palette
  was read again every frame and the old copy kept, until the C heap was full. Checked on a PSP: the heap stays constant in r101.
- Garbled inventory and health dial, Ganados with only their hands, after a few minutes (GitHub issue 1): the C heap ran full and palette
  textures were drawn as DXT1. The draw caches are emptied now when that happens.
On the PSP: codec portraits have the video lines and soft faces; the look view shows the whole valley; pitchforks and other thin parts
keep their thickness.

PPSSPP only, watch for them on the PSP:

- The save / load screen had black bars above and below (the title and its options are checked on a PSP).
- Item pickup screen squashed; fade after the codec squashed.
- The boulder event failed at once. Flash grenades crashed the game.
- The look view's right-stick prompt cycled through the languages.
- Codec: banding of the backdrop, white rim at Hunnigan's headset.
- Options, Screen Adjust: SCREEN INFO switches the numbers on the screen.
- Warmer baked room colours (converter, `PS2_BAKE_WARM`). The warm tint on the model lights and on the whole screen is gone (2026-12-22).

## Fixed 2026-12-21, checked on the PSP

- Codec and menu Leon pale with dark eyes: the codec glow was added over the whole portrait (the PS2 limits it by a mask in the
  copy's alpha). Menu characters also needed the GE's 2x colour.
- Opening shot of r101: a black sky. (Then hidden by the port's 18 m fog; without that fog since 2026-12-25 the sky has the PS2's own.)
- Options: Screen Adjust has a sharpness slider (0 soft, 10 filter off) instead of brightness; the widescreen row is now SCREEN INFO.

## Fixed 2026-12-20, checked in PPSSPP only

- Ladders: Leon climbed down into the ground (every ladder; PS2 record layout). Opening movie skipped on New Game (GameCube file name).
- Lit scenery (r100's trunks and all kindid 2 lit models) got no lights: an undefined switch read as code (PSP checked).
- Fades to black did not show (colour words byte-swapped on the PSP). PPSSPP only.
- On the PSP: ladders (r101 tower), r100 white sky corner (TexRender corner not cleared), r101 tower walls streaked (texture
  transposed for baked models; r101 reconverted, 7 more rooms to do).

## Fixed 2026-12-19, watch for them

Checked on the PSP:

- Saving: the PSP refused the system's save utility (80110388) while the game said "Save Successful". Saves are now the file
  `save.bin` in the game's folder. Save and load screens no longer freeze; Yes / No prompts take up and down.
- White haze in r205, invisible barrel pieces in r227.
- Flat stand-ins for far models (halos, smears, visible edges in r109, r227, r50d, r200) are gone.

Checked in PPSSPP only:

- The shake-off prompt named the wrong direction. Holes in the fog of r103. Blurred typewriter in the save screen.
