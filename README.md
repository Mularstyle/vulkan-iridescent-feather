# Vulkan Iridescent Feather Rendering

Computer Graphics term project exploring the minimum spectral sample count that stays within 5% Relative RMSE of a dense numerical reference. Development repository; results are not yet available.

## Current milestone: Week 1 foundation

- C++20 / Vulkan 1.3 window, instance, surface, device, swapchain and dynamic-rendering clear pass.
- Two frames in flight, per-image presentation semaphores, explicit image-layout transitions, resize/minimize/restore and shutdown handling.
- Khronos validation and synchronization validation enabled by default.
- Deterministic project-owned noise and three synthetic preset descriptions.
- Double-precision trapezoidal integration with analytic tests for the dense-reference foundation.

The window currently displays a dark teal background. Feather geometry, spectral BRDF, spectral-to-RGB conversion, offline reference images, FLIP integration and benchmark results are not implemented. The current presets are synthetic spectral descriptors for scaffolding, not measured feather materials or a validated appearance model.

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

Validation remains enabled in Release unless `-NoValidation` is explicitly supplied. This skeleton uses FIFO presentation (VSync); its timings are not benchmark results.

For direct commands, initialize the current shell first:

```powershell
& .\scripts\Enter-DevEnvironment.ps1
cmake --preset debug
cmake --build --preset debug
ctest --preset debug
.\build\debug\feather-viewer.exe --frames 90 --exercise-window --validation
```

Viewer flags: `--frames 1..1000000`, `--width 64..8192`, `--height 64..8192`, `--gpu-name NAME` (exact device name), `--validation`, `--no-validation`, `--exercise-window`, `--help`. Without `--frames`, the viewer runs interactively. The window diagnostic needs at least 60 frames when a frame limit is specified. Discrete GPUs are preferred, with a suitable integrated fallback.

For CPU-only verification on a machine without a desktop Vulkan session, configure `cmake --preset debug -DFEATHER_GPU_TESTS=OFF` and run the normal build/test commands. Re-enable with `-DFEATHER_GPU_TESTS=ON` before GPU validation.

## Generate synthetic inputs

```powershell
.\build\debug\feather-data.exe --output generated\seed-123 --seed 123 --resolution 64
```

Outputs are `manifest.json` (algorithm, seed, dimensions, format and three original presets) and `procedural-noise.f32` (row-major IEEE-754 float32, little-endian, values in [0,1)). The generator refuses to overwrite an existing dataset; choose a new output directory. Equal seed/resolution produce equal bytes. Seeds must be nonzero uint32 values; resolution is 1..4096. `generated/` is git-ignored.

`integrateTrapezoid` is tested over 380-780 nm using 401 samples and analytic functions. It is not yet the feather BRDF reference or a color-conversion implementation.

## Evaluation direction

Compare 8/16/32/50 GPU spectral samples against the project-owned dense reference. Relative RMSE is measured in linear RGB before tone mapping. Offline LDR-FLIP scores/error maps supplement it using identical tone mapping/exposure. LUT work is optional stretch scope.

```powershell
python -m venv .venv
.\.venv\Scripts\python.exe -m pip install -r requirements-tools.txt
```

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
