// feather-reference: renders the fixed evaluation scene on the CPU in double precision.
//   --samples 0 (default) : dense numerical reference, 401 nodes 380..780 nm, trapezoid rule
//   --samples N           : N-sample midpoint grid (same grid the GPU uses; for shader cross-checks)
//   --model airy|multilayer : specular reflectance model (default airy = single thin film)
//   --grid uniform|cmf|gauss|optimized : N-sample wavelength set (ignored for the dense grid), see core/spectral.hpp
//   --species default|rockdove|starling|bronzewing : FeatherLab-based material preset (sets the model; see core/scene.hpp)
//   --export-basis FILE.json : write the GPU inputs for every material (default airy/multilayer + species) and grid
//                              (uniform, optimized; N = 4/6/8/16/32/50) plus the dense 401 basis, then exit (web viewer)
// Output: linear sRGB PFM (before tone mapping) + a small JSON manifest next to it.
#include "core/pfm.hpp"
#include "core/sample_basis.hpp"
#include "core/scene.hpp"
#include "core/spectral.hpp"
#include <charconv>
#include <cstring>
#include <iomanip>
#include <numbers>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>

namespace {
int parseInt(std::string_view text, int lo, int hi, const char* name) {
    int value = 0;
    const auto [ptr, ec] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (ec != std::errc{} || ptr != text.data() + text.size() || value < lo || value > hi)
        throw std::invalid_argument(std::string("Invalid ") + name + ": " + std::string(text));
    return value;
}
// JSON export of exactly what FeatherPass::create uploads to the SceneData buffer (feather.frag), so a WebGL port can
// use the same numbers: header vec4s in the same order, the spectral basis (lambda [nm], linear sRGB weight) per
// configuration, the default camera frame and the lights. Values are written with 17 significant digits (double).
void writeVec4(std::ostream& out, double x, double y = 0.0, double z = 0.0, double w = 0.0) {
    out << '[' << x << ", " << y << ", " << z << ", " << w << ']';
}
void writeBasis(std::ostream& out, const feather::SpectralBasis& basis) {
    out << '[';
    for (std::size_t k = 0; k < basis.lambdaNm.size(); ++k) {
        out << (k ? ", " : "");
        writeVec4(out, basis.lambdaNm[k], basis.rgbWeight[k].r, basis.rgbWeight[k].g, basis.rgbWeight[k].b);
    }
    out << ']';
}
void exportBasis(const std::filesystem::path& path) {
    if (path.has_parent_path()) std::filesystem::create_directories(path.parent_path());
    std::ofstream out(path);
    out << std::setprecision(17);
    struct Entry { const char* name; feather::Species species; feather::FilmModel model; };
    const Entry entries[] = {{"default_airy", feather::Species::Default, feather::FilmModel::Airy},
                             {"default_multilayer", feather::Species::Default, feather::FilmModel::Multilayer},
                             {"rockdove", feather::Species::RockDove, feather::FilmModel::Airy},
                             {"starling", feather::Species::Starling, feather::FilmModel::Airy},
                             {"bronzewing", feather::Species::Bronzewing, feather::FilmModel::Multilayer}};
    const feather::Scene base = feather::defaultScene();
    const feather::CameraBasis cam = feather::cameraBasis(base.camera);
    out << "{\n  \"generator\": \"feather-reference --export-basis\",\n"
        << "  \"note\": \"header = SceneData vec4s of feather.frag in order (ids as integers); basis rows = [lambda nm, r, g, b]\",\n"
        << "  \"camera\": {\"eye\": [" << cam.eye.x << ", " << cam.eye.y << ", " << cam.eye.z << "], \"right\": [" << cam.right.x
        << ", " << cam.right.y << ", " << cam.right.z << "], \"up\": [" << cam.up.x << ", " << cam.up.y << ", " << cam.up.z
        << "], \"forward\": [" << cam.forward.x << ", " << cam.forward.y << ", " << cam.forward.z << "], \"target\": ["
        << base.camera.target.x << ", " << base.camera.target.y << ", " << base.camera.target.z << "], \"tan_half_fov\": "
        << cam.tanHalf << "},\n  \"lights\": [";
    for (std::size_t i = 0; i < base.lights.size(); ++i) {
        out << (i ? ", " : "");
        writeVec4(out, base.lights[i].position.x, base.lights[i].position.y, base.lights[i].position.z, base.lights[i].intensity);
    }
    out << "],\n  \"dense401\": ";
    writeBasis(out, feather::makeSpectralBasis(feather::makeDenseGrid()));
    out << ",\n  \"materials\": {";
    bool firstMaterial = true;
    for (const Entry& e : entries) {
        feather::Scene scene = feather::sceneForSpecies(e.species);
        scene.material.model = e.model;
        const auto& F = scene.feather;
        const auto& m = scene.material;
        const auto& st = m.stack;
        out << (firstMaterial ? "" : ",") << "\n    \"" << e.name << "\": {\"model\": " << (e.model == feather::FilmModel::Multilayer ? 1 : 0)
            << ", \"layers\": " << st.layerCount << ", \"seed\": " << F.seed << ",\n      \"header\": [";
        firstMaterial = false;
        // Same order and values as FeatherPass::create (feather_pass.cpp).
        writeVec4(out, std::tan(scene.camera.verticalFovDeg * std::numbers::pi / 360.0), scene.camera.supersampleGrid); out << ", ";
        writeVec4(out, F.halfLength, F.widthPos, F.widthNeg, F.rachisCurve); out << ", ";
        writeVec4(out, F.rachisRadius, F.quillLength, F.rachisAlbedo, F.ragged); out << ", ";
        writeVec4(out, F.barbPeriod, F.barbSlope, F.barbTanBase, F.barbTanGain); out << ", ";
        writeVec4(out, F.barbCurvature, F.barbJitter, F.gapWidth); out << ", ";
        writeVec4(out, F.barbulePeriod, F.barbuleSlope, F.thicknessVariation, F.thicknessGradient); out << ", ";
        writeVec4(out, m.film.ambientIndex, m.film.filmIndex, m.film.thicknessNm, m.roughnessAlpha); out << ", ";
        writeVec4(out, m.film.baseIndex.real(), m.film.baseIndex.imag(), m.diffuseAlbedo); out << ", ";
        writeVec4(out, F.seed, st.layerCount); out << ", ";
        writeVec4(out, st.substrateIndex.real(), st.substrateIndex.imag(), st.ambientIndex);
        for (int j = 0; j < feather::kMaxLayers; ++j) {
            out << ", ";
            if (j < st.layerCount) writeVec4(out, st.layers[j].index.real(), st.layers[j].index.imag(), st.layers[j].thicknessNm);
            else writeVec4(out, 0.0);
        }
        out << "],\n      \"bases\": {";
        bool firstGrid = true;
        for (feather::GridKind grid : {feather::GridKind::Midpoint, feather::GridKind::Optimized}) {
            out << (firstGrid ? "" : ",") << "\n        \"" << feather::gridName(grid) << "\": {";
            firstGrid = false;
            bool firstN = true;
            for (int n : {4, 6, 8, 16, 32, 50}) {
                out << (firstN ? "" : ", ") << "\"" << n << "\": ";
                firstN = false;
                writeBasis(out, feather::makeSampleBasis(grid, n, m));
            }
            out << '}';
        }
        out << "}}";
    }
    out << "\n  }\n}\n";
    if (!out) throw std::runtime_error("Cannot write " + path.string());
    std::cout << "Wrote " << path.string() << '\n';
}
void usage() {
    std::cout << "Usage: feather-reference --out <file.pfm> [--width 1920] [--height 1080] [--samples 0|N] [--threads T] [--model airy|multilayer] [--grid uniform|cmf|gauss|optimized]\n"
                 "       [--species default|rockdove|starling|bronzewing]\n"
                 "       feather-reference --export-basis <file.json>\n";
}
}

int main(int argc, char** argv) {
    try {
        std::filesystem::path outPath, exportPath;
        int width = 1920, height = 1080, samples = 0;
        feather::FilmModel model = feather::FilmModel::Airy;
        feather::GridKind gridKind = feather::GridKind::Midpoint;
        feather::Species species = feather::Species::Default;
        int threads = static_cast<int>(std::max(1u, std::thread::hardware_concurrency()));
        for (int i = 1; i < argc; ++i) {
            const std::string_view arg = argv[i];
            auto value = [&]() -> std::string_view {
                if (i + 1 >= argc) throw std::invalid_argument(std::string("Missing value for ") + std::string(arg));
                return argv[++i];
            };
            if (arg == "--out") outPath = std::filesystem::path(std::string(value()));
            else if (arg == "--width") width = parseInt(value(), 1, 8192, "width");
            else if (arg == "--height") height = parseInt(value(), 1, 8192, "height");
            else if (arg == "--samples") samples = parseInt(value(), 0, 4096, "samples");
            else if (arg == "--threads") threads = parseInt(value(), 1, 256, "threads");
            else if (arg == "--model") {
                const std::string_view name = value();
                if (name == "airy") model = feather::FilmModel::Airy;
                else if (name == "multilayer") model = feather::FilmModel::Multilayer;
                else throw std::invalid_argument("--model must be airy or multilayer");
            }
            else if (arg == "--grid") gridKind = feather::gridFromName(value());
            else if (arg == "--species") species = feather::speciesFromName(value());
            else if (arg == "--export-basis") exportPath = std::filesystem::path(std::string(value()));
            else if (arg == "--help") { usage(); return 0; }
            else throw std::invalid_argument("Unknown argument: " + std::string(arg));
        }
        if (!exportPath.empty()) { exportBasis(exportPath); return 0; }
        if (outPath.empty()) { usage(); return 2; }
        if (outPath.has_parent_path()) std::filesystem::create_directories(outPath.parent_path());

        feather::Scene scene = feather::sceneForSpecies(species);
        if (species == feather::Species::Default) scene.material.model = model; // presets fix their own model
        const feather::SpectralBasis basis = samples == 0 ? feather::makeSpectralBasis(feather::makeDenseGrid())
                                                          : feather::makeSampleBasis(gridKind, samples, scene.material);
        const auto start = std::chrono::steady_clock::now();
        const feather::Image image = feather::renderImage(scene, basis, width, height, static_cast<unsigned>(threads));
        const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        feather::writePfm(outPath, image);

        const auto& m = scene.material;
        const auto& F = scene.feather;
        std::ofstream manifest(std::filesystem::path(outPath).replace_extension(".json"));
        manifest << "{\n"
                 << "  \"generator\": \"feather-reference\",\n"
                 << "  \"mode\": \"" << (samples == 0 ? "dense-trapezoid" : feather::gridName(gridKind)) << "\",\n"
                 << "  \"spectral_samples\": " << basis.lambdaNm.size() << ",\n"
                 << "  \"lambda_range_nm\": [380, 780],\n"
                 << "  \"cmf\": \"CIE 1931 2deg, Wyman-Sloan-Shirley 2013 multi-lobe fit\",\n"
                 << "  \"illuminant\": \"E (flat), white-balanced to linear sRGB (1,1,1)\",\n"
                 << "  \"width\": " << width << ", \"height\": " << height << ",\n"
                 << "  \"species\": \"" << feather::speciesName(species) << "\",\n"
                 << "  \"model\": \"" << (scene.material.model == feather::FilmModel::Multilayer ? "multilayer" : "airy") << "\",\n"
                 << "  \"multilayer\": {\"layers\": [";
        for (int j = 0; j < m.stack.layerCount; ++j)
            manifest << (j ? ", " : "") << "{\"n\": [" << m.stack.layers[j].index.real() << ", " << m.stack.layers[j].index.imag()
                     << "], \"thickness_nm\": " << m.stack.layers[j].thicknessNm << "}";
        manifest << "], \"substrate\": [" << m.stack.substrateIndex.real() << ", " << m.stack.substrateIndex.imag() << "]},\n"
                 << "  \"film\": {\"n_film\": " << m.film.filmIndex << ", \"thickness_nm_base\": " << m.film.thicknessNm
                 << ", \"n_base\": [" << m.film.baseIndex.real() << ", " << m.film.baseIndex.imag() << "]},\n"
                 << "  \"ggx_alpha\": " << m.roughnessAlpha << ", \"diffuse_albedo\": " << m.diffuseAlbedo << ",\n"
                 << "  \"lights\": [";
        for (std::size_t i = 0; i < scene.lights.size(); ++i) {
            const auto& light = scene.lights[i];
            manifest << (i ? ", " : "") << "{\"position\": [" << light.position.x << ", " << light.position.y << ", "
                     << light.position.z << "], \"intensity\": " << light.intensity << "}";
        }
        manifest << "],\n"
                 << "  \"camera\": {\"eye\": [" << scene.camera.eye.x << ", " << scene.camera.eye.y << ", " << scene.camera.eye.z
                 << "], \"vertical_fov_deg\": " << scene.camera.verticalFovDeg
                 << ", \"supersample_grid\": " << scene.camera.supersampleGrid << "},\n"
                 << "  \"feather\": {\"half_length\": " << F.halfLength << ", \"width_pos\": " << F.widthPos
                 << ", \"width_neg\": " << F.widthNeg << ", \"barb_period\": " << F.barbPeriod
                 << ", \"barbule_period\": " << F.barbulePeriod << ", \"thickness_variation\": " << F.thicknessVariation
                 << ", \"thickness_gradient\": " << F.thicknessGradient << ", \"seed\": " << F.seed << "},\n"
                 << "  \"threads\": " << threads << ",\n"
                 << "  \"cpu_seconds\": " << seconds << "\n"
                 << "}\n";
        std::cout << "Wrote " << outPath.string() << " (" << width << "x" << height << ", " << basis.lambdaNm.size()
                  << " spectral samples, " << threads << " threads, " << seconds << " s)\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "error: " << e.what() << '\n';
        return 1;
    }
}
