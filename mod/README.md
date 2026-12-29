# NFS Heat DLSS mod (DLAA)

Replaces Need for Speed Heat's TAA with NVIDIA DLSS at the same resolution (DLAA). Render
resolution stays whatever the game's Resolution Scale gives; the game's own upscale still runs after.

## Install

Copy into the game folder (next to `NeedForSpeedHeat.exe`):

- `out\dinput8.dll` (the mod; replaces the probe if that is installed)
- `out\NFSHeatDLSS.ini`
- `nvngx_dlss.dll` (DLSS runtime, 310.x)

In game, Anti-Aliasing must stay on TAA: the mod replaces that pass. Use Borderless or Fullscreen.

Uninstall: delete those three files and the `NFSHeatDLSS` folder.

## Use

- **F10** toggles DLSS and the game's TAA (high beep = DLSS, low beep = TAA).
- `NFSHeatDLSS\NFSHeatDLSS.log`: what the mod did, status every 10 s, NGX messages.
- Remote control while the game runs: write commands, one per line, into
  `NFSHeatDLSS\command.txt`: `on`, `off`, `toggle`, `snap` (PNG of the next frame's AA output),
  `reset` (clear DLSS history), `status`, `reload` (re-read the ini; jitter and motion-vector
  scales apply at once, preset and flags rebuild the DLSS feature).

The first frame with DLSS stalls for a few seconds while NGX loads (once per game start).
Before DLSS, the game's colour and motion vectors are cleaned: NaN/Inf removed, negative colour set
to 0, motion clamped to +-4 NDC (the game writes garbage velocities near the screen edges at speed,
which made DLSS draw white squares). The result goes back with alpha = red, like the game's TAA.

`diag [n]` (command file) saves n frames of statistics plus input, output and motion PNGs.

If anything the mod needs is missing (TAA off, unexpected formats, no jitter found, DLSS error),
it lets the game's TAA run for that frame and logs why.

## Build

`build.bat` (MSVC x64, Windows SDK `fxc`, DLSS SDK at `%DLSS_SDK%`, default `D:\GRB-DLSS-Dev\sdk`).

## How it works

See the header of `src\dlssmod.cpp` and `RECON.md` (TAA pass inputs, jitter location).
