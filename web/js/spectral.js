// Double-precision JS port of the film / multilayer reflectance (src/core/thinfilm.cpp), used by the HUD (peak
// wavelength) and the spectrum probe. Inputs come from the exported SceneData header, so the numbers are the
// renderer's. Complex numbers are [re, im]; wavelengths and thicknesses in nm; cosTheta0 = cos(l.h) in the ambient.
(function () {
  const mul = (a, b) => [a[0] * b[0] - a[1] * b[1], a[0] * b[1] + a[1] * b[0]];
  const div = (a, b) => { const d = b[0] * b[0] + b[1] * b[1]; return [(a[0] * b[0] + a[1] * b[1]) / d, (a[1] * b[0] - a[0] * b[1]) / d]; };
  const add = (a, b) => [a[0] + b[0], a[1] + b[1]];
  const sub = (a, b) => [a[0] - b[0], a[1] - b[1]];
  const norm = (a) => a[0] * a[0] + a[1] * a[1];
  function csqrt(z) { // principal root, Re >= 0 (std::sqrt(std::complex))
    const r = Math.hypot(z[0], z[1]);
    if (r === 0) return [0, 0];
    if (z[0] >= 0) { const re = Math.sqrt(0.5 * (r + z[0])); return [re, z[1] / (2 * re)]; }
    let im = Math.sqrt(0.5 * (r - z[0])); if (z[1] < 0) im = -im;
    return [z[1] / (2 * im), im];
  }
  const cosIn = (n, s) => { const si = div([s, 0], n); return csqrt(sub([1, 0], mul(si, si))); };
  const fS = (ni, ci, nt, ct) => { const a = mul(ni, ci), b = mul(nt, ct); return div(sub(a, b), add(a, b)); };
  const fP = (ni, ci, nt, ct) => { const a = mul(nt, ci), b = mul(ni, ct); return div(sub(a, b), add(a, b)); };

  // Returns R(lambda) for one shading point: material = {model, layers, header}, thicknessScale = d / d0.
  function reflectanceFunction(material, cosTheta0, thicknessScale) {
    const H = material.header;
    const c0 = Math.min(1, Math.max(0, cosTheta0));
    if (material.model === 0) {
      const film = H[6], base = H[7];
      const s = film[0] * Math.sqrt(Math.max(0, 1 - c0 * c0));
      const n0 = [film[0], 0], n1 = [film[1], 0], n2 = [base[0], base[1]];
      const cos0 = [c0, 0], cos1 = cosIn(n1, s), cos2 = cosIn(n2, s);
      const r01s = fS(n0, cos0, n1, cos1), r01p = fP(n0, cos0, n1, cos1);
      const r12s = fS(n1, cos1, n2, cos2), r12p = fP(n1, cos1, n2, cos2);
      const phase = 4 * Math.PI * film[1] * film[2] * thicknessScale * cos1[0];
      return (lambda) => {
        const d = phase / lambda, e = [Math.cos(d), Math.sin(d)];
        const rs = div(add(r01s, mul(r12s, e)), add([1, 0], mul(mul(r01s, r12s), e)));
        const rp = div(add(r01p, mul(r12p, e)), add([1, 0], mul(mul(r01p, r12p), e)));
        return 0.5 * (norm(rs) + norm(rp));
      };
    }
    const subst = H[9], L = material.layers;
    const s = subst[2] * Math.sqrt(Math.max(0, 1 - c0 * c0));
    const rs = [], rp = [], ph = [];
    let nPrev = [subst[2], 0], cPrev = [c0, 0];
    for (let j = 0; j <= L; j++) {
      const last = j === L;
      const n = last ? [subst[0], subst[1]] : [H[10 + j][0], H[10 + j][1]];
      const c = cosIn(n, s);
      rs.push(fS(nPrev, cPrev, n, c)); rp.push(fP(nPrev, cPrev, n, c));
      if (!last) { const nc = mul(n, c), k = 4 * Math.PI * H[10 + j][2] * thicknessScale; ph.push([nc[0] * k, nc[1] * k]); }
      nPrev = n; cPrev = c;
    }
    return (lambda) => {
      let Rs = rs[L], Rp = rp[L];
      for (let j = L - 1; j >= 0; j--) {
        const dr = ph[j][0] / lambda, di = ph[j][1] / lambda, m = Math.exp(-di);
        const e = [m * Math.cos(dr), m * Math.sin(dr)];
        const a = mul(Rs, e), b = mul(Rp, e);
        Rs = div(add(rs[j], a), add([1, 0], mul(rs[j], a)));
        Rp = div(add(rp[j], b), add([1, 0], mul(rp[j], b)));
      }
      return 0.5 * (norm(Rs) + norm(Rp));
    };
  }

  // Dense curve 380..780 nm every 1 nm and its maximum (the HUD's "peak lambda").
  function curve(material, cosTheta0, thicknessScale) {
    const R = reflectanceFunction(material, cosTheta0, thicknessScale);
    const lam = [], val = [];
    let best = -1, at = 380;
    for (let l = 380; l <= 780; l += 1) { const r = R(l); lam.push(l); val.push(r); if (r > best) { best = r; at = l; } }
    return { lam, val, peak: at, peakR: best, R };
  }

  // Peak search with the same windows and 0.5 nm step as tests/brdf_tests.cpp (parity check in verify.html).
  function peakIn(material, cosTheta0, lo, hi) {
    const R = reflectanceFunction(material, cosTheta0, 1);
    let best = -1, at = lo;
    for (let l = lo; l <= hi + 1e-9; l += 0.5) { const r = R(l); if (r > best) { best = r; at = l; } }
    return at;
  }

  window.Spectral = { reflectanceFunction, curve, peakIn };
})();
