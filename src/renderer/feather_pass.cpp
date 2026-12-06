#include "renderer/feather_pass.hpp"
#include "core/sample_basis.hpp"
#include "core/spectral.hpp"
#include <array>
#include <cstddef>
#include <sstream>
#include <cmath>
#include <cstring>
#include <numbers>
#include <stdexcept>

namespace feather {
namespace {
// SPIR-V generated at build time by glslc (-mfmt=num), see CMakeLists.txt.
const std::uint32_t kVertSpv[] = {
#include "fullscreen.vert.inc"
};
const std::uint32_t kFragSpv[] = {
#include "feather.frag.inc"
};

VkShaderModule makeModule(VkDevice device, const std::uint32_t* code, std::size_t bytes) {
    VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    info.codeSize = bytes;
    info.pCode = code;
    VkShaderModule module{};
    checkVk(vkCreateShaderModule(device, &info, nullptr, &module), "Create shader module");
    return module;
}
void put(float* dst, double x, double y = 0.0, double z = 0.0, double w = 0.0) {
    dst[0] = static_cast<float>(x); dst[1] = static_cast<float>(y);
    dst[2] = static_cast<float>(z); dst[3] = static_cast<float>(w);
}
constexpr std::size_t kHeaderVec4 = 10 + kMaxLayers; // must match the fixed members of SceneData in feather.frag
}

void checkVk(VkResult result, const char* operation) {
    if (result != VK_SUCCESS) throw std::runtime_error(std::string(operation) + " failed: VkResult " + std::to_string(result));
}

std::uint32_t findMemoryType(VkPhysicalDevice physical, std::uint32_t typeBits, VkMemoryPropertyFlags required) {
    VkPhysicalDeviceMemoryProperties props{};
    vkGetPhysicalDeviceMemoryProperties(physical, &props);
    for (std::uint32_t i = 0; i < props.memoryTypeCount; ++i)
        if ((typeBits & (1u << i)) && (props.memoryTypes[i].propertyFlags & required) == required) return i;
    return UINT32_MAX;
}

GpuBuffer createHostBuffer(VkPhysicalDevice physical, VkDevice device, VkDeviceSize size, VkBufferUsageFlags usage,
                           bool preferDeviceLocal) {
    GpuBuffer out;
    out.size = size;
    VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    info.size = size;
    info.usage = usage;
    info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    checkVk(vkCreateBuffer(device, &info, nullptr, &out.buffer), "Create buffer");
    VkMemoryRequirements req{};
    vkGetBufferMemoryRequirements(device, out.buffer, &req);
    constexpr VkMemoryPropertyFlags host = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    std::uint32_t type = UINT32_MAX;
    if (preferDeviceLocal) {
        type = findMemoryType(physical, req.memoryTypeBits, host | VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        out.deviceLocal = type != UINT32_MAX;
    }
    if (type == UINT32_MAX) type = findMemoryType(physical, req.memoryTypeBits, host);
    if (type == UINT32_MAX) { vkDestroyBuffer(device, out.buffer, nullptr); throw std::runtime_error("No host-visible memory type"); }
    VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    alloc.allocationSize = req.size;
    alloc.memoryTypeIndex = type;
    if (vkAllocateMemory(device, &alloc, nullptr, &out.memory) != VK_SUCCESS) {
        vkDestroyBuffer(device, out.buffer, nullptr);
        throw std::runtime_error("Allocate buffer memory failed");
    }
    checkVk(vkBindBufferMemory(device, out.buffer, out.memory, 0), "Bind buffer memory");
    checkVk(vkMapMemory(device, out.memory, 0, VK_WHOLE_SIZE, 0, &out.mapped), "Map buffer memory");
    return out;
}

void destroyBuffer(VkDevice device, GpuBuffer& buffer) noexcept {
    if (buffer.mapped) vkUnmapMemory(device, buffer.memory);
    if (buffer.buffer) vkDestroyBuffer(device, buffer.buffer, nullptr);
    if (buffer.memory) vkFreeMemory(device, buffer.memory, nullptr);
    buffer = {};
}

void FeatherPass::create(VkPhysicalDevice physical, VkDevice device, const Scene& scene, GridKind grid) {
    device_ = device;
    grid_ = grid;
    scene_ = scene;
    multilayer_ = scene.material.model == FilmModel::Multilayer;
    // Spectral bases: the four GPU configurations plus the dense grid (GPU float version of the reference).
    std::vector<SpectralBasis> bases;
    for (int n : {4, 6, 8, 16, 32, 50}) {
        bases.push_back(makeSampleBasis(grid, n, scene.material));
        configs_.push_back({"n" + std::to_string(n), 0, static_cast<std::uint32_t>(n)});
    }
    bases.push_back(makeSpectralBasis(makeDenseGrid()));
    configs_.push_back({"dense401", 0, static_cast<std::uint32_t>(kDenseSamples)});
    std::uint32_t total = 0;
    for (std::size_t i = 0; i < bases.size(); ++i) { configs_[i].offset = total; total += configs_[i].count; }

    std::vector<float> data((kHeaderVec4 + total) * 4, 0.0f);
    // Camera position/basis are push constants (makePush); only the field of view and supersampling are here.
    const Camera& cam = scene.camera;
    float* h = data.data();
    put(h + 0, std::tan(cam.verticalFovDeg * std::numbers::pi / 360.0), cam.supersampleGrid);
    const Feather& F = scene.feather;
    put(h + 4, F.halfLength, F.widthPos, F.widthNeg, F.rachisCurve);
    put(h + 8, F.rachisRadius, F.quillLength, F.rachisAlbedo, F.ragged);
    put(h + 12, F.barbPeriod, F.barbSlope, F.barbTanBase, F.barbTanGain);
    put(h + 16, F.barbCurvature, F.barbJitter, F.gapWidth);
    put(h + 20, F.barbulePeriod, F.barbuleSlope, F.thicknessVariation, F.thicknessGradient);
    const Material& m = scene.material;
    put(h + 24, m.film.ambientIndex, m.film.filmIndex, m.film.thicknessNm, m.roughnessAlpha);
    put(h + 28, m.film.baseIndex.real(), m.film.baseIndex.imag(), m.diffuseAlbedo);
    const Multilayer& stack = m.stack;
    // uvec4 member: copied bit-exact, never converted. x = hash seed, y = multilayer layer count.
    const std::uint32_t ids[4] = {F.seed, static_cast<std::uint32_t>(stack.layerCount), 0u, 0u};
    std::memcpy(h + 32, ids, sizeof(ids));
    put(h + 36, stack.substrateIndex.real(), stack.substrateIndex.imag(), stack.ambientIndex);
    for (int j = 0; j < stack.layerCount; ++j)
        put(h + 40 + 4 * j, stack.layers[j].index.real(), stack.layers[j].index.imag(), stack.layers[j].thicknessNm);
    float* s = h + kHeaderVec4 * 4;
    for (const auto& basis : bases)
        for (std::size_t k = 0; k < basis.lambdaNm.size(); ++k, s += 4)
            put(s, basis.lambdaNm[k], basis.rgbWeight[k].r, basis.rgbWeight[k].g, basis.rgbWeight[k].b);

    buffer_ = createHostBuffer(physical, device, data.size() * sizeof(float), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, true);
    std::memcpy(buffer_.mapped, data.data(), data.size() * sizeof(float));

    VkDescriptorSetLayoutBinding binding{};
    binding.binding = 0;
    binding.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    binding.descriptorCount = 1;
    binding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    VkDescriptorSetLayoutCreateInfo setInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    setInfo.bindingCount = 1;
    setInfo.pBindings = &binding;
    checkVk(vkCreateDescriptorSetLayout(device, &setInfo, nullptr, &setLayout_), "Create descriptor set layout");
    VkDescriptorPoolSize poolSize{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1};
    VkDescriptorPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    poolInfo.maxSets = 1;
    poolInfo.poolSizeCount = 1;
    poolInfo.pPoolSizes = &poolSize;
    checkVk(vkCreateDescriptorPool(device, &poolInfo, nullptr, &pool_), "Create descriptor pool");
    VkDescriptorSetAllocateInfo allocInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    allocInfo.descriptorPool = pool_;
    allocInfo.descriptorSetCount = 1;
    allocInfo.pSetLayouts = &setLayout_;
    checkVk(vkAllocateDescriptorSets(device, &allocInfo, &set_), "Allocate descriptor set");
    VkDescriptorBufferInfo bufferInfo{buffer_.buffer, 0, VK_WHOLE_SIZE};
    VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    write.dstSet = set_;
    write.dstBinding = 0;
    write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    write.pBufferInfo = &bufferInfo;
    vkUpdateDescriptorSets(device, 1, &write, 0, nullptr);

    VkPushConstantRange range{VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(FeatherPush)};
    VkPipelineLayoutCreateInfo layoutInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    layoutInfo.setLayoutCount = 1;
    layoutInfo.pSetLayouts = &setLayout_;
    layoutInfo.pushConstantRangeCount = 1;
    layoutInfo.pPushConstantRanges = &range;
    checkVk(vkCreatePipelineLayout(device, &layoutInfo, nullptr, &layout_), "Create pipeline layout");
    vert_ = makeModule(device, kVertSpv, sizeof(kVertSpv));
    frag_ = makeModule(device, kFragSpv, sizeof(kFragSpv));
}

VkPipeline FeatherPass::pipelineFor(VkFormat format, bool multilayer) {
    const auto key = std::make_pair(format, multilayer);
    if (auto it = pipelines_.find(key); it != pipelines_.end()) return it->second;
    // constant_id 0 in feather.frag: MODEL (0 = single Airy film, 1 = multilayer).
    // constant_id 1: LAYERS, the multilayer layer count (compile-time loop bound, see feather.frag).
    struct { std::uint32_t model; std::int32_t layers; } constants{multilayer ? 1u : 0u, scene_.material.stack.layerCount};
    const std::array<VkSpecializationMapEntry, 2> entries{{{0, offsetof(decltype(constants), model), sizeof(std::uint32_t)},
                                                           {1, offsetof(decltype(constants), layers), sizeof(std::int32_t)}}};
    const VkSpecializationInfo specialization{static_cast<std::uint32_t>(entries.size()), entries.data(), sizeof(constants), &constants};
    std::array<VkPipelineShaderStageCreateInfo, 2> stages{};
    stages[0] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, vert_, "main", nullptr};
    stages[1] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, frag_, "main", &specialization};
    VkPipelineVertexInputStateCreateInfo vertexInput{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    viewport.viewportCount = 1;
    viewport.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    raster.polygonMode = VK_POLYGON_MODE_FILL;
    raster.cullMode = VK_CULL_MODE_NONE;
    raster.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    raster.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo multisample{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineColorBlendAttachmentState blendAttachment{};
    blendAttachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    VkPipelineColorBlendStateCreateInfo blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    blend.attachmentCount = 1;
    blend.pAttachments = &blendAttachment;
    std::array<VkDynamicState, 2> dynamicStates{VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    dynamic.dynamicStateCount = static_cast<std::uint32_t>(dynamicStates.size());
    dynamic.pDynamicStates = dynamicStates.data();
    VkPipelineRenderingCreateInfo rendering{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
    rendering.colorAttachmentCount = 1;
    rendering.pColorAttachmentFormats = &format;
    VkGraphicsPipelineCreateInfo info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    info.pNext = &rendering;
    info.stageCount = static_cast<std::uint32_t>(stages.size());
    info.pStages = stages.data();
    info.pVertexInputState = &vertexInput;
    info.pInputAssemblyState = &assembly;
    info.pViewportState = &viewport;
    info.pRasterizationState = &raster;
    info.pMultisampleState = &multisample;
    info.pColorBlendState = &blend;
    info.pDynamicState = &dynamic;
    info.layout = layout_;
    if (captureStatistics_) info.flags |= VK_PIPELINE_CREATE_CAPTURE_STATISTICS_BIT_KHR;
    VkPipeline pipeline{};
    checkVk(vkCreateGraphicsPipelines(device_, VK_NULL_HANDLE, 1, &info, nullptr, &pipeline), "Create graphics pipeline");
    pipelines_[key] = pipeline;
    return pipeline;
}

std::string FeatherPass::pipelineStatisticsJson(VkFormat format, bool multilayer) {
    if (!captureStatistics_) return "null";
    const VkPipeline pipeline = pipelineFor(format, multilayer);
    auto getProperties = reinterpret_cast<PFN_vkGetPipelineExecutablePropertiesKHR>(
        vkGetDeviceProcAddr(device_, "vkGetPipelineExecutablePropertiesKHR"));
    auto getStatistics = reinterpret_cast<PFN_vkGetPipelineExecutableStatisticsKHR>(
        vkGetDeviceProcAddr(device_, "vkGetPipelineExecutableStatisticsKHR"));
    if (!getProperties || !getStatistics) return "null";
    VkPipelineInfoKHR pipelineInfo{VK_STRUCTURE_TYPE_PIPELINE_INFO_KHR};
    pipelineInfo.pipeline = pipeline;
    std::uint32_t count = 0;
    checkVk(getProperties(device_, &pipelineInfo, &count, nullptr), "Query pipeline executables");
    std::vector<VkPipelineExecutablePropertiesKHR> executables(count, {VK_STRUCTURE_TYPE_PIPELINE_EXECUTABLE_PROPERTIES_KHR});
    checkVk(getProperties(device_, &pipelineInfo, &count, executables.data()), "Query pipeline executables");
    std::ostringstream out;
    out << "{";
    bool first = true;
    for (std::uint32_t e = 0; e < count; ++e) {
        if (!(executables[e].stages & VK_SHADER_STAGE_FRAGMENT_BIT)) continue;
        VkPipelineExecutableInfoKHR exec{VK_STRUCTURE_TYPE_PIPELINE_EXECUTABLE_INFO_KHR};
        exec.pipeline = pipeline;
        exec.executableIndex = e;
        std::uint32_t n = 0;
        checkVk(getStatistics(device_, &exec, &n, nullptr), "Query pipeline statistics");
        std::vector<VkPipelineExecutableStatisticKHR> stats(n, {VK_STRUCTURE_TYPE_PIPELINE_EXECUTABLE_STATISTIC_KHR});
        checkVk(getStatistics(device_, &exec, &n, stats.data()), "Query pipeline statistics");
        for (const auto& s : stats) {
            out << (first ? "" : ", ") << "\"" << executables[e].name << ": " << s.name << "\": ";
            first = false;
            switch (s.format) {
            case VK_PIPELINE_EXECUTABLE_STATISTIC_FORMAT_BOOL32_KHR: out << (s.value.b32 ? "true" : "false"); break;
            case VK_PIPELINE_EXECUTABLE_STATISTIC_FORMAT_INT64_KHR: out << s.value.i64; break;
            case VK_PIPELINE_EXECUTABLE_STATISTIC_FORMAT_UINT64_KHR: out << s.value.u64; break;
            default: out << s.value.f64; break;
            }
        }
    }
    out << "}";
    return out.str();
}

void FeatherPass::draw(VkCommandBuffer command, VkFormat format, VkExtent2D extent, const FeatherPush& push) {
    VkViewport vp{0.0f, 0.0f, static_cast<float>(extent.width), static_cast<float>(extent.height), 0.0f, 1.0f};
    VkRect2D scissor{{0, 0}, extent};
    vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineFor(format, multilayer_));
    vkCmdSetViewport(command, 0, 1, &vp);
    vkCmdSetScissor(command, 0, 1, &scissor);
    vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_GRAPHICS, layout_, 0, 1, &set_, 0, nullptr);
    vkCmdPushConstants(command, layout_, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(FeatherPush), &push);
    vkCmdDraw(command, 3, 1, 0, 0);
}

FeatherPush FeatherPass::makePush(VkExtent2D extent, const SpectralConfig& config, bool toneMap, float exposure) const {
    return makePush(extent, config, toneMap, exposure, scene_.camera);
}

FeatherPush FeatherPass::makePush(VkExtent2D extent, const SpectralConfig& config, bool toneMap, float exposure,
                                  const Camera& camera) const {
    FeatherPush push;
    // Same basis as primaryRay() (scene.cpp), evaluated in double then rounded to float.
    const CameraBasis b = cameraBasis(camera);
    put(push.eye, b.eye.x, b.eye.y, b.eye.z);
    put(push.right, b.right.x, b.right.y, b.right.z);
    put(push.up, b.up.x, b.up.y, b.up.z);
    put(push.forward, b.forward.x, b.forward.y, b.forward.z);
    push.width = extent.width;
    push.height = extent.height;
    push.sampleOffset = config.offset;
    push.sampleCount = config.count;
    for (std::size_t i = 0; i < 2; ++i) {
        const auto& light = scene_.lights[i];
        put(push.lights[i], light.position.x, light.position.y, light.position.z, light.intensity);
    }
    push.flags = toneMap ? kPushToneMap : 0u;
    push.exposure = exposure;
    return push;
}

const SpectralConfig& FeatherPass::config(std::uint32_t samples) const {
    for (const auto& c : configs_) if (c.count == samples) return c;
    throw std::invalid_argument("No spectral configuration with " + std::to_string(samples) + " samples");
}

void FeatherPass::destroy(VkDevice device) noexcept {
    for (auto& [key, pipeline] : pipelines_) vkDestroyPipeline(device, pipeline, nullptr);
    pipelines_.clear();
    if (frag_) vkDestroyShaderModule(device, frag_, nullptr);
    if (vert_) vkDestroyShaderModule(device, vert_, nullptr);
    if (layout_) vkDestroyPipelineLayout(device, layout_, nullptr);
    if (pool_) vkDestroyDescriptorPool(device, pool_, nullptr);
    if (setLayout_) vkDestroyDescriptorSetLayout(device, setLayout_, nullptr);
    destroyBuffer(device, buffer_);
    frag_ = vert_ = VK_NULL_HANDLE;
    layout_ = VK_NULL_HANDLE;
    pool_ = VK_NULL_HANDLE;
    setLayout_ = VK_NULL_HANDLE;
}
}
