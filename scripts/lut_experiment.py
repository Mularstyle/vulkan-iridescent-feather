"""Offline LUT experiment (numpy, no renderer change): can a precomputed reflectance table replace spectral sampling?

Idea: with illuminant E and a BRDF where only the film term depends on wavelength, the spectral part of the specular
colour is a 2D function per material:
    F_rgb(cos_d, s) = sum_lambda R(lambda, cos_d, s * d0) * w_rgb(lambda) / white
  cos_d : cos of the angle between light and half vector (the film is evaluated at l.h, as in the renderer)
  s     : thickness scale of the whole film/stack (scene varies thickness by about +-8 %; we use 0.90..1.10)
  w_rgb : CIE 1931 (Wyman fit) -> linear sRGB weights, white-balanced so a flat spectrum gives (1,1,1)
A LUT stores F_rgb on an (n_cos x n_s) grid built with the dense 401-sample integral and is read with bilinear
interpolation. Spectral sampling instead evaluates R at N wavelengths per pixel.

Both are compared on the same random test points (cos_d uniform in [0.05, 1], s uniform in [0.90, 1.10], fixed seed)
against the dense 401-sample value, metric = relative RMSE over all points and channels:
    sqrt(sum (t - r)^2 / sum r^2)
This is a per-sample error of the film colour, NOT the image relRMSE of the paper (no D, G, lights or pixel weighting),
so compare LUT and N within this table only. GPU time of a LUT is not measured.

The film model is the numpy port of scripts/angle_sweep.py (mirrors src/core/thinfilm.cpp); it is checked against the
C++ species peaks before anything is computed.
Usage: .venv/Scripts/python.exe scripts/lut_experiment.py [OUT_DIR]   (default results/lut)
"""
import os, sys, csv
import numpy as np

OUT = sys.argv[1] if len(sys.argv) > 1 else "results/lut"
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
    ("single film", stack([(1.56 + 0j, 380.0)], 1.80 + 0.20j)),
    ("multilayer", default_ml()),
    ("rock dove", stack([(KER, 595.0)], 1.0 + 0j)),
    ("starling", stack([(KER, 320.0)], MEL)),
    ("bronzewing", bronzewing()),
]


def scaled(st, s):
    return stack([(n, d * s) for n, d in st["layers"]], st["sub"], st["amb"])


def reflectance(st, cos0, lam):
    """Recursive Airy (Rouard), unpolarised average of s and p. lam: array in nm. Same as angle_sweep.py."""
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


def basis(lam):
    """Per-sample linear sRGB weights, white-balanced per channel so a flat spectrum gives exactly (1,1,1)."""
    w = cmf(lam) @ M.T
    return w / w.sum(axis=0)


LAM_D = np.arange(380.0, 781.0, 1.0)  # dense reference, 401 samples
W_D = basis(LAM_D)


def uniform(n):  # midpoint grid over [380, 780], as the renderer's uniform grid
    lam = 380.0 + (np.arange(n) + 0.5) * 400.0 / n
    return lam, basis(lam)


def film_rgb(st, cos, s, lam, w):
    return reflectance(scaled(st, s), cos, lam) @ w


# ---- port check against the C++ species peaks (brdf tests), as in angle_sweep.py
fine = np.arange(300.0, 800.0, 0.5)
mat = dict(MATERIALS)
for name, (lo, hi, p0c, p45c) in {"rock dove": (480, 580, 527.5, 469.5), "starling": (430, 580, 512.0, 455.5),
                                  "bronzewing": (560, 760, 655.5, 591.5)}.items():
    def peak(c, lo, hi):
        l = fine[(fine >= lo) & (fine <= hi)]
        return l[np.argmax(reflectance(mat[name], c, l))]
    p0, p45 = peak(1.0, lo, hi), peak(np.cos(np.radians(45)), lo - 80, hi)
    if not (p0 == p0c and p45 == p45c):
        print(f"port check FAILED for {name}: {p0}/{p45} vs C++ {p0c}/{p45c}")
        sys.exit(1)
print("port check OK (species peaks match C++)")

# ---- flat-spectrum sanity check: a constant R must give grey (1,1,1) for every basis
for n in (6, 8):
    lam, w = uniform(n)
    assert np.allclose(np.ones(n) @ w, 1.0)
assert np.allclose(np.ones(401) @ W_D, 1.0)

C_LO, C_HI, S_LO, S_HI = 0.05, 1.0, 0.90, 1.10
rng = np.random.default_rng(12345)
NT = 4000
tc = rng.uniform(C_LO, C_HI, NT)
ts = rng.uniform(S_LO, S_HI, NT)


def rel_rmse(t, r):
    return float(np.sqrt(np.sum((t - r) ** 2) / np.sum(r ** 2)))


LUT_SIZES = [(16, 4), (32, 8), (64, 16), (128, 32)]
NS = [4, 6, 8, 16]
rows = []
for name, st in MATERIALS:
    ref = np.array([film_rgb(st, c, s, LAM_D, W_D) for c, s in zip(tc, ts)])
    res = {}
    for n in NS:
        lam, w = uniform(n)
        res[f"N={n}"] = rel_rmse(np.array([film_rgb(st, c, s, lam, w) for c, s in zip(tc, ts)]), ref)
    for nc, nsz in LUT_SIZES:
        gc = np.linspace(C_LO, C_HI, nc)
        gs = np.linspace(S_LO, S_HI, nsz)
        table = np.array([[film_rgb(st, c, s, LAM_D, W_D) for s in gs] for c in gc])  # [nc, ns, 3], dense integral
        fc = (tc - C_LO) / (C_HI - C_LO) * (nc - 1)
        fs = (ts - S_LO) / (S_HI - S_LO) * (nsz - 1)
        i0 = np.clip(np.floor(fc).astype(int), 0, nc - 2)
        j0 = np.clip(np.floor(fs).astype(int), 0, nsz - 2)
        a = (fc - i0)[:, None]
        b = (fs - j0)[:, None]
        lut = ((1 - a) * (1 - b) * table[i0, j0] + a * (1 - b) * table[i0 + 1, j0]
               + (1 - a) * b * table[i0, j0 + 1] + a * b * table[i0 + 1, j0 + 1])
        res[f"LUT {nc}x{nsz}"] = rel_rmse(lut, ref)
        res[f"LUT {nc}x{nsz} fp16"] = rel_rmse(
            ((1 - a) * (1 - b) * table.astype(np.float16)[i0, j0] + a * (1 - b) * table.astype(np.float16)[i0 + 1, j0]
             + (1 - a) * b * table.astype(np.float16)[i0, j0 + 1] + a * b * table.astype(np.float16)[i0 + 1, j0 + 1]
             ).astype(np.float64), ref)
    rows.append((name, res))
    print(name, " ".join(f"{k}:{v * 100:.4g}%" for k, v in res.items()))

keys = list(rows[0][1].keys())
with open(os.path.join(OUT, "lut_vs_sampling.csv"), "w", newline="") as f:
    wr = csv.writer(f)
    wr.writerow(["material"] + keys)
    for name, res in rows:
        wr.writerow([name] + [f"{res[k] * 100:.6g}" for k in keys])
print("LUT memory per material (RGBA16F): " + ", ".join(f"{nc}x{nsz}: {nc * nsz * 8} B" for nc, nsz in LUT_SIZES))
print("wrote", OUT)
