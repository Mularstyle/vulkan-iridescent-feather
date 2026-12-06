"""Compare evaluation runs (e.g. uniform midpoint vs CMF-importance wavelength grids) at equal sample count N.

Inputs: two or more LABEL=PATH pairs, PATH = a metrics.csv written by scripts/eval.py.
Outputs (into --out): grids.md (relative RMSE / FLIP / GPU ms per N and run) and rmse_vs_samples_grids.png.
All metrics are the ones eval.py already computed (relative RMSE in linear RGB before tone mapping).
"""
from __future__ import annotations

import argparse
import csv
from pathlib import Path

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt  # noqa: E402

RMSE_TARGET = 0.05


def load(path: Path) -> dict[int, dict[str, float]]:
    rows = {}
    with open(path, newline="") as f:
        for row in csv.DictReader(f):
            n = int(row["samples"])
            if n in (8, 16, 32, 50):
                rows[n] = {k: float(row[k]) for k in ("rel_rmse", "flip_mean", "gpu_ms_median")}
    return rows


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("runs", nargs="+", help="LABEL=path/to/metrics.csv")
    parser.add_argument("--out", type=Path, required=True)
    args = parser.parse_args()
    runs = []
    for spec in args.runs:
        label, _, path = spec.partition("=")
        if not path:
            parser.error(f"expected LABEL=PATH, got {spec!r}")
        runs.append((label, load(Path(path))))
    args.out.mkdir(parents=True, exist_ok=True)
    samples = sorted(set().union(*(r.keys() for _, r in runs)))

    lines = ["# Wavelength grid comparison (equal N)", "",
             "Relative RMSE: linear RGB before tone mapping, against the dense 401-sample CPU reference.", "",
             "| N | " + " | ".join(f"{label} relRMSE" for label, _ in runs) + " | "
             + " | ".join(f"{label} FLIP" for label, _ in runs) + " | "
             + " | ".join(f"{label} GPU ms" for label, _ in runs) + " |",
             "|---:|" + "---:|" * (3 * len(runs))]
    for n in samples:
        cells = [f"{r[n]['rel_rmse'] * 100:.4g} %" if n in r else "-" for _, r in runs]
        cells += [f"{r[n]['flip_mean']:.4g}" if n in r else "-" for _, r in runs]
        cells += [f"{r[n]['gpu_ms_median']:.3g}" if n in r else "-" for _, r in runs]
        lines.append(f"| {n} | " + " | ".join(cells) + " |")
    lines += ["", "Minimum tested N meeting relRMSE <= 5 %:", ""]
    for label, r in runs:
        ok = [n for n in sorted(r) if r[n]["rel_rmse"] <= RMSE_TARGET]
        lines.append(f"- {label}: {ok[0] if ok else 'none of 8/16/32/50'}")
    (args.out / "grids.md").write_text("\n".join(lines) + "\n", encoding="utf-8")

    fig, ax = plt.subplots(figsize=(6, 4))
    for label, r in runs:
        ns = sorted(r)
        ax.plot(ns, [r[n]["rel_rmse"] * 100 for n in ns], marker="o", label=label)
    ax.axhline(RMSE_TARGET * 100, color="gray", linestyle="--", linewidth=1, label="5 % target")
    ax.set_xscale("log", base=2)
    ax.set_yscale("log")
    ax.set_xticks(samples, [str(n) for n in samples])
    ax.set_xlabel("spectral samples N")
    ax.set_ylabel("relative RMSE (%)")
    ax.set_title("Uniform midpoint vs CMF-importance grid")
    ax.grid(True, which="both", alpha=0.3)
    ax.legend()
    fig.tight_layout()
    fig.savefig(args.out / "rmse_vs_samples_grids.png", dpi=150)
    print((args.out / "grids.md").read_text(encoding="utf-8"))


if __name__ == "__main__":
    main()
