// Feather pass on three.js: a fullscreen triangle with the ported shader (feather_shader.js). Mirrors
// src/renderer/feather_pass.cpp: one sample table per material and grid (N = 4/6/8/16/32/50 + dense 401), one
// shader per material (MODEL / LAYERS compile-time, like the Vulkan specialization constants), camera and lights
// as per-frame uniforms. Needs WebGL2 with float textures; readbacks need EXT_color_buffer_float.
(function () {
  const NS = [4, 6, 8, 16, 32, 50];

  // Camera frame exactly as cameraBasis() in src/core/scene.cpp: f = normalize(target - eye), r = normalize(f x up),
  // u = r x f (world +Y up).
  function cameraFrame(eye, target) {
    const f = new THREE.Vector3().subVectors(target, eye).normalize();
    const r = new THREE.Vector3().crossVectors(f, new THREE.Vector3(0, 1, 0)).normalize();
    const u = new THREE.Vector3().crossVectors(r, f);
    return { eye: eye.clone(), right: r, up: u, forward: f };
  }

  class FeatherPass {
    constructor(renderer, data) {
      this.renderer = renderer;
      this.data = data;
      this.scene = new THREE.Scene();
      this.camera = new THREE.OrthographicCamera(-1, 1, 1, -1, 0, 1);
      const geo = new THREE.BufferGeometry();
      geo.setAttribute('position', new THREE.BufferAttribute(new Float32Array([-1, -1, 0, 3, -1, 0, -1, 3, 0]), 3));
      this.mesh = new THREE.Mesh(geo, null);
      this.mesh.frustumCulled = false;
      this.scene.add(this.mesh);
      this.materials = {};   // shader per material name
      this.tables = {};      // sample texture + offsets per material|grid
      this.lights = data.lights.map((l) => l.slice());
      this.probeTarget = new THREE.WebGLRenderTarget(1, 1, { type: THREE.FloatType, format: THREE.RGBAFormat,
        minFilter: THREE.NearestFilter, magFilter: THREE.NearestFilter, depthBuffer: false });
      this.probeBuf = new Float32Array(4);
    }

    material(name) {
      if (this.materials[name]) return this.materials[name];
      const m = this.data.materials[name];
      const header = m.header.map((v) => new THREE.Vector4(v[0], v[1], v[2], v[3]));
      const mat = new THREE.RawShaderMaterial({
        glslVersion: THREE.GLSL3,
        vertexShader: FeatherShader.vertex,
        fragmentShader: FeatherShader.fragment(m.model, m.layers),
        uniforms: {
          uHeader: { value: header }, uSeed: { value: m.seed >>> 0 }, uSamples: { value: null },
          uEye: { value: new THREE.Vector3() }, uRight: { value: new THREE.Vector3() }, uUp: { value: new THREE.Vector3() },
          uForward: { value: new THREE.Vector3() }, uSize: { value: new THREE.Vector2(1, 1) },
          uOffsetPx: { value: new THREE.Vector2(0, 0) }, uFullSize: { value: new THREE.Vector2(1, 1) },
          uFirst: { value: 0 }, uCount: { value: 0 },
          uLights: { value: [new THREE.Vector4(), new THREE.Vector4()] },
          uMode: { value: 0 }, uExposure: { value: 3.0 }, uGrid: { value: Math.round(m.header[0][1]) },
        },
        depthTest: false, depthWrite: false, transparent: true,
        blending: THREE.CustomBlending, blendSrc: THREE.OneFactor, blendDst: THREE.OneMinusSrcAlphaFactor,
        blendSrcAlpha: THREE.OneFactor, blendDstAlpha: THREE.OneMinusSrcAlphaFactor,
      });
      this.materials[name] = mat;
      return mat;
    }

    // Sample table [N=4..50 for the grid, then dense 401] as a 1-row RGBA32F texture: x = lambda, yzw = weights.
    table(name, grid) {
      const key = name + '|' + grid;
      if (this.tables[key]) return this.tables[key];
      const rows = [], offsets = {};
      for (const n of NS) { offsets[n] = rows.length; rows.push(...this.data.materials[name].bases[grid][String(n)]); }
      offsets[401] = rows.length; rows.push(...this.data.dense401);
      const buf = new Float32Array(rows.length * 4);
      rows.forEach((r, i) => buf.set(r, i * 4));
      const tex = new THREE.DataTexture(buf, rows.length, 1, THREE.RGBAFormat, THREE.FloatType);
      tex.minFilter = tex.magFilter = THREE.NearestFilter;
      tex.needsUpdate = true;
      const out = { tex, offsets, rows: (n) => (n === 401 ? this.data.dense401 : this.data.materials[name].bases[grid][String(n)]) };
      this.tables[key] = out;
      return out;
    }

    // opts: {name, grid, n, frame (cameraFrame), fullW, fullH, mode, exposure, target, offset:[x,y], size:[w,h], grid G}
    render(o) {
      const mat = this.material(o.name), t = this.table(o.name, o.grid), u = mat.uniforms;
      u.uSamples.value = t.tex;
      u.uFirst.value = t.offsets[o.n];
      u.uCount.value = o.n;
      u.uEye.value.copy(o.frame.eye); u.uRight.value.copy(o.frame.right);
      u.uUp.value.copy(o.frame.up); u.uForward.value.copy(o.frame.forward);
      const size = o.size || [o.fullW, o.fullH];
      u.uSize.value.set(size[0], size[1]);
      u.uOffsetPx.value.set(o.offset ? o.offset[0] : 0, o.offset ? o.offset[1] : 0);
      u.uFullSize.value.set(o.fullW, o.fullH);
      const lights = o.lights || this.lights;
      for (let i = 0; i < 2; i++) u.uLights.value[i].set(lights[i][0], lights[i][1], lights[i][2], lights[i][3]);
      u.uMode.value = o.mode || 0;
      u.uExposure.value = o.exposure ?? 3.0;
      if (o.supersample) u.uGrid.value = o.supersample;
      else u.uGrid.value = Math.round(this.data.materials[o.name].header[0][1]);
      // Opaque passes (evaluation, probe) must not blend.
      mat.blending = (o.mode || 0) === 0 ? THREE.CustomBlending : THREE.NoBlending;
      this.mesh.material = mat;
      const r = this.renderer, prevTarget = r.getRenderTarget(), prevClear = r.autoClear;
      r.setRenderTarget(o.target || null);
      if (o.clear) r.clear();
      r.autoClear = false;
      // Split heavy draws into scissor tiles. Browsers run WebGL on top of D3D/GL with a GPU watchdog (Windows TDR,
      // ~2 s): one fullscreen draw of a dense multilayer spectrum (e.g. 11 interfaces x 401 wavelengths x 2x2
      // supersamples) can exceed it and the context is lost. Each tile is a separate, flushed draw call; the shader
      // is unchanged because gl_FragCoord stays window-relative and the viewport stays the full frame.
      const m = this.data.materials[o.name];
      const G = u.uGrid.value, layers = m.model === 1 ? Math.max(1, m.layers) : 1;
      const work = size[0] * size[1] * G * G * o.n * layers;        // ~ wavelength x interface evaluations
      const BUDGET = 1.5e8;                                          // per draw call (fullscreen airy N=50 is 4e8)
      const [w, h] = o.target ? [o.target.width, o.target.height] : [r.domElement.width, r.domElement.height];
      if (o.rect && o.target) { // caller-driven tiling (incremental rendering across frames): one scissored draw
        o.target.scissor.set(o.rect[0], o.rect[1], o.rect[2], o.rect[3]); o.target.scissorTest = true; r.setRenderTarget(o.target);
        r.render(this.scene, this.camera);
        r.getContext().flush();
        o.target.scissor.set(0, 0, w, h); o.target.scissorTest = false; r.setRenderTarget(o.target);
      } else if (work <= BUDGET) {
        r.render(this.scene, this.camera);
      } else {
        const tile = Math.max(32, Math.floor(Math.sqrt(BUDGET / (G * G * o.n * layers))));
        const gl = r.getContext();
        for (let y = 0; y < h; y += tile) for (let x = 0; x < w; x += tile) {
          const tw = Math.min(tile, w - x), th = Math.min(tile, h - y);
          // three.js copies a render target's scissor into GL state only in setRenderTarget(), so re-bind per tile.
          if (o.target) { o.target.scissor.set(x, y, tw, th); o.target.scissorTest = true; r.setRenderTarget(o.target); }
          else { r.setScissor(x, y, tw, th); r.setScissorTest(true); }
          r.render(this.scene, this.camera);
          gl.flush();
        }
        if (o.target) { o.target.scissor.set(0, 0, w, h); o.target.scissorTest = false; r.setRenderTarget(o.target); }
        else r.setScissorTest(false);
      }
      r.setRenderTarget(prevTarget);
      r.autoClear = prevClear;
    }

    // Geometry at one pixel of the full frame: {cosKey, cosRim, thicknessScale, hit: 0 | 0.5 (rachis) | 1}.
    probe(o, px, py) {
      this.render(Object.assign({}, o, { mode: 2, target: this.probeTarget, size: [1, 1], offset: [px, py], clear: true }));
      this.renderer.readRenderTargetPixels(this.probeTarget, 0, 0, 1, 1, this.probeBuf);
      const b = this.probeBuf;
      return { cosKey: b[0], cosRim: b[1], thicknessScale: b[2], hit: b[3] };
    }
  }

  window.FeatherPassJS = { FeatherPass, cameraFrame, NS };
})();
