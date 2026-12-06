#version 450
// GPU port of the CPU reference path (src/core/scene.cpp, brdf.cpp, thinfilm.cpp) in float32.
// Every equation mirrors the CPU code; see the comments there for derivations.
//
// Spaces/units: world space (+Y up), wavelengths and film thickness in nm, output = linear sRGB
// (white-balanced, illuminant E) BEFORE tone mapping unless toneMap != 0 (display only).
// The spectral basis (lambda_k, rgbWeight_k) is computed on the CPU in double precision and uploaded,
// so the shader never evaluates colour matching functions itself.

layout(location = 0) out vec4 outColor;

layout(std430, set = 0, binding = 0) readonly buffer SceneData {
    vec4 eye;      // xyz camera position
    vec4 right;    // xyz camera right  (unit)
    vec4 up;       // xyz camera up     (unit)
    vec4 forward;  // xyz camera forward(unit)
    vec4 camera;   // x = tan(verticalFov / 2)
    vec4 vane;     // x = half length a, y = half width b, z = ridge period P, w = ridge slope s
    vec4 vane2;    // x = tan(barb angle phi)
    vec4 film;     // x = n0, y = n1 (film), z = thickness d [nm], w = GGX alpha
    vec4 base;     // x = Re(n2), y = Im(n2), z = diffuse albedo rho_d
    vec4 samples[]; // x = lambda [nm], yzw = linear sRGB weight of that sample
} scene;

layout(push_constant, std430) uniform Push {
    uvec4 frame;      // x = width, y = height, z = first sample index, w = sample count
    vec4 lights[2];   // xyz = position, w = intensity
    uint toneMap;     // 0 = write linear radiance (evaluation), 1 = exposure + clamp (display; swapchain applies sRGB OETF)
    float exposure;
} pc;

const float PI = 3.14159265358979;

// ---- complex numbers as vec2 (re, im) ----
vec2 cmul(vec2 a, vec2 b) { return vec2(a.x * b.x - a.y * b.y, a.x * b.y + a.y * b.x); }
vec2 cdiv(vec2 a, vec2 b) { return vec2(a.x * b.x + a.y * b.y, a.y * b.x - a.x * b.y) / dot(b, b); }
// Principal square root (Re >= 0), matching std::sqrt(std::complex), computed without cancellation.
vec2 csqrt(vec2 z) {
    float r = length(z);
    if (r == 0.0) return vec2(0.0);
    if (z.x >= 0.0) {
        float re = sqrt(0.5 * (r + z.x));
        return vec2(re, z.y / (2.0 * re));
    }
    float im = sqrt(0.5 * (r - z.x));
    if (z.y < 0.0) im = -im;
    return vec2(z.y / (2.0 * im), im);
}
// cos(theta_j) in medium nJ from the Snell invariant s = n0 sin(theta0).
vec2 cosInMedium(vec2 nJ, float s) {
    vec2 sinJ = cdiv(vec2(s, 0.0), nJ);
    return csqrt(vec2(1.0, 0.0) - cmul(sinJ, sinJ));
}
vec2 fresnelS(vec2 ni, vec2 ci, vec2 nt, vec2 ct) {
    vec2 a = cmul(ni, ci), b = cmul(nt, ct);
    return cdiv(a - b, a + b);
}
vec2 fresnelP(vec2 ni, vec2 ci, vec2 nt, vec2 ct) {
    vec2 a = cmul(nt, ci), b = cmul(ni, ct);
    return cdiv(a - b, a + b);
}

// ---- thin film: angle-dependent part (thinfilm.cpp prepareFilm) ----
struct Film { vec2 r01s, r01p, r12s, r12p; float phaseNm; };
Film prepareFilm(float cosTheta0) {
    float c0 = clamp(cosTheta0, 0.0, 1.0);
    float s = scene.film.x * sqrt(max(0.0, 1.0 - c0 * c0));
    vec2 n0 = vec2(scene.film.x, 0.0), n1 = vec2(scene.film.y, 0.0), n2 = scene.base.xy;
    vec2 cos0 = vec2(c0, 0.0), cos1 = cosInMedium(n1, s), cos2 = cosInMedium(n2, s);
    Film f;
    f.r01s = fresnelS(n0, cos0, n1, cos1);
    f.r01p = fresnelP(n0, cos0, n1, cos1);
    f.r12s = fresnelS(n1, cos1, n2, cos2);
    f.r12p = fresnelP(n1, cos1, n2, cos2);
    f.phaseNm = 4.0 * PI * scene.film.y * scene.film.z * cos1.x; // 4 pi n1 d cos(theta1)
    return f;
}
// Airy reflectance R(lambda) = 0.5 (|r_s|^2 + |r_p|^2), r = (r01 + r12 e^{i delta}) / (1 + r01 r12 e^{i delta}).
float filmReflectance(Film f, float lambdaNm) {
    float delta = f.phaseNm / lambdaNm;
    vec2 e = vec2(cos(delta), sin(delta));
    vec2 rs = cdiv(f.r01s + cmul(f.r12s, e), vec2(1.0, 0.0) + cmul(cmul(f.r01s, f.r12s), e));
    vec2 rp = cdiv(f.r01p + cmul(f.r12p, e), vec2(1.0, 0.0) + cmul(cmul(f.r01p, f.r12p), e));
    return 0.5 * (dot(rs, rs) + dot(rp, rp));
}

// ---- microfacet terms (brdf.cpp) ----
float ggxD(float cosH, float alpha) {
    if (cosH <= 0.0) return 0.0;
    float a2 = alpha * alpha;
    float d = cosH * cosH * (a2 - 1.0) + 1.0;
    return a2 / (PI * d * d);
}
float smithG1(float c, float alpha) {
    if (c <= 0.0) return 0.0;
    float a2 = alpha * alpha;
    return 2.0 * c / (c + sqrt(a2 + (1.0 - a2) * c * c));
}

// ---- scene (scene.cpp) ----
vec3 vaneNormal(float x, float z) {
    float k = 2.0 * PI / scene.vane.z;
    float tanPhi = scene.vane2.x;
    float u = x - abs(z) * tanPhi;
    float dhdu = scene.vane.w * cos(k * u);
    float signZ = z < 0.0 ? -1.0 : 1.0;
    return normalize(vec3(-dhdu, 1.0, dhdu * signZ * tanPhi));
}

void main() {
    vec2 size = vec2(pc.frame.xy);
    float tanHalf = scene.camera.x;
    float aspect = size.x / size.y;
    // gl_FragCoord.xy = pixel centre (px + 0.5, py + 0.5), origin top-left: same convention as primaryRay().
    float x = (2.0 * gl_FragCoord.x / size.x - 1.0) * tanHalf * aspect;
    float y = (1.0 - 2.0 * gl_FragCoord.y / size.y) * tanHalf;
    vec3 dir = normalize(scene.forward.xyz + scene.right.xyz * x + scene.up.xyz * y);
    vec3 origin = scene.eye.xyz;

    vec3 rgb = vec3(0.0);
    // Ray vs plane y = 0 inside the ellipse (x/a)^2 + (z/b)^2 <= 1.
    if (dir.y < -1e-12 && origin.y > 0.0) {
        float t = -origin.y / dir.y;
        vec3 p = origin + t * dir;
        vec2 e = vec2(p.x / scene.vane.x, p.z / scene.vane.y);
        if (dot(e, e) <= 1.0) {
            vec3 n = vaneNormal(p.x, p.z);
            vec3 v = -dir;
            float alpha = scene.film.w;
            for (int li = 0; li < 2; ++li) {
                vec3 toLight = pc.lights[li].xyz - p;
                float dist2 = dot(toLight, toLight);
                vec3 l = toLight * inversesqrt(dist2);
                float cosI = dot(n, l), cosO = dot(n, v);
                if (cosI <= 0.0 || cosO <= 0.0) continue;
                vec3 h = normalize(l + v);
                float diffuse = scene.base.z / PI;
                float specularScale = ggxD(dot(n, h), alpha) * smithG1(cosI, alpha) * smithG1(cosO, alpha) / (4.0 * cosI * cosO);
                Film f = prepareFilm(dot(l, h));
                float irradiance = pc.lights[li].w * cosI / dist2;
                uint first = pc.frame.z, count = pc.frame.w;
                for (uint k = 0u; k < count; ++k) {
                    vec4 smp = scene.samples[first + k];
                    float radiance = (diffuse + specularScale * filmReflectance(f, smp.x)) * irradiance;
                    rgb += radiance * smp.yzw;
                }
            }
        }
    }
    if (pc.toneMap != 0u) rgb = clamp(rgb * pc.exposure, 0.0, 1.0);
    outColor = vec4(rgb, 1.0);
}
