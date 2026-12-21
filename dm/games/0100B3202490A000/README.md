# Windswept (`0100B3202490A000`)

Update 1.0.2 (v131072) on base 1.0.0. SDK **18.3.2**. A **GameMaker Studio 2** game by Weird Beluga Studio. The RomFS holds:

- `game.win`, the runner's data file: `FORM`, bytecode 17, game speed 60, a 1366x768 default window;
- five `audiogroup*.dat` banks;
- three attract movies (`Attract1.mp4` to `Attract3.mp4`);
- `options.ini`, naming the `LLVM-Switch` target;
- SDL's controller tables.

It renders with **OpenGL**, as [Well Dweller](../0100217023F6C000/README.md) does. `main` imports nine EGL functions, including `eglCreateWindowSurface` and `eglSwapBuffers`, and takes every GL function from `eglGetProcAddress`. Its loader names 459 GL functions, OpenGL ES and extension names among them. The modules are `main`, `subsdk1` (`NintendoSDK_movie`) and `sdk`. `subsdk0` is NVIDIA's GL driver (`NintendoSDK_OpenGL`), and nothing loads it.

**Status (current): not run on a device yet.** The tools ran on the game's files on Linux: the survey and the rewrite of the three modules, with no `[RED]` line. The Android GL window it needs is new and unproven on a device ([below](#android-the-gl-window)).

## What it needs

| Setting | Where | Why |
|---|---|---|
| `modules main subsdk1 sdk` | [`game.tsv`](game.tsv) | the GL layer answers `main`'s EGL imports, so `subsdk0` stays unloaded |
| `sys_resource 0x0`; `mem_reserve 0x100000000`, `mem_alias 0x10000000`, `mem_stack 0x10000000`, `app_pool 0xCD500000` | [`game.tsv`](game.tsv) | the survey's guess (`dm/games/profile_guess.py`): the NPDM declares no system resource. The rewritten modules take about 55 MB, under the default 64 MB, so there is no `mem_used` |
| `fps_limit 60` | [`game.tsv`](game.tsv) | GameMaker steps its game once per frame at its game speed (60): the frame limit holds the swaps to it |
| no `thermal_cap` | [`game.tsv`](game.tsv) | at 30 the game would run at half speed |
| `shader_note … no NVN shaders`, the six shader tables empty | [`game.tsv`](game.tsv) | the runner writes GLSL ES 1.00 at run time, and the system's OpenGL ES compiles it as it is. The build expects no NVN shaders (`ShaderLibs.noNvnShaders`), but its shaders step still reads every table, as for Hades: with `shader_pairs.tsv` missing it stopped with `FileNotFoundError … shader_pairs.tsv (dmsh_build.py:883)` (fork build 16, on the AYN Thor) |

## Android: the GL window

On Android, `dm/gfx/vk_android/vka_gl.c` forwards the game's EGL and OpenGL to the system's EGL and OpenGL ES. Until now that layer served only GL drawn into textures that NVN shows (NARUTO X BORUTO's interface), so a game whose whole frame is GL had no window. It now gives the game one, following [A game that draws its whole frame with OpenGL on Android](../../../peanuts-docs/reference/rendering.md#a-game-that-draws-its-whole-frame-with-opengl-on-android):

- **The window surface.** The surface is made on the launcher's window at the game's layer size, and the compositor scales it to the panel.
- **The swap.** It is held to the frame limit, and the panel is asked for 60 Hz.
- **Window changes.** A new launcher window (going to Home and back) gets a new surface. While there is no window, frames are dropped.

The cost is in the game's own size: 1920x1080 docked (the launcher's default) and 1280x720 handheld. The GPU draws only that many pixels, of a 2D scene, and the system's OpenGL ES driver sets its own clocks. The launcher's GPU options (Turnip, the adaptive GPU clock floor, upscalers, frame generation) apply to NVN and Vulkan games, not to this one.

## Found on this game

- [A game that draws its whole frame with OpenGL on Android](../../../peanuts-docs/reference/rendering.md#a-game-that-draws-its-whole-frame-with-opengl-on-android): its EGL window surface and swap had no Android implementation.

## Open

- **`baseline 3`** (the newest default gates, taken with the fork's merge of 0.2.2.1): the runs above were at baseline 0; the gates are the Vulkan replay's texture cache and uniform buffers, which this GL game uses little. Not yet run on a device at 3.
- **A run on the phone:** the boot, the window surface and its size, the first room, the attract movies (nn::movie into GL textures), sound, saves, and the frame rate and temperature.
- **Client-memory vertex arrays:** if the runner draws from client memory with a vertex array object bound, which desktop GL allows and OpenGL ES 3 does not, those draws fail on the system's driver. On the Mac, Well Dweller's runner draws from client memory ([Draws from client memory](../../../peanuts-docs/reference/rendering.md#draws-from-client-memory)).
- **The base game 1.0.0:** not listed. Only the update's build is in the profile.
