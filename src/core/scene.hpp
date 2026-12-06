#pragma once
// Fixed evaluation scene shared by the CPU reference and (via the same numbers) the GPU shader.
//
// Geometry : a flat feather "vane" lying in the world plane y = 0, clipped to an ellipse
//            (x / a)^2 + (z / b)^2 <= 1. Ray hits are exact (ray-plane), no mesh.
// Normal   : analytic SHADING normal from a procedural chevron height field (barb ridges):
//              u(x, z) = x - |z| tan(phi)                      ridge coordinate (barbs leave the rachis z = 0 at angle phi)
//              h(x, z) = (s / k) sin(k u),  k = 2 pi / P       height [world units], P = ridge period, s = max slope
//              n = normalize(-dh/dx, 1, -dh/dz)                with dh/dx = s cos(k u), dh/dz = -s cos(k u) sign(z) tan(phi)
//            The geometry itself stays planar (bump-style normal), so CPU and GPU hit the same point.
// Camera   : pinhole, one ray through each PIXEL CENTRE (no anti-aliasing) so CPU and GPU pixels match 1:1.
//            Pixel (px, py) with py = 0 at the TOP row.
// Lights   : two isotropic point lights, spectrally flat (illuminant E), radiant intensity I [relative W/sr].
//            Irradiance at p: E = I cos(theta_i) / |light - p|^2, theta_i w.r.t. the shading normal. No shadows.
//            Two lights are needed because, for one small light, theta_d = angle(l, h) is almost the same over the
//            whole image (it depends only on light/viewer directions), so the film shows nearly ONE colour.
//            Key light near the camera -> small theta_d (red/magenta); rim light grazing from behind -> large theta_d (green/cyan).
// Output   : L(lambda) = f(lambda) * E  -> linear sRGB via SpectralBasis. Background (miss) = 0.
//
// Why ridges: the thin-film colour depends on theta_d = angle(l, h) only, i.e. on light/view positions.
// The ridges spread specular highlights over the whole vane, so the angle-dependent colour gradient is visible
// everywhere instead of only in one small mirror spot.
#include "core/brdf.hpp"
#include "core/spectral.hpp"
#include "core/vec3.hpp"
#include <array>
#include <optional>
#include <vector>

namespace feather {
struct Camera {
    Vec3 eye{0.0, 3.2, 1.6};
    Vec3 target{0.0, 0.0, 0.0};
    Vec3 up{0.0, 1.0, 0.0};
    double verticalFovDeg = 40.0;
};
struct Vane {
    double halfLengthX = 2.0;   // a, along the rachis (world x)
    double halfWidthZ = 0.8;    // b, across the rachis (world z)
    double ridgePeriod = 0.12;  // P [world units]
    double ridgeSlope = 0.30;   // s, max |dh/du| (tilt up to atan(0.3) = 16.7 deg)
    double barbAngleDeg = 35.0; // phi
};
struct PointLight {
    Vec3 position;
    double intensity = 0.0;
};
struct Scene {
    Camera camera;
    Vane vane;
    std::array<PointLight, 2> lights{{
        {{-0.8, 3.0, 1.2}, 10.0}, // key: near the camera
        {{1.5, 0.9, -2.0}, 6.0},  // rim: low and behind the vane
    }};
    Material material;
};
Scene defaultScene();

struct Ray { Vec3 origin, direction; };
Ray primaryRay(const Camera& camera, int px, int py, int width, int height);
// Hit distance on the vane (plane y = 0 inside the ellipse), front side only.
std::optional<double> intersectVane(const Vane& vane, const Ray& ray);
// Analytic shading normal at a point on the vane (world space, unit length).
Vec3 vaneNormal(const Vane& vane, double x, double z);

// Linear RGB image, float32, row-major, row 0 = top.
struct Image {
    int width = 0, height = 0;
    std::vector<float> rgb; // size = width * height * 3
};
Rgb shadePixel(const Scene& scene, const SpectralBasis& basis, int px, int py, int width, int height);
// Rows are distributed across threads; every pixel is independent, so output is thread-count invariant.
Image renderImage(const Scene& scene, const SpectralBasis& basis, int width, int height, unsigned threads);
}
