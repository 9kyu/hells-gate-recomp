# Fork changes (9kyu/hells-gate-recomp, branch `local/alderlake-laptop`)

What this branch adds on top of upstream `florinp93/hells-gate-recomp` `main`
(v0.8.8-beta, `e273597`). The branch targets one machine:
- Intel Alder Lake laptop
- 2560x1600 @ 165 Hz (16:10) panel
- Windows build with Clang 23 + Ninja + ThinLTO

Every addition to the game's menus is built from the game's own widgets, sounds and
strings, so it looks like it shipped with the original.

## Build

| Change | Where |
|---|---|
| ThinLTO for Windows Clang builds (`DANTESINFERNO_LTO`) | `CMakeLists.txt` |
| `DANTESINFERNO_MARCH` cache option (e.g. `alderlake`) with `-ffp-contract=off` | `CMakeLists.txt` |
| Vulkan with VSync prefers FIFO over FIFO_RELAXED (VRR paces late frames instead of tearing) | `patches/diligent/diligent-core.patch` |
| The SDK keeps the CPU affinity the process inherits (a P-core-only launch stays on P-cores) | `patches/sdk/rexglue-sdk-v0.10.0.patch` |

Configure used on this machine:
`-DDANTESINFERNO_MARCH=alderlake -DDANTESINFERNO_LTO=ON -DDANTESINFERNO_FIDELITYFX=OFF -DREXGLUE_ENABLE_FIDELITYFX=OFF -DDANTESINFERNO_DEV_CHEATS=OFF`.

## Renderer

- **FSR 1 (EASU + RCAS) in GLSL** for the final upscale when the internal
  resolution is below the screen's: `dante_fsr`, `dante_fsr_sharpness`, FP16 path.
  The headers in `src/renderer/ffx` are MIT and embedded at build time. No AMD DLL
  is needed.
- **`dante_present_fifo`** presents with sync interval 1. **`dante_gpu_timing`** logs
  per-pass GPU timestamps.
- **Letterboxed video** clears the render target first, so the bars are black.
- **16:10 fullscreen UI.** Untextured fullscreen quads (fades, death transition,
  pause dimmer) cover the whole frame. Opaque fullscreen backdrops keep their 16:9
  shape with black margins (`draw_renderer.cpp`).
- **Aspect Auto** follows the active monitor's desktop aspect, read from Win32. The
  exe's static SDL copy never initializes video, so SDL queries made from game code
  return nothing (`src/display_modes.cpp`).

## In-game Options > Video submenu (`src/video_menu.cpp`)

A "Video" row after Video Calibration, made from the game's own list items:

| Entry | Values |
|---|---|
| Internal Resolution | One value in the game's own font (e.g. `1920x1200 (75%)`), stepped with left/right in 5 % steps of the display resolution, from the first step at or above 720 lines up to 200 %. Uses the game's step sounds and stops at the ends. Applies live: below 100 % FSR upscales, above it the image is downsampled. |
| Aspect Ratio | Auto (monitor) / Original (16:9 with black bars) |
| Frame Rate | Multiples of 60 up to the monitor's highest refresh rate at its native size (60/120 on 165 Hz) |
| Shadow Quality | Low / Medium / High (1x / 2x / 4x) |
| Fullscreen | Off / On |
| FPS Counter | Off / On (shared with F1) |

- **Input** uses the game's own back button, sounds and guards (input enabled, UI not
  busy, back allowed).
- **Settings** are saved to `dantes_inferno.toml` through a temp file and rename.
- **Leaving and re-entering** Options keeps the Video row working: the saved list is
  no longer dropped when the screen closes.

## Language (`src/game_language.h`)

All text the port adds to the game's menus follows `user_language`, the language the
game runs in: English, French, Spanish, German, Italian. This covers the Video
submenu and "Quit to Desktop".

## Launcher (WPF, `launcher/`)

- **Screen resolution** is a slider over the monitor's real modes with its aspect. It
  is stored as `display_resolution`. The monitor's own mode stays borderless (no
  `fullscreen_exclusive`). Any other mode switches the monitor with exclusive
  fullscreen.
- **Internal resolution** is a slider in percent of the screen resolution. It writes
  `render_resolution` / `dante_resolution` (WxH), the same keys the in-game slider
  writes.
  - Both sides use the same integer rounding, so the launcher and the game always
    show the same step.
  - The percentage is derived, not stored.
- **Aspect choices** are Auto (monitor aspect) and Original (16:9).
- **Other launcher additions:**
  - Anisotropic filtering setting.
  - `--high-priority`.
  - Presets gated by `ultimate.txt` (Fast = 75 %, Balanced/Quality = 100 %).
  - Settings are reloaded after the game exits, so in-game changes are not
    overwritten.

## Not covered

The Linux Qt launcher (`launcher-linux`) and the Android launcher keep a single
render resolution. The in-game slider still works with them: it measures against
`fullscreen_exclusive` or the monitor's own size.
