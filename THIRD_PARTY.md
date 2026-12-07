# Dependency provenance

Only dependencies needed by the Week 1 code are fetched. Upstream license files remain in the downloaded source under `build/<configuration>/_deps/`.

| Dependency | Version / immutable commit | License | Archive SHA-256 |
| --- | --- | --- | --- |
| [GLFW](https://github.com/glfw/glfw) | 3.4 / `7b6aead9fb88b3623e3b3725ebb42670cbe4c579` | zlib/libpng | `169d49096e339caabbc12e1762273c5cb9130a535a282ba46cf5c14ab6e55694` |
| [vk-bootstrap](https://github.com/charles-lunarg/vk-bootstrap) | v1.3.290 / `5836b6cb94bb42102757d13e0cdeacda9df5f0d4` | MIT | `fa11c46f7060c783a8e539a18f43db93ff76f304d096439d4413139c33a9c4ad` |

Vulkan headers, loader and validation tools come from the separately installed LunarG Vulkan SDK and GPU driver. Their notices remain with those installations. No SDK installer or driver binary is redistributed here.

Offline evaluation uses [FLIP](https://github.com/NVlabs/flip) through the pinned `flip-evaluator==1.7` Python package (BSD 3-Clause). Cite the LDR-FLIP paper when using its evaluation results; retain applicable notices if distributing dependency binaries.

## Web viewer (`web/`)

| Dependency | Version | License | How it is used | Integrity |
| --- | --- | --- | --- | --- |
| [three.js](https://github.com/mrdoob/three.js) | r160 (`0.160.0`), `build/three.min.js` | MIT | Vendored as `web/vendor/three.min.js` (downloaded from cdnjs; the file keeps its `@license` header) | SHA-256 `170c6789f43217c96b3170f4b42fafe135de7f7cd48497a4218f9757ee1d49fa`; matches cdnjs SRI `sha512-vnmn/Qqn…mU8+tA==` |
| [Press Start 2P](https://fonts.google.com/specimen/Press+Start+2P) | Google Fonts | SIL OFL 1.1 | HUD font, loaded at runtime from Google Fonts (not bundled; falls back to a monospace font offline) | — |
| [VT323](https://fonts.google.com/specimen/VT323) | Google Fonts | SIL OFL 1.1 | HUD body font, loaded at runtime from Google Fonts (not bundled) | — |

Loading the fonts sends the visitor's IP address to Google. `web/data/*.js` is generated from this repository's own renderer (`scripts/web_data.py`), not third-party data.

No FeatherLab code, parameter/noise binaries, paper PDF, original figures or photographs are included. Research references in the README are citations, not bundled assets. Future binary distribution must include dependency notices; no binary release is part of this scaffold.
