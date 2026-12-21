<!-- PEANUTS: Peanuts-only profile, provisional -->
# Sonic Frontiers (`01004AD014BF0000`)

Switch update 1.4.1 (`v458752`) over the base game (`v0`), SDK 13.3.2. SEGA / Sonic Team's game on Hedgehog Engine 2 with CRIWARE (`.acb` / `.awb` sound, `.usm` movies). The registered modules are `main` and `sdk`. The base game alone is not registered.

## Status

Provisional. On an AYN Thor the game builds on the phone, boots and plays at its own 30 fps. Use **Turnip 27.0.0-R2**: it played the open zone for 30 minutes with no crash. Turnip T30 hangs the GPU in the open zone, and Qualcomm's own driver leaves the terrain out (Open). On T30, Cyber Space 1-1 drew with correct lighting (30.4 fps presented, 32.8 ms a frame, the GPU busy 7.7 ms p50 / 8.1 ms p90). The profile offers no frame rate caps; game speed was not measured.

## Tested on

- AYN Thor: Qualcomm QCS8550 (Adreno 740), 14.9 GiB of reported RAM, Android 13.
- Turnip 27.0.0-R2 (Mesa 27.0.0-devel, `git-2648b2059f`): 30 minutes in the open zone (Kronos Island), 54,905 frames, no crash and no GPU hang. 30.4 fps median over five-second windows, lowest window 15.2 fps. PSS peak 3,071 MiB. The build was dev `3476a7839` + #1679 + this profile + a hang trace diagnostic. The smoke route passed on `bcdcf7631` (dev `d5d0f9c63` + #1679 + this profile), at 30.4 fps, p95 35.4 ms.
- Turnip PurpleVK T30 (26.3.0-devel, `git-62ac221a33`, driver `0x6802063`): boot, the title screen and Cyber Space 1-1. In the open zone the GPU hung in four runs of four (Open).
- Qualcomm's own driver: a short run only; the terrain was missing (Open).

## Builds

| Version | Display | `main` build ID |
|---|---|---|
| `v458752` | 1.4.1 | `d7a05d106ff46fc0c09605c54dc8fbbd` |

The base game's `main` is `432d4198d8c563c5e5c2f669410ea643` (not registered); `sdk` is `357efc198e728cb5d55265aff304f03c` in both.

## What it needs

| Setting | Where | Why |
|---|---|---|
| `mem_used 0x6000000` | `game.tsv` | `nninitStartup` sets a heap of the total memory less the used memory less 1 MB (`SetHeapSize 0xc9400000` with the default 64 MB reported), and the rewritten modules take 94 MB (`main` 77.8 MB, `sdk` 14.3 MB on Android): heap and modules were past the pool, and Rsdx's memory system asserted (`hhRsdxMemorySystemMemory.cpp` line 155). 96 MB reported leaves both inside it |
| `unorm_tie_rtne on` | `game.tsv` | The G-buffer shaders write their flags byte as the constant 66.5 / 255 into the albedo target's alpha. The Switch rounds that halfway value to the even code (66), Adreno up (67, bit 0 set), and the final lighting shader (`43dbf27415f793a1`) applies the sky's fill light only when bit 0 is clear: everything out of direct sun drew black. With the row the constant is rounded as the Switch does (`vka_shader.c` `unorm_tie_rtne`; `docs/reference/shaders.md`, "8-bit UNORM outputs of a halfway constant round the other way") |

## Shaders

The RomFS holds 1,418 `.pac` archives under `raw/` (Hedgehog Engine 2's PACx 403, LZ4 chunks), 166 `.acb` and 91 `.usm`; there is no loose BNSH. The shaders are Needle (`HNSHV002`) containers, in `main` and in `raw/NeedleShader.pac`, read by the split's `needle_shaders` (the same reader as the Switch 2 Definitive Edition's NVN2 shaders, here NVN). No game decoder or Mac host is needed.

The split gave 6,587 shaders (4,413 pixel, 1,775 vertex, 399 compute; 4,273 from `raw/NeedleShader.pac`, 2,314 from `main`) and 7,100 variation pairs. The 1,775 vertex shaders are single-stage programs, paired with a cover of 4 pixel shaders.

| Split | Files scanned | Time (Windows PC, from the `.nup`) |
|---|---|---|
| Full (`DM_SPLIT_FILES`) | 1,871 | 45 s |
| Targeted (`DM_SPLIT_TARGETED=1`) | 1 (`raw/NeedleShader.pac`) | 7 s |

Both splits were run with the current `shader_split.py`: their tables (`shader_map.tsv`, `shader_facts.tsv`, `shader_pairs.tsv`, `pso_pairs.tsv`) match each other and this profile's, byte for byte, and `shader_files.tsv` (the one RomFS file with shaders) is the full split's. The phone's Prepare on the Thor reported the same (`targeted split: its tables are the profile's, byte for byte`).

## Power

The rows that keep the phone cool, as in the fork's other profiles (Spyro Reignited Trilogy, Crash Bandicoot 4):

- `fps_limit 30`: the game's own rate. It makes 30 the active cap, so the adaptive GPU floor (`DM_VK_GPU_FLOOR_AUTO`, the host's default on the AYN Thor with Turnip) aims at a 33.3 ms frame instead of 16.7 ms and holds lower clocks when a frame has time to spare (`vka_dev.c` `vka_cap_period_clamp`).
- `screen_mode always`: handheld by default; docked stays a choice in the launcher.
- `option DM_VK_GPU_FLOOR_AUTO` with `recommend any option.DM_VK_GPU_FLOOR_AUTO=on`: on by default for this game (a run of Rayman Legends on the AYN Thor with Turnip showed the option off by default and the GPU floor at the highest clock every frame); the player can turn it off in Game settings > Game options if frames drop.
- `thermal_cap 1`: a limit above 30, if the player picks one, holds 30 while Android reports a severe thermal status.
- `baseline 3`: the newest default gates, which cut CPU work per frame.

None of these is measured on this game yet (Open). Checked off the device, on the fork's dump of 1.4.1 (`main` `d7a05d106ff46fc0c09605c54dc8fbbd`, read in place from the NSPs): the full split (1,871 files) and the targeted split (1 file, 3.7 s) both give this profile's tables byte for byte; all 6,587 shaders translate to 12,163 Vulkan modules, every one valid for `spirv-val --target-env vulkan1.3`; `main` and `sdk` rewrite for Android.

## Open

- The power rows above on the device: temperature, GPU clock and frame times, Adaptive GPU clock on against off, handheld against docked; and `baseline 3` (the runs above were at 0).
- Turnip T30 hangs the GPU in the open zone, four runs of four (frames 13,685 to 29,685). Each time it stops in compute shader `a0bcb141d5c829ec` (groups 512,1,1) and the kernel reports `gpu timeout`, with no page fault. Its inputs look complete and harmless, and three builds of the shader hang the same way. It looks like a T30 driver problem; use Turnip 27.0.0-R2.
- Qualcomm's own driver leaves the open zone's terrain out. Not looked into.
- Game speed against a stopwatch, and frame times at each cap the profile could offer.
- A Cyber Space stage on Turnip 27.0.0-R2.
- The pipeline keys of a fresh-cache run per driver for the prewarm seed.
- The base game alone (`v0`).
