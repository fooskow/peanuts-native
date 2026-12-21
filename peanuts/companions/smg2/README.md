# Super Mario Galaxy 2 observatory (dual-screen companion)

A second-screen companion for Super Mario Galaxy 2 (`0100FD8022DAA000`, update 1.4.0, main build
`4C4513D976582B4A`), in Eden Duo's `.dsmod.zip` format, as Peanuts Native loads it. It follows what
WiiDS does for the first game on the DS-style lower screen (the planet you are on in 3D, the HUD,
and the Star Pointer under your thumb), written anew for this game and this runtime: nothing of
WiiDS's code is in it.

- **The planet you are on, in 3D**, from the game's own models and textures. A planet walked all
  the way round (a point, torus, cube, cylinder... gravity at its heart) is seen from above Mario
  and turns under him as he walks. A planet walked on one side only (a plane or disk gravity, or a
  flat model) is seen from straight above it and stays still, with Mario's marker moving over it.
  Mario is the HUD's own Mario icon, dimmed where the planet hides him.
- **In a galaxy:** the galaxy's name and the mission being played (the game's own names, in the
  game's language), and a chart of the galaxy's Power Stars (the HUD's star icon: gold where the
  save holds it, grey where it does not, the mission being played ringed).
- **On Starship Mario, the world maps and anywhere else:** a ledger of every galaxy the save has
  opened, the unfinished ones first, with its stars.
- **Counters:** lives, Star Bits banked, and Power Stars owned, with the HUD's icons and its number
  font.
- **The Star Pointer from the second screen:** the map's area is a trackpad. In *Trackpad* mode
  (the default) a finger moves the pointer by how far it slides, like a laptop's pad; in *Direct*
  mode the pad is a map of the game's screen; *Off* gives the area back to the page. The button at
  the top right cycles the three. The pointer stays where it was when the finger lifts.

## How it reads the game

The Switch release is compiled for the Switch's CPU (NERD's Hagi stands in only for the Wii's GPU,
DSP and disc), so the game's objects are native little-endian C++ objects, all reached from one
global. `module/smg_live.h`'s head names every address and the code of main it was read from:
`GameSystem` (the current stage's name and scenario), the scene's object holder (the MarioHolder,
its MarioActor and the actor's position, or the ride's while riding) and the current user's game
data (`GameDataPlayerStatus` for lives and Star Bits, `GameDataAllGalaxyStorage` for each galaxy's
scenarios, bit 0 of a scenario's flag being its Power Star).

Everything drawn of the game is read at runtime from the player's RomFS:

- fonts and names: `LocalizeData/<language>/LayoutData/Font.arc` (the menu, message and HUD number
  fonts) and `MessageData/SystemMessage.arc`;
- the HUD's icons: the stationed archive `StationedData/GDDR3.zst` (a zstd frame holding the
  stationed RARCs: `StarCounter`, `StarPieceCounter`, `PlayerLeft`, and `PlanetMapDataTable`), and
  the release's high-resolution replacement of each icon in `data/texture_replace/MarioGalaxy.har`,
  found through `MarioGalaxy.hix` by its key (`module/0100FD8022DAA000.cpp`, `kStar` / `kBits` /
  `kMario`: found by matching every replacement against the layout textures of 1.4.0; without the
  replacement the layout's own texture is drawn);
- the map: the mission's layer masks (`StageData/<galaxy>/<galaxy>Scenario.arc`, ScenarioData's
  column of each zone, keyed by the zone name's hash), the zones and planets placed in those
  layers and their gravities (`StageData/<zone>/<zone>Map.arc`), and each planet's model
  (`ObjectData/<planet>.arc`, or `<planet>Low.arc` where the planet table says it has one). A
  galaxy with no planet of the table (platforms and map parts only, as Flip-Swap Galaxy) takes as
  its ground the placed objects and map parts that have a model and collision of their own, each
  seen from above.

The Switch release keeps the Wii's file formats with their headers and tables little-endian (RARC
as `CRAR`, MSBT and J3D section names reversed, BCSV and TPL headers) and the GX texels and display
lists as on the Wii (big-endian). `module/smg_fmt.h`, `smg_tex.h`, `smg_j3d.h` and `smg_world.h`
read them; `smg_raster.h` draws the planet.

Nothing of the game is in the package, and this source holds no game data.

## Power

The page is drawn when what it shows changes and the counters when a count does. The map is drawn
only while its view moves (Mario walking round a planet), at most 7.5 frames a second; a still view
costs nothing, and on a one-sided planet the planet is drawn once and only the marker is redrawn
over it (about 1 ms). A galaxy's world is built once per mission (its planets' bounds, read from
their models: tens of milliseconds), and the planet's mesh once per planet (the last two kept).
Mario is followed 15 times a second while in a galaxy; everything else is read 4 times a second.

## The trackpad

The page can't touch the game's screen itself, so the host does it: the module publishes the pad's
area and mode as `__pn_tp_rect`, `__pn_tp_mode` and `__pn_tp_speed` (host values, the `__pn_`
prefix), and `dm/peanuts/peanuts.c` takes a finger that lands in the area and moves a second touch
point on the game's screen (`dm_touch_aux`, `dm/host/hle_touch.c`: finger id 15, merged with the
front screen's own fingers; `dm/host/tests/t_touch.c` case 8). Super Mario Galaxy 2 aims the Star
Pointer at a touch in handheld mode, which the fork's profile sets. Any companion can use it; with no
`__pn_tp_rect` published nothing changes.

## Compared with WiiDS

Not here (yet): the scenery and moving parts placed around a planet (WiiDS draws the placed map
parts and objects with their live positions; this map draws the planet table's planets at their
placements), dragging the map to turn it (the map's area is the trackpad), the coins and purple
coins of the current run, and the veil over cutscenes. Galaxies are listed in the order the save
stores them, not grouped by world.

## Building

```sh
$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/aarch64-linux-android26-clang -O2 -fPIC -fvisibility=hidden \
  -DZSTDLIB_VISIBLE= -DZSTDERRORLIB_VISIBLE= -c ../../../dm/third_party/zstd/zstddeclib.c -o zstddec.o
$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/aarch64-linux-android26-clang++ -std=c++17 -O2 -fPIC -shared \
  -fvisibility=hidden -static-libstdc++ -I module -I ../../../dm/peanuts/rt/mods \
  module/0100FD8022DAA000.cpp zstddec.o -o 0100FD8022DAA000.so -lz -s -Wl,--gc-sections
python3 build_package.py 0100FD8022DAA000.so out 1.1.0
```

`.github/workflows/smg2-companion.yml` does both and publishes the package as a release of the fork.

`module/host_test.cpp` runs the module on the desktop against a made-up game state and the player's
own RomFS (a folder of its files, or the dumps themselves through libnximport): it checks the
reader, the fonts, the icons, a galaxy's world (IslandFleetGalaxy, mission 2), the planet under a
made-up Mario, the view following him round a round planet and the meshes' winding, and times the
pages and the map's frames. Its head gives the build line.

## Open

- Not yet run on a device. Check: the star flags against the game's own star list, the planet the
  map picks as Mario moves between planets (the `map: planet` log lines), the trackpad's feel
  (`__pn_tp_speed` 100), and the map's cost while walking (about 20 ms a frame on a desktop core).
