# Doors the story keeps shut

The door test (`scenetest.txt` = `doors ROOM:X:Y:Z:ANGLE`) takes every door of every room. It had to force the doors below, so each one was opened
a second time the way a player does it (`keys.txt`, 2026-12-23, PPSSPP). All of them open. Nothing in the second column was forced.

How it was opened: **key** = the key item was in the bag, the item screen came up at the door and the item was used there;
**inside** = unlocked from its other side (both sides share one flag, `Key_flg`); **event** = the story step itself ran.

| Door | What opens it in the story | Opened by |
|---|---|---|
| r101 -> r102 | Insignia Key (0x3B) | key |
| r101 -> r105 | r105 -> r101 opened from the inside | inside |
| r105 -> r101 | examining it once | event |
| r104 -> r107 | Hexagonal Emblem (0xA6) | key |
| r108 -> r117, r118 -> r117 | r117 -> r118 opened from the inside (one flag for the three) | inside |
| r117 -> r118 | turning its lock | inside |
| r118 -> r117 (second door) | key item 0x3C | key |
| r10e -> r109 | never: at night the way leads to r119 | leads to r119 |
| r10f -> r200 | false eye (0x3D) | key |
| r10f -> r11d, r10f -> r11e | the way back: r11d -> r10f, r11e -> r10f opened from the other side | inside |
| r11d -> r10f | examining it once | event |
| r11e -> r10f | Old Key (0x8B) | key |
| r113 -> r11c | Leon lifts Ashley to the window | event |
| r201 -> r210 | r210 -> r201 opened from the inside | inside |
| r203 -> r201 | Castle Gate Key (0xA7) | key |
| r206 -> r20d | r20d -> r206 opened from the inside | inside |
| r20c -> r20f | examining it once | event |
| r225 -> r21d | examining the grave, it slides away | event |
| r303 -> r306 | r306 -> r303 opened from the inside | inside |
| r306 -> r308 | Freezer Card Key (0x84) | key |
| r306 -> r30b | card key 0x92 | key |
| r30d -> r30f | both levers together with Ashley, pressed at 0 of the count | event |
| r311 -> r30d | the third throw of the wrecking ball | event |
| r31c -> r320 | the three crests (0x85, 0x86, 0x87) | key |
| r332 -> r331 | Saddler's death | event, by way of the cutscene in r331 on to r333 |

Not testable: rooms of the bonus campaign (r5xx) and r40a, whose doors lead to room 000: their story code does not exist in this source.
