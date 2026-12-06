// feather-reference: renders the fixed evaluation scene on the CPU in double precision.
//   --samples 0 (default) : dense numerical reference, 401 nodes 380..780 nm, trapezoid rule
//   --samples N           : N-sample midpoint grid (same grid the GPU uses; for shader cross-checks)
//   --model airy|multilayer : specular reflectance model (default airy = single thin film)
//   --grid uniform|cmf|gauss|optimized : N-sample wavelength set (ignored for the dense grid), see core/spectral.hpp
//   --species default|rockdove|starling|bronzewing : FeatherLab-based material preset (sets the model; see core/scene.hpp)
// Output: linear sRGB PFM (before tone mapping) + a small JSON manifest next to it.
#include "core/pfm.hpp"
#include "core/sample_basis.hpp"
#include "core/scene.hpp"
#include "core/spectral.hpp"
#include <charconv>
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
void usage() {
    std::cout << "Usage: feather-reference --out <file.pfm> [--width 1920] [--height 1080] [--samples 0|N] [--threads T] [--model airy|multilayer] [--grid uniform|cmf|gauss|optimized]\n"
                 "       [--species default|rockdove|starling|bronzewing]\n";
}
}

int main(int argc, char** argv) {
    try {
        std::filesystem::path outPath;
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
            else if (arg == "--help") { usage(); return 0; }
            else throw std::invalid_argument("Unknown argument: " + std::string(arg));
        }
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
