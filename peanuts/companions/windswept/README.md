# Windswept collectibles hub (dual-screen companion)

A second-screen companion for Windswept (`0100B3202490A000`, update 1.0.2, main build
`B0A854D40EBE23AA`), in Eden Duo's `.dsmod.zip` format, as Peanuts Native loads it.

- **In a stage** (its bonus rooms too), over the world's own map art: the stage's C-O-M-E-T letters,
  its Moon Coins (one per bonus room), its Cloud and Comet Coins, collected or still missing, with a
  progress bar; the leader of the moment, animated with the game's idle sprite, on a cloud; the
  world's stages below as map markers on a dotted path, each with its own progress bar.
- **On a world map:** the same for the stage under the cursor (`HUD_StageNumber`), and the world.
- **Anywhere else:** the whole collection, against what the game's rooms place.

## How it reads the game

`module/ws_live.h` reads the game's GameMaker (YYC) globals: `array_CometShards`, `array_MoonCoins`,
`array_CloudCoins`, `array_CometCoins`, `collected_SunCoin`, `stageNumber`, `HUD_StageNumber`, and
the room index. Its head comment gives every address and the code it was read from. The game writes
these arrays when the HUD's pick-up animation ends (`gml_Script_collectible_Save`, from
`gml_Object_oStage_Step_2` and `gml_Script_setGUI`), indexed by `stageNumber`.

The leader is the instance the game controls (global `player`, a reference resolved through the
runner's id map), read by its own `isDuck` / `isTurtle` (`gml_Script_player_TagTeam` swaps it).
1.0 read the global `player_Character`, which a tag swap does not change.

`module/ws_gm.h` reads pictures and fonts from the player's own `romfs:/game.win` at runtime:
texture pages are bzip2 + GameMaker's QOI ("2zoq"), decoded by `ws_bz2.h` and `ws_gm.h`. How many
of each item a stage holds comes from its rooms (`sN`, `sNbK`).

Nothing of the game is in the package, and this source holds no game data.

## Building

```sh
$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/aarch64-linux-android26-clang++ -std=c++17 -O2 -fPIC -shared \
  -fvisibility=hidden -static-libstdc++ -I module -I ../../../dm/peanuts/rt/mods \
  module/0100B3202490A000.cpp -o 0100B3202490A000.so -s
python3 build_package.py 0100B3202490A000.so <out dir>
```

The fork's workflow `windswept-companion.yml` does both and publishes the file.

Test on Linux against your own game.win (kept outside the repository):

```sh
g++ -std=c++17 -I module -I ../../../dm/peanuts/rt/mods module/0100B3202490A000.cpp module/host_test.cpp -lz -o host_test
./host_test <work dir>/game.win <work dir>/pages
```

## State

1.0 ran on the AYN Thor (the owner's test): the pages followed the stage and the room, the
collectibles did not change while playing, the leader did not follow a tag swap and its portrait
(`sGUI_SoulLink_*`, a silhouette) read as a dark blot. 1.1 reads the leader as above, draws its idle
sprite instead, reads a stage's row by `stageNumber` (learned per stage when it is not the room's
number), accepts string values, and logs: the shapes of the arrays once, the stage's row each time
it changes, and what the leader was read from. Not yet run on a device.

Not yet: hiding the main screen's collectible HUD while the companion shows it.

Companion code: GPL-3.0-or-later.
