# Vulkan Iridescent Feather Rendering

Computer Graphics term project exploring the minimum spectral sample count that stays within 5% Relative RMSE of a dense numerical reference. Development repository.

## Current state

- Spectral thin-film BRDF: single keratin film (Airy reflectance) on a melanin-like absorbing base, GGX specular lobe, small flat diffuse term. Alternative model: keratin/melanin multilayer (7 layers, recursive Airy = transfer-matrix reflection), selected with `--model multilayer`.
- Procedural feather in the plane y = 0: tapered outline, curved rachis, curved jittered barbs, barbules, per-barb film thickness (seeded hash), analytic shading normal, 2x2 supersampling; two point lights, pinhole camera; no mesh or texture files.
- Dense CPU reference (`feather-reference`): 401 wavelengths 380-780 nm at 1 nm, double precision, linear sRGB PFM before tone mapping.
- Vulkan 1.3 fullscreen fragment shader with the same model in float32 for 4/6/8/16/32/50 (and 401) spectral samples; interactive window and offscreen benchmark with GPU timestamp queries and PFM readback.
- Khronos validation and synchronization validation enabled by default.

Results are numerical convergence within this model only; nothing is validated against real feathers.

## Requirements

- Windows x64 with a Vulkan 1.3-capable GPU/driver supporting dynamic rendering and synchronization2.
- Visual Studio Build Tools 2022 with Desktop C++ tools, Windows SDK, CMake and Ninja.
- Vulkan SDK 1.3 or newer, including the Khronos validation layer.
- Git and an internet connection for the first dependency download.
- Optional: Python 3.12 for offline FLIP; RenderDoc for graphics debugging.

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

Viewer flags: `--frames 1..1000000`, `--width 64..8192`, `--height 64..8192`, `--gpu-name NAME` (exact device name), `--samples 4|6|8|16|32|50|401`, `--model airy|multilayer`, `--grid uniform|cmf|gauss|optimized` (wavelength set for N = 4..50: uniform midpoint, CMF importance, Gauss-Legendre, or uniform nodes with per-channel weights fitted to the model; optimized disables the M key), `--validation`, `--no-validation`, `--exercise-window`, `--benchmark DIR`, `--warmup N`, `--help`. Without `--frames`, the viewer runs interactively: keys 1-5 select 8/16/32/50/401 spectral samples, M switches between the single-film and multilayer models, left-drag orbits the camera around the feather, the mouse wheel zooms, R resets the camera, Space orbits the rim light, the title shows the GPU time of the spectral pass. The window diagnostic needs at least 60 frames when a frame limit is specified. Discrete GPUs are preferred, with a suitable integrated fallback.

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

## Generate synthetic inputs

```powershell
.\build\debug\feather-data.exe --output generated\seed-123 --seed 123 --resolution 64
```

Outputs are `manifest.json` (algorithm, seed, dimensions, format and three original presets) and `procedural-noise.f32` (row-major IEEE-754 float32, little-endian, values in [0,1)). The generator refuses to overwrite an existing dataset; choose a new output directory. Equal seed/resolution produce equal bytes. Seeds must be nonzero uint32 values; resolution is 1..4096. `generated/` is git-ignored.

## Evaluation direction

Compare 8/16/32/50 GPU spectral samples against the project-owned dense reference. Relative RMSE is measured in linear RGB before tone mapping. Offline LDR-FLIP scores/error maps supplement it using identical tone mapping/exposure. LUT work is optional stretch scope.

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
```

`scripts/eval.py` writes `results/eval/results.md` (table), `metrics.csv`, `summary.json` (all settings and versions), tone-mapped images, error heatmaps, FLIP error maps, a close-up crop and three plots (RMSE vs samples, time vs samples, RMSE vs time).

## Research and provenance

Research anchor: [Appearance Modeling of Iridescent Feathers with Diverse Nanostructures](https://blaire9989.github.io/assets/2_FeatherLab/project.html), ACM TOG / SIGGRAPH Asia 2024. [FeatherLab](https://github.com/blaire9989/FeatherLab) is cited as related work. This repository uses no FeatherLab source code, binaries, original figures or photographs.

Dependencies are pinned by commit and archive SHA-256; see [THIRD_PARTY.md](THIRD_PARTY.md). Project-generated code/data/renders remain separate from external research material. No public distribution license has been selected yet.

## Source layout

```text
src/app/       CLI and application entry
src/renderer/  Vulkan/window lifetime and presentation
src/core/      deterministic noise and numerical integration
tools/         synthetic dataset generator
tests/         CPU, file-output and GPU lifecycle checks
cmake/         pinned dependencies
scripts/       Windows build/run environment
```

Local machine notes, AI planning files, environments and generated output stay git-ignored. The project makes numerical-convergence claims only after experiments exist; physical agreement with real feathers is outside the term-project scope.
