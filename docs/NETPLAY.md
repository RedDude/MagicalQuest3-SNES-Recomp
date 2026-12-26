# Rollback netplay (experimental)

Off by default. The netcode is the framework's (`snesrecomp/docs/ROLLBACK.md`), as in the first Magical Quest; this
project adds the build option, a view for each player and the state of its own hooks.

## Build and run

    cmake -S . -B <build> -G Ninja -DCMAKE_BUILD_TYPE=Release -DMQ3_NETPLAY=ON
    ninja -C <build> MagicalQuest3SNESRecomp

Both players need the same build, ROM and mod options. PowerShell; the second player swaps the slot (1) and the address:

    $env:SNES_NETPLAY=1; $env:SNES_NET_SLOTS=2; $env:SNES_NET_MODE="rollback"
    $env:SNES_NET_TRANSPORT="udp"; $env:SNES_NET_DELAY=2; $env:SNES_RB_PREDICTION=10
    $env:SNES_NET_SLOT=0; $env:SNES_NET_INPUT_PLAYER=0
    $env:SNES_NET_BIND="0.0.0.0:7000"; $env:SNES_NET_PEER="<other PC>:7000"
    .\MagicalQuest3SNESRecomp.exe --no-launcher --rom "<rom.sfc>"

`SNES_NET_INPUT_PLAYER` is whose controls of this PC are used (0 = player 1's). UDP port 7000 must be reachable. Then
choose the two-player game in the menu. On one PC: 127.0.0.1 with two ports; `RNET_SIM_LATENCY_MS=30` on both adds
60 ms of round trip.

## A view for each player

- With the mod "Split screen" on, an online match has no halves. Each PC shows its own player's whole picture.
- Each player has a camera from the start, also when they are together: nothing has to join, so the picture never jumps.
  (In the first game both see one shared camera while they are near.)
- One camera for both stays where the split screen also closes: boss fights, limits held by a script, one player out.
- Both PCs simulate both cameras, with the spawner and the sprite pass for both ends of each wide picture. Only
  `end_frame` in `src/split.c` asks whose PC it is (`Mq3SoloPlayer`). `MQ3_SOLO=1|2` shows one player's view offline.

## What must be the same on both PCs

- `SIM_STATE` (`src/netstate.h`): host variables the hooks carry to a later frame. Rollback rewinds RAM, not them.
  **A new hook that remembers something must mark it.** The sprites of `src/blocks.c` are saved too, without pointers.
- Nothing local reaches the simulation: no cheat menu, no right stick for costumes, FastROM always on, and the picture
  is 16:9 whatever the window, for enemies appear at its edges.
- After a save file is loaded, `src/blocks.c` writes to RAM to get its tiles again. A rollback must not
  (`Mq3SplitRewound`).
- Drawing puts back all it changes in VRAM, CGRAM and the raster tables. A frame run again draws nothing.

## Checked (2026-12-26)

Two processes on one PC, random keys on both sides, forced mispredictions. A FORK is a corrected frame that differs.

| Start | Round trip | Corrections (per peer) | FORK |
|---|---|---|---|
| menus | 60 ms | 63 / 65 | 0 |
| save, stage 1, three places | 60, 60, 140 ms | 41 / 42, 46 / 65, 38 / 39 | 0 |
| save, room 9 | 60 ms | 76 / 83 | 0 |
| save, room 14 | 60 ms | 62 / 73 | 1 |

The one in room 14 came from the test: a forced error of one peer was not corrected yet when the other opened a
correction one frame later. It was refused, and the next one replayed 31 frames and agreed.

- Replay probe (`SNESRECOMP_RB_PROBE=9:4`, sound off) in four places: 328 snapshots, all replayed to the same bytes. With
  sound on it can report a byte near the end of the DSP: the read cursor of the sound output.
- The same input seen as player 1 and as player 2 (rooms 4, 9, 14): WRAM, VRAM, CGRAM and OAM equal at the end.
- Offline, five saves with the split open: all pictures and dumps equal to those of the build before.
- A life lost and the way back on a balloon happened in the 46 / 65 run.
- Cost: a view for each player takes about 30% more processor time than the split screen.

## Not checked

Two real PCs, the launcher's lobby, speed (the PC was busy with other programs), boss fights,
sound during corrections, a visible window.

## Testing

| Variable | What |
|---|---|
| MQ3_BOT=300-306:Return,900-:random=7:Left+Right+Z | presses keys in place of a person; input scripts are refused online |
| MQ3_NET_STATE=file | both load that save state at the same early frame |
| SNES_RB_FORCE_MISPREDICT=25 | a wrong prediction every 25 frames |
