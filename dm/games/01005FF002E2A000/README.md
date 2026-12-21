# Rayman Legends Definitive Edition (`01005FF002E2A000`)

Update 1.2 (`v131072`) over the base game 1.0 (`v0`), SDK 1.3.1, the same launch-era SDK as [LEGO CITY UNDERCOVER](../010085500130A000/README.md). Ubisoft Montpellier's UbiArt Framework on NVN. Modules `main`, `subsdk0` (NintendoSDK_NVN), `subsdk1` (nn::sf), `subsdk2` (NintendoSDK_libcurl), `subsdk3` (NintendoSDK_movie) and `sdk`.

## Status

Provisional: not booted on a device yet. The profile is written from the survey and the shader split of the fork's dump, read in place from its NSPs. The memory keys are the survey's guess.

## Tested on

Nothing yet: no device run.

## Builds

| Version | Display | `main` build ID |
|---|---|---|
| `v0` | 1.0 | `c45906eca35a95e6a260b2f369cf07a3` |
| `v131072` | 1.2 | `f466da1d713533c2e75f8d19d31909b6` |

The update changes `main` only. `subsdk0` `307c150782376a71627df9307a618005`, `subsdk1` `46359884e57ca335974c8c2c3bec549f`, `subsdk2` `cf972e31fa2c3da2d7a1503de468a77f`, `subsdk3` `bd63d95c06faca509fdc2d149a50df2c` and `sdk` `69eb4c1f08de11d8f4e9bbfb596b8472` are the same in both.

## What it needs

| Setting | Where | Why |
|---|---|---|
| `mem_reserve 0x100000000`, `mem_alias 0x10000000`, `mem_stack 0x10000000`, `app_pool 0xCD500000`, `address_space 39`, `sys_resource 0x0` | `game.tsv` | The survey's guess (`dm/games/profile_guess.py`): `main` sets a heap of at most the pool less 64 MB, and the NPDM declares a 39-bit address space and no system resource. Not measured. The modules take about 53 MB before the rewrite and 56.5 MB after it (the rewritten images), under the default 64 MB of used memory, so there is no `mem_used` row (Sonic Frontiers needed one at 94 MB) |
| `modules main subsdk0 subsdk1 subsdk2 subsdk3 sdk` | `game.tsv` | Every module `main` imports from. `main` imports `curl_easy_cleanup` from libcurl (`subsdk2`), which the host does not supply, so libcurl stays loaded. LEGO CITY UNDERCOVER leaves libcurl out only because its `main` takes nothing from it |

## Files and shaders

- The RomFS holds 17 files (2.9 GB): three UbiArt IPK archives (`bundle_nn.ipk` 2.5 GB, `persistentloading_nn.ipk`, `fulllogic_nn.ipk`), nine `.mp4` movies and a few index files. An IPK (big-endian, version 7) is an index of entries, each stored or one zlib stream.
- The shaders are GLSLC outputs inside the compiled effects (`.fxb`) of `bundle_nn.ipk`: `enginedata/shaders/compiled/nx/{afterfx,font,movie,renderpct}.fx.fxb`, 5,893 outputs, and a second build of the same four under `shaders_dev/` with 5,893 more (other keys: other control sections). The split reads only these eight entries (`dm/gfx/tools/ssr_ipk.py`, 14 MB in the archive). `main` holds none, and the game has no GLSLC module, so it compiles nothing at run time.
- The split: 11,786 shaders (10,552 pixel, 1,234 vertex, no compute), 2,468 variation pairs. The 1,234 vertex shaders are single-stage programs, paired with a cover of 2 pixel shaders. `shader_files.tsv` names `bundle_nn.ipk` only.
- Checked off the device, on the fork's dump: two full splits of 1.2 and the targeted split (1 file of 17, under 5 s) give these tables byte for byte, and a full split of the base game 1.0 gives the same tables too, so a dump without the update packs from this profile. All 11,786 shaders translate to 12,076 Vulkan modules (22.6 MB library), every one valid for `spirv-val --target-env vulkan1.3`. All six modules rewrite for Android.

## Power

- `fps_limit 60`: the Switch's rate. It holds the swaps at 60 on a 120 Hz panel and makes 60 the active cap for the adaptive GPU floor (`DM_VK_GPU_FLOOR_AUTO`, the host's default on the AYN Thor with Turnip). A 2D frame leaves the GPU most of its 16.7 ms, so the floor stays low.
- `screen_mode always`: handheld by default; docked stays a choice.
- `option DM_VK_GPU_FLOOR_AUTO` with `recommend any option.DM_VK_GPU_FLOOR_AUTO=on`: on by default for this game (a run of Rayman Legends on the AYN Thor with Turnip showed the option off by default and the GPU floor at the highest clock every frame); the player can turn it off in Game settings > Game options if frames drop.
- `baseline 3`: the newest default gates (less CPU work per frame).
- No lower limit and no `thermal_cap`: whether UbiArt steps its game by frame or by the time that passed is not checked, and a game that counts frames runs slow at 30.

## Open

- The first boot on a device (1.2), the log's `PN_BUILD_ID`, and a run on Turnip and on the system driver: SDK 1.3.1's NVN, services and movie player (as LEGO CITY UNDERCOVER, which plays on the AYN Thor).
- The memory keys: the survey's guess, not checked on this game.
- Frame times at 60 fps, temperature, and whether the game steps by time (then a 30 fps choice and `thermal_cap` could be offered).
- The movies (`.mp4`, `subsdk3`) and sound.
- A smoke route (`smoke.tsv`) from the first run.
