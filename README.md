
# NFS Heat DLSS

NVIDIA DLSS Super Resolution and DLAA for **Need for Speed Heat** (DirectX 11).

By **mirb-404**.

The game only ships its own temporal AA (TAA). This mod replaces that TAA pass with DLSS. It feeds
DLSS the game's own colour, depth, motion vectors and camera jitter, and either writes the result back
where the TAA output went (DLAA) or upscales the low-resolution image to your screen resolution
(DLSS). Post-processing, HUD and menus stay the game's own.

<img width="597" height="335" alt="images" src="https://github.com/user-attachments/assets/0bf24adb-10c3-4cc8-b6a2-4a9eed740ac2" />

## Features

- DLSS Super Resolution and DLAA in place of the game's TAA, in HDR and SDR.
- DLSS presets F, J, K, L and M (CNN, DLSS 4 and DLSS 4.5 transformer models).
- Render resolution chosen in the mod menu: 100% (DLAA), 77%, 67% (Quality), 58% (Balanced),
  50% (Performance), 33% (Ultra Performance). Leave the game's own Resolution Scale at 100%.
- NVIDIA Reflex Low Latency (off / on / on + boost), on by default, integrated the way games with
  built-in Reflex do it: the Reflex sleep runs at the start of the game's own frame, before it reads
  input, with the full set of latency markers. The CPU no longer runs frames ahead of the GPU, which
  cuts input lag a lot when the GPU is the bottleneck. The log shows the driver's measured latency.
- In-game menu (**Home**) for render resolution, DLSS on/off, upscaling on/off, preset, Reflex and
  where Reflex sleeps, with live FPS, frame time (average and worst over the last half second) and
  Reflex's measured input-to-GPU latency, so settings can be compared on the spot. **F10** switches between DLSS and the game's TAA for comparison.
- Sharper textures while upscaling (texture detail follows the output resolution, as in games with
  built-in DLSS).
- Cleans the game's motion data before DLSS sees it, so fast driving and nitrous stay artifact free.
- A log with what the mod does, its GPU cost and FPS per mode.

## Requirements

- An NVIDIA RTX GPU and a current driver.
- **NVIDIA's DLSS runtime, `nvngx_dlss.dll` (310.x or newer), in the game folder.** NFS Heat has no
  DLSS support of its own, so it ships no DLSS DLL. Get it from NVIDIA's official
  [DLSS SDK](https://github.com/NVIDIA/DLSS) (`lib/Windows_x86_64/rel/nvngx_dlss.dll`).
- The `nvngx_dlss.dll` is usually located in the `bin` folder of the extracted zip file in [DLSS SDK](https://github.com/NVIDIA/DLSS)
- Need for Speed Heat on **DirectX 11** (the default; DX12 is not supported).
- In the game's graphics settings, **Anti-Aliasing = TAA**. The mod replaces the TAA pass, so it does
  nothing when TAA is off.
- Borderless or Fullscreen mode.

## Install

1. Download `NFSHeatDLSS-v0.4.4.zip` from the [latest release](../../releases/latest) and unpack it.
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

## Controls

| Key | Action |
|---|---|
| Home | Open / close the menu |
| Up / Down | Select a menu item |
| Left / Right | Change the value |
| Enter | Save settings to `NFSHeatDLSS.ini` (on the Save row) |
| Esc | Close the menu |
| F10 | DLSS on / off (off = the game's own TAA at its own resolution) |

Game keys are blocked while the menu is open. The menu closes by itself during loading screens and
after 60 seconds without a key.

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
