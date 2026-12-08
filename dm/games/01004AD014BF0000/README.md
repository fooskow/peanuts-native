<!-- PEANUTS: Peanuts-only profile, provisional -->
# Sonic Frontiers (`01004AD014BF0000`)

Switch update 1.4.1 (`v458752`) over the base game (`v0`), SDK 13.3.2. SEGA / Sonic Team's game on Hedgehog Engine 2 with CRIWARE (`.acb` / `.awb` sound, `.usm` movies). The registered modules are `main` and `sdk`. The base game alone is not registered.

## Status

Provisional. On an AYN Thor with Turnip, the game builds on the phone, boots and plays: Cyber Space 1-1 with correct lighting, at the game's own 30 fps (30.4 fps presented, 32.8 ms a frame, the GPU busy 7.7 ms p50 / 8.1 ms p90). The profile offers no frame rate caps: game speed and other caps were not measured, nor was the memory peak.

## Tested on

- AYN Thor: Qualcomm QCS8550 (Adreno 740), 14.9 GiB of reported RAM, Android 13.
- Turnip: PurpleVK T30 (26.3.0-devel, `git-62ac221a33`, driver `0x6802063`). Boot, the title screen, Cyber Space 1-1.
- Qualcomm's own driver: not tested.

## Builds

| Version | Display | `main` build ID |
|---|---|---|
| `v458752` | 1.4.1 | `d7a05d106ff46fc0c09605c54dc8fbbd` |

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

## Open

- Game speed and frame times at each cap the profile could offer, and the memory peak.
- The pipeline keys of a fresh-cache run per driver for the prewarm seed.
- Qualcomm's own driver.
- The base game alone (`v0`).
