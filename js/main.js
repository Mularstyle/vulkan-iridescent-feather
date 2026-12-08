// Web viewer: low-poly PS2-style clearing (diorama.js, 448 lines, nearest upscale) with the spectral feather
// (feather_pass.js, ported feather.frag) composited on top at full canvas resolution with premultiplied alpha.
// Controls mirror the Vulkan viewer (src/renderer/viewer.cpp): orbit camera around the target, Space orbits the rim
// light at 0.6 rad/s, T = turntable (yaw 2 pi per period, pitch 47.5 + 22.5 cos(4 pi t) deg), R = reset.
(function () {
  const D = window.FEATHER_DATA, OFFICIAL = window.FEATHER_OFFICIAL || {};
  const NS = [4, 6, 8, 16, 32, 50, 401];
  const SPECIES = [
    { id: 'default_airy', name: 'LAB FILM', sub: 'single keratin film · Airy' },
    { id: 'default_multilayer', name: 'LAB STACK', sub: 'melanin/keratin stack · Rouard' },
    { id: 'rockdove', name: 'ROCK DOVE', sub: 'Columba livia · neck' },
    { id: 'starling', name: 'STARLING', sub: 'Sturnus vulgaris · barbule' },
    { id: 'bronzewing', name: 'BRONZEWING', sub: 'Phaps chalcoptera · wing' },
  ];
  const DEG = Math.PI / 180, DIORAMA_LINES = 448, TURNTABLE_S = 12;

  // ---------- renderer / passes ----------
  const canvas = document.getElementById('view');
  const renderer = new THREE.WebGLRenderer({ canvas, antialias: false, alpha: false, powerPreference: 'high-performance' });
  THREE.ColorManagement.enabled = false;          // feather shader writes display values itself (sRGB OETF)
  renderer.outputColorSpace = THREE.LinearSRGBColorSpace;
  const gl = renderer.getContext();
  if (!(renderer.capabilities.isWebGL2 && gl.getExtension('EXT_color_buffer_float'))) {
    document.getElementById('fatal').hidden = false;
  }
  canvas.addEventListener('webglcontextlost', (e) => { // GPU watchdog reset or driver hiccup
    e.preventDefault();
    const f = document.getElementById('fatal');
    f.innerHTML = 'The GPU reset the WebGL context (a frame took too long).<br>Reload the page; use a smaller N or window on slow GPUs.';
    f.hidden = false;
  });
  const pass = new FeatherPassJS.FeatherPass(renderer, D);
  const diorama = new DioramaJS.Diorama();
  const cam3 = new THREE.PerspectiveCamera(2 * Math.atan(D.camera.tan_half_fov) / DEG, 16 / 9, 0.05, 200);

  const rtOpts = { minFilter: THREE.NearestFilter, magFilter: THREE.NearestFilter, depthBuffer: true };
  let dioramaRT = new THREE.WebGLRenderTarget(16, 16, rtOpts);
  let featherRT = new THREE.WebGLRenderTarget(16, 16, { minFilter: THREE.NearestFilter, magFilter: THREE.NearestFilter, depthBuffer: false });

  // Fullscreen blits: diorama (opaque) then feather (premultiplied over).
  const blitScene = new THREE.Scene(), blitCam = new THREE.OrthographicCamera(-1, 1, 1, -1, 0, 1);
  const tri = new THREE.BufferGeometry();
  tri.setAttribute('position', new THREE.BufferAttribute(new Float32Array([-1, -1, 0, 3, -1, 0, -1, 3, 0]), 3));
  const blitMat = (premul) => new THREE.RawShaderMaterial({
    glslVersion: THREE.GLSL3,
    vertexShader: 'in vec3 position; out vec2 uv; void main(){ uv = position.xy * 0.5 + 0.5; gl_Position = vec4(position.xy, 0, 1); }',
    fragmentShader: 'precision highp float; uniform sampler2D map; in vec2 uv; out vec4 o; void main(){ o = texture(map, uv); }',
    uniforms: { map: { value: null } }, depthTest: false, depthWrite: false,
    transparent: premul, blending: premul ? THREE.CustomBlending : THREE.NoBlending,
    blendSrc: THREE.OneFactor, blendDst: THREE.OneMinusSrcAlphaFactor, blendSrcAlpha: THREE.OneFactor, blendDstAlpha: THREE.OneMinusSrcAlphaFactor,
  });
  const blitBg = new THREE.Mesh(tri, blitMat(false)), blitFg = new THREE.Mesh(tri, blitMat(true));
  blitBg.frustumCulled = blitFg.frustumCulled = false;
  blitScene.add(blitBg, blitFg);

  // ---------- state ----------
  const def = { eye: new THREE.Vector3(...D.camera.eye), target: new THREE.Vector3(...D.camera.target) };
  const off = def.eye.clone().sub(def.target);
  const home = { yaw: Math.atan2(off.z, off.x), pitch: Math.asin(off.y / off.length()), dist: off.length() };
  const S = {
    species: 0, nIdx: 1, grid: 'uniform', yaw: home.yaw, pitch: home.pitch, dist: home.dist,
    turntable: false, ttStart: 0, ttYaw0: home.yaw, orbit: false, orbitAngle: null,
    dirty: true, lastInteract: 0, fullQuality: false, mouse: null, gpuMs: null,
  };
  const species = () => SPECIES[S.species];
  const material = () => D.materials[species().id];
  const N = () => NS[S.nIdx];

  // viewer.cpp orbitCamera(): eye = target + (cos p cos y, sin p, cos p sin y) * distance
  // On screens narrower than 16:9 (portrait phones) the vertical FOV stays fixed, so the horizontal one shrinks:
  // move the camera back by the aspect ratio so the feather still fits the width. Display only; the official numbers
  // are the Vulkan run at 1920x1080.
  const fitK = () => (W && H ? Math.min(3.5, Math.max(1, (16 / 9) / (W / H))) : 1);
  function eye() {
    const c = Math.cos(S.pitch);
    return new THREE.Vector3(c * Math.cos(S.yaw), Math.sin(S.pitch), c * Math.sin(S.yaw)).multiplyScalar(S.dist * fitK()).add(def.target);
  }
  function lights() {
    const L = D.lights.map((l) => l.slice());
    if (S.orbitAngle !== null) { // rim light around +Y at its own radius and height (viewer.cpp displayPush)
      const r = Math.hypot(L[1][0], L[1][2]);
      L[1][0] = r * Math.cos(S.orbitAngle); L[1][2] = r * Math.sin(S.orbitAngle);
    }
    return L;
  }
  const touch = () => { S.dirty = true; S.lastInteract = performance.now(); S.fullQuality = false; };

  // ---------- sizing ----------
  let W = 0, H = 0;
  function resize() {
    const dpr = Math.min(window.devicePixelRatio || 1, 2);
    const w = Math.max(1, Math.round(canvas.clientWidth * dpr)), h = Math.max(1, Math.round(canvas.clientHeight * dpr));
    if (w === W && h === H) return;
    W = w; H = h;
    renderer.setPixelRatio(1);
    renderer.setSize(W, H, false);
    featherRT.setSize(W, H);
    dioramaRT.setSize(Math.max(1, Math.round(DIORAMA_LINES * W / H)), DIORAMA_LINES);
    cam3.aspect = W / H; cam3.updateProjectionMatrix();
    touch();
  }

  // ---------- GPU timer (EXT_disjoint_timer_query_webgl2; often disabled by browsers) ----------
  const timerExt = gl.getExtension('EXT_disjoint_timer_query_webgl2');
  let pendingQuery = null;
  function pollTimer() {
    if (!pendingQuery) return;
    if (!gl.getQueryParameter(pendingQuery, gl.QUERY_RESULT_AVAILABLE)) return;
    if (!gl.getParameter(timerExt.GPU_DISJOINT_EXT)) S.gpuMs = gl.getQueryParameter(pendingQuery, gl.QUERY_RESULT) / 1e6;
    gl.deleteQuery(pendingQuery); pendingQuery = null; updateHud();
  }

  function featherOpts(extra) {
    const f = FeatherPassJS.cameraFrame(eye(), def.target);
    return Object.assign({ name: species().id, grid: S.grid, n: N(), frame: f, fullW: W, fullH: H, lights: lights(), exposure: 3.0 }, extra);
  }

  function renderFeather() {
    // Preview (1 sample/pixel) while the view moves; the material's own supersampling (2x2) once idle.
    const G = S.fullQuality ? 0 : 1;
    renderer.setClearColor(0x000000, 0);
    const timing = timerExt && !pendingQuery;
    if (timing) { pendingQuery = gl.createQuery(); gl.beginQuery(timerExt.TIME_ELAPSED_EXT, pendingQuery); }
    pass.render(featherOpts({ mode: 0, target: featherRT, clear: true, supersample: G || undefined }));
    if (timing) gl.endQuery(timerExt.TIME_ELAPSED_EXT);
    S.dirty = false;
  }

  // ---------- live error: this view, N samples vs dense 401, linear radiance (mode 1, before exposure/tone map) ----------
  // Same metric as scripts/eval.py relative_rmse: sqrt(sum (t - r)^2 / sum r^2) over all pixels and RGB channels.
  // Rendered at 1/LIVE_DIV of the canvas size (same camera and supersampling as the material) to keep it cheap;
  // the dense image is cached per view so switching N or grid only re-renders the N-sample image.
  const LIVE_DIV = 4;
  const liveRT = new THREE.WebGLRenderTarget(1, 1, { type: THREE.FloatType, format: THREE.RGBAFormat, depthBuffer: false,
    minFilter: THREE.NearestFilter, magFilter: THREE.NearestFilter });
  // The dense image is the expensive part (a 6-layer stack x 401 wavelengths is seconds on an integrated GPU), so it
  // is rendered incrementally: a few scissor tiles per frame within FRAME_WORK, then read back once complete.
  const denseRT = new THREE.WebGLRenderTarget(1, 1, { type: THREE.FloatType, format: THREE.RGBAFormat, depthBuffer: false,
    minFilter: THREE.NearestFilter, magFilter: THREE.NearestFilter });
  const FRAME_WORK = 3e7; // wavelength x interface evaluations per frame for the dense job (~2 ms on an RTX 3050)
  const live = { key: '', value: null, ms: 0, size: [0, 0], dense: { key: '', img: null }, job: null };
  const viewKey = () => [species().id, S.grid, S.yaw.toFixed(5), S.pitch.toFixed(5), S.dist.toFixed(5), S.orbitAngle, W, H].join('|');
  function renderLinear(n, w, h) {
    liveRT.setSize(w, h);
    pass.render(featherOpts({ n, mode: 1, target: liveRT, fullW: w, fullH: h, clear: true }));
    const px = new Float32Array(w * h * 4);
    renderer.readRenderTargetPixels(liveRT, 0, 0, w, h, px);
    return px;
  }
  function updateLive() {
    if (N() === 401) { live.job = null; return; }
    const vk = viewKey(), key = vk + '|' + N();
    if (key === live.key) return;
    const w = Math.max(16, Math.round(W / LIVE_DIV)), h = Math.max(16, Math.round(H / LIVE_DIV));
    if (live.dense.key !== vk) {
      // start or continue the incremental dense render for this view
      if (!live.job || live.job.key !== vk) {
        const m = material(), G = Math.round(m.header[0][1]), layers = m.model === 1 ? Math.max(1, m.layers) : 1;
        const tile = Math.max(8, Math.floor(Math.sqrt(FRAME_WORK / (G * G * 401 * layers))));
        const tiles = [];
        for (let y = 0; y < h; y += tile) for (let x = 0; x < w; x += tile) tiles.push([x, y, Math.min(tile, w - x), Math.min(tile, h - y)]);
        denseRT.setSize(w, h);
        renderer.setRenderTarget(denseRT); renderer.setClearColor(0x000000, 1); renderer.clear(); renderer.setRenderTarget(null);
        live.job = { key: vk, w, h, tiles, next: 0, t0: performance.now() };
      }
      const job = live.job, t0 = performance.now();
      while (job.next < job.tiles.length && performance.now() - t0 < 12) {
        pass.render(featherOpts({ n: 401, mode: 1, target: denseRT, fullW: w, fullH: h, rect: job.tiles[job.next++] }));
      }
      if (job.next < job.tiles.length) { live.progress = job.next / job.tiles.length; updateHud(); return; }
      const img = new Float32Array(w * h * 4);
      renderer.readRenderTargetPixels(denseRT, 0, 0, w, h, img);
      live.dense = { key: vk, img, ms: performance.now() - job.t0 };
      live.job = null;
    }
    const t0 = performance.now();
    const t = renderLinear(N(), w, h), r = live.dense.img;
    let num = 0, den = 0;
    for (let i = 0; i < r.length; i += 4) for (let c = 0; c < 3; c++) { const d = t[i + c] - r[i + c]; num += d * d; den += r[i + c] * r[i + c]; }
    live.value = den > 0 ? Math.sqrt(num / den) : null;
    live.key = key; live.ms = performance.now() - t0; live.size = [w, h];
    updateHud();
  }

  // ---------- frame loop ----------
  let last = performance.now();
  function frame(now) {
    const dt = Math.min(0.1, (now - last) / 1000); last = now;
    resize();
    if (S.turntable) {
      const t = ((now - S.ttStart) / 1000 / TURNTABLE_S) % 1;
      S.yaw = S.ttYaw0 + 2 * Math.PI * t;
      S.pitch = (47.5 + 22.5 * Math.cos(4 * Math.PI * t)) * DEG;
      touch();
    }
    if (S.orbit) { if (S.orbitAngle === null) S.orbitAngle = Math.atan2(D.lights[1][2], D.lights[1][0]); S.orbitAngle += 1.5 * dt; touch(); } // rad/s; one turn in ~4.2 s
    if (!S.fullQuality && !S.turntable && !S.orbit && now - S.lastInteract > 180) { S.fullQuality = true; S.dirty = true; }
    if (S.dirty) { renderFeather(); probeHud(); updateHud(); }
    else if (S.fullQuality && !S.turntable && !S.orbit && !drag && now - S.lastInteract > 400) updateLive();
    pollTimer();

    const L = lights();
    diorama.update(dt, L);
    cam3.position.copy(eye()); cam3.up.set(0, 1, 0); cam3.lookAt(def.target);
    renderer.setRenderTarget(dioramaRT); renderer.setClearColor(0x000000, 1); renderer.clear();
    renderer.render(diorama.scene, cam3);
    renderer.setRenderTarget(null);
    blitBg.material.uniforms.map.value = dioramaRT.texture;
    blitFg.material.uniforms.map.value = featherRT.texture;
    renderer.autoClear = true;
    renderer.render(blitScene, blitCam);
    requestAnimationFrame(frame);
  }

  // ---------- probe: peak wavelength of the key-light reflectance at the cursor (or frame centre) ----------
  const hud = (id) => document.getElementById(id);
  let probeAt = 0;
  function probePixel(clientX, clientY) {
    const r = canvas.getBoundingClientRect();
    return [Math.floor((clientX - r.left) * W / r.width), Math.floor((clientY - r.top) * H / r.height)];
  }
  function probe(px, py) {
    const p = pass.probe(featherOpts({}), px, py);
    if (p.hit < 0.25) return null; // background
    if (p.hit < 0.75) return { rachis: true };
    return Object.assign(p, Spectral.curve(material(), p.cosKey, p.thicknessScale));
  }
  // Display colour of a single wavelength from the renderer's own dense table (CIE 1931 -> linear sRGB weights).
  function lambdaColor(l) {
    const row = D.dense401[Math.max(0, Math.min(400, Math.round(l - 380)))];
    let [r, g, b] = [row[1], row[2], row[3]].map((v) => Math.max(0, v));
    const m = Math.max(r, g, b) || 1;
    const oetf = (c) => (c <= 0.0031308 ? 12.92 * c : 1.055 * Math.pow(c, 1 / 2.4) - 0.055);
    return `rgb(${[r, g, b].map((c) => Math.round(255 * oetf(c / m))).join(',')})`;
  }
  // Colour of the whole reflected spectrum R(lambda) at one angle (illuminant E, dense 401 weights), brightness
  // normalised so the hue is readable. A mix like purple (red + blue peaks) cannot come from one peak wavelength.
  function reflectColor(m, cosTheta) {
    const R = Spectral.reflectanceFunction(m, cosTheta, 1);
    let r = 0, g = 0, b = 0;
    for (const row of D.dense401) { const v = R(row[0]); r += v * row[1]; g += v * row[2]; b += v * row[3]; }
    [r, g, b] = [r, g, b].map((v) => Math.max(0, v));
    const k = Math.max(r, g, b) || 1;
    const oetf = (c) => (c <= 0.0031308 ? 12.92 * c : 1.055 * Math.pow(c, 1 / 2.4) - 0.055);
    return `rgb(${[r, g, b].map((c) => Math.round(255 * oetf(c / k))).join(',')})`;
  }
  function probeHud(force) {
    const now = performance.now();
    if (!force && now - probeAt < 90) return;
    probeAt = now;
    const [px, py] = S.mouse ? probePixel(S.mouse[0], S.mouse[1]) : [W >> 1, H >> 1];
    const p = probe(px, py);
    if (!p) { hud('peak').textContent = '---'; hud('peakSwatch').style.background = '#222'; hud('probeWhere').textContent = 'NO FEATHER'; return; }
    if (p.rachis) { hud('peak').textContent = '---'; hud('peakSwatch').style.background = '#3a2a1a'; hud('probeWhere').textContent = 'RACHIS (no film)'; return; }
    hud('peak').textContent = p.peak;
    hud('peakSwatch').style.background = lambdaColor(p.peak);
    hud('probeWhere').textContent = `${S.mouse ? 'CURSOR' : 'CENTRE'} · θd ${(Math.acos(Math.min(1, p.cosKey)) / DEG).toFixed(1)}°`;
  }

  // ---------- HUD ----------
  function officialFor(id, grid, n) {
    const e = OFFICIAL[id] && OFFICIAL[id][grid] && OFFICIAL[id][grid][String(n)];
    return e ? e.rel_rmse : null;
  }
  function updateHud() {
    const sp = species(), n = N();
    hud('spName').textContent = sp.name;
    hud('spSub').textContent = sp.sub;
    hud('nVal').textContent = n === 401 ? '401' : String(n);
    hud('gridVal').textContent = n === 401 ? 'DENSE 1 nm' : S.grid.toUpperCase();
    const e = n === 401 ? 0 : officialFor(sp.id, S.grid, n);
    hud('errVal').textContent = n === 401 ? 'REFERENCE' : e === null ? 'n/a' : (100 * e).toFixed(e < 0.001 ? 3 : 2) + ' %';
    // error bars: log scale, full at 20 %, empty at 0.01 %; green <= 1 %, yellow <= 5 % (project target), red above
    const bar = (id, err) => {
      const fill = err === null || err <= 0 ? 0 : Math.max(0, Math.min(1, (Math.log10(err) + 4) / (Math.log10(0.2) + 4)));
      hud(id).style.width = (100 * fill).toFixed(1) + '%';
      hud(id).className = 'bar-fill ' + (err !== null && err > 0.05 ? 'bad' : err !== null && err > 0.01 ? 'mid' : 'good');
    };
    const pct = (v) => (100 * v).toFixed(v < 0.001 ? 3 : 2) + ' %';
    bar('errBar', n === 401 ? null : e);
    const liveKey = viewKey() + '|' + n, fresh = live.key === liveKey;
    hud('liveVal').textContent = n === 401 ? 'REFERENCE' : fresh && live.value !== null ? pct(live.value) : '...';
    bar('liveBar', n === 401 || !fresh ? null : live.value);
    const measuring = live.job && live.job.key === viewKey();
    hud('liveNote').textContent = n === 401 ? 'dense 401 is the reference itself'
      : fresh ? `this view at ${live.size[0]}×${live.size[1]} in your browser (dense ${(live.dense.ms / 1000).toFixed(1)} s)`
      : measuring ? `rendering dense 401… ${Math.round(100 * live.progress)} %` : 'measuring when the view is still…';
    hud('gpuVal').textContent = S.gpuMs === null ? (timerExt ? '...' : 'n/a') : S.gpuMs.toFixed(2) + ' ms';
    hud('quality').textContent = S.fullQuality ? 'FULL 2×2' : 'PREVIEW 1×1';
    hud('modeTT').classList.toggle('on', S.turntable);
    hud('modeOrbit').classList.toggle('on', S.orbit);
    document.querySelectorAll('.card').forEach((c, i) => c.classList.toggle('sel', i === S.species));
    document.querySelectorAll('.nbtn').forEach((c, i) => c.classList.toggle('sel', i === S.nIdx));
    document.querySelectorAll('.gbtn').forEach((c) => c.classList.toggle('sel', c.dataset.grid === S.grid));
  }

  // Portrait: a 16x16 pixel gem whose facets are the species' reflected colour at 0 deg (upper facets) and 45 deg
  // (lower facets) incidence, from the JS port of the reflectance. Upscaled with image-rendering: pixelated.
  function gem(c0, c45) {
    const cv = document.createElement('canvas'); cv.width = cv.height = 16;
    const g = cv.getContext('2d'), shade = (css, k) => { const m = css.match(/\d+/g).map(Number); return `rgb(${m.map((v) => Math.round(Math.min(255, v * k))).join(',')})`; };
    for (let y = 0; y < 16; y++) for (let x = 0; x < 16; x++) {
      const dx = x - 7.5, dy = y - 7.5, d = Math.abs(dx) + Math.abs(dy) * 1.1;
      if (d > 8.2) continue;
      let c;
      if (d > 7.0) c = '#0b0d18';                                   // outline
      else if (dy < -1.5) c = dx < 0 ? shade(c0, 1.25) : shade(c0, 0.95);   // crown facets
      else if (dy < 0.5) c = dx < 0 ? shade(c0, 1.05) : shade(c45, 0.9);    // girdle
      else c = dx < 0 ? shade(c45, 0.9) : shade(c45, 0.6);                  // pavilion facets
      g.fillStyle = c; g.fillRect(x, y, 1, 1);
    }
    g.fillStyle = '#fff'; g.fillRect(4, 4, 2, 1); g.fillRect(4, 5, 1, 1); // glint
    return `url(${cv.toDataURL()})`;
  }
  function portraits() {
    const box = hud('cards');
    SPECIES.forEach((sp, i) => {
      const m = D.materials[sp.id];
      const c0 = Spectral.curve(m, 1.0, 1).peak, c45 = Spectral.curve(m, Math.cos(45 * DEG), 1).peak;
      const el = document.createElement('button');
      el.className = 'pbtn card';
      el.innerHTML = `<span class="gem" style="background-image:${gem(reflectColor(m, 1.0), reflectColor(m, Math.cos(45 * DEG)))}"></span>
        <span class="cname">${sp.name}</span><span class="ckey">${i + 1}</span>`;
      el.title = `${sp.sub} — peak ${c0} nm at 0°, ${c45} nm at 45°`;
      el.onclick = () => selectSpecies(i);
      box.appendChild(el);
    });
    const nb = hud('nButtons');
    NS.forEach((n, i) => {
      const b = document.createElement('button'); b.className = 'pbtn nbtn'; b.textContent = n;
      b.onclick = () => { S.nIdx = i; touch(); updateHud(); closeSpectrum(); };
      nb.appendChild(b);
    });
    document.querySelectorAll('.gbtn').forEach((b) => (b.onclick = () => { S.grid = b.dataset.grid; touch(); updateHud(); closeSpectrum(); }));
  }
  function selectSpecies(i) {
    S.species = (i + SPECIES.length) % SPECIES.length;
    diorama.setPalette(species().id);
    pass.material(species().id); // compile now (first use per material)
    touch(); updateHud(); closeSpectrum();
    const icon = document.querySelectorAll('.card .gem')[S.species];
    if (icon) hud('plateIcon').style.backgroundImage = icon.style.backgroundImage;
    const t = hud('banner'); t.textContent = species().name; t.classList.remove('show'); void t.offsetWidth; t.classList.add('show');
  }

  // ---------- spectrum popup (click on the feather) ----------
  function closeSpectrum() { hud('spectrum').hidden = true; }
  function openSpectrum(clientX, clientY) {
    const [px, py] = probePixel(clientX, clientY);
    const p = probe(px, py);
    if (!p || p.rachis) { closeSpectrum(); return; }
    const w = 380, h = 190, l0 = 380, l1 = 780, top = Math.max(0.05, Math.max(...p.val) * 1.1);
    const X = (l) => 34 + (w - 44) * (l - l0) / (l1 - l0), Y = (r) => h - 26 - (h - 40) * r / top;
    const n = N();
    const rows = pass.table(species().id, S.grid).rows(n);
    let svg = `<svg viewBox="0 0 ${w} ${h}" width="${w}" height="${h}">`;
    for (let l = 400; l <= 760; l += 20) svg += `<rect x="${X(l - 10)}" y="${h - 24}" width="${X(l + 10) - X(l - 10)}" height="6" fill="${lambdaColor(l)}"/>`;
    if (n !== 401) for (const r of rows) svg += `<line x1="${X(r[0])}" x2="${X(r[0])}" y1="14" y2="${h - 26}" class="smp"/><circle cx="${X(r[0])}" cy="${Y(p.R(r[0]))}" r="3.2" class="smpdot"/>`;
    svg += `<polyline class="curve" points="${p.lam.map((l, i) => `${X(l).toFixed(1)},${Y(p.val[i]).toFixed(1)}`).join(' ')}"/>`;
    svg += `<line x1="${X(p.peak)}" x2="${X(p.peak)}" y1="14" y2="${h - 26}" class="pk"/>`;
    svg += `<text x="34" y="${h - 4}">380</text><text x="${w - 36}" y="${h - 4}">780 nm</text><text x="2" y="${Y(top / 1.1) + 4}">${(top / 1.1).toFixed(2)}</text><text x="18" y="${h - 26}">0</text>`;
    svg += '</svg>';
    hud('specPlot').innerHTML = svg;
    hud('specInfo').innerHTML = `R(λ) film/stack, key light · θd ${(Math.acos(Math.min(1, p.cosKey)) / DEG).toFixed(1)}° · thickness ×${p.thicknessScale.toFixed(3)}<br>
      peak <b style="color:${lambdaColor(p.peak)}">${p.peak} nm</b> (R = ${p.peakR.toFixed(3)}) · ${n === 401 ? 'dense 401 samples' : `${n} ${S.grid} samples (dots)`}`;
    const box = hud('spectrum');
    box.hidden = false;
    box.style.left = Math.min(window.innerWidth - box.offsetWidth - 8, clientX + 14) + 'px';
    box.style.top = Math.min(window.innerHeight - box.offsetHeight - 8, Math.max(8, clientY - 40)) + 'px';
  }

  // ---------- input ----------
  let drag = null, pinch = null;
  const pts = new Map();                                     // active pointers (touch: two fingers = pinch zoom)
  const spread = () => { const [a, b] = [...pts.values()]; return Math.hypot(a[0] - b[0], a[1] - b[1]); };
  canvas.addEventListener('pointerdown', (e) => {
    pts.set(e.pointerId, [e.clientX, e.clientY]);
    try { canvas.setPointerCapture(e.pointerId); } catch (_) { /* synthetic or already released pointer */ }
    if (pts.size === 2) { pinch = { d: spread(), dist: S.dist }; drag = null; closeSpectrum(); }
    else if (pts.size === 1) drag = { x: e.clientX, y: e.clientY, moved: false };
  });
  canvas.addEventListener('pointermove', (e) => {
    if (pts.has(e.pointerId)) pts.set(e.pointerId, [e.clientX, e.clientY]);
    if (pinch && pts.size === 2) {
      S.dist = Math.max(1.8, Math.min(9, pinch.dist * pinch.d / Math.max(1, spread())));
      touch(); updateHud(); return;
    }
    if (e.pointerType !== 'touch') S.mouse = [e.clientX, e.clientY];
    if (drag) {
      const dx = e.clientX - drag.x, dy = e.clientY - drag.y;
      if (Math.abs(dx) + Math.abs(dy) > 3) drag.moved = true;
      if (drag.moved) {
        S.turntable = false;
        S.yaw += dx * 0.008; S.pitch = Math.max(5 * DEG, Math.min(85 * DEG, S.pitch + dy * 0.006));
        drag.x = e.clientX; drag.y = e.clientY; touch(); updateHud(); closeSpectrum();
      }
    } else if (!S.dirty) probeHud();
  });
  const endPointer = (e) => {
    pts.delete(e.pointerId);
    if (pinch) { if (pts.size < 2) pinch = null; drag = null; return; }
    if (e.type === 'pointerup' && drag && !drag.moved) openSpectrum(e.clientX, e.clientY);
    drag = null;
  };
  canvas.addEventListener('pointerup', endPointer);
  canvas.addEventListener('pointercancel', endPointer);
  canvas.addEventListener('pointerleave', () => { S.mouse = null; probeHud(true); });
  canvas.addEventListener('wheel', (e) => { e.preventDefault(); S.dist = Math.max(1.8, Math.min(9, S.dist * Math.exp(e.deltaY * 0.0012))); touch(); closeSpectrum(); }, { passive: false });
  window.addEventListener('keydown', (e) => {
    const k = e.key;
    if (k >= '1' && k <= '5') selectSpecies(+k - 1);
    else if (k === 'ArrowLeft' || k === 'q') selectSpecies(S.species - 1);
    else if (k === 'ArrowRight' || k === 'e') selectSpecies(S.species + 1);
    else if (k === 'ArrowUp' || k === 'w') { S.nIdx = Math.min(NS.length - 1, S.nIdx + 1); touch(); closeSpectrum(); }
    else if (k === 'ArrowDown' || k === 's') { S.nIdx = Math.max(0, S.nIdx - 1); touch(); closeSpectrum(); }
    else if (k === 'g') { S.grid = S.grid === 'uniform' ? 'optimized' : 'uniform'; touch(); closeSpectrum(); }
    else if (k === ' ') { S.orbit = !S.orbit; touch(); }
    else if (k === 't') { S.turntable = !S.turntable; S.ttStart = performance.now(); S.ttYaw0 = S.yaw; touch(); }
    else if (k === 'r') { Object.assign(S, { yaw: home.yaw, pitch: home.pitch, dist: home.dist, turntable: false, orbit: false, orbitAngle: null }); touch(); }
    else if (k === 'Escape') { closeSpectrum(); hud('about').hidden = true; }
    else if (k === 'i' || k === '?') hud('about').hidden = !hud('about').hidden;
    else if (k === 'h') document.body.classList.toggle('nohud');
    else return;
    e.preventDefault(); updateHud();
  });
  hud('specClose').onclick = closeSpectrum;
  hud('aboutClose').onclick = hud('aboutStart').onclick = () => { hud('about').hidden = true; };
  hud('modeAbout').onclick = () => { hud('about').hidden = !hud('about').hidden; };
  hud('modeTT').onclick = () => window.dispatchEvent(new KeyboardEvent('keydown', { key: 't' }));
  hud('modeOrbit').onclick = () => window.dispatchEvent(new KeyboardEvent('keydown', { key: ' ' }));
  hud('modeReset').onclick = () => window.dispatchEvent(new KeyboardEvent('keydown', { key: 'r' }));

  portraits();
  selectSpecies(0);
  const gpuName = String((gl.getExtension('WEBGL_debug_renderer_info') && gl.getParameter(0x9246)) || 'GPU');
  hud('glInfo').textContent = gpuName.replace(/^ANGLE \((.*?),\s*(.*?)(\s*\(0x[0-9a-fA-F]+\))?\s*Direct3D.*$/, '$2'); // "ANGLE (vendor, name ...)" -> name
  hud('glInfo').title = gpuName;
  requestAnimationFrame(frame);
  window.FEATHER_VIEWER = { S, probe, pass, live }; // for debugging / automated checks
})();
