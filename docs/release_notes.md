# What is new

**Second hotfix of 26 December 2026.** Its two fixes come first, then the hotfix of 25 December, then everything since 23 December.

## How to update

- **To get both fixes:** convert your disc with this zip, then copy the result over the old one on the memory stick. To save time, move the
  `build` folder of your last release into this one first: then only changed files are converted. You can also start without it. All steps:
  [README](https://github.com/bruder-grimm/re4_psp#readme).
- **You play release 6a0a6c7, 03e24f0 or 4ff86d6 and only want the freeze fixed:** do not convert. Copy `EBOOT.PBP` and `re4.prx` from
  `prebuilt/link/stub` in this zip to `PSP/GAME/RE4PSP` on the memory stick, over the old ones. The armor stays see-through.

Your saves stay in every case.

## New on 26 December

- **Bulldozer ride (r30f):** the game no longer freezes at the second truck, when enemies jump off the bulldozer.
- **Body armor:** Leon's armor is solid again. It was see-through and made holes in everything behind it.

Both were tested in the PPSSPP emulator, not on a PSP. For the test of the whole ride, Leon could not die and the trucks broke by themselves.

## New on 25 December

- **GameCube saves:** `port/tools/gcsave.py` converts them for the PSP, and PSP saves back to `.gci` files. How:
  [README](https://github.com/bruder-grimm/re4_psp#use-gamecube-saves).
- **Merchant:** the "Tune up" button is visible again. A blank plate covered it in every save.
- **"Save failed" although the save was there:** the game writes three times per save, and one failed write was enough for the message. It
  now tries again first. Why a write fails is not known yet.
- **Easy, Normal, Professional and the extra modes** can be chosen from the start, without finishing the game.
- **Damage, health, prices, drops and enemies follow the PS2 version** on each difficulty. The port had the values of the harder USA GameCube
  version. Easy has fewer enemies and some shorter ways.
- **Picture:** light shafts no longer vanish while you walk or turn. The close-up of the bottle caps looks as on the PS2.

The hotfix of 25 December was tested in the PPSSPP emulator, not on a PSP. No difficulty was played through. If something is wrong, please
[report it](https://github.com/bruder-grimm/re4_psp#report-a-problem).

# Since 23 December 2026

## Game

- **Cutscenes and prompts:** a missed prompt no longer leaves Leon stuck. The siege with Luis and Ashley's own section no longer stop the
  game. After a cutscene, Leon stands where the PS2 version puts him.
- **Enemies:** Ganados no longer get stuck at windows and fences. Groups and events that only the PS2 version has are in, for example
  the enemies and fish on the way to the fish well.
- **Things to shoot:** one kind of window ignored bullets. It breaks now, so do lanterns and torches, and the church bell can be shot.
- **Weapons:** scopes and stocks work, the infrared scope shows heat, the Matilda fires bursts, and the Chicago Typewriter never needs a
  reload, as on the PS2.
- **Saves:** all 20 slots work; before, the card was full at about 11. A save that fails says so instead of hanging.
- **Controls:** the d-pad works in menus. Short taps on a prompt count.

## Picture

- **The port's own fog is gone.** The view reaches as far as the game's own fog.
- **Leon's hair** no longer vanishes for single frames, and the hole in the back of the head is closed.
- **Leaves, wire and trees:** no white rims, no black trees.
- **Floors, walls and ceilings:** no missing pieces, no shimmering seams, less flicker between layers.
- **Sharper:** room textures have the PS2's size, and menu pictures keep all their colours.
- **New:** shine on jackets and weapons, heat haze, water refraction and ripples, falling leaves outdoors, the glow over the picture, and
  lights that flicker or move now light the rooms.
- **Menus:** chapter ends and The Mercenaries' menus fill the screen. Save messages say PSP and Memory Stick.

## Speed

Measured on a PSP-2000:

- **Village walk:** 29.6 fps, with the far view open and all the new effects. The new shine costs about 1.5 ms of it.
- **Castle hall with the water (r208), with enemies:** 29 fps, measured before the shine was added. It was about 20.
- **Tower (r227), with enemies:** 28.5 fps, also before the shine. It was 19 to 25.

## Freezes and sound

- Fixed: freezes while a room loads, at the start of movies, and on leaving the inventory with some weapons.
- Paused sounds go on where they were. The save menu's music ends with the menu. The title's voice is played to its end.
