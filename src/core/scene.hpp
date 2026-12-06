#pragma once
// Fixed evaluation scene shared by the CPU reference and (via the same numbers) the GPU shader.
//
// Geometry : a flat feather lying in the world plane y = 0 (exact ray-plane hit, no mesh). All detail
//            (outline, rachis, barbs, barbules, film-thickness variation) is a deterministic analytic
//            function of the hit point (x, z), so CPU (double) and GPU (float) evaluate the same formulas.
//            World units are arbitrary ("feather units"): the vane is ~3.8 long, ~1.5 wide.
//
// Feather frame (all in the plane y = 0, +x = towards the TIP):
//   t(x)    = (x + L) / (2 L)                                  position along the rachis, 0 = base, 1 = tip
//   zr(x)   = C t^2                (t >= 0, else 0)            curved rachis centre line
//   z'      = z - zr(x)                                        signed distance across the rachis (approx.)
//   r(t)    = r0 (1 - 0.75 t)      (t clamped to [0, 1])       rachis half width
//   W(t)    = W± sin(pi t^0.75)^0.7                            vane half width, W+ for z' > 0, W- for z' < 0
//                                                              (rounded base, pointed tip, asymmetric vane)
//   rachis region : |z'| < r(t) and -L - quill <= x <= L        (quill = bare calamus below the vane)
//   vane region   : |z'| <= W_b (per-barb length, below)
//
// Barbs (curved, chevron-like, sweeping towards the tip):
//   u(x, z) = x - |z'| (a0 + a1 t) - kappa z'^2                barb coordinate; barbs are the curves u = const
//   phi     = u / P + J vnoise(u / (3 P))                      barb phase; integer part = barb index,
//                                                              the smooth value-noise warp jitters the spacing
//   i = floor(phi), f = phi - i                                barb index and position across the barb [0, 1)
//   barb height h_b = (s P / 2 pi) sin(2 pi phi)  ->  grad h_b = s cos(2 pi phi) P dphi/du grad u
//   barb length  W_b = W(t) (1 - ragged rho_b)                 ragged outline (rho_b below)
//   tip taper    e = 1 - smooth(0.85 W_b, W_b, |z'|)           barb narrows to a point near its tip
//   coverage     c = smooth(e/2, e/2 - g, |f - 1/2|)           0 in the gaps between barbs and beyond the
//                                                              tapered tip (background shows through); continuous
// Barbules (fine striations on each barb):
//   h_bb = (sb / kb) sin(kb |z'|) * m(f),  kb = 2 pi / Pb,  m(f) = sin^2(pi f)   (fades out at barb edges)
//   (grad of m is ignored on purpose: the shading normal is a sum of slope perturbations, bump-style)
// Per-barb randomness (deterministic integer hash, seed fixed):
//   rho_b = mix(rnd(i), rnd(i + 1), smooth(1 - g', 1, f))      constant over the barb, blended inside the gap,
//                                                              so it is CONTINUOUS in (x, z): float vs double
//                                                              rounding of floor() cannot flip a pixel's colour.
//   film thickness d = d0 (1 + gL (t - 0.5)) (1 + V (2 rho_b - 1))   [nm]
// Rachis : cylinder-like shading normal across its width, NO film (d = 0 -> bare melanin Fresnel),
//          its own diffuse albedo.
// Normal : n = normalize(-dh/dx, 1, -dh/dz) with h = h_b + h_bb (vane) - planar geometry, bump-style normal.
//
// Camera   : pinhole, G x G stratified sub-pixel rays per pixel at offsets ((sx + 0.5) / G, (sy + 0.5) / G),
//            box-filtered. Same offsets on GPU, so CPU and GPU pixels still match 1:1. Pixel row 0 = TOP.
// Lights   : two isotropic point lights, spectrally flat (illuminant E), radiant intensity I [relative W/sr].
//            Irradiance at p: E = I cos(theta_i) / |light - p|^2, theta_i w.r.t. the shading normal. No shadows.
//            Key light near the camera -> small theta_d (red/magenta); rim light grazing from behind -> large theta_d.
// Output   : L(lambda) = c * f(lambda) * E  -> linear sRGB via SpectralBasis. Background (miss) = 0.
#include "core/brdf.hpp"
#include "core/spectral.hpp"
#include "core/vec3.hpp"
#include <array>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace feather {
struct Camera {
    Vec3 eye{0.0, 3.2, 1.6};
    Vec3 target{0.0, 0.0, 0.0};
    Vec3 up{0.0, 1.0, 0.0};
    double verticalFovDeg = 40.0;
    int supersampleGrid = 2;      // G: G x G rays per pixel (1 = pixel centre only)
};
struct Feather {
    // Outline / rachis (feather units)
    double halfLength = 1.75;     // L: vane spans x in [-L, L], tip at +L
    double widthPos = 0.80;       // W+ : max half width on the z' > 0 side
    double widthNeg = 0.64;       // W- : max half width on the z' < 0 side
    double rachisCurve = 0.15;    // C : rachis bend, zr = C t^2
    double rachisRadius = 0.030;  // r0 : rachis half width at the base
    double quillLength = 0.30;    // bare calamus length below the vane
    double rachisAlbedo = 0.06;   // diffuse albedo of the rachis (no film)
    // Barbs
    double barbPeriod = 0.032;    // P : mean barb spacing along u
    double barbSlope = 0.15;      // s : max barb surface slope (tilt up to atan(0.15) = 8.5 deg)
    double barbTanBase = 0.55;    // a0 : tan of barb sweep at the base   (barb angle to rachis ~ 61 deg)
    double barbTanGain = 0.45;    // a1 : extra sweep towards the tip     (~ 45 deg at the tip)
    double barbCurvature = 0.40;  // kappa : barbs bend towards the tip further out [1 / feather unit]
    double barbJitter = 0.35;     // J : spacing jitter amplitude in barb periods (< 1 keeps phi monotonic)
    double gapWidth = 0.08;       // g : fraction of a barb period on each side that fades to the gap
    // Barbules
    double barbulePeriod = 0.006; // Pb
    double barbuleSlope = 0.08;   // sb
    // Film thickness variation
    double thicknessVariation = 0.03; // V : per-barb +-3 %
    double thicknessGradient = 0.10;  // gL : +-5 % from base to tip
    double ragged = 0.10;             // per-barb shortening of the outline (ragged edge)
    std::uint32_t seed = 20261207u;   // hash seed (recorded in DECISIONS.md)
};
struct PointLight {
    Vec3 position;
    double intensity = 0.0;
};
struct Scene {
    Camera camera;
    Feather feather;
    std::array<PointLight, 2> lights{{
        {{-0.8, 3.0, 1.2}, 10.0}, // key: near the camera
        {{1.5, 0.9, -2.0}, 6.0},  // rim: low and behind the feather
    }};
    Material material;            // film.thicknessNm is d0, diffuseAlbedo is the vane's rho_d
};
Scene defaultScene();

// Species presets: barbule structure values from Yu et al. 2024 (FeatherLab), supplemental Sec. 1.1-1.3, which cite
// Nakamura 2008 (rock dove), Freyer 2021 (starling) and Xiao 2014 (bronzewing). Only the reflectance structure
// changes; the procedural feather shape, lights and camera stay the same. Refractive indices are the paper's
// dispersive formulas [Stavenga 2015] evaluated once at 550 nm and held constant over wavelength (our simplification):
//   keratin n_k = 1.532 + 5890 / 550^2 = 1.552,  melanin n_m = 1.648 + 23700 / 550^2 + j 0.56 e^{-550/270} = 1.726 + 0.073j
//   Default    : the project's own scene (keratin 1.56 film or quarter-wave stack, melanin 1.80 + 0.20j)
//   RockDove   : Airy, air / keratin cortex 595 nm / air (green neck barbules; interior air + granules -> base = air)
//   Starling   : Airy, air / keratin 320 nm / melanin (green chest barbules; melanosome layer as the base)
//   Bronzewing : multilayer, no cover (thickness not given), 6 melanin layers 99 nm separated by 5 keratin
//                gaps 100 nm, keratin substrate (red barbules; "spacing" read as the keratin gap, see DECISIONS.md)
enum class Species { Default, RockDove, Starling, Bronzewing };
Scene sceneForSpecies(Species species); // defaultScene() with the species' material
const char* speciesName(Species species);       // "default", "rockdove", "starling", "bronzewing"
Species speciesFromName(std::string_view name); // throws std::invalid_argument

// Pinhole camera frame in world space (unit vectors) and tan(verticalFov / 2). Shared by CPU rays and GPU push constants.
struct CameraBasis { Vec3 eye, right, up, forward; double tanHalf = 0.0; };
CameraBasis cameraBasis(const Camera& camera);

struct Ray { Vec3 origin, direction; };
// Ray through image-plane position (fx, fy) in PIXEL units (fx = px + 0.5 is the centre of pixel px).
Ray primaryRay(const Camera& camera, double fx, double fy, int width, int height);
// Ray through the centre of pixel (px, py).
Ray primaryRay(const Camera& camera, int px, int py, int width, int height);
// Hit distance on the plane y = 0, front side only.
std::optional<double> intersectPlane(const Ray& ray);

// Integer hash (lowbias32, Chris Wellons) and its [0, 1) float: identical bit-exact on CPU and GPU.
std::uint32_t hash32(std::uint32_t x);
double hashToUnit(std::uint32_t h); // (h >> 8) / 2^24, exactly representable in float

// Everything the shader needs at one point of the plane.
struct FeatherSample {
    bool hit = false;
    Vec3 normal{0.0, 1.0, 0.0};   // world-space shading normal (unit)
    double thicknessScale = 0.0;  // d / d0 at this point (0 on the rachis); multilayer scales every layer by it
    double thicknessNm = 0.0;     // film thickness d = d0 * thicknessScale (Airy model)
    double diffuseAlbedo = 0.0;   // rho_d
    double coverage = 0.0;        // c in [0, 1]: fraction of the point covered by keratin (gaps between barbs)
};
FeatherSample sampleFeather(const Scene& scene, double x, double z);

// Linear RGB image, float32, row-major, row 0 = top.
struct Image {
    int width = 0, height = 0;
    std::vector<float> rgb; // size = width * height * 3
};
Rgb shadePoint(const Scene& scene, const SpectralBasis& basis, const Ray& ray);
Rgb shadePixel(const Scene& scene, const SpectralBasis& basis, int px, int py, int width, int height);
// Rows are distributed across threads; every pixel is independent, so output is thread-count invariant.
Image renderImage(const Scene& scene, const SpectralBasis& basis, int width, int height, unsigned threads);
}
