# Magical Quest 3 (Japan): notes on the game's code

HiROM + FastROM, 2 MB. File offset = (bank & $3F) << 16 | address. `python tools/dev/re/dis65.py 80:EE81 40 1 0`
disassembles 40 instructions with 8-bit A and 16-bit X. Some `JSL`s take parameters in the bytes after them
($80:80BB, $80:81E7, $80:FEAC), and the disassembler does not know that.

## Tasks
Three tasks, slots $0028, $1E28, $1F28. The NMI ($80:850D) ends in an RTI to the scheduler at $80:8041.

The IRQ on the bottom border ($80:95E3) blanks the screen and uploads the first two sprite tile entries ($1D00, $1D08);
the NMI sends the other ten, and the sprite table.

## Main loop of a level, $80:BCC1
| Address | What |
|---|---|
| $80:BCFB → $C1:0D69 | players (P1 to $C1:0DAC, P2 from $C1:0DAE) |
| $80:BD13 → $C1:A6FE | enemies, each through $C1:A9F9 |
| $80:BD24 → $C1:0F12 | players, second part (P2 from $C1:0F59 to $C1:0F97) |
| $80:BD28 → $80:EE81 | camera |
| $80:BD3F → $C1:864F | shots and effects ($0600...) |
| $80:BD57 → $C1:FBC1 | items ($1900...), each through $C1:FD70 with X = item |
| $80:BD6F → $80:9CB2 | tilemap streaming |
| $80:BD8F → $80:ADDD | objects: world to screen, on-screen test |
| $80:BDA6 → $80:AEC1 | sprite build |
| $80:BDA9 | INC $68: frame ready, the next NMI shows it |
| $80:BE26 → $C1:F325 | spawner |

## Variables
| Address | What |
|---|---|
| $50/$52, $58/$5A | pads: held, newly pressed |
| $68, $6A | frame ready, frame counter |
| $71/$74 | camera X/Y = BG1 scroll |
| $77/$7A | BG2 scroll. Added up from the camera's step ($71 − $1DD0): move the camera and this must follow |
| $8E | room |
| $96 | leaving the level |
| $9C | camera mode: 0 fixed, 2 follows P1, 4 follows P2, 6 both |
| $A0–$AE | spawner state |
| $A8 | far layer's movement (table $80:F2A6); $1E = it is the boss |
| $B9, $BB | pause / event; the room moves the camera itself |
| $1DD0/$1DD2 | camera of the frame before |
| $1DD4–$1DDA | camera limits: min Y, max Y, min X, max X |
| $0100–$03FF | sprite buffer: high table at $0100, entries from $03FF **down** |

Players at $0400 and $0500, $100 each; objects $80 each from $0600; items $20 each from $1900.
+0 active, +1 on screen, +5 X, +8 Y, +$0A fixed on the screen, +$17 frames off screen, +$1A blink after a hit (counted
by the sprite build), +$1C/+$1E screen X/Y, +$2A state.

Player fields used by the cheats (+ from $0400 / $0500): +$6F hearts, +$9C most hearts, +$86 lives, +$84 coins,
+$8A/$8B power and its limit, +$9A costumes owned (4 bits), +$9F bit 0 invincible (the game's own flag).

Pads: $C1:0D69 copies them into the record, +$90 held, +$92 new; +$94 / +$96 / +$98 = buttons for jump, action, costume.
+$02 form (4 or $0C + +$9D), +$9D costume chosen (0 normal, 2 knight, 4 magician, 6 lumberjack), +$2A state (0 stands,
2 walks, 4 runs, 6-$0C in the air, $6E changes costume), +$20 speed: limits at $89:97C3, applied in $C1:39D2.
+$0A: 1-$7F = placed on the screen, $80 and up = placed in the room with an offset (players on some floors have $81).
A player stops 16 pixels from the edges of the game's picture ($C1:35C4).

To go to a room: $96 = 1 and jump from $80:BCC5 to $80:BE22, then set $8E and $BC at $80:BEF5. Set earlier, the map and
stage card are those of the old stage.

Touching ($80:A647 player 1, $80:A89B player 2): a box's centre is +5, +8 plus +$4C, its half sizes +$48 and +$4A.
Enemies are 24 slots from $0A00; the sums are kept at $1B00 + slot * 8.

## Spawner
List of a room: $88:E6AC[room], entries of 7 bytes: id, class, variant, X (12 bits, the rest is the difficulty, tested
with $88:8000[$8C]), Y. $7E:2600[id] = used. An entry starts when its X crosses the edge of the picture
($C1:F4EC, $C1:F4F9); objects too far away are removed at $C1:F77A and $C1:F7C0. The first sweep of a room ($80:BCBD)
takes everything on the first picture.

## Level map
Page map $7E:3B00 (BG1), $7E:3E00 (BG2): page = [(Y >> 8) * 32 + (X >> 8)]. A page is 16×16 block numbers at
$7E:8000 + page * $200. A block is 4 tiles at $7E:5000 + number * 8: top left, top right, bottom left, bottom right.
VRAM: BG1 $6800, BG2 $6000, both 64×32. Changed blocks are queued at $7E:2F80.

## Split screen (src/split.c)
The file's head comment explains it. Lessons:
- Player 2's code reads the camera at $0071/$0074, so with camera 2 there its own limits just work.
- The extra passes run on a copy of RAM; only what belongs to camera 2 is taken out.
- An object seen only by camera 2 must keep what the second sprite pass did to it, or its blink never ends.
- Change camera 2's height before the far layer is computed ($80:EE9F), or the layer drifts.
- Refill the tilemap in whole 16-pixel blocks, as the streamer assumes.

- The foreground strips move at their own speed through a table with accumulators; camera 2 needs its own set.
- Objects that write waves into the raster tables ($8D:CFBC-$DBA9, $8C:83B9-$84A6; room 14) add $71 or $77 to every
  line. They must run with camera 1, or camera 2's distance is added twice. Their lines are from before the cameras
  moved, so camera 2's lines need the distance of that moment (`s_wave`).
- A boss script waits for $71 to pass a place, then makes $1DD8 = $1DDA (all bosses; e.g. $8B:EFC4). It takes both
  players to be there. The split closes then, and a player left outside is put with the other one (`locked`, `bring`).
  Rooms that set $BB first pull the player in themselves.
- The camera limits $1DD4-$1DDA belong to the page the camera is on: $80:FABF reads them each frame through $7E:28C0
  and $7E:2B00, unless a script holds its own ($97 = 1). Rooms with more than one zone: 2, 3, 5, 7, 10, 14, 17, 19, 21, 27.
  Never test one player with the other camera's limits: in room 14 the halves tried to join and camera 2 shook.
- A script may set limits that are not one picture ($97 = 1; room 9, $8C:B0FF: X 832-1024, then up by itself). The
  player outside them is brought along (`cut_off`), as in a boss room.
- Players can pass each other at different heights with the split open; the halves then change sides (`CROSSED`).

## Widescreen (src/split.c)
- The emulated picture stays 256 wide. The two sides are drawn by us from the level map, and the sprite build runs again
  with the camera moved for each side. These runs are not charged to the emulated CPU.
- The spawner also runs again for the two new edges, but not in a room's first sweep: moving the edge there loses
  entries (the boat in room 2).
- The far layer's map is often no wider than the original needs. Past its end it is repeated: 1 page, 2 pages or whole.
- Outside levels the picture is centred with black sides.
- When a boss locks the camera ($1DD8 = $1DDA) the bars must slide in from the edges of the picture, not from the old
  limits (`ease_limits`): those can be 2500 pixels away, which took 10 seconds of the fight. Now about 12 frames.
- At the end of a room the players are stopped 225 pixels apart, before the halves could stop overlapping. The split
  opens there by distance, and the halves are put side by side (`halves`). Do not jump the camera instead: some layers
  are loaded apart from the tilemaps and miss columns.

## VRAM and more than one camera (src/regions.c, src/blocks.c)
**Tiles that change along the room.** All of a room's tiles are in $7F; VRAM holds a part. Invisible objects (class 8 in
the spawn lists, slots $1600-$18FF, scripts at $8B:80CB-$8CA7, $8B:B3D1, $8C:FD2E) compare $71 with a limit and upload
tiles, palettes and colour animations for that side. Script command $27 = from (3 bytes), VRAM word, bytes; $80:FEC0 =
copy a palette to $7E:2000.
- They must run with camera 1, whose picture is the game's own. The other pictures get their set while they are drawn.
- Slots $1600-$18FF do not go through $C1:A9F9. The hook for "which camera" must also be on $C1:AABA, or they run
  with the camera of the object before them.
- After a limit is passed the old colour animation runs on for a few frames.
- Between two limits the colours depend on the side the camera came from (room 56, $7A0-$860: purple or blue), so they can
  not be told from camera 1's place alone; `is_other` looks at what is in CGRAM.
- Objects of type $A0 (shutters) load tiles too: table by room at $8D:A1F1 when they start, $8D:A67D (what was there
  before) when they have left the picture. In room 56 the shutter and the pumpkin share VRAM $5C00.
- The border IRQ's second upload can pass V=225, for a DMA is charged to the beam before its bytes are moved. Those words
  belong after the field just closed (`s_vram_tail` in ppu.c), or big sprites (the turkey, room 2) break for a frame.

**Sprite tiles.** Eight pieces of $100 words from VRAM $5000, in use = $1DE0-$1DE7. Search $C1:E099, give back
$C1:E02C, frame upload $C1:0595 to the list at $1D00 (active, from, bank, VRAM word, bytes). Object: +$59 VRAM address,
+$5E size, +$0E first tile, +$5B frame shown, +$15 = 5 if it has tiles of its own. With none free the object does not
appear; it now gets a block of ours (+$59 = $8000 + block * $800).
The sprite build comes to each object at $80:AFDF with X = object and S = place in the sprite table.

## Speed
Almost all game code runs in the interpreter (`snesrecomp/runner/src/snes/interp_bridge.c`): `src/gen` holds what is
reachable from the reset and NMI vectors, and the pre-opcode hooks of split.c, coop.c, moves.c, blocks.c and cheats.c
fire **only** in the interpreter. A function made native (`emit = true`) loses the hooks inside it.
- Over a third of the instructions were the scheduler waiting at $80:806A-$8092. `interp_bridge_set_idle_loop` records one
  lap and then charges only its time.
- Hooks are looked up through a table by the low 12 bits of the PC, so their number costs nothing.
- `ppu_setRenderClip` limits the extra draws to the columns that reach the screen.
- Tried and dropped, because memory was no longer equal to the byte: syncing the sound chip less often, and walking the
  beam in one go during the wait.
- Measure with `tools/dev/prof.py EXE [seconds]` while the game runs (`PROF_GUEST=40` adds the game's own addresses; the
  wait loop shows there even when it is skipped). To check a change, compare dumps and MQ3_SHOT pictures of the old and new
  exe over the same script: two runs of one exe are identical.

## Coins and the HUD (src/coop.c)
The head comment lists every place that changes the coins and the HUD's tiles. More:
- $80:C5D0 builds the HUD at $7E:2700 every second frame; $80:C8B9 prints the coins (three digits).
- Each player's half can hold text instead (press start, game over): that is moved, not mirrored.
- End-of-stage count: script $8D:E8C6. To see it anywhere, put its address in a running object's script record:
  record = word at object +$66; +4 timer = 1, +5 address (`poke 3444 01c6e88d`).

## Testing
`tools/dev/run.sh SCRIPT DUMPDIR` runs an input script (`turbo on`, `wait N`, `press right+b+p2:left N`, `loadstate N`,
`dump NAME`, `quit`). Do not start two copies in the same instant: they share the mod state file. Environment:

| Variable | What |
|---|---|
| MQ3_SPLIT=0/1 | split screen off / on, whatever the mod switch says |
| MQ3_SOLO=1/2 | the view an online match gives player 1 / 2, offline; more in NETPLAY.md |
| MQ3_SPLIT_DBG=1 | prints open/close, and each frame whose tilemap or sprites are not what they should be |
| MQ3_VTRACE=1 | prints uploads to VRAM below $6000: layer tiles below $4000, sprites above |
| MQ3_COOP=0/1, MQ3_COOP_HUD=mirror/classic | shared coins off / on, player 1's HUD, whatever the mod's switches say |
| MQ3_ROOM=n | start in room n (1–33) |
| MQ3_SHOT=dir, MQ3_SHOT_EVERY=n | writes the finished picture every n frames |
| MQ3_TRACE=a-b | camera values for frames a to b |
| MQ3_WS=px | widescreen: pixels added on each side (0 = off, at most 48; 46 is 16:9), whatever the window's shape |
| MQ3_FILL=0/1 | black lines of the levels cut off / on, whatever the mod switch says (src/fill.c) |
| MQ3_CHEATS=hex | cheats on from the start; bit = line * 2 + player, lines as in the menu |
| MQ3_CHEATS_MENU=f, MQ3_CHEATS_WARP=f:room, MQ3_CHEATS_KEYS=f:key,... | at frame f open the menu, go to a room, press menu keys |
| MQ3_RUN=0/1, MQ3_SUIT=0/1 | run button, quick costume change, whatever the mod switches say |
| MQ3_FRAMES=1 | frame counter on |

With MQ3_SPLIT_DBG, one block wrong for one or two frames is the normal delay of a changed block, and BG2 reports in
boss rooms are the boss.
