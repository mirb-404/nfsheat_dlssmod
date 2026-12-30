# NFS Heat DLSS mod

Replaces Need for Speed Heat's TAA with NVIDIA DLSS: DLAA at native resolution, or DLSS upscaling
from a lower render resolution to the output (HDR and SDR). Includes an in-game menu (Home).

## Install

Copy into the game folder (next to `NeedForSpeedHeat.exe`):

- `out\dinput8.dll` (the mod; replaces the probe if that is installed)
- `out\NFSHeatDLSS.ini`
- `nvngx_dlss.dll` (DLSS runtime, 310.x)

In game, Anti-Aliasing must stay on TAA: the mod replaces that pass. Use Borderless or Fullscreen.

Uninstall: delete those three files and the `NFSHeatDLSS` folder.

## Use

- **Home** opens the menu: render resolution (100% DLAA, 77/67/58/50/33%, or the game's setting),
  DLSS on/off, upscaling on/off, preset, NVIDIA Reflex (off / on / on + boost), Reflex sleep (auto /
  game thread / render thread / driver), Save to ini. The top shows FPS, frame time (average and
  max over 0.5 s) and Reflex input -> GPU done latency. Up/Down select, Left/Right change, Enter on
  Save, Home or Esc close. Game keys are blocked while it is open. Failsafes: it closes by itself
  when it is not on screen for 1 s (loading) or after 60 s without a key.
- Render resolution from the menu needs the engine's render scale, which the mod looks up through
  fixed pointers in the exe and checks against the real render size. Keep the game's own Resolution
  Scale at 100% when using it. If the menu says the control is not available, use the game setting.
- **F10** toggles DLSS and the game's TAA (high beep = DLSS, low beep = TAA). With DLSS off the
  game also gets its own Resolution Scale back, so F10 compares DLSS against the vanilla game.
- Upscaling replaces the game's final pass with a copy of it (LUT, HUD, colour-blind filter) at
  output resolution. Only the two final-pass variants used at reduced Resolution Scale are copied;
  with any other variant the mod uses DLAA and lets the game upscale.
- While upscaling, texture LOD is biased by log2(render / output) (`MipBias`, `MipBiasOffset`).
- `NFSHeatDLSS\NFSHeatDLSS.log`: what the mod did, status every 10 s, NGX messages.
- Remote control while the game runs: write commands, one per line, into
  `NFSHeatDLSS\command.txt`: `on`, `off`, `toggle`, `snap` (PNG of the next frame's AA output),
  `reset` (clear DLSS history), `status`, `reload` (re-read the ini; jitter and motion-vector
  scales apply at once, preset and flags rebuild the DLSS feature), `menu`, `shot` (PNG of the
  final output), `fps`, `finaldiag`, `scale <0..1>`, and the memory search used to find the render
  scale: `scan <value>`, `next <value>`, `cands`, `poke <i> <value>`, `usecand <i>`, `ptrscan`, `dump`.
  Reflex: `reflexsleep <0-3>` (sleep site, see the ini), `reflextune` (compare the sleep sites again).
  `menutext` writes the menu as text into the log.
- NVIDIA Reflex: the mod hooks Present (inside `dxgi.dll`) and the game's input and message functions
  (PeekMessage, raw input, XInput, DirectInput), finds the call that starts each game-thread frame,
  and runs `NvAPI_D3D_Sleep` plus the simulation / render-submit / present latency markers there, as
  built-in Reflex does. Each status logs the driver's latency report (input -> GPU done) and the
  newest frame's timeline.
- Every status also logs the cost (GPU ms of the mod's passes against the game's own, mod CPU ms per
  frame) and FPS per mode and render size: game TAA (DLSS off), DLAA, DLSS, with average and 1% low.

The first frame with DLSS stalls for a few seconds while NGX loads (once per game start).
Before DLSS, the game's colour and motion vectors are cleaned: NaN/Inf removed, negative colour set
to 0, motion clamped to +-4 NDC (the game writes garbage velocities near the screen edges at speed,
which made DLSS draw white squares). The result goes back with alpha = red, like the game's TAA.

`diag [n]` (command file) saves n frames of statistics plus input, output and motion PNGs.

If anything the mod needs is missing (TAA off, unexpected formats, no jitter found, DLSS error),
it lets the game's TAA run for that frame and logs why.

## Build

`build.bat` (MSVC x64, Windows SDK `fxc`, NVIDIA DLSS SDK in the folder named by `%DLSS_SDK%`).

## Credits

By mirb-404. Sources used are listed under "Credits and references" in the main `README.md`.

## How it works

See the header of `src\dlssmod.cpp` (TAA pass inputs, jitter location).
