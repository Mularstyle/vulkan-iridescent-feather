#include "core/scene.hpp"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <numbers>
#include <stdexcept>
#include <thread>

namespace feather {
Scene defaultScene() { return Scene{}; }

Ray primaryRay(const Camera& cam, int px, int py, int width, int height) {
    // Camera basis in world space: forward f, right r, up u.
    const Vec3 f = normalize(cam.target - cam.eye);
    const Vec3 r = normalize(cross(f, cam.up));
    const Vec3 u = cross(r, f);
    const double tanHalf = std::tan(cam.verticalFovDeg * std::numbers::pi / 360.0);
    const double aspect = static_cast<double>(width) / height;
    // Pixel centre -> image plane at distance 1. +x right, +y up (py grows downward).
    const double x = (2.0 * (px + 0.5) / width - 1.0) * tanHalf * aspect;
    const double y = (1.0 - 2.0 * (py + 0.5) / height) * tanHalf;
    return {cam.eye, normalize(f + r * x + u * y)};
}

std::optional<double> intersectVane(const Vane& vane, const Ray& ray) {
    // Plane y = 0, front side only (ray must travel downward).
    if (ray.direction.y >= -1e-12 || ray.origin.y <= 0.0) return std::nullopt;
    const double t = -ray.origin.y / ray.direction.y;
    const double x = ray.origin.x + t * ray.direction.x;
    const double z = ray.origin.z + t * ray.direction.z;
    const double ex = x / vane.halfLengthX, ez = z / vane.halfWidthZ;
    if (ex * ex + ez * ez > 1.0) return std::nullopt;
    return t;
}

Vec3 vaneNormal(const Vane& vane, double x, double z) {
    const double k = 2.0 * std::numbers::pi / vane.ridgePeriod;     // ridge wavenumber [1/world unit]
    const double tanPhi = std::tan(vane.barbAngleDeg * std::numbers::pi / 180.0);
    const double u = x - std::abs(z) * tanPhi;                       // chevron ridge coordinate
    const double dhdu = vane.ridgeSlope * std::cos(k * u);           // d/du of (s/k) sin(k u)
    const double signZ = z < 0.0 ? -1.0 : 1.0;
    const double dhdx = dhdu;                                        // du/dx = 1
    const double dhdz = dhdu * (-signZ * tanPhi);                    // du/dz = -sign(z) tan(phi)
    return normalize(Vec3{-dhdx, 1.0, -dhdz});
}

Rgb shadePixel(const Scene& scene, const SpectralBasis& basis, int px, int py, int width, int height) {
    const Ray ray = primaryRay(scene.camera, px, py, width, height);
    const auto t = intersectVane(scene.vane, ray);
    if (!t) return {};
    const Vec3 p = ray.origin + ray.direction * *t;
    const Vec3 n = vaneNormal(scene.vane, p.x, p.z);
    const Vec3 v = -ray.direction;
    Rgb out;
    for (const PointLight& light : scene.lights) {
        const Vec3 toLight = light.position - p;
        const double dist2 = dot(toLight, toLight);
        const Vec3 l = toLight * (1.0 / std::sqrt(dist2));
        const auto brdf = prepareBrdf(scene.material, n, l, v);
        if (!brdf) continue;
        const double irradiance = light.intensity * brdf->cosThetaI / dist2; // E, flat over lambda
        for (std::size_t k = 0; k < basis.lambdaNm.size(); ++k) {
            const double radiance = brdf->eval(basis.lambdaNm[k]) * irradiance; // L(lambda_k)
            out.r += radiance * basis.rgbWeight[k].r;
            out.g += radiance * basis.rgbWeight[k].g;
            out.b += radiance * basis.rgbWeight[k].b;
        }
    }
    return out;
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
}
