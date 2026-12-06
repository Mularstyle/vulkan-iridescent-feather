// WebGL2 (GLSL ES 3.00) port of shaders/feather.frag. Every equation is the same as the Vulkan shader and the CPU
// reference (src/core/scene.cpp, brdf.cpp, thinfilm.cpp); only the bindings change:
//   SceneData header  -> uniform vec4 uHeader[22]   (exported by feather-reference --export-basis, same order)
//   samples[]         -> RGBA32F texture uSamples    (x = lambda [nm], yzw = linear sRGB weight), texelFetch
//   push constants    -> uniforms (camera frame, frame size, sample range, lights, flags, exposure)
//   spec constants    -> #define MODEL / LAYERS     (shader is recompiled per material, as Vulkan builds a pipeline)
// Spaces/units: world space (+Y up), wavelengths and thickness in nm, linear sRGB radiance (illuminant E).
// Output modes (uMode): 0 = display (exposure, clamp, sRGB OETF, premultiplied alpha = coverage for compositing),
//                       1 = linear radiance (evaluation, alpha 1, black background like the Vulkan benchmark),
//                       2 = probe: (cos(l.h) key, cos(l.h) rim, thicknessScale, hit) at the probed pixel.
// Classic script (no ES modules) so the page also opens from file:// for the offline backup.
window.FeatherShader = {};
FeatherShader.fragment = function (model, layers) {
  return `#define MODEL ${model}
#define LAYERS ${Math.max(1, layers)}
precision highp float;
precision highp int;
precision highp sampler2D;
out vec4 outColor;

uniform vec4 uHeader[22];
uniform uint uSeed;
uniform highp sampler2D uSamples;
uniform vec3 uEye, uRight, uUp, uForward;
uniform vec2 uSize;        // render target size [px]
uniform vec2 uOffsetPx;    // pixel offset of this target inside the full frame (probe renders one pixel)
uniform vec2 uFullSize;    // full frame size [px] used for ray generation
uniform int uFirst, uCount;
uniform vec4 uLights[2];
uniform int uMode;
uniform float uExposure;
uniform int uGrid;         // supersample grid G (header value, can be lowered for speed)

#define camera_ uHeader[0]
#define outline_ uHeader[1]
#define rachis_ uHeader[2]
#define barbs_ uHeader[3]
#define barbs2_ uHeader[4]
#define detail_ uHeader[5]
#define film_ uHeader[6]
#define base_ uHeader[7]
#define substrate_ uHeader[9]

const float PI = 3.14159265358979;

vec2 cmul(vec2 a, vec2 b) { return vec2(a.x * b.x - a.y * b.y, a.x * b.y + a.y * b.x); }
vec2 cdiv(vec2 a, vec2 b) { return vec2(a.x * b.x + a.y * b.y, a.y * b.x - a.x * b.y) / dot(b, b); }
vec2 csqrt(vec2 z) {
  float r = length(z);
  if (r == 0.0) return vec2(0.0);
  if (z.x >= 0.0) { float re = sqrt(0.5 * (r + z.x)); return vec2(re, z.y / (2.0 * re)); }
  float im = sqrt(0.5 * (r - z.x));
  if (z.y < 0.0) im = -im;
  return vec2(z.y / (2.0 * im), im);
}
vec2 cosInMedium(vec2 nJ, float s) { vec2 sinJ = cdiv(vec2(s, 0.0), nJ); return csqrt(vec2(1.0, 0.0) - cmul(sinJ, sinJ)); }
vec2 fresnelS(vec2 ni, vec2 ci, vec2 nt, vec2 ct) { vec2 a = cmul(ni, ci), b = cmul(nt, ct); return cdiv(a - b, a + b); }
vec2 fresnelP(vec2 ni, vec2 ci, vec2 nt, vec2 ct) { vec2 a = cmul(nt, ci), b = cmul(ni, ct); return cdiv(a - b, a + b); }

// ---- single film (prepareFilm / Airy) ----
struct Film { vec2 r01s, r01p, r12s, r12p; float phaseNm; };
Film prepareFilm(float cosTheta0, float thicknessNm) {
  float c0 = clamp(cosTheta0, 0.0, 1.0);
  float s = film_.x * sqrt(max(0.0, 1.0 - c0 * c0));
  vec2 n0 = vec2(film_.x, 0.0), n1 = vec2(film_.y, 0.0), n2 = base_.xy;
  vec2 cos0 = vec2(c0, 0.0), cos1 = cosInMedium(n1, s), cos2 = cosInMedium(n2, s);
  Film f;
  f.r01s = fresnelS(n0, cos0, n1, cos1); f.r01p = fresnelP(n0, cos0, n1, cos1);
  f.r12s = fresnelS(n1, cos1, n2, cos2); f.r12p = fresnelP(n1, cos1, n2, cos2);
  f.phaseNm = 4.0 * PI * film_.y * thicknessNm * cos1.x; // 4 pi n1 d cos(theta1)
  return f;
}
float filmReflectance(Film f, float lambdaNm) {
  float delta = f.phaseNm / lambdaNm;
  vec2 e = vec2(cos(delta), sin(delta));
  vec2 rs = cdiv(f.r01s + cmul(f.r12s, e), vec2(1.0, 0.0) + cmul(cmul(f.r01s, f.r12s), e));
  vec2 rp = cdiv(f.r01p + cmul(f.r12p, e), vec2(1.0, 0.0) + cmul(cmul(f.r01p, f.r12p), e));
  return 0.5 * (dot(rs, rs) + dot(rp, rp));
}

// ---- multilayer (recursive Airy / Rouard) ----
vec2 stRs[LAYERS + 1], stRp[LAYERS + 1], stPhaseNm[LAYERS];
void prepareStack(float cosTheta0, float thicknessScale) {
  float c0 = clamp(cosTheta0, 0.0, 1.0);
  float s = substrate_.z * sqrt(max(0.0, 1.0 - c0 * c0));
  vec2 nPrev = vec2(substrate_.z, 0.0), cosPrev = vec2(c0, 0.0);
  for (int j = 0; j <= LAYERS; ++j) {
    bool sub = j == LAYERS;
    vec2 n = sub ? substrate_.xy : uHeader[10 + min(j, LAYERS - 1)].xy;
    vec2 c = cosInMedium(n, s);
    stRs[j] = fresnelS(nPrev, cosPrev, n, c);
    stRp[j] = fresnelP(nPrev, cosPrev, n, c);
    if (!sub) stPhaseNm[j] = 4.0 * PI * cmul(n, c) * (uHeader[10 + j].z * thicknessScale);
    nPrev = n; cosPrev = c;
  }
}
float stackReflectance(float lambdaNm) {
  vec2 Rs = stRs[LAYERS], Rp = stRp[LAYERS];
  for (int j = LAYERS - 1; j >= 0; --j) {
    vec2 delta = stPhaseNm[j] / lambdaNm;
    vec2 e = exp(-delta.y) * vec2(cos(delta.x), sin(delta.x));
    vec2 a = cmul(Rs, e), b = cmul(Rp, e);
    Rs = cdiv(stRs[j] + a, vec2(1.0, 0.0) + cmul(stRs[j], a));
    Rp = cdiv(stRp[j] + b, vec2(1.0, 0.0) + cmul(stRp[j], b));
  }
  return 0.5 * (dot(Rs, Rs) + dot(Rp, Rp));
}

float ggxD(float cosH, float alpha) {
  if (cosH <= 0.0) return 0.0;
  float a2 = alpha * alpha; float d = cosH * cosH * (a2 - 1.0) + 1.0;
  return a2 / (PI * d * d);
}
float smithG1(float c, float alpha) {
  if (c <= 0.0) return 0.0;
  float a2 = alpha * alpha;
  return 2.0 * c / (c + sqrt(a2 + (1.0 - a2) * c * c));
}

float smooth01(float e0, float e1, float x) { float t = clamp((x - e0) / (e1 - e0), 0.0, 1.0); return t * t * (3.0 - 2.0 * t); }
uint hash32(uint x) { x ^= x >> 16; x *= 0x7feb352du; x ^= x >> 15; x *= 0x846ca68bu; x ^= x >> 16; return x; }
float latticeRandom(int i, uint side, uint salt) {
  uint key = uint(i) * 2u + side;
  return float(hash32(key ^ salt) >> 8) * (1.0 / 16777216.0);
}
const uint WARP_SALT = 0x9E3779B9u;

struct FeatherSample { bool hit; vec3 normal; float thicknessScale; float thicknessNm; float albedo; float coverage; };
FeatherSample sampleFeather(float x, float z) {
  FeatherSample o = FeatherSample(false, vec3(0.0, 1.0, 0.0), 0.0, 0.0, 0.0, 0.0);
  float L = outline_.x;
  float t = (x + L) / (2.0 * L);
  float tc = clamp(t, 0.0, 1.0);
  float tz = max(t, 0.0);
  float C = outline_.w;
  float zr = C * tz * tz;
  float dzr = C * tz / L;
  float zp = z - zr;
  if (x >= -L - rachis_.y && x <= L) {
    float r = rachis_.x * (1.0 - 0.75 * tc);
    if (abs(zp) < r) {
      float q = 0.9 * zp / r;
      vec3 across = normalize(vec3(-dzr, 0.0, 1.0));
      o.hit = true;
      o.normal = normalize(across * q + vec3(0.0, 1.0, 0.0) * sqrt(1.0 - q * q));
      o.albedo = rachis_.z;
      o.coverage = 1.0;
      return o;
    }
  }
  if (t <= 0.0 || t >= 1.0) return o;
  uint side = zp >= 0.0 ? 0u : 1u;
  float sgn = zp >= 0.0 ? 1.0 : -1.0;
  float a = abs(zp);
  float width = (side == 0u ? outline_.y : outline_.z) * pow(sin(PI * pow(t, 0.75)), 0.7);
  if (a > width) return o;
  float a0 = barbs_.z, a1 = barbs_.w, kappa = barbs2_.x;
  float tanSweep = a0 + a1 * t;
  float u = x - a * tanSweep - kappa * zp * zp;
  float k = sgn * tanSweep + 2.0 * kappa * zp;
  float dudx = 1.0 - a * a1 / (2.0 * L) + k * dzr;
  float dudz = -k;
  float P = barbs_.x, J = barbs2_.y, g = barbs2_.z;
  uint seed = uSeed;
  float xn = u / (3.0 * P);
  float j = floor(xn), fn = xn - j;
  float w0 = 2.0 * latticeRandom(int(j), side, seed + WARP_SALT) - 1.0;
  float w1 = 2.0 * latticeRandom(int(j) + 1, side, seed + WARP_SALT) - 1.0;
  float warp = w0 + (w1 - w0) * fn * fn * (3.0 - 2.0 * fn);
  float warpDeriv = (w1 - w0) * 6.0 * fn * (1.0 - fn);
  float phi = u / P + J * warp;
  float dphidu = (1.0 + J * warpDeriv / 3.0) / P;
  float i = floor(phi), f = phi - i;
  float rho0 = latticeRandom(int(i), side, seed);
  float rho1 = latticeRandom(int(i) + 1, side, seed);
  float rho = rho0 + (rho1 - rho0) * smooth01(1.0 - g, 1.0, f);
  float barbEnd = width * (1.0 - rachis_.w * rho);
  if (a > barbEnd) return o;
  float e = 1.0 - smooth01(0.85 * barbEnd, barbEnd, a);
  float barb = barbs_.y * cos(2.0 * PI * f) * P * dphidu;
  float sinPf = sin(PI * f);
  float Pb = detail_.x;
  float barbulePhase = 2.0 * PI * (a / Pb - floor(a / Pb));
  float barbule = detail_.y * cos(barbulePhase) * sinPf * sinPf;
  float dhdx = barb * dudx + barbule * (-sgn * dzr);
  float dhdz = barb * dudz + barbule * sgn;
  o.hit = true;
  o.normal = normalize(vec3(-dhdx, 1.0, -dhdz));
  o.thicknessScale = (1.0 + detail_.w * (t - 0.5)) * (1.0 + detail_.z * (2.0 * rho - 1.0));
  o.thicknessNm = film_.z * o.thicknessScale;
  o.albedo = base_.z;
  o.coverage = smooth01(0.5 * e, 0.5 * e - g, abs(f - 0.5));
  return o;
}

// Radiance (linear sRGB) along one primary ray; .a = keratin coverage (0 = background visible).
vec4 shadeRay(vec3 origin, vec3 dir) {
  vec3 rgb = vec3(0.0);
  if (!(dir.y < -1e-12 && origin.y > 0.0)) return vec4(0.0);
  float tHit = -origin.y / dir.y;
  vec3 p = origin + tHit * dir;
  FeatherSample s = sampleFeather(p.x, p.z);
  if (!s.hit || s.coverage <= 0.0) return vec4(0.0);
  vec3 n = s.normal, v = -dir;
  float alpha = film_.w;
  for (int li = 0; li < 2; ++li) {
    vec3 toLight = uLights[li].xyz - p;
    float dist2 = dot(toLight, toLight);
    vec3 l = toLight * inversesqrt(dist2);
    float cosI = dot(n, l), cosO = dot(n, v);
    if (cosI <= 0.0 || cosO <= 0.0) continue;
    vec3 h = normalize(l + v);
    float diffuse = s.albedo / PI;
    float specularScale = ggxD(dot(n, h), alpha) * smithG1(cosI, alpha) * smithG1(cosO, alpha) / (4.0 * cosI * cosO);
    float irradiance = s.coverage * uLights[li].w * cosI / dist2;
#if MODEL == 1
    prepareStack(dot(l, h), s.thicknessScale);
    for (int k = 0; k < uCount; ++k) {
      vec4 smp = texelFetch(uSamples, ivec2(uFirst + k, 0), 0);
      rgb += (diffuse + specularScale * stackReflectance(smp.x)) * irradiance * smp.yzw;
    }
#else
    Film fl = prepareFilm(dot(l, h), s.thicknessNm);
    for (int k = 0; k < uCount; ++k) {
      vec4 smp = texelFetch(uSamples, ivec2(uFirst + k, 0), 0);
      rgb += (diffuse + specularScale * filmReflectance(fl, smp.x)) * irradiance * smp.yzw;
    }
#endif
  }
  return vec4(rgb, s.coverage);
}

vec3 rayDir(vec2 fp) {
  float tanHalf = camera_.x;
  float aspect = uFullSize.x / uFullSize.y;
  float x = (2.0 * fp.x / uFullSize.x - 1.0) * tanHalf * aspect;
  float y = (1.0 - 2.0 * fp.y / uFullSize.y) * tanHalf;
  return normalize(uForward + uRight * x + uUp * y);
}

vec3 oetf(vec3 c) { return mix(12.92 * c, 1.055 * pow(c, vec3(1.0 / 2.4)) - 0.055, step(vec3(0.0031308), c)); }

void main() {
  // Pixel index with origin top-left (Vulkan convention); WebGL's gl_FragCoord has origin bottom-left.
  vec2 pixel = vec2(gl_FragCoord.x - 0.5, uSize.y - gl_FragCoord.y - 0.5) + uOffsetPx;
  if (uMode == 2) { // probe: geometry at the pixel centre, cos(l.h) per light
    vec3 dir = rayDir(pixel + 0.5);
    vec4 res = vec4(-1.0, -1.0, 0.0, 0.0);
    if (dir.y < -1e-12 && uEye.y > 0.0) {
      vec3 p = uEye - uEye.y / dir.y * dir;
      FeatherSample s = sampleFeather(p.x, p.z);
      if (s.hit && s.coverage > 0.0) {
        vec3 l0 = normalize(uLights[0].xyz - p), l1 = normalize(uLights[1].xyz - p), v = -dir;
        res = vec4(dot(l0, normalize(l0 + v)), dot(l1, normalize(l1 + v)), s.thicknessScale, s.thicknessScale > 0.0 ? 1.0 : 0.5);
      }
    }
    outColor = res;
    return;
  }
  int G = max(1, uGrid);
  vec4 acc = vec4(0.0);
  for (int sy = 0; sy < 8; ++sy) {
    if (sy >= G) break;
    for (int sx = 0; sx < 8; ++sx) {
      if (sx >= G) break;
      vec2 fp = pixel + (vec2(sx, sy) + 0.5) / float(G);
      acc += shadeRay(uEye, rayDir(fp));
    }
  }
  acc /= float(G * G); // box filter; acc.a = mean coverage
  if (uMode == 1) { outColor = vec4(acc.rgb, 1.0); return; }
  vec3 c = clamp(acc.rgb * uExposure, 0.0, 1.0);
  float a = clamp(acc.a, 0.0, 1.0);
  // Radiance is already weighted by coverage, i.e. premultiplied; encode the un-premultiplied colour, re-multiply.
  outColor = a > 0.0 ? vec4(oetf(min(c / a, vec3(1.0))) * a, a) : vec4(0.0);
}
`;
};

FeatherShader.vertex = `
in vec3 position;
void main() { gl_Position = vec4(position.xy, 0.0, 1.0); }
`;
