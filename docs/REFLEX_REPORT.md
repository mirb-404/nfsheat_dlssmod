# NVIDIA Reflex in the Need for Speed Heat DLSS mod: test report

Tests on 2026-12-30, mod NFSHeatDLSS 0.5.0. All numbers come from the mod's own log
(`NFSHeatDLSS\NFSHeatDLSS.log`, one status line every 10 s) during normal play.

## Summary

- Reflex works in Need for Speed Heat. While driving at Ultra Quality 77%, where the GPU limits the
  frame rate, it lowers input to GPU done latency from **42.6-51.2 ms to 28.4-31.0 ms**: about 15 ms
  or 34% less.
- In a heavier scene (GPU 24.5 ms per frame) it went from 61.7 ms (off) to 33.8 ms (on + boost):
  about 28 ms or 45% less.
- In menus and the garage the GPU has little work (under 5 ms per frame) and Reflex has nothing to
  remove.
- No GPU hang in any session, including fast switches of upscaling and render scale.

## Test setup

| Item | Value |
|---|---|
| GPU | NVIDIA GeForce RTX 3050 Ti Laptop GPU, 4 GB (Optimus laptop) |
| Output | 2560x1440 |
| Game | Need for Speed Heat, DirectX 11, free roam driving |
| DLSS | Preset K (11), output 2560x1440 |
| Mod | NFSHeatDLSS 0.5.0: full Reflex (low latency mode, sleep, latency markers, latency report) |

**What "Input to GPU" means.** The driver's own latency report (`NvAPI_D3D_GetLatency`, last 64
frames): from the simulation start of a frame to the end of its GPU work. It does not include the
display or the mouse. The mod sends the latency markers with Reflex off as well, so off and on are
measured the same way.

**Method.** About 30 s or more per Reflex setting at a fixed render scale, driving. Each table row
is the range of the 10 s status lines for that setting. The first line after a switch, and single
spikes from loading or menu transitions, are left out. Heat's status lines carry no FPS; GPU time
per frame shows the load (above 16.7 ms = under 60 FPS).

## Results

| Mode | Reflex | GPU per frame | Input to GPU | Reflex sleep per frame |
|---|---|---|---|---|
| Ultra Quality 77% | off | 18.0-21.5 ms | **42.6-51.2 ms** | none |
| Ultra Quality 77% | on | 18.6-20.0 ms | **28.4-31.0 ms** | 4.4-6.9 ms |
| Ultra Quality 77% (heavy scene) | off | 24.5 ms | 61.7 ms | none |
| Ultra Quality 77% (heavy scene) | on + boost | 24.5 ms | 33.8 ms | 9.8 ms |
| Ultra Quality 77% | on + boost | 17.6-20.6 ms | 27.3-31.1 ms | 3.8-6.2 ms |
| Quality 67% | on | 16.6-18.6 ms | 28.6-29.3 ms | 2.2-7.3 ms |
| Lighter driving scenes | on / on + boost | 9-11 ms | 16.7-24.4 ms | 0.1-3.4 ms |
| Upscaling off (DLAA-like) | on + boost | 30.4 ms | 64.9 ms | 13.3 ms |
| DLAA 100% (about 4 s) | on | 31.4 ms | 48.1 ms | 8.1 ms |
| Menus, garage | on | 4.4-4.8 ms | 8.1-11.9 ms | 0-2.9 ms |

Earlier session the same day (13:14, 28 status lines, mostly Reflex on): every line had a complete
latency report (64 frames), median 22.1 ms, range 1.2-55.1 ms.

### Reading the results

- **Heat is GPU-bound while driving** at these settings (17-21 ms of GPU work per frame). Without
  Reflex the CPU runs ahead and frames wait in the queue; with Reflex the driver holds the CPU 4-10
  ms per frame so input is read later, close to when the GPU is ready. The latency drops by about
  the length of that queue.
- **Boost** gave about the same latency as on (27-31 ms against 28-31 ms at Ultra Quality).
- **Sleep site.** The mod sleeps after Present on the render thread. It did not find a steady
  game-thread input read in Heat, so the stronger game-thread sleep is not used. The gains above are
  from the after-Present sleep alone.
- **Lower GPU time gives lower latency.** Light scenes (9-11 ms of GPU work) give 17-24 ms; DLAA and
  upscaling off (30 ms) give 48-65 ms even with Reflex on, because one frame alone takes that long.

## Comparison: Borderlands 3

Same laptop, BL3DLSS 0.4.0 (full report in that repo, `docs/REFLEX_REPORT.md`). BL3 holds a 60 FPS
cap with GPU time to spare in most modes, so Reflex helps only at DLAA there:

| Game, mode | Reflex off | Reflex on | Gain |
|---|---|---|---|
| Borderlands 3, DLAA 100% | 37.9-39.1 ms | 25.1-27.6 ms | about 12 ms (31%) |
| Borderlands 3, Quality 67% (at the 60 FPS cap) | 25.1-27.2 ms | 24.4-27.3 ms | none |
| Need for Speed Heat, Ultra Quality 77% | 42.6-51.2 ms | 28.4-31.0 ms | about 15 ms (34%) |

## Stability

- No GPU hang in Heat. In one session upscaling was switched 11 times in 42 s (some switches 0.5 s
  apart) and render scale stepped 58 -> 67 -> 77% within 1 s.
- Borderlands 3 hung the GPU on such fast switches. The cause there was Unreal Engine 4 presenting
  from another thread after loading, which broke the mod's Reflex frame ids (see the BL3 report).
- **Latent bug in Heat 0.5.0.** The same code stores the presenting thread once (`g_ctxTid`) and does
  not clear its "frame valid" flag after Present. Frostbite presents from one thread, so it never
  triggered in Heat (every latency report was complete). The fix (present thread checked every
  frame, marker guard, watchdog that falls back to basic Reflex) is in the dlss-creator skill
  template and should be ported to Heat in the next release.

## NVIDIA Reflex and this mod

The mod uses the driver's real Reflex functions through NVAPI, the same ones the Reflex SDK uses:
`NvAPI_D3D_SetSleepMode` (low latency, boost, markers optimization), `NvAPI_D3D_Sleep`,
`NvAPI_D3D_SetLatencyMarker` and `NvAPI_D3D_GetLatency`. The difference from a game with built-in
Reflex is where the markers come from: the mod finds them from outside (input reads, D3D calls,
Present) instead of the game's own engine code. It is not certified by NVIDIA.

## Recommendations

- Reflex **on** while driving at Ultra Quality or higher: about 15 ms less latency.
- Boost brings no extra benefit on this laptop.

## Not covered

- No end-to-end (input to photon) measurement: the numbers are the driver's input-to-GPU-done time.
- No FPS or 1% lows in Heat's log.
- Reflex off was measured at Ultra Quality only; Quality, Balanced and DLAA have no off run.
- One GPU (laptop RTX 3050 Ti) and one driver.
