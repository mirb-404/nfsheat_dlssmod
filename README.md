# NFS Heat DLSS

**NVIDIA DLSS, DLAA and NVIDIA Reflex for Need for Speed Heat (DirectX 11).** By **mirb-404**.

<p align="center">
  <img src="https://img.shields.io/badge/NVIDIA-DLSS%204.5-76B900?style=for-the-badge&logo=nvidia&logoColor=white" alt="NVIDIA DLSS 4.5" />
  <img src="https://img.shields.io/badge/NVIDIA-DLAA-76B900?style=for-the-badge&logo=nvidia&logoColor=white" alt="NVIDIA DLAA" />
  <img src="https://img.shields.io/badge/NVIDIA-Reflex-76B900?style=for-the-badge&logo=nvidia&logoColor=white" alt="NVIDIA Reflex" />
</p>

<img width="100%" alt="Need for Speed Heat" src="https://github.com/user-attachments/assets/0bf24adb-10c3-4cc8-b6a2-4a9eed740ac2" />

Need for Speed Heat only comes with its own anti-aliasing (TAA), which goes soft and blurry at speed.
This mod swaps it for NVIDIA DLSS. You can run the game at a lower resolution and let DLSS bring it
back up to your screen for more FPS, or keep full resolution and use DLAA for the sharpest picture.
NVIDIA Reflex is built in too, so the car reacts faster to your input when your graphics card is
working hard. The HUD, menus and effects stay exactly as the game draws them, in SDR and HDR.

## Features

- **DLSS and DLAA** in place of the game's TAA, with presets F, J, K, L and M (including the DLSS 4
  and 4.5 transformer models).
- **Render resolution** picked in the mod's menu: 100% (DLAA), 77%, 67% (Quality), 58% (Balanced),
  50% (Performance) or 33% (Ultra Performance). Leave the game's own Resolution Scale at 100%.
- **NVIDIA Reflex** (off / on / on + boost), on by default. In our tests it cut the input delay while
  driving from 43-51 ms to 28-31 ms ([full report](docs/REFLEX_REPORT.md)).
- **An in-game menu** on the **Home** key with live FPS, frame time and input delay, so you can compare
  settings on the spot. **F10** flips between DLSS and the game's TAA.
- **Sharper textures** while upscaling, like games with built-in DLSS.
- **Clean motion:** the mod tidies up the game's motion data before DLSS sees it, so fast driving
  and nitrous stay free of artifacts.
- A log with what the mod does, its GPU cost and FPS per mode.

## The in-game menu

<p align="center">
  <img src="docs/images/menu.png" width="800" alt="The mod menu in game, opened with the Home key" /><br />
  <em>Press <b>Home</b> while driving to open the menu.</em>
</p>

The top lines show what DLSS is doing right now (render size, output size, mode and FPS), your frame
time and the input delay Reflex measures. Below that are the settings: render resolution, DLSS on/off,
upscaling, preset, NVIDIA Reflex, Reflex sleep (leave it on auto), and Save.

| Key | Action |
|---|---|
| Home | Open / close the menu |
| Up / Down | Select a menu item |
| Left / Right | Change the value |
| Enter | Save settings to `NFSHeatDLSS.ini` (on the Save row) |
| Esc | Close the menu |
| F10 | DLSS on / off (off = the game's own TAA at its own resolution) |

While the menu is open your keys only steer the menu, not the car. It closes by itself during loading
screens, or after a minute without a key press.

### DLSS and Upscaling: what each switch does

They are two different switches:

- **DLSS** decides who does the anti-aliasing: DLSS (on) or the game's own TAA (off).
- **Upscaling** decides who brings the render resolution up to your screen resolution: DLSS (on) or
  the game (off, "DLAA only" in the menu).

| DLSS | Upscaling | Render resolution | Result |
|---|---|---|---|
| on | on | below 100% | DLSS Super Resolution: renders smaller, DLSS outputs full resolution. Best for frame rate |
| on | any | 100% | **DLAA**: no upscaling, DLSS only cleans and sharpens the full-resolution image. Best image |
| on | off | below 100% | DLSS anti-aliasing at the lower resolution, then the game's own stretch: softer, rarely useful |
| off | any | any | The game's own TAA (as without the mod) |

**Want no upscaling, just a sharper image than the game's TAA?** Set Render resolution to
**100% DLAA**. Turning Upscaling off at a lower resolution does not do that: the image is still
rendered smaller, only stretched by the game instead of DLSS. DLAA costs more GPU time than the
game's TAA (see Performance notes).

## Requirements

- An NVIDIA RTX GPU and a current driver (Reflex comes with the driver; nothing extra to install).
- **NVIDIA's DLSS runtime, `nvngx_dlss.dll` (310.x or newer), in the game folder.** NFS Heat has no
  DLSS support of its own, so it ships no DLSS DLL. Get it from NVIDIA's official
  [DLSS SDK](https://github.com/NVIDIA/DLSS) (`lib/Windows_x86_64/rel/nvngx_dlss.dll`).
- The `nvngx_dlss.dll` is usually located in the `bin` folder of the extracted zip file in [DLSS SDK](https://github.com/NVIDIA/DLSS)
- Need for Speed Heat on **DirectX 11** (the default; DX12 is not supported).
- In the game's graphics settings, **Anti-Aliasing = TAA**. The mod replaces the TAA pass, so it does
  nothing when TAA is off.
- Borderless or Fullscreen mode.

## Install

1. Download `NFSHeatDLSS-v0.5.0.zip` from the [latest release](../../releases/latest) and unpack it.
2. Copy `dinput8.dll` and `NFSHeatDLSS.ini` into the game folder, next to `NeedForSpeedHeat.exe`
   (for Steam: right-click the game, Manage, Browse local files).
3. Put `nvngx_dlss.dll` (see Requirements) in the same folder. **This step is required**: without it
   DLSS can't run and the game keeps its own TAA.
4. Start the game. In the graphics settings set Anti-Aliasing to TAA and Resolution Scale to 100%.
5. Load into free roam and press **Home**. Pick a render resolution (67% Quality is a good start),
   then select Save and press Enter.

The first time DLSS starts, the game pauses for a few seconds while NVIDIA's runtime loads. That
happens once per game start.

To uninstall, delete `dinput8.dll`, `NFSHeatDLSS.ini`, `nvngx_dlss.dll` and the `NFSHeatDLSS` folder.

> Use the mod in single player / offline. NFS Heat has no anti-cheat that we know of, and the mod only
> changes rendering, but online use is at your own risk.

## NVIDIA Reflex

Without Reflex, the CPU prepares frames ahead of the GPU and they wait in a queue, so what you see
was decided from input read several frames ago. Reflex holds the CPU back just enough that each
frame reaches the GPU as soon as the GPU is free, so the queue stays empty.

What the mod does:

- It turns on Reflex Low Latency mode for the game (and boost, if chosen) and calls the Reflex sleep
  (`NvAPI_D3D_Sleep`) once per frame, with Reflex latency markers (simulation, render submit,
  present) so the driver can pace frames and report latency.
- **Current state in NFS Heat: the sleep runs on the render thread, right after each frame is
  presented.** That is the mod's fallback, and it works.
- The mod also contains the "native" variant that games with built-in Reflex use: the sleep at the
  start of the game's own frame, right before the game reads input. It finds that point by watching
  the game's input and window-message calls. In NFS Heat it has **not found that point yet** (every
  log line says `frame start render thread`), so the native variant is not active there yet. When it
  does find it, the default `ReflexSleep=1` (auto) compares both variants for 16 s of driving and
  keeps the one with lower measured latency.

In the menu:

| Row | Values |
|---|---|
| NVIDIA Reflex | off, on, on + boost (boost keeps the GPU at full clocks: a little lower latency, more power) |
| Reflex sleep | auto, game thread, render thread, driver |

The second line of the menu shows `Frame time` and `Input->GPU`. `Frame time` is exact. `Input->GPU`
is the driver's measured time from the start of a frame to the GPU finishing it; while the sleep runs
on the render thread (the current state in NFS Heat) that start is the render thread's, not the
moment the game read input, so the number reads lower than the real input lag. Use it to compare
settings with each other, not as an absolute value. Frame time is the reliable number for now.

Reflex helps most when the GPU is the bottleneck (high settings, high resolution, DLAA). When the CPU
is the bottleneck there is little queue to remove, and frame rate stays the same. These are results
from a test program built like Frostbite (game thread plus render thread), limited by the GPU to
27 FPS, not from the game: input to GPU done was 182 ms with Reflex off, 77-124 ms with the sleep
after Present, and 46 ms with the native variant (sleep at the start of the game thread's frame).

Every status line in the log has a `Reflex:` entry with the driver state, where the sleep runs and
the latency report.

## Performance notes

DLSS cost depends on the **output** resolution, not the render resolution. Measured on an RTX 3050 Ti
Laptop GPU at 1440p output:

| Preset | DLSS time per frame |
|---|---|
| F (CNN) | ~2.6 ms |
| K (transformer) | ~3.9 ms |

The mod's own passes add about 0.1-0.3 ms of GPU time and 0.2-0.3 ms of CPU time per frame. At 67% or
lower, rendering fewer pixels saves much more than that, so FPS goes up. On slower GPUs preset F is
the faster choice; K is sharper.

Every status line in `NFSHeatDLSS\NFSHeatDLSS.log` shows the measured cost and the FPS of each mode
(game TAA, DLAA, DLSS) with average and 1% low, so you can compare on your own PC.

## Troubleshooting

- **Nothing changes, no menu**: check that `NFSHeatDLSS\NFSHeatDLSS.log` exists. If not, the game did
  not load the mod: rename `dinput8.dll` to `version.dll` and try again.
- **Log says DLSS is not available**: `nvngx_dlss.dll` is missing or too old, or the GPU is not RTX.
- **Menu says "Render resolution control not available yet"**: the mod could not find the game's
  render-scale setting in this game version. Use the game's own Resolution Scale instead; DLSS
  upscaling still works.
- **Image looks soft at 50%**: use 67% (Quality), and turn off motion blur and film grain in the game.
- **Menu shows "NVIDIA Reflex on (unavailable)"**: the driver did not turn Reflex on. Update the
  NVIDIA driver; the log line `Reflex: NVAPI ...` says whether NVAPI loaded.
- **Menu shows "Reflex sleep game thread (not found)"**: the mod has not found the game's frame start
  (so far it never does in NFS Heat). Use auto or render thread.
- **Game crashes at startup after updating**: set `Reflex=0` and `ReflexSleep=0` in
  `NFSHeatDLSS.ini`. That turns off the hooks Reflex needs; DLSS keeps working.

## How it works

Need for Speed Heat uses Frostbite on D3D11, with everything on the immediate context.

1. **Proxy and hooks.** `dinput8.dll` forwards the real system DLL and hooks D3D11 by patching the
   context's static vtable template inside `d3d11.dll` (per-object vtables do not hold). No swap-chain
   vtable hooks: they crash with the Steam overlay. Present is hooked inside `dxgi.dll`'s code instead
   (MinHook), for Reflex.
2. **TAA pass.** Shaders carry no names, so the TAA compute shader is identified by its bytecode
   hash. At its dispatch the mod reads depth, velocity and colour, cleans them (NaN/Inf, garbage
   motion near the screen edges), and runs DLSS.
3. **Jitter.** The camera jitter sits in the view constants, written through a 1 MB dynamic constant
   ring. The mod gives the game a write-watched copy of that ring and reads the jitter from it.
4. **Upscaling.** Frostbite runs post-processing at render resolution and stretches the image in a
   final pass that also adds the HUD. When upscaling, the mod runs DLSS on that image instead and
   redoes the final pass (colour curve, HUD, colour-blind filter) at full resolution.
5. **Render scale.** The mod writes the engine's render-scale value, found through fixed pointers in
   the exe and checked against the real render size each session.
6. **Menu.** Drawn by a compute shader straight into the game's final image.
7. **Reflex.** NVAPI is loaded from the driver. MinHook hooks Present inside `dxgi.dll` and the
   game's input and message functions (PeekMessage, raw input, XInput, DirectInput). The call that
   starts each game-thread frame is looked for by counting call bursts per presented frame; when one
   is found, the Reflex sleep and simulation markers go there, otherwise right after Present.
   Render-submit markers go at the render thread's first D3D call, present markers around Present.
   In NFS Heat no game-thread frame start has been found yet, so the sleep runs after Present.

Details: [`mod/README.md`](mod/README.md) and the header of
[`mod/src/dlssmod.cpp`](mod/src/dlssmod.cpp).

## Build

Windows, MSVC x64 (Visual Studio Build Tools), Windows SDK (`fxc`), and NVIDIA's DLSS SDK:

```bat
set DLSS_SDK=C:\path\to\DLSS        rem the folder with include\nvsdk_ngx.h
mod\build.bat                       rem -> mod\out\dinput8.dll, version.dll, NFSHeatDLSS.ini
```

`probe/` is the developer tool used to find the TAA pass (shader dumps and frame captures). It is
not needed to play.

## License

MIT. See [LICENSE](LICENSE).

## Credits and references

- **mirb-404**: author. Research, in-game testing and development of this mod, built together with
  Claude Code.
- NVIDIA NVAPI ([NVAPI SDK](https://github.com/NVIDIA/nvapi), MIT): Reflex struct layouts and
  interface IDs. NVAPI itself is loaded from the driver.
- [MinHook](https://github.com/TsudaKageyu/minhook) by Tsuda Kageyu (BSD 2-clause), in
  `mod/src/minhook`: inline hooks for Present and the game's input functions.
- NVIDIA DLSS / NGX ([DLSS SDK](https://github.com/NVIDIA/DLSS)). No NVIDIA binaries are included:
  the NGX core comes from the driver, and `nvngx_dlss.dll` from NVIDIA's DLSS SDK.
- GRB-DLSS 1.1 by Umair Bin Mohammad (MIT), the DLSS mod for Ghost Recon Breakpoint: the overall
  approach (proxy DLL that replaces the TAA pass) and the menu font atlas (`mod/src/font.h`).
- DejaVu Sans Mono (Bitstream Vera license): glyphs of the menu font.
