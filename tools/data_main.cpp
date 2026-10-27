#include "core/numeric.hpp"
#include <bit>
#include <charconv>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string_view>

int main(int argc, char** argv) {
    try {
        std::filesystem::path output = "generated";
        std::uint32_t seed = 1, resolution = 64;
        for (int i = 1; i < argc; ++i) {
            const std::string_view flag = argv[i];
            if (flag == "--help") {
                std::cout << "feather-data [--output DIRECTORY] [--seed NONZERO_UINT32] [--resolution 1..4096]\n";
                return 0;
            }
            if (flag != "--output" && flag != "--seed" && flag != "--resolution") throw std::invalid_argument("Unknown generator option");
            if (++i == argc) throw std::invalid_argument("Missing generator option value");
            if (flag == "--output") { output = argv[i]; continue; }
            std::uint32_t number = 0;
            const std::string_view text = argv[i];
            const auto result = std::from_chars(text.data(), text.data() + text.size(), number);
            if (result.ec != std::errc{} || result.ptr != text.data() + text.size() || number == 0)
                throw std::invalid_argument("Expected a nonzero uint32 value");
            if (flag == "--seed") seed = number; else resolution = number;
        }
        auto values = feather::makeNoise(seed, resolution, resolution);
        std::filesystem::create_directories(output);
        // Refuse to overwrite an earlier generated dataset without an explicit new output folder.
        const auto noisePath = output / "procedural-noise.f32";
        const auto manifestPath = output / "manifest.json";
        if (std::filesystem::exists(noisePath) || std::filesystem::exists(manifestPath))
            throw std::runtime_error("Output already contains generated data; choose a new directory");
        static_assert(std::endian::native == std::endian::little && std::numeric_limits<float>::is_iec559);
        std::ofstream noise(noisePath, std::ios::binary);
        noise.exceptions(std::ios::badbit | std::ios::failbit);
        noise.write(reinterpret_cast<const char*>(values.data()), static_cast<std::streamsize>(values.size() * sizeof(float)));
        noise.close();
        std::ofstream manifest(manifestPath);
        manifest.exceptions(std::ios::badbit | std::ios::failbit);
        manifest << "{\n  \"schema_version\": 1,\n  \"purpose\": \"synthetic scaffold inputs, not measured feathers\",\n"
                 << "  \"noise\": {\"algorithm\": \"xorshift32-high24\", \"seed\": " << seed
                 << ", \"width\": " << resolution << ", \"height\": " << resolution
                 << ", \"format\": \"float32-le\", \"file\": \"procedural-noise.f32\"},\n"
                 << "  \"presets\": [\n"
                 << "    {\"name\": \"synthetic-blue\", \"peak_nm\": 450, \"bandwidth_nm\": 30},\n"
                 << "    {\"name\": \"synthetic-green\", \"peak_nm\": 550, \"bandwidth_nm\": 45},\n"
                 << "    {\"name\": \"synthetic-red\", \"peak_nm\": 650, \"bandwidth_nm\": 60}\n  ]\n}\n";
        manifest.close();
        std::cout << "Generated " << values.size() << " noise values and three synthetic presets in " << output.string() << '\n';
        return 0;
    } catch (const std::exception& e) { std::cerr << "Error: " << e.what() << '\n'; return 1; }
}
