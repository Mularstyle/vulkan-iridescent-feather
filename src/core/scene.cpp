#include "core/scene.hpp"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <numbers>
#include <stdexcept>
#include <thread>

namespace feather {
namespace {
constexpr double kPi = std::numbers::pi;
// Hermite smoothstep, written out so the shader uses the identical formula (GLSL smoothstep needs e0 < e1).
double smooth(double e0, double e1, double x) {
    const double t = std::clamp((x - e0) / (e1 - e0), 0.0, 1.0);
    return t * t * (3.0 - 2.0 * t);
}
// Random value in [0, 1) for integer lattice index i on one side of the rachis, in one stream (salt).
double latticeRandom(std::int64_t i, std::uint32_t side, std::uint32_t salt) {
    // uint32 wrap-around of a negative index matches GLSL uint(int) (two's complement).
    const std::uint32_t key = static_cast<std::uint32_t>(i) * 2u + side;
    return hashToUnit(hash32(key ^ salt));
}
constexpr std::uint32_t kWarpSalt = 0x9E3779B9u; // added to the seed for the spacing-jitter stream
}

Scene defaultScene() { return Scene{}; }

std::uint32_t hash32(std::uint32_t x) {
    x ^= x >> 16; x *= 0x7feb352du;
    x ^= x >> 15; x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}
double hashToUnit(std::uint32_t h) { return static_cast<double>(h >> 8) * (1.0 / 16777216.0); }

CameraBasis cameraBasis(const Camera& cam) {
    // forward f = towards the target, right r = f x worldUp, up u = r x f (right-handed, world +Y up).
    CameraBasis b;
    b.eye = cam.eye;
    b.forward = normalize(cam.target - cam.eye);
    b.right = normalize(cross(b.forward, cam.up));
    b.up = cross(b.right, b.forward);
    b.tanHalf = std::tan(cam.verticalFovDeg * kPi / 360.0);
    return b;
}

Ray primaryRay(const Camera& cam, double fx, double fy, int width, int height) {
    const CameraBasis b = cameraBasis(cam);
    const double aspect = static_cast<double>(width) / height;
    // Pixel-space position -> image plane at distance 1. +x right, +y up (fy grows downward).
    const double x = (2.0 * fx / width - 1.0) * b.tanHalf * aspect;
    const double y = (1.0 - 2.0 * fy / height) * b.tanHalf;
    return {b.eye, normalize(b.forward + b.right * x + b.up * y)};
}
Ray primaryRay(const Camera& cam, int px, int py, int width, int height) {
    return primaryRay(cam, px + 0.5, py + 0.5, width, height);
}

std::optional<double> intersectPlane(const Ray& ray) {
    // Plane y = 0, front side only (ray must travel downward).
    if (ray.direction.y >= -1e-12 || ray.origin.y <= 0.0) return std::nullopt;
    return -ray.origin.y / ray.direction.y;
}

FeatherSample sampleFeather(const Scene& scene, double x, double z) {
    const Feather& F = scene.feather;
    const double L = F.halfLength;
    FeatherSample out;
    // ---- feather frame ----
    const double t = (x + L) / (2.0 * L);              // 0 = base, 1 = tip
    const double tc = std::clamp(t, 0.0, 1.0);
    const double tz = std::max(t, 0.0);
    const double zr = F.rachisCurve * tz * tz;         // rachis centre line z
    const double dzr = F.rachisCurve * tz / L;         // d zr / dx  (dt/dx = 1 / 2L)
    const double zp = z - zr;                          // z' : across the rachis

    // ---- rachis (and quill): cylinder-like normal across its width, no film ----
    if (x >= -L - F.quillLength && x <= L) {
        const double r = F.rachisRadius * (1.0 - 0.75 * tc);
        if (std::abs(zp) < r) {
            const double q = 0.9 * zp / r;                                    // sin of the tilt across the rachis
            const Vec3 across = normalize(Vec3{-dzr, 0.0, 1.0});              // in-plane, perpendicular to the rachis
            out.hit = true;
            out.normal = normalize(across * q + Vec3{0.0, 1.0, 0.0} * std::sqrt(1.0 - q * q));
            out.thicknessScale = 0.0;
            out.thicknessNm = 0.0;
            out.diffuseAlbedo = F.rachisAlbedo;
            out.coverage = 1.0;
            return out;
        }
    }
    if (t <= 0.0 || t >= 1.0) return out;

    // ---- outline: W(t) = W+- sin(pi t^0.75)^0.7 ----
    const std::uint32_t side = zp >= 0.0 ? 0u : 1u;
    const double sgn = zp >= 0.0 ? 1.0 : -1.0;
    const double a = std::abs(zp);
    const double width = (side == 0u ? F.widthPos : F.widthNeg) * std::pow(std::sin(kPi * std::pow(t, 0.75)), 0.7);
    if (a > width) return out;

    // ---- barb coordinate u and its gradient (d/dx, d/dz) ----
    const double tanSweep = F.barbTanBase + F.barbTanGain * t;
    const double u = x - a * tanSweep - F.barbCurvature * zp * zp;
    const double k = sgn * tanSweep + 2.0 * F.barbCurvature * zp;           // -du/dz
    const double dudx = 1.0 - a * F.barbTanGain / (2.0 * L) + k * dzr;
    const double dudz = -k;

    // ---- barb phase with smooth spacing jitter: phi = u/P + J vnoise(u / 3P) ----
    const double P = F.barbPeriod;
    const double xn = u / (3.0 * P);
    const double j = std::floor(xn), fn = xn - j;
    const double w0 = 2.0 * latticeRandom(static_cast<std::int64_t>(j), side, F.seed + kWarpSalt) - 1.0;
    const double w1 = 2.0 * latticeRandom(static_cast<std::int64_t>(j) + 1, side, F.seed + kWarpSalt) - 1.0;
    const double warp = w0 + (w1 - w0) * fn * fn * (3.0 - 2.0 * fn);
    const double warpDeriv = (w1 - w0) * 6.0 * fn * (1.0 - fn);           // d warp / d xn
    const double phi = u / P + F.barbJitter * warp;
    const double dphidu = (1.0 + F.barbJitter * warpDeriv / 3.0) / P;
    const double i = std::floor(phi), f = phi - i;                          // barb index, position across barb

    // ---- per-barb random value, blended inside the gap so it is continuous ----
    const double g = F.gapWidth;
    const double rho0 = latticeRandom(static_cast<std::int64_t>(i), side, F.seed);
    const double rho1 = latticeRandom(static_cast<std::int64_t>(i) + 1, side, F.seed);
    const double rho = rho0 + (rho1 - rho0) * smooth(1.0 - g, 1.0, f);
    const double barbEnd = width * (1.0 - F.ragged * rho);                  // ragged outline: per-barb length
    if (a > barbEnd) return out;
    // Barb tip taper: over the last 15 % of its length the barb narrows to a point (e: 1 -> 0).
    const double e = 1.0 - smooth(0.85 * barbEnd, barbEnd, a);

    // ---- slopes: barb ridge + barbule striations ----
    const double barb = F.barbSlope * std::cos(2.0 * kPi * f) * P * dphidu; // dh_b/du (cos periodic: f instead of phi)
    const double sinPf = std::sin(kPi * f);
    const double barbulePhase = 2.0 * kPi * (a / F.barbulePeriod - std::floor(a / F.barbulePeriod));
    const double barbule = F.barbuleSlope * std::cos(barbulePhase) * sinPf * sinPf; // dh_bb/d|z'|
    const double dhdx = barb * dudx + barbule * (-sgn * dzr);
    const double dhdz = barb * dudz + barbule * sgn;

    out.hit = true;
    out.normal = normalize(Vec3{-dhdx, 1.0, -dhdz});
    out.thicknessScale = (1.0 + F.thicknessGradient * (t - 0.5)) * (1.0 + F.thicknessVariation * (2.0 * rho - 1.0));
    out.thicknessNm = scene.material.film.thicknessNm * out.thicknessScale;
    out.diffuseAlbedo = scene.material.diffuseAlbedo;
    // Coverage across the barb: 1 in the middle, 0 within the gap / outside the tapered half width e/2.
    out.coverage = smooth(0.5 * e, 0.5 * e - g, std::abs(f - 0.5));
    return out;
}

Rgb shadePoint(const Scene& scene, const SpectralBasis& basis, const Ray& ray) {
    const auto t = intersectPlane(ray);
    if (!t) return {};
    const Vec3 p = ray.origin + ray.direction * *t;
    const FeatherSample s = sampleFeather(scene, p.x, p.z);
    if (!s.hit || s.coverage <= 0.0) return {};
    Material material = scene.material;
    material.film.thicknessNm = s.thicknessNm;
    material.thicknessScale = s.thicknessScale;
    material.diffuseAlbedo = s.diffuseAlbedo;
    const Vec3 v = -ray.direction;
    Rgb out;
    for (const PointLight& light : scene.lights) {
        const Vec3 toLight = light.position - p;
        const double dist2 = dot(toLight, toLight);
        const Vec3 l = toLight * (1.0 / std::sqrt(dist2));
        const auto brdf = prepareBrdf(material, s.normal, l, v);
        if (!brdf) continue;
        const double irradiance = s.coverage * light.intensity * brdf->cosThetaI / dist2; // c * E, flat over lambda
        for (std::size_t k = 0; k < basis.lambdaNm.size(); ++k) {
            const double radiance = brdf->eval(basis.lambdaNm[k]) * irradiance; // L(lambda_k)
            out.r += radiance * basis.rgbWeight[k].r;
            out.g += radiance * basis.rgbWeight[k].g;
            out.b += radiance * basis.rgbWeight[k].b;
        }
    }
    return out;
}

Rgb shadePixel(const Scene& scene, const SpectralBasis& basis, int px, int py, int width, int height) {
    const int G = std::max(1, scene.camera.supersampleGrid);
    Rgb sum;
    for (int sy = 0; sy < G; ++sy)
        for (int sx = 0; sx < G; ++sx) {
            const Ray ray = primaryRay(scene.camera, px + (sx + 0.5) / G, py + (sy + 0.5) / G, width, height);
            const Rgb c = shadePoint(scene, basis, ray);
            sum.r += c.r; sum.g += c.g; sum.b += c.b;
        }
    const double inv = 1.0 / (G * G); // box filter
    return {sum.r * inv, sum.g * inv, sum.b * inv};
}

Image renderImage(const Scene& scene, const SpectralBasis& basis, int width, int height, unsigned threads) {
    if (width < 1 || height < 1 || width > 8192 || height > 8192) throw std::invalid_argument("Image size must be in [1, 8192]");
    Image image{width, height, std::vector<float>(static_cast<std::size_t>(width) * height * 3)};
    std::atomic<int> nextRow{0};
    auto worker = [&] {
        for (int py = nextRow++; py < height; py = nextRow++) {
            for (int px = 0; px < width; ++px) {
                const Rgb c = shadePixel(scene, basis, px, py, width, height);
                float* dst = &image.rgb[(static_cast<std::size_t>(py) * width + px) * 3];
                dst[0] = static_cast<float>(c.r);
                dst[1] = static_cast<float>(c.g);
                dst[2] = static_cast<float>(c.b);
            }
        }
    };
    threads = std::max(1u, threads);
    std::vector<std::thread> pool;
    for (unsigned i = 1; i < threads; ++i) pool.emplace_back(worker);
    worker();
    for (auto& th : pool) th.join();
    return image;
}

Scene sceneForSpecies(Species species) {
    Scene scene = defaultScene();
    const Complex keratin(1.552, 0.0), melanin(1.726, 0.073), air(1.0, 0.0); // Stavenga 2015 at 550 nm
    Material& m = scene.material;
    switch (species) {
    case Species::RockDove:
        m.model = FilmModel::Airy;
        m.film.filmIndex = keratin.real();
        m.film.thicknessNm = 595.0;
        m.film.baseIndex = air;
        break;
    case Species::Starling:
        m.model = FilmModel::Airy;
        m.film.filmIndex = keratin.real();
        m.film.thicknessNm = 320.0;
        m.film.baseIndex = melanin;
        break;
    case Species::Bronzewing: {
        m.model = FilmModel::Multilayer;
        Multilayer st;
        // No keratin cover: its thickness is not given in the source, and it matters. A 100 nm cover moved the
        // normal-incidence peak from 655 to 603 nm and halved R; 0 nm reproduces the Bragg estimate (652 nm, red).
        for (int k = 0; k < 6; ++k) {
            st.layers[st.layerCount++] = {melanin, 99.0};                       // melanosome layer
            if (k < 5) st.layers[st.layerCount++] = {keratin, 100.0};           // keratin gap between layers
        }
        st.substrateIndex = keratin; // barbule interior below the stack
        m.stack = st;
        break;
    }
    default: break;
    }
    return scene;
}

const char* speciesName(Species species) {
    switch (species) {
    case Species::RockDove: return "rockdove";
    case Species::Starling: return "starling";
    case Species::Bronzewing: return "bronzewing";
    default: return "default";
    }
}

Species speciesFromName(std::string_view name) {
    if (name == "default") return Species::Default;
    if (name == "rockdove") return Species::RockDove;
    if (name == "starling") return Species::Starling;
    if (name == "bronzewing") return Species::Bronzewing;
    throw std::invalid_argument("--species must be default, rockdove, starling or bronzewing");
}
}
