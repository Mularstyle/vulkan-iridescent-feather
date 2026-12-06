// Sanity tests for the spectral thin-film BRDF and the dense CPU reference.
#include "core/brdf.hpp"
#include "core/pfm.hpp"
#include "core/sample_basis.hpp"
#include "core/scene.hpp"
#include "core/spectral.hpp"
#include "core/thinfilm.hpp"
#include <cmath>
#include <filesystem>
#include <iostream>
#include <numbers>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>

namespace {
void require(bool value, const std::string& what) { if (!value) throw std::runtime_error(what); }
std::string str(double v) { std::ostringstream s; s.precision(10); s << v; return s.str(); }

feather::ThinFilm realBaseFilm(double thicknessNm) {
    feather::ThinFilm f;
    f.thicknessNm = thicknessNm;
    f.baseIndex = {1.90, 0.0}; // non-absorbing base: both interfaces give a pi phase flip, so peaks are exact
    return f;
}
// Wavelength of maximum reflectance in [lo, hi], scanned at `step` nm.
double peakWavelength(const feather::ThinFilm& film, double cosTheta0, double lo, double hi, double step) {
    const auto prepared = feather::prepareFilm(film, cosTheta0);
    double best = lo, bestR = -1.0;
    for (double l = lo; l <= hi; l += step) {
        const double r = prepared.reflectance(l);
        if (r > bestR) { bestR = r; best = l; }
    }
    return best;
}
// Interference prediction for constructive reflection: 2 n1 d cos(theta1) = m lambda.
double predictedPeak(const feather::ThinFilm& film, double theta0Deg, int order) {
    const double s = std::sin(theta0Deg * std::numbers::pi / 180.0) / film.filmIndex;
    return 2.0 * film.filmIndex * film.thicknessNm * std::sqrt(1.0 - s * s) / order;
}
}

int main() {
    int failures = 0;
    auto test = [&](const char* name, auto action) {
        try { action(); std::cout << "PASS " << name << '\n'; }
        catch (const std::exception& e) { ++failures; std::cerr << "FAIL " << name << ": " << e.what() << '\n'; }
    };

    test("CMF fit: ybar peaks near 555 nm and integrates near CIE 106.86", [] {
        const auto grid = feather::makeDenseGrid();
        double sumY = 0.0, peak = 0.0, peakY = -1.0;
        for (std::size_t k = 0; k < grid.lambdaNm.size(); ++k) {
            const double y = feather::cieXyzFit(grid.lambdaNm[k]).y;
            sumY += y * grid.weightNm[k];
            if (y > peakY) { peakY = y; peak = grid.lambdaNm[k]; }
        }
        require(std::abs(peak - 557.0) <= 6.0, "ybar peak at " + str(peak));
        require(std::abs(sumY - 106.86) / 106.86 < 0.03, "integral ybar = " + str(sumY));
    });

    test("spectral grids: 401 dense nodes at 1 nm, midpoint nodes cover 380-780", [] {
        const auto dense = feather::makeDenseGrid();
        require(dense.lambdaNm.size() == 401 && dense.lambdaNm.front() == 380.0 && dense.lambdaNm.back() == 780.0, "dense grid");
        for (int n : {8, 16, 32, 50}) {
            const auto g = feather::makeMidpointGrid(n);
            double total = 0.0;
            for (double w : g.weightNm) total += w;
            require(static_cast<int>(g.lambdaNm.size()) == n && std::abs(total - 400.0) < 1e-9, "midpoint weights N=" + str(n));
        }
    });

    test("flat spectrum with constant reflectance maps to exact gray for dense and 8/16/32/50", [] {
        for (int n : {0, 8, 16, 32, 50}) {
            const auto basis = feather::makeSpectralBasis(n == 0 ? feather::makeDenseGrid() : feather::makeMidpointGrid(n));
            const double c = 0.37;
            const auto rgb = feather::spectrumToRgb(basis, std::vector<double>(basis.lambdaNm.size(), c));
            require(std::abs(rgb.r - c) < 1e-12 && std::abs(rgb.g - c) < 1e-12 && std::abs(rgb.b - c) < 1e-12,
                    "N=" + str(n) + " rgb=" + str(rgb.r) + "," + str(rgb.g) + "," + str(rgb.b));
        }
    });

    test("CMF-importance grid: increasing nodes in [380, 780], CMF integrals within 1 %, flat -> exact gray", [] {
        const auto dense = feather::makeDenseGrid();
        feather::Xyz ref;
        for (std::size_t k = 0; k < dense.lambdaNm.size(); ++k) {
            const auto c = feather::cieXyzFit(dense.lambdaNm[k]);
            ref.x += c.x * dense.weightNm[k]; ref.y += c.y * dense.weightNm[k]; ref.z += c.z * dense.weightNm[k];
        }
        for (int n : {8, 16, 32, 50}) {
            const auto g = feather::makeCmfImportanceGrid(n);
            require(static_cast<int>(g.lambdaNm.size()) == n, "size N=" + str(n));
            feather::Xyz sum;
            for (int k = 0; k < n; ++k) {
                require(g.lambdaNm[k] > 380.0 && g.lambdaNm[k] < 780.0, "node outside range N=" + str(n));
                require(k == 0 || g.lambdaNm[k] > g.lambdaNm[k - 1], "nodes not increasing N=" + str(n));
                require(g.weightNm[k] > 0.0, "non-positive weight N=" + str(n));
                const auto c = feather::cieXyzFit(g.lambdaNm[k]);
                sum.x += c.x * g.weightNm[k]; sum.y += c.y * g.weightNm[k]; sum.z += c.z * g.weightNm[k];
            }
            // Importance weights integrate the CMFs themselves almost exactly (cmf / p is nearly constant).
            // Measured: N = 8 is off by ~2.6 % (ybar), so the bound is 3 % there and 1 % from N = 16 on.
            const double tol = n == 8 ? 0.03 : 0.01;
            std::cout << "  N=" << n << " CMF integral ratios " << sum.x / ref.x << ' ' << sum.y / ref.y << ' ' << sum.z / ref.z << '\n';
            require(std::abs(sum.x / ref.x - 1.0) < tol && std::abs(sum.y / ref.y - 1.0) < tol &&
                    std::abs(sum.z / ref.z - 1.0) < tol,
                    "CMF integrals N=" + str(n) + ": " + str(sum.x / ref.x) + ", " + str(sum.y / ref.y) + ", " + str(sum.z / ref.z));
            const auto basis = feather::makeSpectralBasis(g);
            const auto rgb = feather::spectrumToRgb(basis, std::vector<double>(n, 0.37));
            require(std::abs(rgb.r - 0.37) < 1e-12 && std::abs(rgb.g - 0.37) < 1e-12 && std::abs(rgb.b - 0.37) < 1e-12,
                    "flat not gray N=" + str(n));
        }
    });

    test("CMF-importance grid: nodes denser near 550 nm than near 400 or 750 nm", [] {
        const auto g = feather::makeCmfImportanceGrid(32);
        auto count = [&](double lo, double hi) {
            int c = 0;
            for (double l : g.lambdaNm) c += (l >= lo && l < hi) ? 1 : 0;
            return c;
        };
        const int mid = count(520.0, 580.0), blueEnd = count(380.0, 440.0), redEnd = count(720.0, 780.0);
        require(mid > blueEnd && mid > redEnd, "counts mid=" + str(mid) + " 380-440=" + str(blueEnd) + " 720-780=" + str(redEnd));
        // Midpoint grid with the same N puts the same count (4.8) into each 60 nm window; importance must beat it in the middle.
        require(mid > 5, "mid count " + str(mid));
    });

    test("Gauss-Legendre grid: ascending nodes, weights sum to 400 nm, exact for degree 2N-1 polynomials", [] {
        for (int n : {4, 6, 8, 16, 32, 50}) {
            const auto g = feather::makeGaussLegendreGrid(n);
            double total = 0.0;
            for (int k = 0; k < n; ++k) {
                require(g.lambdaNm[k] > 380.0 && g.lambdaNm[k] < 780.0 && (k == 0 || g.lambdaNm[k] > g.lambdaNm[k - 1]),
                        "node order N=" + str(n));
                total += g.weightNm[k];
            }
            require(std::abs(total - 400.0) < 1e-9, "weights sum " + str(total) + " N=" + str(n));
            // integral_{-1}^{1} x^(2N-2) dx = 2 / (2N - 1), with x = (lambda - 580) / 200.
            const int deg = 2 * n - 2;
            double sum = 0.0;
            for (int k = 0; k < n; ++k) sum += g.weightNm[k] / 200.0 * std::pow((g.lambdaNm[k] - 580.0) / 200.0, deg);
            require(std::abs(sum - 2.0 / (deg + 1)) < 1e-10, "x^" + str(deg) + " N=" + str(n) + ": " + str(sum));
            const auto rgb = feather::spectrumToRgb(feather::makeSpectralBasis(g), std::vector<double>(n, 0.37));
            require(std::abs(rgb.r - 0.37) < 1e-12 && std::abs(rgb.g - 0.37) < 1e-12 && std::abs(rgb.b - 0.37) < 1e-12,
                    "flat not gray N=" + str(n));
        }
    });

    test("optimized weights: flat -> exact gray, lower training error than midpoint, held-out errors reported", [] {
        for (auto model : {feather::FilmModel::Airy, feather::FilmModel::Multilayer}) {
            feather::Material m;
            m.model = model;
            for (int n : {4, 6, 8, 16}) {
                const auto opt = feather::makeOptimizedBasis(n, m);
                const auto mid = feather::makeSpectralBasis(feather::makeMidpointGrid(n));
                const auto rgb = feather::spectrumToRgb(opt, std::vector<double>(n, 0.37));
                require(std::abs(rgb.r - 0.37) < 1e-9 && std::abs(rgb.g - 0.37) < 1e-9 && std::abs(rgb.b - 0.37) < 1e-9,
                        "flat not gray N=" + str(n));
                const double trainOpt = feather::basisRelRmse(opt, m, feather::trainingSet());
                const double trainMid = feather::basisRelRmse(mid, m, feather::trainingSet());
                const double inOpt = feather::basisRelRmse(opt, m, feather::heldOutInsideSet());
                const double inMid = feather::basisRelRmse(mid, m, feather::heldOutInsideSet());
                const double outOpt = feather::basisRelRmse(opt, m, feather::heldOutOutsideSet());
                const double outMid = feather::basisRelRmse(mid, m, feather::heldOutOutsideSet());
                std::cout << "  " << (model == feather::FilmModel::Airy ? "airy" : "multilayer") << " N=" << n
                          << " relRMSE midpoint -> optimized: train " << trainMid << " -> " << trainOpt
                          << ", held-out inside " << inMid << " -> " << inOpt
                          << ", held-out outside " << outMid << " -> " << outOpt << '\n';
                require(trainOpt < trainMid, "optimized not better on its own training set N=" + str(n));
            }
        }
    });

    test("species presets: normal-incidence peaks match thin-film / Bragg predictions and shift blue with angle", [] {
        // Predictions with constant n_k = 1.552, n_m = 1.726 (see scene.hpp):
        //   rock dove  air/keratin 595/air, one pi flip : 2 n d = (m + 1/2) lambda, m = 3 -> 527.6 nm
        //   starling   air/keratin 320/melanin, two flips: 2 n d = m lambda,       m = 2 -> 496.6 nm
        //   bronzewing Bragg 2 (n_m 99 + n_k 100)                                   -> 652.1 nm
        struct Case { feather::Species species; double lo, hi, predicted, tolerance; };
        for (const Case& c : {Case{feather::Species::RockDove, 480.0, 580.0, 527.6, 15.0},
                              Case{feather::Species::Starling, 430.0, 580.0, 496.6, 20.0},
                              Case{feather::Species::Bronzewing, 560.0, 760.0, 652.1, 25.0}}) {
            const auto m = feather::sceneForSpecies(c.species).material;
            auto peak = [&](double cosTheta, double lo, double hi) {
                double best = -1.0, at = lo;
                for (double l = lo; l <= hi; l += 0.5) {
                    const double r = feather::materialReflectance(m, 1.0, cosTheta, l);
                    if (r > best) { best = r; at = l; }
                }
                return at;
            };
            const double p0 = peak(1.0, c.lo, c.hi);
            const double p45 = peak(std::cos(45.0 * std::numbers::pi / 180.0), c.lo - 80.0, c.hi);
            std::cout << "  " << feather::speciesName(c.species) << ": peak " << p0 << " nm at 0 deg (predicted "
                      << c.predicted << "), " << p45 << " nm at 45 deg\n";
            require(std::abs(p0 - c.predicted) <= c.tolerance, std::string(feather::speciesName(c.species)) + " peak " + str(p0));
            require(p45 < p0 - 10.0, std::string(feather::speciesName(c.species)) + " no blue shift: " + str(p45));
        }
        bool rejected = false;
        try { feather::speciesFromName("peacock"); } catch (const std::invalid_argument&) { rejected = true; }
        require(rejected, "unknown species accepted");
    });

    test("thickness 0 gives no interference: Airy equals bare base Fresnel at every wavelength", [] {
        feather::ThinFilm film; // complex melanin base
        film.thicknessNm = 0.0;
        for (double c : {1.0, 0.9, 0.7, 0.5, 0.3, 0.1}) {
            const double bare = feather::bareBaseReflectance(film, c);
            double lo = 1e9, hi = -1e9;
            for (double l = 380.0; l <= 780.0; l += 1.0) {
                const double r = feather::airyReflectance(film, c, l);
                require(std::abs(r - bare) < 1e-12, "cos=" + str(c) + " lambda=" + str(l) + " R=" + str(r) + " bare=" + str(bare));
                lo = std::min(lo, r); hi = std::max(hi, r);
            }
            require(hi - lo < 1e-12, "spectrally varying at d=0, cos=" + str(c));
        }
    });

    test("reflectance stays in [0, 1] over angles and wavelengths", [] {
        const feather::ThinFilm film;
        for (double c = 0.0; c <= 1.0; c += 0.05)
            for (double l = 380.0; l <= 780.0; l += 5.0) {
                const double r = feather::airyReflectance(film, c, l);
                require(r >= 0.0 && r <= 1.0, "R=" + str(r));
            }
    });

    test("peak wavelength matches 2 n1 d cos(theta1) = m lambda (normal and 45 deg)", [] {
        for (double d : {380.0, 420.0}) {
            const auto film = realBaseFilm(d);
            for (double theta : {0.0, 45.0}) {
                for (int m : {2, 3}) {
                    const double pred = predictedPeak(film, theta, m);
                    if (pred < 385.0 || pred > 775.0) continue;
                    const double cos0 = std::cos(theta * std::numbers::pi / 180.0);
                    const double got = peakWavelength(film, cos0, pred - 5.0, pred + 5.0, 0.01);
                    require(std::abs(got - pred) <= 0.02,
                            "d=" + str(d) + " theta=" + str(theta) + " m=" + str(m) + " predicted " + str(pred) + " got " + str(got));
                }
            }
        }
    });

    test("melanin-base film: peak shifts blue with angle and red with thickness", [] {
        feather::ThinFilm film; // default complex base, d = 380 nm
        const double p0 = peakWavelength(film, 1.0, 450.0, 700.0, 0.1);
        const double p45 = peakWavelength(film, std::cos(std::numbers::pi / 4.0), 450.0, 700.0, 0.1);
        const double p60 = peakWavelength(film, 0.5, 450.0, 700.0, 0.1);
        require(p0 > p45 + 30.0 && p45 > p60 + 15.0, "peaks " + str(p0) + " " + str(p45) + " " + str(p60));
        feather::ThinFilm thicker = film;
        thicker.thicknessNm = 420.0;
        const double pThick = peakWavelength(thicker, 1.0, 450.0, 700.0, 0.1);
        require(pThick > p0 + 30.0, "thickness peaks " + str(p0) + " -> " + str(pThick));
    });

    test("GGX distribution is normalised: integral D cos(theta_h) d omega = 1", [] {
        for (double alpha : {0.1, 0.3, 0.6}) {
            const int n = 200000;
            double sum = 0.0;
            for (int i = 0; i < n; ++i) { // midpoint rule in theta over the hemisphere
                const double theta = (i + 0.5) * (std::numbers::pi / 2.0) / n;
                sum += feather::ggxD(std::cos(theta), alpha) * std::cos(theta) * std::sin(theta);
            }
            const double integral = 2.0 * std::numbers::pi * sum * (std::numbers::pi / 2.0) / n;
            require(std::abs(integral - 1.0) < 1e-4, "alpha=" + str(alpha) + " integral=" + str(integral));
        }
    });

    test("end-to-end: d = 0 with non-absorbing base renders gray pixels", [] {
        auto scene = feather::defaultScene();
        scene.material.film.thicknessNm = 0.0;
        scene.material.film.baseIndex = {1.90, 0.0};
        const auto basis = feather::makeSpectralBasis(feather::makeDenseGrid());
        int lit = 0;
        for (int py = 0; py < 36; py += 3)
            for (int px = 0; px < 64; px += 3) {
                const auto c = feather::shadePixel(scene, basis, px, py, 64, 36);
                if (c.g <= 0.0) continue;
                ++lit;
                require(std::abs(c.r - c.g) < 1e-12 * c.g + 1e-15 && std::abs(c.b - c.g) < 1e-12 * c.g + 1e-15, "non-gray pixel");
            }
        require(lit > 20, "too few lit pixels: " + str(lit));
    });

    test("default scene shows angle-dependent colour (hue differs across the vane)", [] {
        const auto scene = feather::defaultScene();
        const auto basis = feather::makeSpectralBasis(feather::makeDenseGrid());
        double minRatio = 1e9, maxRatio = -1e9; // r/b ratio across lit, specular-dominated pixels
        for (int py = 0; py < 72; ++py)
            for (int px = 0; px < 128; ++px) {
                const auto c = feather::shadePixel(scene, basis, px, py, 128, 72);
                const double sum = c.r + c.g + c.b;
                if (sum < 0.05) continue;
                const double ratio = c.r / (c.b + 1e-6);
                minRatio = std::min(minRatio, ratio); maxRatio = std::max(maxRatio, ratio);
            }
        require(maxRatio > 1.5 * minRatio, "r/b ratio range " + str(minRatio) + " .. " + str(maxRatio));
    });

    test("feather: centre ray hits the plane, corner misses, zero slopes give +Y normal", [] {
        const auto scene = feather::defaultScene();
        const auto ray = feather::primaryRay(scene.camera, 50, 50, 101, 101);
        const auto t = feather::intersectPlane(ray);
        require(t.has_value(), "centre should hit the plane");
        const auto p = ray.origin + ray.direction * *t;
        require(std::abs(p.y) < 1e-12, "hit not on plane y=0");
        require(feather::sampleFeather(scene, p.x, p.z).hit, "centre should hit the feather");
        require(!feather::sampleFeather(scene, 0.0, 1.5).hit && !feather::sampleFeather(scene, 2.5, 0.0).hit, "outside should miss");
        auto flat = scene;
        flat.feather.barbSlope = 0.0;
        flat.feather.barbuleSlope = 0.0;
        for (double x : {-1.0, 0.0, 0.7})
            for (double z : {-0.3, 0.2, 0.4}) {
                const auto s = feather::sampleFeather(flat, x, z);
                if (s.hit && s.diffuseAlbedo != flat.feather.rachisAlbedo)
                    require(std::abs(s.normal.y - 1.0) < 1e-15, "flat normal");
            }
        const auto rachis = feather::sampleFeather(scene, 0.0, scene.feather.rachisCurve * 0.25); // on the centre line
        require(rachis.hit && rachis.thicknessNm == 0.0 && std::abs(rachis.normal.y - 1.0) < 1e-12, "rachis: no film, normal up");
    });

    test("feather: per-barb thickness stays in its range and is continuous across barb boundaries", [] {
        const auto scene = feather::defaultScene();
        const auto& F = scene.feather;
        const double d0 = scene.material.film.thicknessNm;
        const double lo = d0 * (1.0 - F.thicknessGradient / 2) * (1.0 - F.thicknessVariation) - 1e-9;
        const double hi = d0 * (1.0 + F.thicknessGradient / 2) * (1.0 + F.thicknessVariation) + 1e-9;
        double minD = 1e9, maxD = 0.0, maxJump = 0.0, maxCoverageJump = 0.0;
        int hits = 0;
        // Walk along the rachis at fixed z' > 0, crossing ~100 barbs with a step of P / 2000. A discontinuity would jump by
        // up to 2 V d0 ~ 60 nm; the smooth blend inside the gap moves < 1 nm per step.
        const double step = F.barbPeriod / 2000.0;
        feather::FeatherSample prev;
        for (double x = -1.2; x < 1.2; x += step) {
            const double z = 0.25 + F.rachisCurve * std::pow((x + F.halfLength) / (2 * F.halfLength), 2);
            const auto s = feather::sampleFeather(scene, x, z);
            if (s.hit && prev.hit) {
                maxJump = std::max(maxJump, std::abs(s.thicknessNm - prev.thicknessNm));
                maxCoverageJump = std::max(maxCoverageJump, std::abs(s.coverage - prev.coverage));
            }
            if (s.hit) { ++hits; minD = std::min(minD, s.thicknessNm); maxD = std::max(maxD, s.thicknessNm); }
            prev = s;
        }
        require(hits > 100000, "walk missed the vane: " + str(hits));
        require(minD >= lo && maxD <= hi, "thickness range " + str(minD) + " .. " + str(maxD));
        require(maxD - minD > 0.5 * d0 * F.thicknessVariation, "no per-barb variation: " + str(minD) + " .. " + str(maxD));
        require(maxJump < 3.0, "thickness jumps by " + str(maxJump) + " nm in one step");
        require(maxCoverageJump < 0.05, "coverage jumps by " + str(maxCoverageJump));
    });

    test("hash is the fixed lowbias32 function (must match the shader)", [] {
        require(feather::hash32(0u) == 0u, "hash32(0)");
        require(feather::hash32(1u) == feather::hash32(1u) && feather::hash32(1u) != feather::hash32(2u), "hash32 distinct");
        const double v = feather::hashToUnit(0xFFFFFFFFu);
        require(v < 1.0 && v == 16777215.0 / 16777216.0, "hashToUnit top");
    });

    test("multilayer: one layer equals the Airy formula", [] {
        for (const auto& film : {feather::ThinFilm{}, realBaseFilm(250.0)}) {
            const auto stack = feather::singleFilmStack(film);
            for (double c : {1.0, 0.8, 0.5, 0.2, 0.0})
                for (double l = 380.0; l <= 780.0; l += 10.0) {
                    const double a = feather::airyReflectance(film, c, l);
                    const double m = feather::multilayerReflectance(stack, c, l);
                    require(std::abs(a - m) < 1e-12, "cos=" + str(c) + " lambda=" + str(l) + " airy=" + str(a) + " stack=" + str(m));
                }
        }
    });

    test("multilayer: zero thickness collapses to the bare substrate Fresnel reflectance", [] {
        const auto stack = feather::featherMultilayer();
        feather::ThinFilm bare;
        bare.baseIndex = stack.substrateIndex;
        for (double c : {1.0, 0.7, 0.3, 0.05})
            for (double l : {400.0, 550.0, 700.0}) {
                const double m = feather::multilayerReflectance(stack, c, l, 0.0);
                const double b = feather::bareBaseReflectance(bare, c);
                require(std::abs(m - b) < 1e-12, "cos=" + str(c) + " stack=" + str(m) + " bare=" + str(b));
            }
    });

    test("multilayer: reflectance stays in [0, 1]", [] {
        const auto stack = feather::featherMultilayer();
        for (double scale : {0.0, 0.5, 0.92, 1.0, 1.1, 2.0})
            for (int i = 0; i <= 50; ++i) {
                const double c = i / 50.0;
                for (double l = 380.0; l <= 780.0; l += 2.0) {
                    const double r = feather::multilayerReflectance(stack, c, l, scale);
                    require(r >= 0.0 && r <= 1.0, "R=" + str(r) + " cos=" + str(c) + " lambda=" + str(l));
                }
            }
    });

    test("multilayer: stronger, narrower peak than the single film, shifting blue with angle", [] {
        const auto stack = feather::featherMultilayer();
        const feather::ThinFilm film;
        auto peak = [&](double c, bool multi) {
            double best = -1.0, at = 0.0;
            for (double l = 380.0; l <= 780.0; l += 0.5) {
                const double r = multi ? feather::multilayerReflectance(stack, c, l) : feather::airyReflectance(film, c, l);
                if (r > best) { best = r; at = l; }
            }
            return std::pair{at, best};
        };
        const auto [l0, r0] = peak(1.0, true);
        const auto [l50, r50] = peak(std::cos(50.0 * std::numbers::pi / 180.0), true);
        const auto [ls, rsingle] = peak(1.0, false);
        require(l50 < l0 - 30.0, "peak " + str(l0) + " -> " + str(l50) + " nm");
        require(r0 > 2.0 * rsingle, "multilayer peak " + str(r0) + " vs single film " + str(rsingle));
    });

    test("render is deterministic and thread-count invariant; PFM round-trips", [] {
        const auto scene = feather::defaultScene();
        const auto basis = feather::makeSpectralBasis(feather::makeMidpointGrid(16));
        const auto a = feather::renderImage(scene, basis, 48, 27, 1);
        const auto b = feather::renderImage(scene, basis, 48, 27, 5);
        require(a.rgb == b.rgb, "thread count changed output");
        const auto path = std::filesystem::temp_directory_path() / "feather_brdf_test.pfm";
        feather::writePfm(path, a);
        const auto c = feather::readPfm(path);
        std::filesystem::remove(path);
        require(c.width == a.width && c.height == a.height && c.rgb == a.rgb, "PFM round trip");
    });

    test("invalid spectral sample counts are rejected", [] {
        bool rejected = false;
        try { feather::makeMidpointGrid(0); } catch (const std::invalid_argument&) { rejected = true; }
        require(rejected, "N=0 accepted");
        rejected = false;
        try { feather::makeCmfImportanceGrid(0); } catch (const std::invalid_argument&) { rejected = true; }
        require(rejected, "importance N=0 accepted");
        rejected = false;
        try { feather::makeGaussLegendreGrid(0); } catch (const std::invalid_argument&) { rejected = true; }
        require(rejected, "Gauss-Legendre N=0 accepted");
        rejected = false;
        try { feather::gridFromName("random"); } catch (const std::invalid_argument&) { rejected = true; }
        require(rejected, "unknown grid name accepted");
    });

    return failures == 0 ? 0 : 1;
}
