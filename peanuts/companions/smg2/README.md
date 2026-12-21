# Super Mario Galaxy 2 observatory (dual-screen companion)

A second-screen companion for Super Mario Galaxy 2 (`0100FD8022DAA000`, update 1.4.0, main build
`4C4513D976582B4A`), in Eden Duo's `.dsmod.zip` format, as Peanuts Native loads it. It follows what
WiiDS does for the first game on the DS-style lower screen (a second-screen map, the HUD, and the
Star Pointer under your thumb), written anew for this game and this runtime: nothing of WiiDS's code
is in it.

- **In a galaxy:** the galaxy's name and the mission being played (the game's own names, in the
  game's language), a star chart of the galaxy's missions (owned, missing, the one being played),
  and the galaxy's mission list.
- **On Starship Mario, the world maps and anywhere else:** a ledger of every galaxy the save has
  opened, the unfinished ones first, with its stars.
- **Counters** (both pages): lives, Star Bits banked, and Power Stars owned of those the save knows.
- **The Star Pointer from the second screen:** the page's middle is a trackpad. In *Trackpad* mode
  (the default) a finger moves the pointer by how far it slides, like a laptop's pad; in *Direct*
  mode the pad is a map of the game's screen; *Off* gives the area back to the page. The button at the
  top right cycles the three. The pointer stays where it was when the finger lifts.

## How it reads the game

The Switch release is compiled for the Switch's CPU (NERD's Hagi stands in only for the Wii's GPU,
DSP and disc), so the game's objects are native little-endian C++ objects, all reached from one
global. `module/smg_live.h`'s head names every address and the code of main it was read from:
`GameSystem` (the current stage's name and scenario) and the current user's game data
(`GameDataPlayerStatus` for lives and Star Bits, `GameDataAllGalaxyStorage` for each galaxy's
scenarios, bit 0 of a scenario's flag being its Power Star). The module samples every quarter of a
second and the galaxy list every two seconds; it draws a page only when something on it changed.

The names, the mission titles and the two fonts are the game's own, read at runtime from the
player's RomFS (`LocalizeData/<language>/MessageData/SystemMessage.arc` and `LayoutData/Font.arc`;
the Switch release keeps these Wii formats little-endian, with RARC as `CRAR` and the MSBT section
names reversed). Icons and the backdrop are drawn by the module. Nothing of the game is in the
package, and this source holds no game data.

## The trackpad

The page can't touch the game's screen itself, so the host does it: the module publishes the pad's
area and mode as `__pn_tp_rect`, `__pn_tp_mode` and `__pn_tp_speed` (host values, the `__pn_`
prefix), and `dm/peanuts/peanuts.c` takes a finger that lands in the area and moves a second touch
point on the game's screen (`dm_touch_aux`, `dm/host/hle_touch.c`: finger id 15, merged with the
front screen's own fingers; `dm/host/tests/t_touch.c` case 8). Super Mario Galaxy 2 aims the Star
Pointer at a touch in handheld mode, which the fork's profile sets. Any companion can use it; with no
`__pn_tp_rect` published nothing changes.

## Compared with WiiDS

Not here (yet): WiiDS's textured 3D planet with the player on it (it needs the galaxies' models
baked and a renderer of its own, which costs GPU time and battery on a handheld, against this
fork's priorities), the coins and purple coins of the current run, and the veil over cutscenes.
Galaxies are listed in the order the save stores them, not grouped by world.

## Building

```sh
$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/aarch64-linux-android26-clang++ -std=c++17 -O2 -fPIC -shared \
  -fvisibility=hidden -static-libstdc++ -I module -I ../../../dm/peanuts/rt/mods \
  module/0100FD8022DAA000.cpp -o 0100FD8022DAA000.so -s -Wl,--gc-sections
python3 build_package.py 0100FD8022DAA000.so out 1.0.0
```

`.github/workflows/smg2-companion.yml` does both and publishes the package as a release of the fork.

`module/host_test.cpp` runs the module on the desktop against a made-up game state (and, given a
directory holding the two RomFS files above, the game's fonts and names):

```sh
g++ -std=c++17 -O2 -I module -I ../../../dm/peanuts/rt/mods module/host_test.cpp -o host_test && ./host_test <romfs dir>
```

## Open

- Not yet run on a device. Check: the star flags against the game's own star list (the companion's
  `stage '...' scenario` log lines name the stage, scenario and counts), the trackpad's feel (`__pn_tp_speed` 100), and the
  cost of a page (a page is drawn on the asset worker in about 0.1 s on a desktop core, and only
  when it changes).
