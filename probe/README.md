# NFSHeatProbe 0.2.0

Probe-only DLL for Need for Speed Heat (DirectX 11). It finds the TAA pass for a later DLSS mod.
It only records what the game does. It changes nothing in the game's rendering.

## Build

`build.bat` (MSVC x64 Build Tools). Output: `out\dinput8.dll`, `out\version.dll`, `out\NFSHeatProbe.ini`.
Both DLLs are the same probe under two proxy names.

## Use

1. In the game, set graphics API to DirectX 11 (DX12 off) and anti-aliasing to TAA.
2. Copy `out\dinput8.dll` and `out\NFSHeatProbe.ini` next to `NeedForSpeedHeat.exe`.
3. Start the game. Check that `NFSHeatProbe\NFSHeatProbe.log` appears in the game folder.
   If it doesn't appear, delete `dinput8.dll` and try `version.dll` instead. Never install both.
4. Drive in the open world, at both day and night, with the camera moving. Press **F9**: you hear two beeps
   and about 120 ms of frames are captured to `NFSHeatProbe\capture_N.txt`.
5. Optional: set Resolution Scale below 100% and capture again (this shows how the upscale pass works).
6. Quit the game. Send the `NFSHeatProbe` folder (log, `shaders.txt`, captures). The `shaders\` folder
   is only needed on request.

Uninstall: delete `dinput8.dll` (or `version.dll`), `NFSHeatProbe.ini` and the `NFSHeatProbe` folder.

## Output

- `NFSHeatProbe.log`: proxy name, game device, swap chain, DX12 warning, stats every 10 s.
- `shaders.txt`: every unique shader the game creates, with its hash and its reflection names
  (cbuffers, variables, textures). `*KEYWORD*` marks names containing taa/temporal/jitter/velocity/...
- `capture_N.txt`: every draw, dispatch, copy, clear and command-list event, with bound shaders,
  render targets, SRVs, UAVs, viewport and constant-buffer contents.
