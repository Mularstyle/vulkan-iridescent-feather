"""Offline evaluation of GPU spectral sample counts against the dense CPU reference.

Inputs (produced by the C++ tools):
  reference : linear sRGB PFM from feather-reference (401 samples, 1 nm, double precision) + its .json manifest
  gpu dir   : gpu_<config>.pfm files + gpu_timings.json from `feather-viewer --benchmark`

Metrics:
  * Relative RMSE (PRIMARY, linear RGB, before tone mapping):
        relRMSE = sqrt( sum_{pixels, channels} (test - ref)^2 / sum_{pixels, channels} ref^2 )
    Acceptance criterion from the project plan: relRMSE <= 5 %.
  * Per-pixel relative RMSE (secondary, linear RGB, lit pixels only):
        sqrt( mean_{lit pixels} ( |test - ref|^2 / (|ref|^2 + eps^2) ) ),  eps = 1 % of the mean lit-pixel |ref|
    It weights dark pixels as much as bright ones, so it is stricter than the global metric.
  * LDR-FLIP (NVIDIA flip_evaluator), supplementary perceptual evidence. Reference and test go through the
    IDENTICAL display transform: linear * exposure -> clamp [0,1] -> sRGB OETF -> 8-bit quantisation.
    No pass threshold is defined for FLIP.

Outputs (default results/eval): results.md, metrics.csv, summary.json, plots and images.
"""
from __future__ import annotations

import argparse
import csv
import json
import platform
import sys
from importlib import metadata
from pathlib import Path

import numpy as np

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt  # noqa: E402
import flip_evaluator  # noqa: E402

RMSE_TARGET = 0.05


def read_pfm(path: Path) -> np.ndarray:
    """Colour PFM -> float64 array (H, W, 3), row 0 = top."""
    with open(path, "rb") as f:
        if f.readline().strip() != b"PF":
            raise ValueError(f"{path}: not a colour PFM")
        width, height = map(int, f.readline().split())
        scale = float(f.readline())
        dtype = "<f4" if scale < 0 else ">f4"
        data = np.fromfile(f, dtype=dtype, count=width * height * 3)
    if data.size != width * height * 3:
        raise ValueError(f"{path}: truncated")
    return data.reshape(height, width, 3)[::-1].astype(np.float64)  # PFM stores bottom row first


def display_transform(linear: np.ndarray, exposure: float) -> np.ndarray:
    """Linear sRGB -> 8-bit-quantised sRGB in [0, 1]. Same function for reference and test."""
    x = np.clip(linear * exposure, 0.0, 1.0)
    srgb = np.where(x <= 0.0031308, 12.92 * x, 1.055 * np.power(x, 1.0 / 2.4) - 0.055)
    return np.round(srgb * 255.0) / 255.0


def relative_rmse(test: np.ndarray, ref: np.ndarray) -> float:
    return float(np.sqrt(np.sum((test - ref) ** 2) / np.sum(ref ** 2)))


def per_pixel_relative_rmse(test: np.ndarray, ref: np.ndarray, lit: np.ndarray) -> float:
    ref_norm = np.linalg.norm(ref, axis=2)[lit]
    err = np.linalg.norm(test - ref, axis=2)[lit]
    eps = 0.01 * float(ref_norm.mean())
    return float(np.sqrt(np.mean(err ** 2 / (ref_norm ** 2 + eps ** 2))))


def save_png(path: Path, srgb01: np.ndarray) -> None:
    plt.imsave(path, np.clip(srgb01, 0.0, 1.0))


def save_heatmap(path: Path, error: np.ndarray, vmax: float, title: str) -> None:
    fig, ax = plt.subplots(figsize=(9.6, 5.8), dpi=100)
    im = ax.imshow(error, cmap="inferno", vmin=0.0, vmax=vmax)
    ax.set_title(title)
    ax.axis("off")
    fig.colorbar(im, ax=ax, fraction=0.03, pad=0.02, label="|test - ref| (linear RGB L2)")
    fig.tight_layout()
    fig.savefig(path)
    plt.close(fig)


def crop_panel(path: Path, images: list[tuple[str, np.ndarray]], center: tuple[int, int], half: int) -> None:
    cy, cx = center
    fig, axes = plt.subplots(1, len(images), figsize=(3.2 * len(images), 3.4), dpi=100)
    for ax, (name, img) in zip(axes, images):
        h, w = img.shape[:2]
        y0, x0 = max(0, cy - half), max(0, cx - half)
        y1, x1 = min(h, cy + half), min(w, cx + half)
        ax.imshow(img[y0:y1, x0:x1], interpolation="nearest")
        ax.set_title(name)
        ax.axis("off")
    fig.suptitle(f"Close-up, pixels x {x0}-{x1}, y {y0}-{y1} (largest N=8 error)")
    fig.tight_layout()
    fig.savefig(path)
    plt.close(fig)


def version(pkg: str) -> str:
    try:
        return metadata.version(pkg)
    except metadata.PackageNotFoundError:
        return "unknown"


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--reference", type=Path, default=Path("results/reference/dense.pfm"))
    ap.add_argument("--gpu-dir", type=Path, default=Path("results/gpu"))
    ap.add_argument("--out", type=Path, default=Path("results/eval"))
    ap.add_argument("--exposure", type=float, default=3.0, help="display exposure applied before FLIP (same for all images)")
    ap.add_argument("--ppd", type=float, default=67.0, help="FLIP pixels per degree (default viewing condition)")
    args = ap.parse_args()

    timings_path = args.gpu_dir / "gpu_timings.json"
    timings = json.loads(timings_path.read_text())
    ref_manifest_path = args.reference.with_suffix(".json")
    ref_manifest = json.loads(ref_manifest_path.read_text()) if ref_manifest_path.exists() else {}
    args.out.mkdir(parents=True, exist_ok=True)

    ref = read_pfm(args.reference)
    lit = np.linalg.norm(ref, axis=2) > 0.0
    ref_ldr = display_transform(ref, args.exposure)
    save_png(args.out / "reference_tonemapped.png", ref_ldr)

    rows = []
    errors = {}
    ldr = {}
    for cfg in timings["configs"]:
        test = read_pfm(args.gpu_dir / cfg["pfm"])
        if test.shape != ref.shape:
            raise ValueError(f"{cfg['pfm']}: size {test.shape} differs from reference {ref.shape}")
        name = cfg["name"]
        test_ldr = display_transform(test, args.exposure)
        flip_map, flip_mean, flip_params = flip_evaluator.evaluate(
            ref_ldr.astype(np.float32), test_ldr.astype(np.float32), "LDR",
            inputsRGB=True, applyMagma=True, computeMeanError=True, parameters={"ppd": args.ppd})
        plt.imsave(args.out / f"flip_{name}.png", np.clip(flip_map, 0.0, 1.0))
        save_png(args.out / f"gpu_{name}_tonemapped.png", test_ldr)
        errors[name] = np.linalg.norm(test - ref, axis=2)
        ldr[name] = test_ldr
        rel = relative_rmse(test, ref)
        rows.append({
            "config": name,
            "samples": cfg["samples"],
            "gpu_ms_median": cfg["ms_median"],
            "gpu_ms_mean": cfg["ms_mean"],
            "gpu_ms_stddev": cfg["ms_stddev"],
            "rel_rmse": rel,
            "per_pixel_rel_rmse": per_pixel_relative_rmse(test, ref, lit),
            "max_abs_error": float(np.abs(test - ref).max()),
            "flip_mean": float(flip_mean),
            "passes_5pct": rel <= RMSE_TARGET,
        })
        print(f"{name:>9}: relRMSE {100 * rel:8.4f} %  FLIP {flip_mean:.5f}  GPU {cfg['ms_median']:.3f} ms")

    # Heatmaps share one colour scale (the largest error among the sample-count configurations).
    sweep = [r for r in rows if r["config"] != "dense401"]
    vmax = max(float(errors[r["config"]].max()) for r in sweep)
    for r in rows:
        save_heatmap(args.out / f"heatmap_{r['config']}.png", errors[r["config"]], vmax,
                     f"{r['config']}: relRMSE {100 * r['rel_rmse']:.3f} % (shared scale)")
    worst = np.unravel_index(np.argmax(errors["n8"]), errors["n8"].shape)
    crop_panel(args.out / "crop_closeup.png",
               [("reference (401)", ref_ldr)] + [(r["config"], ldr[r["config"]]) for r in sweep], worst, 48)

    # Plots: error and time vs spectral samples.
    n = np.array([r["samples"] for r in sweep])
    rel = np.array([100 * r["rel_rmse"] for r in sweep])
    ms = np.array([r["gpu_ms_median"] for r in sweep])
    fig, ax = plt.subplots(figsize=(6.4, 4.2), dpi=120)
    ax.semilogy(n, rel, "o-", label="GPU vs dense reference")
    ax.axhline(100 * RMSE_TARGET, color="tab:red", ls="--", label="5 % target")
    ax.set_xlabel("spectral samples N")
    ax.set_ylabel("relative RMSE (%) - linear RGB")
    ax.set_xticks(n)
    ax.grid(True, which="both", alpha=0.3)
    ax.legend()
    ax.set_title("Error vs spectral samples (1920x1080)")
    fig.tight_layout()
    fig.savefig(args.out / "plot_rmse_vs_samples.png")
    plt.close(fig)

    fig, ax = plt.subplots(figsize=(6.4, 4.2), dpi=120)
    ax.plot(n, ms, "o-", color="tab:green")
    for xi, yi in zip(n, ms):
        ax.annotate(f"{yi:.2f} ms", (xi, yi), textcoords="offset points", xytext=(0, 6), ha="center")
    ax.set_xlabel("spectral samples N")
    ax.set_ylabel("GPU time of spectral pass (ms, median)")
    ax.set_xticks(n)
    ax.grid(True, alpha=0.3)
    ax.set_title(f"GPU time vs samples ({timings['gpu']})")
    fig.tight_layout()
    fig.savefig(args.out / "plot_time_vs_samples.png")
    plt.close(fig)

    fig, ax = plt.subplots(figsize=(6.4, 4.2), dpi=120)
    ax.loglog(ms, rel, "o-", color="tab:purple")
    for r, xi, yi in zip(sweep, ms, rel):
        ax.annotate(f"N={r['samples']}", (xi, yi), textcoords="offset points", xytext=(6, 4))
    ax.axhline(100 * RMSE_TARGET, color="tab:red", ls="--", label="5 % target")
    ax.set_xlabel("GPU time (ms, median)")
    ax.set_ylabel("relative RMSE (%)")
    ax.grid(True, which="both", alpha=0.3)
    ax.legend()
    ax.set_title("Quality / cost trade-off")
    fig.tight_layout()
    fig.savefig(args.out / "plot_rmse_vs_time.png")
    plt.close(fig)

    passing = [r["samples"] for r in sweep if r["passes_5pct"]]
    minimum = min(passing) if passing else None

    with open(args.out / "metrics.csv", "w", newline="") as f:
        writer = csv.DictWriter(f, fieldnames=list(rows[0].keys()))
        writer.writeheader()
        writer.writerows(rows)

    settings = {
        "reference": str(args.reference),
        "reference_manifest": ref_manifest,
        "gpu_timings": {k: v for k, v in timings.items() if k != "configs"},
        "metric_primary": "relative RMSE = sqrt(sum (t-r)^2 / sum r^2), linear sRGB, all pixels and channels, before tone mapping",
        "metric_secondary": "per-pixel relative RMSE over lit pixels, eps = 1% of mean lit |ref|",
        "rmse_target": RMSE_TARGET,
        "flip": {
            "evaluator": "flip_evaluator (NVIDIA FLIP)",
            "version": version("flip-evaluator"),
            "mode": "LDR",
            "ppd": args.ppd,
            "display_transform": f"linear * {args.exposure} -> clamp[0,1] -> sRGB OETF -> 8-bit quantisation (identical for reference and test)",
        },
        "software": {"python": platform.python_version(), "numpy": np.__version__, "matplotlib": matplotlib.__version__},
        "minimum_samples_meeting_target": minimum,
        "rows": rows,
    }
    (args.out / "summary.json").write_text(json.dumps(settings, indent=2))

    g = timings
    lines = [
        "# Spectral sample-count evaluation",
        "",
        f"- GPU: {g['gpu']} (driver {g['driver_version']}), build {g['build_type']}, validation {'on' if g['validation'] else 'off'}",
        f"- Resolution {g['width']}x{g['height']}, warm-up {g['warmup_frames']}, measured {g['measured_frames']} frames, {g['presentation']}",
        f"- Species preset: {ref_manifest.get('species', 'default')} (reference) / {g.get('species', 'default')} (GPU)",
        f"- Reflectance model: {ref_manifest.get('model', 'airy')} (reference) / {g.get('model', 'airy')} (GPU)",
        f"- GPU wavelength grid for N = 4..50: {g.get('grid', 'uniform')} (uniform midpoint / cmf importance / gauss-legendre / optimized weights)",
        f"- Reference: {ref_manifest.get('spectral_samples', 401)} samples, {ref_manifest.get('mode', 'dense')} on CPU (double)",
        f"- FLIP {settings['flip']['version']} LDR, {args.ppd:g} PPD; display transform: {settings['flip']['display_transform']}",
        "",
        "| Config | N | GPU ms (median) | Relative RMSE | Per-pixel rel. RMSE | Max abs error | Mean LDR-FLIP | <= 5 % |",
        "|---|---:|---:|---:|---:|---:|---:|:---:|",
    ]
    for r in rows:
        lines.append(
            f"| {r['config']} | {r['samples']} | {r['gpu_ms_median']:.3f} | {100 * r['rel_rmse']:.4f} % | "
            f"{100 * r['per_pixel_rel_rmse']:.4f} % | {r['max_abs_error']:.2e} | {r['flip_mean']:.5f} | {'yes' if r['passes_5pct'] else 'no'} |")
    lines += [
        "",
        f"Minimum N meeting relative RMSE <= 5 %: **{minimum}**" if minimum else "No tested N meets the 5 % target.",
        "",
        "`dense401` is the GPU float32 render of the same 401-sample grid; its error is float rounding, not sampling error.",
        "Numerical convergence within this model only; no comparison with real feathers.",
        "",
        "Images: `reference_tonemapped.png`, `gpu_<config>_tonemapped.png`, `heatmap_<config>.png`, `flip_<config>.png`, `crop_closeup.png`.",
        "Plots: `plot_rmse_vs_samples.png`, `plot_time_vs_samples.png`, `plot_rmse_vs_time.png`.",
    ]
    (args.out / "results.md").write_text("\n".join(lines) + "\n")
    print(f"Minimum N meeting 5 %: {minimum}")
    print(f"Wrote {args.out / 'results.md'}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
