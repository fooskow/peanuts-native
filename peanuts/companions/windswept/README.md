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
`gml_Object_oStage_Step_2` and `gml_Script_setGUI`): stage N is row N - 1 (`stageNumber - 1`, the
same index `gml_Object_oGUI_Overworld_Step_2` reads them with for the map), and a collected element
holds 2, the only value that map counts.

The game writes those arrays when a stage is finished (the owner's test: Moon Coins and letters
show up at the end of the stage, not when picked up). So during a stage the module also walks the
runner's instances (its id map) and watches the room's collectibles (oCometShard by its
coinNumber, oMoonCoin for its bonus room sNbK, oCloudCoin, oCometCoin): one alive a moment ago and
gone now, in the same room, was picked up. Many gone at once is the room ending or restarting, and
then whatever is back in the room counts as not picked up.

The leader is the player instance (oPlayer1 / oPlayer2) whose isCompanion is false, by its isDuck /
isTurtle; gml_Script_tradeControl flips isCompanion on a swap. Neither the global player_Character
nor the team order array_Characters follows a swap (the owner's tests of 1.0 to 1.0.4).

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

The owner's tests on the AYN Thor: the pages follow the room and the stage, the reads of the
globals work (1.0.3's log: four per-stage arrays of 100 rows, letters and Moon Coins nested);
collectibles show only once a stage is finished and the leader never followed a swap, both up to
1.0.4. 1.0.5 adds the room watch and reads the leader from the player instances; its log lines
("room sN: alive letters ...; picked up this visit ...", "leader ...: oPlayer1 #... isCompanion
...") say what it sees.

Up to 1.0.7 the hub read stage N from row N, the next stage's row: a stage finished showed
nothing on the map while the stage after it showed its collectibles. The owner's 1.0.7 log and photos
settled it (stage 3: the game's map GUI says cloud collected and no Comet Coin, and row 2 holds that,
E missing as on his top screen; row 3 is empty). 1.0.8 reads row N - 1.

The menu font's M and W have a 1 px right stem next to 2 px stems everywhere else ("COMET" looked
broken); the companion draws those two letters symmetric, 7 px wide.

## The main screen's stage bar

The bar at the top left of the main screen (stage name, then the stage wheel, Cloud Coin, letters or
Comet Coin, Moon Coins, Sun Coin) is `gml_Object_oGUI_Overworld_Draw_64`, on the world map and in a
stage alike. While the companion is loaded, the hub's collectibles leave it: the per-build data file
`package/dualscreen/B0A854D40EBE23AA.json` has the runtime turn 17 `bl` into `nop`, each named in
its `why`:

- the `draw_sprite` (native main+0x102bd10) of the Cloud Coin, the letters, the Comet Coin and the
  Moon Coins, each as icon, stencil (not collected) and pick-up blink;
- the moves of the bar's pen `xx` after them (`-= 2`, `+= ` a letter, `+= 2`, `+= 12`, `+= 12`), so
  the Sun Coin closes up after the stage wheel instead of leaving a gap.

The stage name, the stage wheel, the Sun Coin, the moth menu, the description box and the pick-up
flight (`oGUI_Collectibles_Animation`) stay. `bl` to `nop` may be written under a running thread, so
the game's threads are not stopped. The runtime logs its patches to logcat only; the module reads the
17 sites back and writes "main screen's stage bar: N of 17 collectible draws off" in the app's log.
Without the companion, the game is as it ships.

Companion code: GPL-3.0-or-later.
