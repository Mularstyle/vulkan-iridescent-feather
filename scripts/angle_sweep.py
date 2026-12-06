"""Angle sweep figures per species (CPU model port, numpy). Mirrors src/core/thinfilm.cpp + spectral.cpp.
Usage: .venv/Scripts/python.exe scripts/angle_sweep.py [OUT_DIR]   (default results/angle_sweep)
The port is checked against the brdf test peaks (0 and 45 deg) before any figure is written; it exits 1 on mismatch.

Outputs (results/angle_sweep/):
  strips.png      colour vs viewing angle 0..80 deg, one row per material (reflectance colour, illuminant E)
  spectra_map.png R(lambda, theta) maps, one panel per material
  peak_vs_angle.png  main reflectance peak wavelength vs angle, with thin-film / Bragg predictions
  peaks.csv
"""
import os, sys, csv
import numpy as np
import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt

OUT = sys.argv[1] if len(sys.argv) > 1 else "results/angle_sweep"
os.makedirs(OUT, exist_ok=True)

KER, MEL = 1.552 + 0j, 1.726 + 0.073j  # Stavenga 2015 at 550 nm (scene.cpp)


def stack(layers, sub, amb=1.0):
    return {"layers": layers, "sub": sub, "amb": amb}


def bronzewing():
    L = []
    for k in range(6):
        L.append((MEL, 99.0))
        if k < 5:
            L.append((KER, 100.0))
    return stack(L, KER)


def default_ml():
    k, m = 1.56 + 0j, 1.80 + 0.20j
    L = [(k, 120.0)]
    for _ in range(3):
        L += [(m, 83.0), (k, 96.0)]
    return stack(L, m)


MATERIALS = [
    ("default (single film)", stack([(1.56 + 0j, 380.0)], 1.80 + 0.20j)),
    ("default (multilayer)", default_ml()),
    ("rock dove", stack([(KER, 595.0)], 1.0 + 0j)),
    ("starling", stack([(KER, 320.0)], MEL)),
    ("bronzewing", bronzewing()),
]


def reflectance(st, cos0, lam):
    """Recursive Airy (Rouard), unpolarised average of s and p. lam: array in nm."""
    c0 = np.clip(cos0, 0.0, 1.0)
    s = st["amb"] * np.sqrt(1.0 - c0 * c0)  # Snell invariant
    ns = [l[0] for l in st["layers"]] + [st["sub"]]
    rs, rp, ph = [], [], []
    nprev, cprev = complex(st["amb"]), complex(c0)
    for j, n in enumerate(ns):
        c = np.sqrt(1.0 - (s / n) ** 2 + 0j)
        rs.append((nprev * cprev - n * c) / (nprev * cprev + n * c))
        rp.append((n * cprev - nprev * c) / (n * cprev + nprev * c))
        if j < len(st["layers"]):
            ph.append(4.0 * np.pi * n * c * st["layers"][j][1])
        nprev, cprev = n, c
    Rs = np.full(lam.shape, rs[-1], dtype=complex)
    Rp = np.full(lam.shape, rp[-1], dtype=complex)
    for j in range(len(ph) - 1, -1, -1):
        e = np.exp(1j * ph[j] / lam)
        Rs = (rs[j] + Rs * e) / (1 + rs[j] * Rs * e)
        Rp = (rp[j] + Rp * e) / (1 + rp[j] * Rp * e)
    return 0.5 * (np.abs(Rs) ** 2 + np.abs(Rp) ** 2)


def lobe(l, mu, a, b):
    t = (l - mu) / np.where(l < mu, a, b)
    return np.exp(-0.5 * t * t)


def cmf(l):  # Wyman 2013 fit of CIE 1931 2 deg
    x = 1.056 * lobe(l, 599.8, 37.9, 31.0) + 0.362 * lobe(l, 442.0, 16.0, 26.7) - 0.065 * lobe(l, 501.1, 20.4, 26.2)
    y = 0.821 * lobe(l, 568.8, 46.9, 40.5) + 0.286 * lobe(l, 530.9, 16.3, 31.1)
    z = 1.217 * lobe(l, 437.0, 11.8, 36.0) + 0.681 * lobe(l, 459.0, 26.0, 13.8)
    return np.stack([x, y, z], axis=-1)


M = np.array([[3.2404542, -1.5371385, -0.4985314], [-0.9692660, 1.8760108, 0.0415560], [0.0556434, -0.2040259, 1.0572252]])
LAM = np.arange(380.0, 781.0, 1.0)  # dense grid, 401 samples
W = cmf(LAM) @ M.T  # per-wavelength linear sRGB weights
WHITE = W.sum(axis=0)  # illuminant E white -> (1,1,1) after division (same white balance as the renderer)


def colour(R):
    return (R @ W) / WHITE  # linear sRGB of the reflected light


def srgb(c):
    c = np.clip(c, 0, 1)
    return np.where(c <= 0.0031308, 12.92 * c, 1.055 * np.power(c, 1 / 2.4) - 0.055)


angles = np.arange(0, 81, 1)
cosines = np.cos(np.radians(angles))

# ---- verification against the C++ test (brdf_tests: species peaks at 0 and 45 deg, 0.5 nm search)
fine = np.arange(300.0, 800.0, 0.5)
checks = {"rock dove": (480, 580, 527.5, 469.5), "starling": (430, 580, 512.0, 455.5), "bronzewing": (560, 760, 655.5, 591.5)}
mat = dict(MATERIALS)
for name, (lo, hi, p0c, p45c) in checks.items():
    def peak(c, lo, hi):
        l = fine[(fine >= lo) & (fine <= hi)]
        return l[np.argmax(reflectance(mat[name], c, l))]
    p0, p45 = peak(1.0, lo, hi), peak(np.cos(np.radians(45)), lo - 80, hi)
    ok = p0 == p0c and p45 == p45c
    print(f"verify {name}: 0deg {p0} (C++ {p0c}), 45deg {p45} (C++ {p45c}) {'OK' if ok else 'MISMATCH'}")
    if not ok:
        sys.exit(1)

# ---- compute sweep
maps, strips = {}, {}
for name, st in MATERIALS:
    Rm = np.array([reflectance(st, c, LAM) for c in cosines])  # [angle, lambda]
    maps[name] = Rm
    strips[name] = colour(Rm)  # [angle, 3]

# ---- figure 1: colour strips (per-row exposure so hue is readable; brightness noted in the label)
fig, axes = plt.subplots(len(MATERIALS), 1, figsize=(10, 1.1 * len(MATERIALS) + 0.6), sharex=True)
for ax, (name, _) in zip(axes, MATERIALS):
    c = strips[name]
    lum = c @ np.array([0.2126, 0.7152, 0.0722])
    scale = 0.8 / max(lum.max(), 1e-6)
    img = srgb(c * scale)[None, :, :]
    ax.imshow(np.repeat(img, 12, axis=0), aspect="auto", extent=[0, 80, 0, 1])
    ax.set_yticks([])
    ax.set_ylabel(name, rotation=0, ha="right", va="center", fontsize=9)
    ax.text(80.5, 0.5, f"x{scale:.1f}", va="center", fontsize=7)
axes[-1].set_xlabel("viewing angle from normal (deg)")
fig.suptitle("Reflected colour vs viewing angle (dense 401-sample model, illuminant E, per-row exposure)", fontsize=10)
fig.tight_layout()
fig.savefig(os.path.join(OUT, "strips.png"), dpi=160)
plt.close(fig)

# ---- figure 2: R(lambda, theta)
fig, axes = plt.subplots(1, len(MATERIALS), figsize=(3.2 * len(MATERIALS), 3.4), sharey=True)
for ax, (name, _) in zip(axes, MATERIALS):
    im = ax.imshow(maps[name], aspect="auto", origin="lower", extent=[380, 780, 0, 80], cmap="magma")
    ax.set_title(name, fontsize=9)
    ax.set_xlabel("wavelength (nm)")
    fig.colorbar(im, ax=ax, fraction=0.046, pad=0.02, label="R")
axes[0].set_ylabel("angle (deg)")
fig.suptitle("Reflectance R(lambda, angle): bands bend to shorter wavelength as the angle grows", fontsize=10)
fig.tight_layout()
fig.savefig(os.path.join(OUT, "spectra_map.png"), dpi=150)
plt.close(fig)


# ---- figure 3: tracked main peak vs angle + predictions
def tracked_peak(st, start_lo, start_hi):
    out, prev = [], None
    for c in cosines:
        lo, hi = (start_lo, start_hi) if prev is None else (prev - 40, prev + 10)
        l = fine[(fine >= lo) & (fine <= hi)]
        prev = l[np.argmax(reflectance(st, c, l))]
        out.append(prev)
    return np.array(out)


def cos_t(n):
    return np.sqrt(1 - (np.sin(np.radians(angles)) / n) ** 2)


pred = {
    "rock dove": 2 * 1.552 * 595 * cos_t(1.552) / 3.5,            # 2 n d cos = (m + 1/2) lambda, m = 3
    "starling": 2 * 1.552 * 320 * cos_t(1.552) / 2,               # 2 n d cos = m lambda, m = 2
    "bronzewing": 2 * (1.726 * 99 * cos_t(1.726) + 1.552 * 100 * cos_t(1.552)),  # Bragg, real parts
}
colors = {"rock dove": "tab:green", "starling": "tab:blue", "bronzewing": "tab:red"}
rows = []
fig, ax = plt.subplots(figsize=(6.4, 4.2))
for name, (lo, hi, _, _) in checks.items():
    p = tracked_peak(mat[name], lo, hi)
    ax.plot(angles, p, color=colors[name], label=f"{name} (model)")
    ax.plot(angles, pred[name], "--", color=colors[name], alpha=0.6, label=f"{name} (prediction)")
    for a, pk, pr in zip(angles, p, pred[name]):
        rows.append([name, a, pk, round(pr, 1)])
ax.set_xlabel("viewing angle from normal (deg)")
ax.set_ylabel("main reflectance peak (nm)")
ax.set_title("Peak wavelength shifts blue with angle", fontsize=10)
ax.grid(alpha=0.3)
ax.legend(fontsize=7)
fig.tight_layout()
fig.savefig(os.path.join(OUT, "peak_vs_angle.png"), dpi=160)
plt.close(fig)

with open(os.path.join(OUT, "peaks.csv"), "w", newline="") as f:
    w = csv.writer(f)
    w.writerow(["species", "angle_deg", "peak_nm_model", "peak_nm_prediction"])
    w.writerows(rows)

for name, _, _, _ in [(n, 0, 0, 0) for n in checks]:
    sel = [r for r in rows if r[0] == name and r[1] in (0, 30, 45, 60, 80)]
    print(name, " ".join(f"{r[1]}deg:{r[2]}({r[3]})" for r in sel))
print("wrote", OUT)
