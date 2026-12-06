# Windswept collectibles hub (dual-screen companion)

A second-screen companion for Windswept (`0100B3202490A000`, update 1.0.2, main build
`B0A854D40EBE23AA`), in Eden Duo's `.dsmod.zip` format, as Peanuts Native loads it.

- **In a stage** (its bonus rooms too): the stage's C-O-M-E-T letters, its Moon Coins (one per bonus
  room), its Cloud and Comet Coins, collected or still missing; the leader of the moment with the
  game's own portrait; the world's other stages below, a dot per item.
- **On a world map:** the same for the stage under the cursor (`HUD_StageNumber`), and the world.
- **Anywhere else:** the whole collection, against what the game's rooms place.

## How it reads the game

`module/ws_live.h` reads the game's GameMaker (YYC) globals: `array_CometShards`, `array_MoonCoins`,
`array_CloudCoins`, `array_CometCoins`, `collected_SunCoin`, `HUD_StageNumber`, `player_Character`,
and the room index. Its head comment gives every address and the code it was read from. The game
writes these arrays the moment an item is picked up (`gml_Script_collectible_Save`).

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

Version 1.0.0 has not been run on a device yet. The shapes of the four arrays are an inference
from the code (the stage's row, then a nested row for the letters and the Moon Coins). The module
logs what it finds the first time (`[windswept] array_CometShards array[...]`), and each room change,
so a log tells whether the reading is right. `player_Character` 1 is taken to be Checkers: also to
be confirmed in a log.

Not yet: hiding the main screen's collectible HUD while the companion shows it.

Companion code: GPL-3.0-or-later.
