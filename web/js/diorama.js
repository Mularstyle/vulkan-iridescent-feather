// Low-poly PS2-style forest clearing around the feather. Everything is procedural (three.js primitives, flat shading,
// vertex colours, fog); it is drawn into a 448-line render target and upscaled with nearest filtering. It is decoration
// only: the feather itself is the ported spectral shader drawn on top at full resolution.
// The feather lies in the plane y = 0 (x in [-2.05, 1.75], |z| < 0.9); the stump top sits just below it.
(function () {
  const PALETTES = {
    default_airy:       { skyTop: 0x6fb3cf, skyLow: 0xe8dcaa, fog: 0xc9d6b0, ground: [0x5f8a3a, 0x7a9a3f, 0x4c7431], dirt: 0xb98a4e, leaf: [0x4f8f3a, 0x77b04a, 0x2f6b34], hemiSky: 0xfff3d6, hemiGround: 0x4a5a2a },
    default_multilayer: { skyTop: 0x2f6f8f, skyLow: 0x9fd3c7, fog: 0x8fbfb4, ground: [0x3f7a55, 0x56915c, 0x2f6047], dirt: 0x8f7a58, leaf: [0x2f8a6a, 0x4fae7c, 0x226048], hemiSky: 0xd8f4ff, hemiGround: 0x2a4a3a },
    rockdove:           { skyTop: 0x7c8a9c, skyLow: 0xc9ccc8, fog: 0xb4b9b6, ground: [0x6a7a5a, 0x7d8a66, 0x56654a], dirt: 0x9a8f80, leaf: [0x5a7a4f, 0x7a9468, 0x44603e], hemiSky: 0xe6eaf0, hemiGround: 0x4a4e48 },
    starling:           { skyTop: 0x7fc3e6, skyLow: 0xf0f2b8, fog: 0xd8e8b0, ground: [0x6f9e3c, 0x93b84a, 0x557f2e], dirt: 0xc09a5a, leaf: [0x6aa83e, 0x9ccc58, 0x3f7a2c], hemiSky: 0xfffbe0, hemiGround: 0x506a2a },
    bronzewing:         { skyTop: 0xd88a4a, skyLow: 0xf6d38a, fog: 0xe8bf86, ground: [0x8a7a3e, 0xa48a48, 0x6e6232], dirt: 0xc4844a, leaf: [0x7a8a4a, 0x9aa25a, 0x5a6a38], hemiSky: 0xffe0b8, hemiGround: 0x6a4a2a },
  };

  // Deterministic pseudo-random numbers so the clearing looks the same on every load.
  let seed = 7;
  const rnd = () => ((seed = (seed * 16807) % 2147483647) - 1) / 2147483646;

  function colorize(geo, pick) { // per-face flat colours (non-indexed geometry: 3 vertices per face)
    const g = geo.index ? geo.toNonIndexed() : geo;
    const pos = g.attributes.position, col = new Float32Array(pos.count * 3), c = new THREE.Color();
    for (let f = 0; f < pos.count; f += 3) {
      const y = (pos.getY(f) + pos.getY(f + 1) + pos.getY(f + 2)) / 3;
      c.set(pick(f / 3, y));
      for (let k = 0; k < 3; k++) col.set([c.r, c.g, c.b], (f + k) * 3);
    }
    g.setAttribute('color', new THREE.BufferAttribute(col, 3));
    g.computeVertexNormals();
    return g;
  }
  const mat = () => new THREE.MeshLambertMaterial({ vertexColors: true, flatShading: true });
  // Vertex jitter keyed on the vertex POSITION, not its index: primitives duplicate vertices at seams, caps and
  // (non-indexed) faces, so an index-based offset tears the mesh apart. Same position -> same offset -> watertight.
  // yAmount defaults to amount; pass 0 to keep flat caps flat.
  const jitter = (geo, amount, yAmount = amount) => {
    const p = geo.attributes.position, salt = rnd() * 1000;
    const h = (x, y, z, k) => { const s = Math.sin(x * 127.1 + y * 311.7 + z * 74.7 + k * 19.3 + salt) * 43758.5453; return s - Math.floor(s) - 0.5; };
    for (let i = 0; i < p.count; i++) {
      const x = Math.round(p.getX(i) * 1e4) / 1e4, y = Math.round(p.getY(i) * 1e4) / 1e4, z = Math.round(p.getZ(i) * 1e4) / 1e4;
      p.setXYZ(i, p.getX(i) + h(x, y, z, 1) * amount, p.getY(i) + h(x, y, z, 2) * yAmount, p.getZ(i) + h(x, y, z, 3) * amount);
    }
    return geo;
  };

  class Diorama {
    constructor() {
      this.scene = new THREE.Scene();
      this.palette = PALETTES.default_airy;
      this.group = new THREE.Group();
      this.scene.add(this.group);
      this.hemi = new THREE.HemisphereLight(0xffffff, 0x444444, 1.1);
      this.scene.add(this.hemi);
      this.key = new THREE.PointLight(0xfff2dc, 2.2, 0, 0.6);
      this.rim = new THREE.PointLight(0xffe2b8, 1.6, 0, 0.6);
      this.scene.add(this.key, this.rim);
      this.leaves = [];
      this.build();
    }

    build() {
      const P = this.palette;
      this.group.clear();
      seed = 7;
      // sky dome: vertex colours from horizon to zenith
      const sky = new THREE.SphereGeometry(60, 12, 8);
      const sp = sky.attributes.position, sc = new Float32Array(sp.count * 3), top = new THREE.Color(P.skyTop), low = new THREE.Color(P.skyLow), c = new THREE.Color();
      for (let i = 0; i < sp.count; i++) { c.copy(low).lerp(top, Math.max(0, sp.getY(i) / 60)); sc.set([c.r, c.g, c.b], i * 3); }
      sky.setAttribute('color', new THREE.BufferAttribute(sc, 3));
      this.group.add(new THREE.Mesh(sky, new THREE.MeshBasicMaterial({ vertexColors: true, side: THREE.BackSide, fog: false })));
      // ground: jittered low-poly disc with a dirt patch around the stump
      const ground = jitter(new THREE.CircleGeometry(40, 28, 0, Math.PI * 2).rotateX(-Math.PI / 2), 0.0, 0.5);
      const gnd = colorize(ground, (f) => P.ground[f % 3]);
      const groundMesh = new THREE.Mesh(gnd, mat()); groundMesh.position.y = -1.6;
      this.group.add(groundMesh);
      const dirt = colorize(new THREE.CircleGeometry(4.2, 9).rotateX(-Math.PI / 2), (f) => (f % 2 ? P.dirt : new THREE.Color(P.dirt).multiplyScalar(0.85).getHex()));
      const dirtMesh = new THREE.Mesh(dirt, mat()); dirtMesh.position.y = -1.55; this.group.add(dirtMesh);
      // stump pedestal (top just below the feather plane)
      // Dark weathered wood: a dark backdrop keeps the thin-film colours readable (the film reflects only a few %).
      const stump = colorize(jitter(new THREE.CylinderGeometry(2.45, 2.9, 1.6, 10, 2, false), 0.06, 0),
        (f, y) => (y > 0.75 ? 0x2e2219 : (f % 3 ? 0x4a3322 : 0x3c2a1c)));
      const stumpMesh = new THREE.Mesh(stump, mat()); stumpMesh.position.y = -0.83; this.group.add(stumpMesh);
      for (let k = 0; k < 5; k++) { // growth rings on the cut face
        const r0 = 0.35 + k * 0.42;
        const ring = colorize(new THREE.RingGeometry(r0, r0 + 0.12, 10).rotateX(-Math.PI / 2), () => (k % 2 ? 0x3d2d20 : 0x47352a));
        const rm = new THREE.Mesh(ring, mat()); rm.position.y = -0.026; this.group.add(rm);
      }
      // blob shadow under the feather (PS2-style)
      const blob = new THREE.Mesh(new THREE.CircleGeometry(1, 16).rotateX(-Math.PI / 2),
        new THREE.MeshBasicMaterial({ color: 0x000000, transparent: true, opacity: 0.32, depthWrite: false }));
      blob.scale.set(2.0, 1, 0.75); blob.position.set(-0.15, -0.02, 0.08); this.group.add(blob);
      // moss on the stump rim
      for (let i = 0; i < 9; i++) {
        const a = (i / 9) * Math.PI * 2 + rnd() * 0.4;
        const m = new THREE.Mesh(colorize(new THREE.IcosahedronGeometry(0.35 + rnd() * 0.25, 0), (f) => P.leaf[f % 3]), mat());
        m.position.set(Math.cos(a) * 2.55, -0.45 - rnd() * 0.5, Math.sin(a) * 2.55); m.scale.y = 0.55; this.group.add(m);
      }
      // trees: trunk + two canopy blobs, ring around the clearing
      for (let i = 0; i < 11; i++) {
        const a = (i / 11) * Math.PI * 2 + rnd() * 0.3, r = 8 + rnd() * 5;
        const tree = new THREE.Group();
        const trunk = colorize(jitter(new THREE.CylinderGeometry(0.35, 0.6, 6, 6), 0.1), (f) => (f % 2 ? 0x5a3f28 : 0x4a3220));
        const t = new THREE.Mesh(trunk, mat()); t.position.y = 1.4; tree.add(t);
        for (let k = 0; k < 2; k++) {
          const crown = colorize(jitter(new THREE.IcosahedronGeometry(2.2 - k * 0.5, 0), 0.4), (f) => P.leaf[(f + k) % 3]);
          const cm = new THREE.Mesh(crown, mat()); cm.position.set((rnd() - 0.5), 4.6 + k * 1.6, (rnd() - 0.5)); tree.add(cm);
        }
        tree.position.set(Math.cos(a) * r, -1.6, Math.sin(a) * r);
        tree.rotation.y = rnd() * 6;
        this.group.add(tree);
      }
      // big fan plants and rocks at the edge of the clearing
      for (let i = 0; i < 7; i++) {
        const a = (i / 7) * Math.PI * 2 + 0.3, r = 4.6 + rnd() * 1.2;
        const plant = new THREE.Group();
        for (let k = 0; k < 6; k++) {
          const leaf = new THREE.BufferGeometry();
          const len = 1.3 + rnd() * 0.8, wid = 0.28;
          leaf.setAttribute('position', new THREE.BufferAttribute(new Float32Array([0, 0, 0, wid, len * 0.45, 0.1, 0, len, 0.25,
            0, 0, 0, 0, len, 0.25, -wid, len * 0.45, 0.1]), 3));
          const lm = new THREE.Mesh(colorize(leaf, (f) => P.leaf[(k + f) % 3]), new THREE.MeshLambertMaterial({ vertexColors: true, flatShading: true, side: THREE.DoubleSide }));
          lm.rotation.set(-0.5 - rnd() * 0.4, (k / 6) * Math.PI * 2, 0);
          plant.add(lm);
        }
        plant.position.set(Math.cos(a) * r, -1.55, Math.sin(a) * r);
        this.group.add(plant);
        const rock = new THREE.Mesh(colorize(jitter(new THREE.DodecahedronGeometry(0.45 + rnd() * 0.3, 0), 0.12), (f) => (f % 2 ? 0x8a8c88 : 0x9fa29c)), mat());
        rock.position.set(Math.cos(a + 0.45) * (r + 0.6), -1.45, Math.sin(a + 0.45) * (r + 0.6));
        this.group.add(rock);
      }
      // falling leaves (animated in update)
      this.leaves = [];
      for (let i = 0; i < 26; i++) {
        const g = new THREE.PlaneGeometry(0.16, 0.24);
        const m = new THREE.Mesh(colorize(g, () => P.leaf[i % 3]), new THREE.MeshLambertMaterial({ vertexColors: true, side: THREE.DoubleSide, flatShading: true }));
        m.userData = { r: 3 + rnd() * 6, a: rnd() * 6.28, y: rnd() * 7, speed: 0.25 + rnd() * 0.35, spin: 1 + rnd() * 2 };
        this.leaves.push(m); this.group.add(m);
      }
      this.scene.fog = new THREE.Fog(P.fog, 9, 34);
      this.hemi.color.set(P.hemiSky); this.hemi.groundColor.set(P.hemiGround);
    }

    setPalette(name) { this.palette = PALETTES[name] || PALETTES.default_airy; this.build(); }

    // lights: the renderer's two point lights [x, y, z, intensity]; the clearing is lit from the same positions.
    update(dt, lights) {
      this.key.position.set(lights[0][0], lights[0][1], lights[0][2]);
      this.rim.position.set(lights[1][0], lights[1][1], lights[1][2]);
      for (const m of this.leaves) {
        const u = m.userData;
        u.y -= u.speed * dt; u.a += 0.15 * dt;
        if (u.y < -1.5) u.y = 6 + rnd() * 2;
        m.position.set(Math.cos(u.a) * u.r, u.y, Math.sin(u.a) * u.r);
        m.rotation.set(u.y * u.spin, u.a * 2, u.y * 0.7);
      }
    }
  }

  window.DioramaJS = { Diorama, PALETTES };
})();
