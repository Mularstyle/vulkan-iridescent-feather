# Dependency provenance

Only dependencies needed by the Week 1 code are fetched. Upstream license files remain in the downloaded source under `build/<configuration>/_deps/`.

| Dependency | Version / immutable commit | License | Archive SHA-256 |
| --- | --- | --- | --- |
| [GLFW](https://github.com/glfw/glfw) | 3.4 / `7b6aead9fb88b3623e3b3725ebb42670cbe4c579` | zlib/libpng | `169d49096e339caabbc12e1762273c5cb9130a535a282ba46cf5c14ab6e55694` |
| [vk-bootstrap](https://github.com/charles-lunarg/vk-bootstrap) | v1.3.290 / `5836b6cb94bb42102757d13e0cdeacda9df5f0d4` | MIT | `fa11c46f7060c783a8e539a18f43db93ff76f304d096439d4413139c33a9c4ad` |

Vulkan headers, loader and validation tools come from the separately installed LunarG Vulkan SDK and GPU driver. Their notices remain with those installations. No SDK installer or driver binary is redistributed here.

Offline evaluation uses [FLIP](https://github.com/NVlabs/flip) through the pinned `flip-evaluator==1.7` Python package (BSD 3-Clause). Cite the LDR-FLIP paper when using its evaluation results; retain applicable notices if distributing dependency binaries.

No FeatherLab code, parameter/noise binaries, paper PDF, original figures or photographs are included. Research references in the README are citations, not bundled assets. Future binary distribution must include dependency notices; no binary release is part of this scaffold.
