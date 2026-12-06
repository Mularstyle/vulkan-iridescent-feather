#version 450
// GPU port of the CPU reference path (src/core/scene.cpp, brdf.cpp, thinfilm.cpp) in float32.
// Feather geometry/detail formulas are documented in src/core/scene.hpp.
// Every equation mirrors the CPU code; see the comments there for derivations.
//
// Spaces/units: world space (+Y up), wavelengths and film thickness in nm, output = linear sRGB
// (white-balanced, illuminant E) BEFORE tone mapping unless flags bit 0 is set (display only).
// The spectral basis (lambda_k, rgbWeight_k) is computed on the CPU in double precision and uploaded,
// so the shader never evaluates colour matching functions itself.

layout(location = 0) out vec4 outColor;

layout(std430, set = 0, binding = 0) readonly buffer SceneData {
    vec4 camera;   // x = tan(verticalFov / 2), y = supersample grid G
    vec4 outline;  // x = half length L, y = W+, z = W-, w = rachis curve C
    vec4 rachis;   // x = rachis radius r0, y = quill length, z = rachis albedo, w = ragged
    vec4 barbs;    // x = period P, y = slope s, z = tan sweep a0, w = tan sweep gain a1
    vec4 barbs2;   // x = curvature kappa, y = jitter J, z = gap width g
    vec4 detail;   // x = barbule period Pb, y = barbule slope sb, z = thickness variation V, w = gradient gL
    vec4 film;     // x = n0, y = n1 (film), z = base thickness d0 [nm], w = GGX alpha
    vec4 base;     // x = Re(n2), y = Im(n2), z = vane diffuse albedo rho_d
    uvec4 ids;     // x = hash seed, y = multilayer layer count L
    vec4 substrate; // multilayer: x = Re(n_sub), y = Im(n_sub), z = ambient index
    vec4 layers[12]; // multilayer, top first: x = Re(n_j), y = Im(n_j), z = thickness d_j [nm]
    vec4 samples[]; // x = lambda [nm], yzw = linear sRGB weight of that sample
} scene;

layout(push_constant, std430) uniform Push {
    vec4 eye;         // xyz camera position (world)
    vec4 right;       // xyz camera right  (unit)
    vec4 up;          // xyz camera up     (unit)
    vec4 forward;     // xyz camera forward(unit)
    uvec4 frame;      // x = width, y = height, z = first sample index, w = sample count
    vec4 lights[2];   // xyz = position, w = intensity
    uint flags;       // bit 0: exposure + clamp (display; swapchain applies sRGB OETF), else linear radiance (evaluation)
    float exposure;
} pc;

const float PI = 3.14159265358979;
// Reflectance model, fixed per pipeline (specialization constant): 0 = single Airy film, 1 = multilayer.
layout(constant_id = 0) const uint MODEL = 0u;
// Multilayer layer count, fixed per pipeline (specialization constant). A compile-time bound lets the compiler unroll
// the layer loops and keep the Stack arrays in registers; with the runtime count from the scene buffer the arrays were
// dynamically indexed and went to local memory (driver statistics: 640 B local memory, 168 registers).
layout(constant_id = 1) const int LAYERS = 7;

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
Film prepareFilm(float cosTheta0, float thicknessNm) {
    float c0 = clamp(cosTheta0, 0.0, 1.0);
    float s = scene.film.x * sqrt(max(0.0, 1.0 - c0 * c0));
    vec2 n0 = vec2(scene.film.x, 0.0), n1 = vec2(scene.film.y, 0.0), n2 = scene.base.xy;
    vec2 cos0 = vec2(c0, 0.0), cos1 = cosInMedium(n1, s), cos2 = cosInMedium(n2, s);
    Film f;
    f.r01s = fresnelS(n0, cos0, n1, cos1);
    f.r01p = fresnelP(n0, cos0, n1, cos1);
    f.r12s = fresnelS(n1, cos1, n2, cos2);
    f.r12p = fresnelP(n1, cos1, n2, cos2);
    f.phaseNm = 4.0 * PI * scene.film.y * thicknessNm * cos1.x; // 4 pi n1 d cos(theta1)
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

// ---- multilayer (thinfilm.cpp prepareStack / StackAtAngle::reflectance) ----
// Recursive Airy (Rouard) = transfer-matrix reflection: R_L = r_{L,L+1};
// R_{j-1} = (r_{j-1,j} + R_j e^{i delta_j}) / (1 + r_{j-1,j} R_j e^{i delta_j}), delta_j = 4 pi n_j d_j cos(theta_j) / lambda.
// Angle-dependent stack state of the current shading point/light (private globals: GLSL forbids initialising a struct
// whose arrays are sized by a specialization constant). r_{j,j+1} for s and p, and 4 pi n_j d_j cos(theta_j) [nm].
vec2 stRs[LAYERS + 1], stRp[LAYERS + 1], stPhaseNm[LAYERS];
void prepareStack(float cosTheta0, float thicknessScale) {
    float c0 = clamp(cosTheta0, 0.0, 1.0);
    float s = scene.substrate.z * sqrt(max(0.0, 1.0 - c0 * c0));
    vec2 nPrev = vec2(scene.substrate.z, 0.0), cosPrev = vec2(c0, 0.0);
    for (int j = 0; j <= LAYERS; ++j) {
        bool sub = j == LAYERS;
        vec2 n = sub ? scene.substrate.xy : scene.layers[j].xy;
        vec2 c = cosInMedium(n, s);
        stRs[j] = fresnelS(nPrev, cosPrev, n, c);
        stRp[j] = fresnelP(nPrev, cosPrev, n, c);
        if (!sub) stPhaseNm[j] = 4.0 * PI * cmul(n, c) * (scene.layers[j].z * thicknessScale);
        nPrev = n;
        cosPrev = c;
    }
}
float stackReflectance(float lambdaNm) {
    vec2 Rs = stRs[LAYERS], Rp = stRp[LAYERS];
    for (int j = LAYERS - 1; j >= 0; --j) {
        vec2 delta = stPhaseNm[j] / lambdaNm;
        vec2 e = exp(-delta.y) * vec2(cos(delta.x), sin(delta.x)); // e^{i delta}, damped when the layer absorbs
        vec2 a = cmul(Rs, e), b = cmul(Rp, e);
        Rs = cdiv(stRs[j] + a, vec2(1.0, 0.0) + cmul(stRs[j], a));
        Rp = cdiv(stRp[j] + b, vec2(1.0, 0.0) + cmul(stRp[j], b));
    }
    return 0.5 * (dot(Rs, Rs) + dot(Rp, Rp));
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

// ---- feather (scene.cpp sampleFeather) ----
float smooth01(float e0, float e1, float x) { // Hermite smoothstep, valid for e0 > e1 too (same formula as CPU)
    float t = clamp((x - e0) / (e1 - e0), 0.0, 1.0);
    return t * t * (3.0 - 2.0 * t);
}
uint hash32(uint x) { // lowbias32, bit-identical to feather::hash32
    x ^= x >> 16; x *= 0x7feb352du;
    x ^= x >> 15; x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}
float latticeRandom(int i, uint side, uint salt) {
    uint key = uint(i) * 2u + side; // uint(int) keeps the two's-complement bits, as on the CPU
    return float(hash32(key ^ salt) >> 8) * (1.0 / 16777216.0);
}
const uint WARP_SALT = 0x9E3779B9u;

struct FeatherSample { bool hit; vec3 normal; float thicknessScale; float thicknessNm; float albedo; float coverage; };

FeatherSample sampleFeather(float x, float z) {
    FeatherSample o = FeatherSample(false, vec3(0.0, 1.0, 0.0), 0.0, 0.0, 0.0, 0.0);
    float L = scene.outline.x;
    float t = (x + L) / (2.0 * L);
    float tc = clamp(t, 0.0, 1.0);
    float tz = max(t, 0.0);
    float C = scene.outline.w;
    float zr = C * tz * tz;
    float dzr = C * tz / L;
    float zp = z - zr;
    // rachis + quill: no film
    if (x >= -L - scene.rachis.y && x <= L) {
        float r = scene.rachis.x * (1.0 - 0.75 * tc);
        if (abs(zp) < r) {
            float q = 0.9 * zp / r;
            vec3 across = normalize(vec3(-dzr, 0.0, 1.0));
            o.hit = true;
            o.normal = normalize(across * q + vec3(0.0, 1.0, 0.0) * sqrt(1.0 - q * q));
            o.thicknessScale = 0.0;
            o.thicknessNm = 0.0;
            o.albedo = scene.rachis.z;
            o.coverage = 1.0;
            return o;
        }
    }
    if (t <= 0.0 || t >= 1.0) return o;
    uint side = zp >= 0.0 ? 0u : 1u;
    float sgn = zp >= 0.0 ? 1.0 : -1.0;
    float a = abs(zp);
    float width = (side == 0u ? scene.outline.y : scene.outline.z) * pow(sin(PI * pow(t, 0.75)), 0.7);
    if (a > width) return o;
    // barb coordinate and gradient
    float a0 = scene.barbs.z, a1 = scene.barbs.w, kappa = scene.barbs2.x;
    float tanSweep = a0 + a1 * t;
    float u = x - a * tanSweep - kappa * zp * zp;
    float k = sgn * tanSweep + 2.0 * kappa * zp;
    float dudx = 1.0 - a * a1 / (2.0 * L) + k * dzr;
    float dudz = -k;
    // barb phase with spacing jitter
    float P = scene.barbs.x, J = scene.barbs2.y, g = scene.barbs2.z;
    uint seed = scene.ids.x;
    float xn = u / (3.0 * P);
    float j = floor(xn), fn = xn - j;
    float w0 = 2.0 * latticeRandom(int(j), side, seed + WARP_SALT) - 1.0;
    float w1 = 2.0 * latticeRandom(int(j) + 1, side, seed + WARP_SALT) - 1.0;
    float warp = w0 + (w1 - w0) * fn * fn * (3.0 - 2.0 * fn);
    float warpDeriv = (w1 - w0) * 6.0 * fn * (1.0 - fn);
    float phi = u / P + J * warp;
    float dphidu = (1.0 + J * warpDeriv / 3.0) / P;
    float i = floor(phi), f = phi - i;
    // per-barb random value, continuous across the gap
    float rho0 = latticeRandom(int(i), side, seed);
    float rho1 = latticeRandom(int(i) + 1, side, seed);
    float rho = rho0 + (rho1 - rho0) * smooth01(1.0 - g, 1.0, f);
    float barbEnd = width * (1.0 - scene.rachis.w * rho);
    if (a > barbEnd) return o;
    float e = 1.0 - smooth01(0.85 * barbEnd, barbEnd, a); // barb tip taper
    // slopes
    float barb = scene.barbs.y * cos(2.0 * PI * f) * P * dphidu;
    float sinPf = sin(PI * f);
    float Pb = scene.detail.x;
    float barbulePhase = 2.0 * PI * (a / Pb - floor(a / Pb));
    float barbule = scene.detail.y * cos(barbulePhase) * sinPf * sinPf;
    float dhdx = barb * dudx + barbule * (-sgn * dzr);
    float dhdz = barb * dudz + barbule * sgn;
    o.hit = true;
    o.normal = normalize(vec3(-dhdx, 1.0, -dhdz));
    o.thicknessScale = (1.0 + scene.detail.w * (t - 0.5)) * (1.0 + scene.detail.z * (2.0 * rho - 1.0));
    o.thicknessNm = scene.film.z * o.thicknessScale;
    o.albedo = scene.base.z;
    o.coverage = smooth01(0.5 * e, 0.5 * e - g, abs(f - 0.5));
    return o;
}

// Radiance (linear sRGB) along one primary ray: scene.cpp shadePoint().
vec3 shadeRay(vec3 origin, vec3 dir) {
    vec3 rgb = vec3(0.0);
    if (!(dir.y < -1e-12 && origin.y > 0.0)) return rgb;
    float tHit = -origin.y / dir.y;
    vec3 p = origin + tHit * dir;
    FeatherSample s = sampleFeather(p.x, p.z);
    if (!s.hit || s.coverage <= 0.0) return rgb;
    vec3 n = s.normal;
    vec3 v = -dir;
    float alpha = scene.film.w;
    for (int li = 0; li < 2; ++li) {
        vec3 toLight = pc.lights[li].xyz - p;
        float dist2 = dot(toLight, toLight);
        vec3 l = toLight * inversesqrt(dist2);
        float cosI = dot(n, l), cosO = dot(n, v);
        if (cosI <= 0.0 || cosO <= 0.0) continue;
        vec3 h = normalize(l + v);
        float diffuse = s.albedo / PI;
        float specularScale = ggxD(dot(n, h), alpha) * smithG1(cosI, alpha) * smithG1(cosO, alpha) / (4.0 * cosI * cosO);
        float irradiance = s.coverage * pc.lights[li].w * cosI / dist2;
        uint first = pc.frame.z, count = pc.frame.w;
        if (MODEL == 1u) {
            prepareStack(dot(l, h), s.thicknessScale);
            for (uint k = 0u; k < count; ++k) {
                vec4 smp = scene.samples[first + k];
                float radiance = (diffuse + specularScale * stackReflectance(smp.x)) * irradiance;
                rgb += radiance * smp.yzw;
            }
        } else {
            Film f = prepareFilm(dot(l, h), s.thicknessNm);
            for (uint k = 0u; k < count; ++k) {
                vec4 smp = scene.samples[first + k];
                float radiance = (diffuse + specularScale * filmReflectance(f, smp.x)) * irradiance;
                rgb += radiance * smp.yzw;
            }
        }
    }
    return rgb;
}

void main() {
    vec2 size = vec2(pc.frame.xy);
    float tanHalf = scene.camera.x;
    float aspect = size.x / size.y;
    int G = max(1, int(scene.camera.y));
    // gl_FragCoord.xy = (px + 0.5, py + 0.5), origin top-left. Sub-pixel position px + (s + 0.5) / G: same as shadePixel().
    vec2 pixel = gl_FragCoord.xy - 0.5;
    vec3 rgb = vec3(0.0);
    for (int sy = 0; sy < G; ++sy)
        for (int sx = 0; sx < G; ++sx) {
            vec2 fp = pixel + (vec2(sx, sy) + 0.5) / float(G);
            float x = (2.0 * fp.x / size.x - 1.0) * tanHalf * aspect;
            float y = (1.0 - 2.0 * fp.y / size.y) * tanHalf;
            vec3 dir = normalize(pc.forward.xyz + pc.right.xyz * x + pc.up.xyz * y);
            rgb += shadeRay(pc.eye.xyz, dir);
        }
    rgb /= float(G * G); // box filter
    if ((pc.flags & 1u) != 0u) rgb = clamp(rgb * pc.exposure, 0.0, 1.0);
    outColor = vec4(rgb, 1.0);
}
