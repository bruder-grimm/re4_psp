# What is new

Compared with the release of 23 December 2026.

**You have to convert your disc again.** Unpack the new zip, move the folder `build` from the old folder into the new one, run `build.sh`,
and copy `build/psp/PSP` over the old one on the memory stick. Almost every room changed, so allow as much time as the first time.
Your saves stay.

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

## Still open

- **Not played from start to end.** Save often, in more than one slot.
- **The end of a movie** froze the PSP about twice in 100 times. A likely cause is fixed, but not proven on a PSP.
- **The scene where Leon meets Luis (end of 1-1):** one tester's PSP switched off there. We could not repeat it. If it happens to you, please
  send `log.txt`.
- **Separate Ways** is not included.
- **Speed:** some rooms are still below 30 fps, for example the island's r31c and the lake merchant's cave.

All open defects: [docs/bugs.md](https://github.com/bruder-grimm/re4_psp/blob/main/docs/bugs.md)
