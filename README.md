# Vulkan Iridescent Feather Rendering

Computer Graphics term project exploring the minimum spectral sample count that stays within 5% Relative RMSE of a dense numerical reference. Development repository.

## Current state

- Spectral thin-film BRDF: single keratin film (Airy reflectance) on a melanin-like absorbing base, GGX specular lobe, small flat diffuse term. Alternative model: keratin/melanin multilayer (7 layers, recursive Airy = transfer-matrix reflection), selected with `--model multilayer`.
- Procedural feather in the plane y = 0: tapered outline, curved rachis, curved jittered barbs, barbules, per-barb film thickness (seeded hash), analytic shading normal, 2x2 supersampling; two point lights, pinhole camera; no mesh or texture files.
- Dense CPU reference (`feather-reference`): 401 wavelengths 380-780 nm at 1 nm, double precision, linear sRGB PFM before tone mapping.
- Vulkan 1.3 fullscreen fragment shader with the same model in float32 for 4/6/8/16/32/50 (and 401) spectral samples; interactive window and offscreen benchmark with GPU timestamp queries and PFM readback.
- Khronos validation and synchronization validation enabled by default.
- Interactive web viewer (WebGL2 port of the same shader and spectral samples): **https://mularstyle.github.io/vulkan-iridescent-feather/**

Results are numerical convergence within this model only; nothing is validated against real feathers.

## Requirements

- Windows x64 with a Vulkan 1.3-capable GPU/driver supporting dynamic rendering and synchronization2. The build scripts are Windows-only (PowerShell + MSVC); other platforms are untested.
- Visual Studio Build Tools 2022 with Desktop C++ tools, Windows SDK, CMake and Ninja.
- Vulkan SDK 1.3 or newer, including the Khronos validation layer.
- Git and an internet connection for the first dependency download.
- Optional: Python 3.12 for offline FLIP; RenderDoc for graphics debugging.

## Tested on

| Item | Value |
| --- | --- |
| GPU | NVIDIA GeForce RTX 3050 Laptop GPU |
| Driver | 610.47 (reports Vulkan API 1.4.341; the project requires 1.3) |
| OS | Windows 11 Home 64-bit |
| Toolchain | MSVC (Visual Studio Build Tools 2022), CMake + Ninja, LunarG Vulkan SDK 1.4.363.0 |
| Python tools | Python 3.12.3, `flip-evaluator==1.7` (see `requirements-tools.txt`) |

All reported timings are offscreen 1920x1080, Release build, validation disabled, median of 200 frames after 20 warm-up frames. Each run writes GPU name, driver and settings into `gpu_timings.json`. Only one GPU was tested.

## Build and run

From PowerShell in the repository root:

```powershell
& .\scripts\Build.ps1 -Configuration Debug -Test
& .\scripts\Run.ps1
```

The first command configures, builds and runs CPU and desktop GPU tests. The viewer closes with Escape or the window close button. Tests open temporary windows and close them automatically; a desktop session and Vulkan GPU are required.

Release:

```powershell
& .\scripts\Build.ps1 -Configuration Release -Test
& .\scripts\Run.ps1 -Configuration Release -Frames 90 -ExerciseWindow -GpuName 'NVIDIA GeForce RTX 3050 Laptop GPU'
```

Validation remains enabled in Release unless `-NoValidation` is explicitly supplied. The interactive window uses FIFO presentation (VSync); use the offscreen `--benchmark` mode for timing.

For direct commands, initialize the current shell first:

```powershell
& .\scripts\Enter-DevEnvironment.ps1
cmake --preset debug
cmake --build --preset debug
ctest --preset debug
.\build\debug\feather-viewer.exe --frames 90 --exercise-window --validation
```

Viewer flags: `--frames 1..1000000`, `--width 64..8192`, `--height 64..8192`, `--gpu-name NAME` (exact device name), `--samples 4|6|8|16|32|50|401`, `--model airy|multilayer`, `--grid uniform|cmf|gauss|optimized` (wavelength set for N = 4..50: uniform midpoint, CMF importance, Gauss-Legendre, or uniform nodes with per-channel weights fitted to the model; optimized disables the M key), `--species default|rockdove|starling|bronzewing` (barbule structure preset; it fixes the model, so `--model` and the M key apply only to `default`), `--validation`, `--no-validation`, `--exercise-window`, `--turntable` (camera orbits by itself, one turn per `--frames`, default 720), `--record FILE.rgb` (offscreen turntable written as raw 8-bit sRGB frames; encode with `ffmpeg -f rawvideo -pix_fmt rgb24 -s 1280x720 -framerate 60 -i FILE.rgb out.mp4`), `--benchmark DIR`, `--warmup N`, `--help`. Without `--frames`, the viewer runs interactively: keys 1-5 select 8/16/32/50/401 spectral samples, M switches between the single-film and multilayer models, left-drag orbits the camera around the feather, the mouse wheel zooms, R resets the camera, Space orbits the rim light, the title shows the GPU time of the spectral pass. The window diagnostic needs at least 60 frames when a frame limit is specified. Discrete GPUs are preferred, with a suitable integrated fallback.

For CPU-only verification on a machine without a desktop Vulkan session, configure `cmake --preset debug -DFEATHER_GPU_TESTS=OFF` and run the normal build/test commands. Re-enable with `-DFEATHER_GPU_TESTS=ON` before GPU validation.

## Reference and benchmark

```powershell
# Dense CPU reference (401 samples) and optional CPU N-sample images, linear PFM + JSON manifest
.\build\release\feather-reference.exe --out results\reference\dense.pfm
.\build\release\feather-reference.exe --samples 16 --out results\cpu\n16.pfm
# Same with the multilayer reflectance model instead of the single Airy film
.\build\release\feather-reference.exe --model multilayer --out results\multilayer\reference\dense.pfm
# Offscreen GPU benchmark, 1920x1080 by default: timestamps per configuration + PFM readback
.\build\release\feather-viewer.exe --benchmark results\gpu --no-validation --warmup 20 --frames 200
# Global relative RMSE (linear RGB) between two PFMs
.\build\release\feather-compare.exe results\gpu\gpu_n16.pfm results\reference\dense.pfm
```

The benchmark renders offscreen (no swapchain, so VSync is not involved) and writes `gpu_timings.json` with GPU, driver, build type, resolution, warm-up and measured frame counts, plus the driver's fragment-shader statistics (register count, local memory) when `VK_KHR_pipeline_executable_properties` is available. Use `--no-validation` for timing and a separate validated run for correctness. The `gpu_cpu_parity` test checks that the shader matches the CPU path at equal sample counts (relative RMSE <= 1e-4). `results/` is git-ignored.

## Web viewer

Live: https://mularstyle.github.io/vulkan-iridescent-feather/ (WebGL2 with `EXT_color_buffer_float`; desktop Chrome, Edge or Firefox). Source in `web/`, published to the `gh-pages` branch.

- The feather is a GLSL ES 3.00 port of `shaders/feather.frag`; the scene header and spectral samples come from `feather-reference --export-basis`, so both renderers use identical numbers. Parity at N = 50, 1920x1080: relative RMSE 0.0045-0.0053 % against the Vulkan `gpu_n50.pfm` for all five materials. The low-poly clearing around it is decoration only.
- HUD: peak wavelength of the reflectance under the cursor, the Vulkan evaluation's relative RMSE for the chosen N and grid, and a live relative RMSE of the current view (N vs dense 401, linear RGB, ¼ resolution) computed in the browser. Click the feather for its reflectance spectrum with the sample positions.
- Keys: drag orbit, wheel zoom, 1-5 species, ↑/↓ samples N, G grid, Space light orbit, T turntable, R reset, H hide HUD.

Rebuild the data and check parity locally (serve the repository root, because `verify.html` reads the Vulkan PFMs from `results/`):

```powershell
.\.venv\Scripts\python.exe scripts\web_data.py      # web/data/basis.js + official.js
.\.venv\Scripts\python.exe -m http.server 8765      # then open http://localhost:8765/web/verify.html
git subtree push --prefix web origin gh-pages       # publish after committing web/
```

## Generate synthetic inputs

```powershell
.\build\debug\feather-data.exe --output generated\seed-123 --seed 123 --resolution 64
```

Outputs are `manifest.json` (algorithm, seed, dimensions, format and three original presets) and `procedural-noise.f32` (row-major IEEE-754 float32, little-endian, values in [0,1)). The generator refuses to overwrite an existing dataset; choose a new output directory. Equal seed/resolution produce equal bytes. Seeds must be nonzero uint32 values; resolution is 1..4096. `generated/` is git-ignored.

## Evaluation direction

Compare GPU renders with N = 4/6/8/16/32/50 spectral samples against the project-owned dense CPU reference (401 samples, double precision). The primary metric is global relative RMSE in linear RGB before tone mapping; the target is <= 5 %. Offline LDR-FLIP scores and error maps supplement it, using identical tone mapping and exposure for both images.

Ablations: sample count N; reflectance model (`--model airy|multilayer`); wavelength grid (`--grid uniform|cmf|gauss|optimized`); species preset (`-Species rockdove|starling|bronzewing`). Species structures (single keratin film for rock dove and starling, melanin multilayer for bronzewing) are read from the FeatherLab supplemental material (Yu et al. 2024) and its cited measurements; indices from Stavenga 2015 at 550 nm. They are literature-based inputs, not a validation against real feathers. GPU time per configuration comes from timestamp queries. The benchmark also records driver shader statistics (registers, local memory), which were used for the multilayer optimisation (about 3x faster).

```powershell
python -m venv .venv
.\.venv\Scripts\python.exe -m pip install -r requirements-tools.txt
# Release build -> dense reference -> validated GPU run -> timing run -> metrics, FLIP, heatmaps, plots
& .\scripts\Evaluate.ps1
# Same pipeline for the multilayer model, into its own folder
& .\scripts\Evaluate.ps1 -Model multilayer -Output results\multilayer
# Other wavelength grids (cmf, gauss, optimized), then compare runs at equal N
& .\scripts\Evaluate.ps1 -Grid optimized -Output results\optimized
.\.venv\Scripts\python.exe scripts\compare_grids.py uniform=results\eval\metrics.csv optimized=results\optimized\eval\metrics.csv --out results\grids
# Colour and reflectance peak vs viewing angle for the default and species materials (CPU model, no GPU)
.\.venv\Scripts\python.exe scripts\angle_sweep.py results\angle_sweep
# One-frame RenderDoc capture + replay summary into results\renderdoc (RenderDoc 1.46, run from the repository root)
& "C:\Program Files\RenderDoc\qrenderdoc.exe" --python scripts\renderdoc_capture.py
```

`scripts/eval.py` writes `results/eval/results.md` (table), `metrics.csv`, `summary.json` (all settings and versions), tone-mapped images, error heatmaps, FLIP error maps, a close-up crop and three plots (RMSE vs samples, time vs samples, RMSE vs time).

## Research and provenance

Research anchor: [Appearance Modeling of Iridescent Feathers with Diverse Nanostructures](https://blaire9989.github.io/assets/2_FeatherLab/project.html), ACM TOG / SIGGRAPH Asia 2024. [FeatherLab](https://github.com/blaire9989/FeatherLab) is cited as related work. This repository uses no FeatherLab source code, binaries, original figures or photographs.

Dependencies are pinned by commit and archive SHA-256; see [THIRD_PARTY.md](THIRD_PARTY.md). Project-generated code/data/renders remain separate from external research material.

## Ethics, license and AI use

- **Assets and data:** the feather is fully procedural (analytic geometry and a seeded hash). No photographs, scans, meshes, textures or assets from games or films are used. No people or personal data are involved.
- **Research material:** the FeatherLab paper is cited as the research anchor and related work. No FeatherLab code, data, figures or parameter files are copied. Material constants (keratin n = 1.56, melanin n = 1.80 + 0.20i, layer thicknesses) are simplified, round values chosen for this project; they are not fitted to measurements.
- **Claims:** results show numerical convergence against a dense reference of the same model only. The renders are not validated against real feathers or measured reflectance.
- **Third-party code:** GLFW (zlib/libpng), vk-bootstrap (MIT), FLIP via `flip-evaluator` (BSD 3-Clause), and in the web viewer three.js (MIT) plus the Press Start 2P and VT323 fonts (OFL); versions and hashes are in [THIRD_PARTY.md](THIRD_PARTY.md). The CIE 1931 colour matching functions use the published Wyman-Sloan-Shirley (JCGT 2013) analytic fit, implemented from the paper.
- **AI use:** AI coding assistants (ChatGPT/Codex in week 1, Claude Code in the final sprint) wrote large parts of the code and documentation under the author's direction. The author set the scope, reviewed the code and checked every result. Every numerical claim is backed by tests (`ctest`) or by the evaluation scripts in this repository. A detailed AI-use log is part of the technical report.
- **License:** no public distribution license has been chosen yet; all rights reserved until one is added.

## Source layout

```text
src/app/       CLI and application entry
src/renderer/  Vulkan/window lifetime and presentation
src/core/      deterministic noise and numerical integration
tools/         synthetic dataset generator
tests/         CPU, file-output and GPU lifecycle checks
cmake/         pinned dependencies
scripts/       Windows build/run environment, evaluation and figure scripts
web/           WebGL2 viewer (three.js r160 vendored), published to gh-pages
```

Local machine notes, AI planning files, environments and generated output stay git-ignored. The project makes numerical-convergence claims only after experiments exist; physical agreement with real feathers is outside the term-project scope.
