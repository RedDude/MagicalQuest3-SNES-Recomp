# Magical Quest 3: native recompilation, with split screen

*Mickey to Donald: Magical Adventure 3* (SNES, Japan) as a native Windows program, built with the
[snesrecomp](snesrecomp/) framework the same way as `MagicalQuest-SNES-Recomp-coop`.

The game has a simultaneous two-player mode of its own. This version adds a **split screen** to it: when Mickey and
Donald walk apart the picture divides and each player gets a camera; when they meet again the halves join.

## Play

Run `dist/MagicalQuest3/MagicalQuest3SNESRecomp.exe`. The first time, choose the ROM:

| | |
|---|---|
| Game | Mickey to Donald: Magical Adventure 3 (Japan), 2 MB (a 512-byte copier header, as in `.fig` files, is skipped) |
| SHA-256, without that header | `453359b20f78787fcfea0dafe715238f0ff3f1d6f4d729285dc72a8004131a3b` |

Translated ROMs can not be chosen here; translations are mods, see below.

For two players choose the second line, ふたりであそぶ, after ゲームスタート (2 JOGADORES after INICIAR JOGO in Portuguese). Keys are in `keybinds.ini`
beside the program and in the launcher; F1-F9 load a state, Shift+F1-F9 save one, Alt+Enter is full screen.

## Split screen

- It is the mod **Split screen** in the launcher's mod list, on by default.
- It opens when one picture can not hold both players, sideways or up and down.
- Enemies, shots and items live around both cameras.
- Each half shows the right scenery, colours and enemies, even where the original has no memory for both places at once.
- It closes for boss fights, and a player who was left behind is brought to the other one. It also stays closed in rooms
  that scroll by themselves, and with one player.
- When a player loses a life the picture goes to the other one, as in the original game.

## Online (experimental)

- Rollback netplay for two PCs, in a build of its own (`-DMQ3_NETPLAY=ON`). Each player sees their own whole picture,
  not halves. How to build, start and what was checked: [docs/NETPLAY.md](docs/NETPLAY.md).

## Widescreen

- It is the mod **Widescreen**, on by default. Make the window wide, or press Alt+Enter: the level is shown up to 46
  pixels further on each side, enough to fill 16:9. A window of the normal shape shows the normal picture.
- It works with one player, with two, and with the split screen, whose halves get wider.
- Black bars come in at the sides where there is no more level to show: narrow rooms, shops, boss fights, menus.
- Enemies appear at the edge of the wide picture, so they start to move a little earlier than in the original.

## Full height

- It is the mod **Full height**, on by default. In levels the original leaves 10 lines at the top and 5 at the bottom
  black (70 pixels on a 1080p screen). They are cut and the picture is enlarged to fill the window.
- Menus, the title and the map use the whole picture and are shown whole. The size changes while the screen is black.
- With it, a 16:9 window needs 34 more pixels on each side instead of 46.

## Shared coins

- It is the mod **Co-op**, on by default. It starts when both players are in a level; one player alone has the original
  game.
- Mickey and Donald have one purse: every coin goes in it and every purchase comes out of it. It holds up to 9999.
- The screen shows one counter, in the middle, with four digits.
- Its option **Player 1 HUD** is *Mirrored* (Mickey's frame by the coins, hearts to the left, facing Donald's) or
  *Classic* (as in the original).

## Run and quick costume change

Two mods, both on by default, for one or two players:

- **Run button**: hold X while walking. A jump keeps the speed as long as X is held. If you give X another use in the
  game's options, it no longer runs.
- **Quick costume change**: hold A, the costume button, and press a direction: up normal, left knight, down magician,
  right lumberjack. Only costumes you already have. Asked for in a jump, it happens on landing. The mod's options can
  change the button to Select, and add the right stick (no button needed). L, R and A work as before.

## Speed

`FastROM = 1` in `config.ini` (on) reads all of the ROM at the fast speed, so the game slows down less when there is a lot
on screen. `FastROM = 0` keeps the timing of the real console. It does not make the program lighter for the PC.

## Cheat menu

The `'` key (or the one above Tab) opens it and stops the game.

| Key | What |
|---|---|
| Up / Down | choose a line |
| Left / Right | player 1 or player 2; on ROOM, the room number |
| Enter or Space | on / off; on ROOM, go there |
| `'` or Esc | close |

- Per player: invincible, infinite lives, infinite power, all costumes, infinite coins.
- Player 2 copies player 1's buttons, or the two players swap controls.
- Views for debugging: tile collision, body collision, camera limits, list of enemies to come.
- ROOM goes to any of the rooms 1-33.
- With the menu closed: N shows a frame counter, Shift+N sets it to zero, U swaps the controls.

## Translation

- **Português (Brasil)**, on by default: RPGOne 1.0, 2020 (Jonny, Goro's Lair, blade133bo). Text with accents, and most
  graphics.
- **English translation**, off by default: RPGOne, 2004 (hacking by Jonny, translation by Bugcatcher).
- Only one can be on at a time. With both off the game is in Japanese. The ROM file is never changed.
- Another patch for the same Japanese ROM without header: put it in the package folder in place of `translation.ips` or
  `translation.bps` (a `.bps` is used first). From a translated ROM, make one with
  `python tools/make_translation.py JAPANESE.sfc TRANSLATED.smc translation.bps`. A package with a new id also needs a
  line in `src/translation.c`.

## Build

Needs GCC (or Clang), CMake, Ninja and Python. `tools/dev/env.sh` puts the portable set used here on the path.

Get the source with its submodules, then apply our framework changes once:

```sh
git clone --recursive https://github.com/RedDude/MagicalQuest3-SNES-Recomp.git
cd MagicalQuest3-SNES-Recomp
git -C snesrecomp apply ../patches/snesrecomp-mq3.patch
```

Put the Japanese ROM in this folder, or pass it with `tools/regen.sh --rom <path>`. The translation files
(`translation.ips`, `translation.bps`) are not in the repository: add them to their package folders in
`mods/preloaded/packages/`. Then build:

```sh
. tools/dev/env.sh
tools/regen.sh                       # recompiles the ROM into src/gen
cmake -S . -B <build> -G Ninja -DCMAKE_BUILD_TYPE=Release
ninja -C <build> MagicalQuest3SNESRecomp
```

`snesrecomp/` carries some changes of ours, kept in `patches/snesrecomp-mq3.patch`; apply it again after updating the
framework:

- The game switches between three tasks by returning from its NMI to its own scheduler; the framework resumed the
  interrupted code instead.
- The game uploads sprite tiles on the black border at the bottom, before the field ends; the framework drew the whole
  field with the new tiles, so a sprite was scrambled for one frame each time its animation changed.
- Speed only, with the same result to the byte: the interpreter does less work per instruction, the wait loop of the
  game's scheduler is counted instead of interpreted, and a field drawn again draws only the columns that are used.
- The `FastROM` setting, and the frame driver's position in save states.
- Mode 7 EXTBG, the launcher's widescreen choice, a `savestate` script command and packaging fixes.

Addresses and test tools: [docs/RE_NOTES.md](docs/RE_NOTES.md).

No ROM and no generated code may be published with this project. MIT license for the project's own code.
