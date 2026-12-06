#pragma once
// Vulkan resources for the spectral feather shader: scene/spectral-basis storage buffer, descriptor set,
// pipeline layout and one graphics pipeline per colour-attachment format (dynamic rendering).
#include "core/scene.hpp"
#include "core/spectral.hpp"
#include <vulkan/vulkan.h>
#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace feather {
struct GpuBuffer {
    VkBuffer buffer{};
    VkDeviceMemory memory{};
    void* mapped{};
    VkDeviceSize size = 0;
    bool deviceLocal = false;
};
// Prefers DEVICE_LOCAL | HOST_VISIBLE | HOST_COHERENT (resizable BAR), falls back to HOST_VISIBLE | HOST_COHERENT.
GpuBuffer createHostBuffer(VkPhysicalDevice physical, VkDevice device, VkDeviceSize size, VkBufferUsageFlags usage,
                           bool preferDeviceLocal);
void destroyBuffer(VkDevice device, GpuBuffer& buffer) noexcept;
std::uint32_t findMemoryType(VkPhysicalDevice physical, std::uint32_t typeBits, VkMemoryPropertyFlags required);
void checkVk(VkResult result, const char* operation);

// Must match `Push` in shaders/feather.frag (std430 push-constant layout, 120 bytes;
// Vulkan guarantees maxPushConstantsSize >= 128). The camera lives here so the viewer can orbit it per frame.
struct FeatherPush {
    float eye[4]{}, right[4]{}, up[4]{}, forward[4]{}; // world space; w unused
    std::uint32_t width = 0, height = 0, sampleOffset = 0, sampleCount = 0;
    float lights[2][4]{};
    std::uint32_t flags = 0;  // bit 0: tone map (display)
    float exposure = 1.0f;
};
static_assert(sizeof(FeatherPush) == 120, "push constant layout must match the shader");

// One spectral configuration inside the shared sample array.
struct SpectralConfig {
    std::string name;      // "n8", ..., "dense401"
    std::uint32_t offset;  // first entry in scene.samples[]
    std::uint32_t count;   // number of wavelength samples
};

class FeatherPass {
public:
    // grid: wavelength set for the 4..50 configurations (core/spectral.hpp GridKind); dense401 is fixed. The optimized
    // kind fits its weights to scene.material (model and film/stack), so it is only valid for that model.
    void create(VkPhysicalDevice physical, VkDevice device, const Scene& scene, GridKind grid = GridKind::Midpoint);
    void destroy(VkDevice device) noexcept;
    // Records viewport/scissor, pipeline, descriptor set, push constants and a 3-vertex draw.
    // Must be called inside vkCmdBeginRendering with a single colour attachment of `format`.
    void draw(VkCommandBuffer command, VkFormat format, VkExtent2D extent, const FeatherPush& push);
    // Push constants for the scene's own camera (benchmark/evaluation) or for any other camera (interactive orbit).
    FeatherPush makePush(VkExtent2D extent, const SpectralConfig& config, bool toneMap, float exposure) const;
    FeatherPush makePush(VkExtent2D extent, const SpectralConfig& config, bool toneMap, float exposure, const Camera& camera) const;
    const std::vector<SpectralConfig>& configs() const { return configs_; }
    const SpectralConfig& config(std::uint32_t samples) const;
    bool sceneBufferDeviceLocal() const { return buffer_.deviceLocal; }
    GridKind grid() const { return grid_; }
    // Profiling: when the device enabled VK_KHR_pipeline_executable_properties, pipelines are created with
    // CAPTURE_STATISTICS and pipelineStatisticsJson() returns the driver's per-stage statistics (e.g. register count,
    // local memory / spill sizes on NVIDIA) for the fragment shader as a JSON object. Call before the first draw.
    void setCaptureStatistics(bool on) { captureStatistics_ = on; }
    std::string pipelineStatisticsJson(VkFormat format, bool multilayer);
    bool multilayer() const { return multilayer_; }
    void setMultilayer(bool on) { multilayer_ = on; }

private:
    // One pipeline per (attachment format, reflectance model): the model is a specialization constant, so each
    // variant is compiled without the other model's code (the Airy timing does not pay for multilayer registers).
    VkPipeline pipelineFor(VkFormat format, bool multilayer);
    VkDevice device_{};
    Scene scene_{};
    GpuBuffer buffer_{};
    VkDescriptorSetLayout setLayout_{};
    VkDescriptorPool pool_{};
    VkDescriptorSet set_{};
    VkPipelineLayout layout_{};
    VkShaderModule vert_{}, frag_{};
    std::map<std::pair<VkFormat, bool>, VkPipeline> pipelines_;
    std::vector<SpectralConfig> configs_;
    bool multilayer_ = false;
    GridKind grid_ = GridKind::Midpoint;
    bool captureStatistics_ = false;
};
constexpr std::uint32_t kPushToneMap = 1u;
}
