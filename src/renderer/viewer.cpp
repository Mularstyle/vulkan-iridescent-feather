#include "renderer/viewer.hpp"
#include "core/pfm.hpp"
#include "core/scene.hpp"
#include "renderer/feather_pass.hpp"
#include <vulkan/vulkan.h>
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include <VkBootstrap.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <numeric>
#include <sstream>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

namespace feather {
namespace {
void check(VkResult result, const char* operation) {
    if (result != VK_SUCCESS) throw std::runtime_error(std::string(operation) + " failed: VkResult " + std::to_string(result));
}
template<class T> T take(vkb::Result<T> result, const char* operation) {
    if (!result) throw std::runtime_error(std::string(operation) + ": " + result.error().message());
    return result.value();
}
struct ValidationState { std::atomic_uint errors{0}; };
VKAPI_ATTR VkBool32 VKAPI_CALL debugMessage(VkDebugUtilsMessageSeverityFlagBitsEXT severity,
    VkDebugUtilsMessageTypeFlagsEXT type, const VkDebugUtilsMessengerCallbackDataEXT* message, void* user) {
    const bool validation = (type & VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT) != 0;
    if (validation && (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT))
        ++static_cast<ValidationState*>(user)->errors;
    if (severity & (VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT))
        std::cerr << (validation ? "[validation] " : "[loader] ") << message->pMessage << '\n';
    return VK_FALSE;
}
#ifndef FEATHER_BUILD_TYPE
#define FEATHER_BUILD_TYPE "unknown"
#endif
struct Frame {
    VkCommandPool pool{};
    VkCommandBuffer command{};
    VkSemaphore acquired{};
    VkFence fence{};
    bool timed = false; // timestamps of this slot were written by its last submission
};
struct TimingStats { double mean = 0, median = 0, min = 0, max = 0, stddev = 0; };
TimingStats summarize(std::vector<double> ms) {
    TimingStats t;
    if (ms.empty()) return t;
    std::sort(ms.begin(), ms.end());
    t.min = ms.front();
    t.max = ms.back();
    t.median = ms.size() % 2 ? ms[ms.size() / 2] : 0.5 * (ms[ms.size() / 2 - 1] + ms[ms.size() / 2]);
    t.mean = std::accumulate(ms.begin(), ms.end(), 0.0) / ms.size();
    double var = 0;
    for (double x : ms) var += (x - t.mean) * (x - t.mean);
    t.stddev = std::sqrt(var / ms.size());
    return t;
}
std::string driverString(const VkPhysicalDeviceProperties& p) {
    std::ostringstream out;
    const auto v = p.driverVersion;
    if (p.vendorID == 0x10DE) out << ((v >> 22) & 0x3ff) << '.' << ((v >> 14) & 0xff); // NVIDIA packing
    else out << VK_API_VERSION_MAJOR(v) << '.' << VK_API_VERSION_MINOR(v) << '.' << VK_API_VERSION_PATCH(v);
    return out.str();
}
constexpr std::array<std::uint32_t, 5> kKeySamples{8, 16, 32, 50, 401};

class Viewer {
public:
    Viewer(const Options& options, ValidationState& validation) : options_(options), validation_(validation) {}
    ~Viewer() { cleanup(); }
    Viewer(const Viewer&) = delete;
    Viewer& operator=(const Viewer&) = delete;

    void initialize() {
        glfwSetErrorCallback([](int code, const char* message) { std::cerr << "GLFW " << code << ": " << message << '\n'; });
        if (!glfwInit()) throw std::runtime_error("GLFW initialization failed");
        glfwReady_ = true;
        if (!glfwVulkanSupported()) throw std::runtime_error("Vulkan loader/driver is unavailable");
        glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
        benchmark_ = !options_.benchmarkDir.empty() || !options_.recordPath.empty(); // both run offscreen
        if (benchmark_) glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE); // offscreen: window only provides a surface for device selection
        window_ = glfwCreateWindow(options_.width, options_.height, "Vulkan Iridescent Feather", nullptr, nullptr);
        if (!window_) throw std::runtime_error("Window creation failed");
        glfwSetWindowUserPointer(window_, this);
        glfwSetFramebufferSizeCallback(window_, [](GLFWwindow* window, int, int) {
            static_cast<Viewer*>(glfwGetWindowUserPointer(window))->resized_ = true;
        });
        glfwSetKeyCallback(window_, [](GLFWwindow* window, int key, int, int action, int) {
            if (action != GLFW_PRESS) return;
            auto* self = static_cast<Viewer*>(glfwGetWindowUserPointer(window));
            if (key == GLFW_KEY_ESCAPE) glfwSetWindowShouldClose(window, GLFW_TRUE);
            if (key >= GLFW_KEY_1 && key <= GLFW_KEY_5) self->samples_ = kKeySamples[static_cast<std::size_t>(key - GLFW_KEY_1)];
            if (key == GLFW_KEY_SPACE) self->orbit_ = !self->orbit_;
            if (key == GLFW_KEY_R) self->resetCamera();
            // Optimized weights are fitted to the start-up model, so the M toggle is disabled for that grid.
            // Species presets define one model, so M is disabled for them as well.
            if (key == GLFW_KEY_M && self->featherPass_.grid() != GridKind::Optimized && self->options_.species == "default")
                self->featherPass_.setMultilayer(!self->featherPass_.multilayer());
        });
        // Orbit camera: left-drag rotates around the feather, wheel zooms. Display only; benchmark keeps the scene camera.
        glfwSetMouseButtonCallback(window_, [](GLFWwindow* window, int button, int action, int) {
            if (button != GLFW_MOUSE_BUTTON_LEFT) return;
            auto* self = static_cast<Viewer*>(glfwGetWindowUserPointer(window));
            self->dragging_ = action == GLFW_PRESS;
            glfwGetCursorPos(window, &self->lastCursorX_, &self->lastCursorY_);
        });
        glfwSetCursorPosCallback(window_, [](GLFWwindow* window, double x, double y) {
            auto* self = static_cast<Viewer*>(glfwGetWindowUserPointer(window));
            if (!self->dragging_) return;
            self->rotateCamera(x - self->lastCursorX_, y - self->lastCursorY_);
            self->lastCursorX_ = x;
            self->lastCursorY_ = y;
        });
        glfwSetScrollCallback(window_, [](GLFWwindow* window, double, double yOffset) {
            static_cast<Viewer*>(glfwGetWindowUserPointer(window))->zoomCamera(yOffset);
        });
        resetCamera();

        // vk-bootstrap enables the Windows surface extensions; GLFW owns window creation only.
        vkb::InstanceBuilder instanceBuilder;
        instanceBuilder.set_app_name("Vulkan Iridescent Feather").require_api_version(1, 3, 0).set_headless(false);
        if (options_.validation) {
            instanceBuilder.enable_validation_layers()
                .set_debug_callback(debugMessage).set_debug_callback_user_data_pointer(&validation_)
                .add_validation_feature_enable(VK_VALIDATION_FEATURE_ENABLE_SYNCHRONIZATION_VALIDATION_EXT);
        }
        instance_ = take(instanceBuilder.build(), "Create Vulkan 1.3 instance");
        check(glfwCreateWindowSurface(instance_.instance, window_, nullptr, &surface_), "Create window surface");
        VkPhysicalDeviceVulkan13Features features{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
        features.dynamicRendering = VK_TRUE;
        features.synchronization2 = VK_TRUE;
        vkb::PhysicalDeviceSelector selector(instance_);
        selector.set_surface(surface_).prefer_gpu_device_type(vkb::PreferredDeviceType::discrete).allow_any_gpu_device_type(false)
            .set_required_features_13(features);
        if (!options_.gpuName.empty()) selector.set_name(options_.gpuName);
        physical_ = take(selector.select(), "Select suitable GPU (check --gpu-name and Vulkan 1.3 features)");
        // Optional profiling support: driver statistics (registers, spills) of the compiled shader for the benchmark.
        VkPhysicalDevicePipelineExecutablePropertiesFeaturesKHR executableFeatures{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PIPELINE_EXECUTABLE_PROPERTIES_FEATURES_KHR};
        executableFeatures.pipelineExecutableInfo = VK_TRUE;
        pipelineStatistics_ = physical_.enable_extension_if_present(VK_KHR_PIPELINE_EXECUTABLE_PROPERTIES_EXTENSION_NAME) &&
                              physical_.enable_extension_features_if_present(executableFeatures);
        std::cout << "GPU: " << physical_.properties.deviceName << '\n';
        std::cout << "Validation: " << (options_.validation ? "enabled (including synchronization)" : "disabled") << '\n';
        device_ = take(vkb::DeviceBuilder(physical_).build(), "Create logical device");
        graphics_ = take(device_.get_queue(vkb::QueueType::graphics), "Find graphics queue");
        present_ = take(device_.get_queue(vkb::QueueType::present), "Find present queue");
        graphicsFamily_ = take(device_.get_queue_index(vkb::QueueType::graphics), "Find graphics queue family");
        timestampValidBits_ = physical_.get_queue_families()[graphicsFamily_].timestampValidBits;
        if (timestampValidBits_ == 0) throw std::runtime_error("Graphics queue does not support timestamps");
        timestampPeriodNs_ = physical_.properties.limits.timestampPeriod;
        // A species preset fixes the material and its model; otherwise --model picks the project's default material.
        const Species species = speciesFromName(options_.species);
        Scene scene = sceneForSpecies(species);
        if (species == Species::Default) scene.material.model = options_.multilayer ? FilmModel::Multilayer : FilmModel::Airy;
        featherPass_.setCaptureStatistics(pipelineStatistics_);
        featherPass_.create(physical_.physical_device, device_.device, scene,
                            gridFromName(options_.grid));
        samples_ = options_.samples;
        VkQueryPoolCreateInfo queryInfo{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
        queryInfo.queryType = VK_QUERY_TYPE_TIMESTAMP;
        queryInfo.queryCount = static_cast<std::uint32_t>(2 * frames_.size());
        check(vkCreateQueryPool(device_.device, &queryInfo, nullptr, &queries_), "Create timestamp query pool");
        if (benchmark_) return;
        createSwapchain();
        for (auto& frame : frames_) {
            VkCommandPoolCreateInfo pool{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
            pool.queueFamilyIndex = graphicsFamily_;
            check(vkCreateCommandPool(device_.device, &pool, nullptr, &frame.pool), "Create command pool");
            VkCommandBufferAllocateInfo allocate{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
            allocate.commandPool = frame.pool;
            allocate.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
            allocate.commandBufferCount = 1;
            check(vkAllocateCommandBuffers(device_.device, &allocate, &frame.command), "Allocate command buffer");
            VkSemaphoreCreateInfo semaphore{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
            check(vkCreateSemaphore(device_.device, &semaphore, nullptr, &frame.acquired), "Create acquire semaphore");
            VkFenceCreateInfo fence{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
            fence.flags = VK_FENCE_CREATE_SIGNALED_BIT;
            check(vkCreateFence(device_.device, &fence, nullptr, &frame.fence), "Create frame fence");
        }
    }

    void run() {
        if (!options_.recordPath.empty()) { runRecord(); return; }
        if (benchmark_) { runBenchmark(); return; }
        bool resizedOnce = false, minimizedOnce = false, restored = false;
        double minimizedAt = 0.;
        while (!glfwWindowShouldClose(window_) && (options_.frames == 0 || presented_ < options_.frames)) {
            glfwPollEvents();
            if (options_.exerciseWindow) {
                if (!resizedOnce && presented_ >= 16) {
                    glfwSetWindowSize(window_, 960, 540);
                    resizedOnce = true;
                }
                if (!minimizedOnce && presented_ >= 32) {
                    glfwIconifyWindow(window_);
                    minimizedOnce = true;
                    minimizedAt = glfwGetTime();
                }
                if (minimizedOnce && !restored) {
                    if (glfwGetTime() - minimizedAt >= 0.15) {
                        glfwRestoreWindow(window_);
                        glfwSetWindowSize(window_, options_.width, options_.height);
                        restored = true;
                    } else { glfwWaitEventsTimeout(0.02); continue; }
                }
            }
            int width = 0, height = 0;
            glfwGetFramebufferSize(window_, &width, &height);
            if (width == 0 || height == 0) { glfwWaitEventsTimeout(0.05); continue; }
            if (resized_) createSwapchain();
            draw();
        }
        check(vkDeviceWaitIdle(device_.device), "Drain device");
        if (options_.frames != 0 && presented_ != options_.frames)
            throw std::runtime_error("Window closed before the requested frame count completed");
        if (options_.exerciseWindow && (!resizedOnce || !minimizedOnce || !restored || swapchainCount_ < 2))
            throw std::runtime_error("Window lifecycle diagnostic did not complete");
        std::cout << "Presented frames: " << presented_ << '\n';
        std::cout << "Swapchains created: " << swapchainCount_ << '\n';
        if (options_.exerciseWindow) std::cout << "Resize/minimize/restore: passed\n";
    }

private:
    void destroySwapchainResources() noexcept {
        for (auto semaphore : finished_) if (semaphore) vkDestroySemaphore(device_.device, semaphore, nullptr);
        finished_.clear();
        for (auto view : views_) if (view) vkDestroyImageView(device_.device, view, nullptr);
        views_.clear();
        images_.clear();
        initialized_.clear();
    }
    void createSwapchain() {
        int width = 0, height = 0;
        glfwGetFramebufferSize(window_, &width, &height);
        if (width == 0 || height == 0) return;
        check(vkDeviceWaitIdle(device_.device), "Wait before swapchain recreation");
        vkb::SwapchainBuilder builder(device_);
        builder.set_desired_extent(static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height))
            .set_desired_format({VK_FORMAT_B8G8R8A8_SRGB, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR})
            .set_desired_present_mode(VK_PRESENT_MODE_FIFO_KHR);
        if (swapchain_.swapchain) builder.set_old_swapchain(swapchain_);
        auto next = take(builder.build(), "Create swapchain");
        destroySwapchainResources();
        if (swapchain_.swapchain) vkb::destroy_swapchain(swapchain_);
        swapchain_ = next;
        images_ = take(swapchain_.get_images(), "Get swapchain images");
        // Retain each successful handle immediately, including on partial allocation failure.
        views_.assign(images_.size(), VK_NULL_HANDLE);
        for (std::size_t i = 0; i < images_.size(); ++i) {
            VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
            view.image = images_[i];
            view.viewType = VK_IMAGE_VIEW_TYPE_2D;
            view.format = swapchain_.image_format;
            view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            check(vkCreateImageView(device_.device, &view, nullptr, &views_[i]), "Create swapchain image view");
        }
        initialized_.assign(images_.size(), false);
        finished_.assign(images_.size(), VK_NULL_HANDLE);
        VkSemaphoreCreateInfo info{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        // Reacquiring an image protects its present-wait semaphore; frame fences alone do not.
        for (auto& semaphore : finished_)
            check(vkCreateSemaphore(device_.device, &info, nullptr, &semaphore), "Create per-image present semaphore");
        resized_ = false;
        ++swapchainCount_;
        std::cout << "Swapchain: " << swapchain_.extent.width << 'x' << swapchain_.extent.height << '\n';
    }
    // Spherical orbit around the scene target (the origin): yaw around +Y, pitch above the feather plane, distance.
    void resetCamera() {
        const Camera cam = defaultScene().camera;
        const Vec3 d = cam.eye - cam.target;
        camDistance_ = length(d);
        camPitch_ = std::asin(d.y / camDistance_);
        camYaw_ = std::atan2(d.z, d.x);
        turntableYaw0_ = camYaw_;
    }
    void rotateCamera(double dxPixels, double dyPixels) {
        constexpr double kRadPerPixel = 0.005;
        // Pitch stays above the plane: the shader shades the front side only (rays must travel downward).
        constexpr double kMinPitch = 5.0 * 3.14159265358979 / 180.0, kMaxPitch = 85.0 * 3.14159265358979 / 180.0;
        camYaw_ += dxPixels * kRadPerPixel;
        camPitch_ = std::clamp(camPitch_ + dyPixels * kRadPerPixel, kMinPitch, kMaxPitch);
    }
    void zoomCamera(double wheelSteps) { camDistance_ = std::clamp(camDistance_ * std::pow(0.9, wheelSteps), 1.0, 10.0); }
    Camera orbitCamera() const {
        Camera cam = defaultScene().camera;
        const double c = std::cos(camPitch_);
        cam.eye = cam.target + Vec3{c * std::cos(camYaw_), std::sin(camPitch_), c * std::sin(camYaw_)} * camDistance_;
        return cam;
    }
    // Turntable: yaw turns 2 pi over the period; pitch swings 70..25 deg twice per turn, so the view angle to the
    // feather normal changes and the film colour sweeps. Driven by the frame index so a recording is reproducible.
    void applyTurntable() {
        constexpr double kPi = 3.14159265358979, kDeg = kPi / 180.0;
        const std::uint32_t period = options_.frames != 0 ? options_.frames : 720;
        const double t = static_cast<double>(presented_ % period) / period; // [0, 1) of one turn
        camYaw_ = turntableYaw0_ + 2.0 * kPi * t;
        camPitch_ = (47.5 + 22.5 * std::cos(4.0 * kPi * t)) * kDeg;
    }
    FeatherPush displayPush() {
        if (options_.turntable) applyTurntable();
        const auto& config = featherPass_.config(samples_);
        FeatherPush push = featherPass_.makePush(swapchain_.extent, config, true, kDisplayExposure, orbitCamera());
        const double now = glfwGetTime();
        if (orbit_) {
            if (!orbitStarted_) { orbitAngle_ = std::atan2(push.lights[1][2], push.lights[1][0]); orbitStarted_ = true; }
            orbitAngle_ += 0.6 * (now - lastTime_); // rad/s
        }
        lastTime_ = now;
        if (orbitStarted_) {
            // Rim light orbits around +Y at its original radius and height, so theta_d (and the film colour) sweeps.
            const double radius = std::hypot(push.lights[1][0], push.lights[1][2]);
            push.lights[1][0] = static_cast<float>(radius * std::cos(orbitAngle_));
            push.lights[1][2] = static_cast<float>(radius * std::sin(orbitAngle_));
        }
        return push;
    }
    void record(VkCommandBuffer command, std::uint32_t image, std::uint32_t slot) {
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        check(vkBeginCommandBuffer(command, &begin), "Begin commands");
        vkCmdResetQueryPool(command, queries_, 2 * slot, 2);
        VkImageMemoryBarrier2 barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
        // Chain the layout transition to the acquire semaphore's COLOR_ATTACHMENT_OUTPUT wait.
        barrier.srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
        barrier.dstStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
        barrier.dstAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
        barrier.oldLayout = initialized_[image] ? VK_IMAGE_LAYOUT_PRESENT_SRC_KHR : VK_IMAGE_LAYOUT_UNDEFINED;
        barrier.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.image = images_[image];
        barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
        dependency.imageMemoryBarrierCount = 1;
        dependency.pImageMemoryBarriers = &barrier;
        vkCmdPipelineBarrier2(command, &dependency);

        VkRenderingAttachmentInfo color{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
        color.imageView = views_[image];
        color.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        color.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        color.clearValue.color = {{0.015f, 0.055f, 0.075f, 1.f}};
        VkRenderingInfo rendering{VK_STRUCTURE_TYPE_RENDERING_INFO};
        rendering.renderArea = {{0, 0}, swapchain_.extent};
        rendering.layerCount = 1;
        rendering.colorAttachmentCount = 1;
        rendering.pColorAttachments = &color;
        vkCmdBeginRendering(command, &rendering);
        vkCmdWriteTimestamp2(command, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, queries_, 2 * slot);
        featherPass_.draw(command, swapchain_.image_format, swapchain_.extent, displayPush());
        vkCmdWriteTimestamp2(command, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, queries_, 2 * slot + 1);
        vkCmdEndRendering(command);

        barrier.srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
        barrier.srcAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
        barrier.dstStageMask = VK_PIPELINE_STAGE_2_NONE;
        barrier.dstAccessMask = 0;
        barrier.oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        barrier.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        vkCmdPipelineBarrier2(command, &dependency);
        check(vkEndCommandBuffer(command), "End commands");
    }
    void draw() {
        auto& frame = frames_[frameIndex_];
        constexpr auto forever = std::numeric_limits<std::uint64_t>::max();
        check(vkWaitForFences(device_.device, 1, &frame.fence, VK_TRUE, forever), "Wait frame fence");
        const auto slot = static_cast<std::uint32_t>(frameIndex_);
        if (frame.timed) {
            std::array<std::uint64_t, 2> stamps{};
            check(vkGetQueryPoolResults(device_.device, queries_, 2 * slot, 2, sizeof(stamps), stamps.data(), sizeof(std::uint64_t),
                                        VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT), "Read frame timestamps");
            updateTitle(elapsedMs(stamps[0], stamps[1]));
        }
        std::uint32_t image = 0;
        auto acquired = vkAcquireNextImageKHR(device_.device, swapchain_.swapchain, forever, frame.acquired, VK_NULL_HANDLE, &image);
        if (acquired == VK_ERROR_OUT_OF_DATE_KHR) { createSwapchain(); return; }
        if (acquired != VK_SUBOPTIMAL_KHR) check(acquired, "Acquire swapchain image");
        check(vkResetCommandPool(device_.device, frame.pool, 0), "Reset frame command pool");
        record(frame.command, image, slot);
        frame.timed = true;
        check(vkResetFences(device_.device, 1, &frame.fence), "Reset frame fence");
        VkSemaphoreSubmitInfo wait{VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO};
        wait.semaphore = frame.acquired;
        wait.stageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
        VkSemaphoreSubmitInfo signal{VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO};
        signal.semaphore = finished_[image];
        signal.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
        VkCommandBufferSubmitInfo command{VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO};
        command.commandBuffer = frame.command;
        VkSubmitInfo2 submit{VK_STRUCTURE_TYPE_SUBMIT_INFO_2};
        submit.waitSemaphoreInfoCount = 1;
        submit.pWaitSemaphoreInfos = &wait;
        submit.commandBufferInfoCount = 1;
        submit.pCommandBufferInfos = &command;
        submit.signalSemaphoreInfoCount = 1;
        submit.pSignalSemaphoreInfos = &signal;
        check(vkQueueSubmit2(graphics_, 1, &submit, frame.fence), "Submit frame");
        initialized_[image] = true;
        VkPresentInfoKHR present{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
        present.waitSemaphoreCount = 1;
        present.pWaitSemaphores = &finished_[image];
        present.swapchainCount = 1;
        present.pSwapchains = &swapchain_.swapchain;
        present.pImageIndices = &image;
        const auto result = vkQueuePresentKHR(present_, &present);
        frameIndex_ = (frameIndex_ + 1) % frames_.size();
        if (result == VK_SUCCESS || result == VK_SUBOPTIMAL_KHR) ++presented_;
        else if (result != VK_ERROR_OUT_OF_DATE_KHR) check(result, "Present frame");
        if (result == VK_ERROR_OUT_OF_DATE_KHR || result == VK_SUBOPTIMAL_KHR || acquired == VK_SUBOPTIMAL_KHR || resized_)
            createSwapchain();
    }
    double elapsedMs(std::uint64_t start, std::uint64_t end) const {
        const std::uint64_t mask = timestampValidBits_ >= 64 ? ~0ull : ((1ull << timestampValidBits_) - 1);
        return static_cast<double>((end - start) & mask) * timestampPeriodNs_ * 1e-6;
    }
    void updateTitle(double gpuMs) {
        const double now = glfwGetTime();
        if (now - lastTitle_ < 0.25) return;
        lastTitle_ = now;
        std::ostringstream title;
        title << "Iridescent Feather | " << (featherPass_.multilayer() ? "multilayer" : "single film") << " | "
              << samples_ << " spectral samples | GPU " << std::fixed << std::setprecision(3) << gpuMs
              << " ms | 1-5: samples, M: model | drag: rotate, wheel: zoom, R: reset | Space: orbit light";
        glfwSetWindowTitle(window_, title.str().c_str());
    }
    void destroyOffscreen() noexcept {
        if (benchFence_) vkDestroyFence(device_.device, benchFence_, nullptr);
        if (benchPool_) vkDestroyCommandPool(device_.device, benchPool_, nullptr);
        destroyBuffer(device_.device, readback_);
        if (offView_) vkDestroyImageView(device_.device, offView_, nullptr);
        if (offImage_) vkDestroyImage(device_.device, offImage_, nullptr);
        if (offMemory_) vkFreeMemory(device_.device, offMemory_, nullptr);
        benchFence_ = VK_NULL_HANDLE; benchPool_ = VK_NULL_HANDLE; offView_ = VK_NULL_HANDLE;
        offImage_ = VK_NULL_HANDLE; offMemory_ = VK_NULL_HANDLE;
    }
    static constexpr VkFormat kOffscreenFormat = VK_FORMAT_R32G32B32A32_SFLOAT; // linear float radiance, no clamping
    void createOffscreen(VkExtent2D extent) {
        VkImageCreateInfo image{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        image.imageType = VK_IMAGE_TYPE_2D;
        image.format = kOffscreenFormat;
        image.extent = {extent.width, extent.height, 1};
        image.mipLevels = 1;
        image.arrayLayers = 1;
        image.samples = VK_SAMPLE_COUNT_1_BIT;
        image.tiling = VK_IMAGE_TILING_OPTIMAL;
        image.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        image.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        check(vkCreateImage(device_.device, &image, nullptr, &offImage_), "Create offscreen image");
        VkMemoryRequirements req{};
        vkGetImageMemoryRequirements(device_.device, offImage_, &req);
        VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        alloc.allocationSize = req.size;
        alloc.memoryTypeIndex = findMemoryType(physical_.physical_device, req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        if (alloc.memoryTypeIndex == UINT32_MAX) throw std::runtime_error("No device-local memory for offscreen image");
        check(vkAllocateMemory(device_.device, &alloc, nullptr, &offMemory_), "Allocate offscreen image memory");
        check(vkBindImageMemory(device_.device, offImage_, offMemory_, 0), "Bind offscreen image memory");
        VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        view.image = offImage_;
        view.viewType = VK_IMAGE_VIEW_TYPE_2D;
        view.format = kOffscreenFormat;
        view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        check(vkCreateImageView(device_.device, &view, nullptr, &offView_), "Create offscreen image view");
        readback_ = createHostBuffer(physical_.physical_device, device_.device,
                                     static_cast<VkDeviceSize>(extent.width) * extent.height * 16, VK_BUFFER_USAGE_TRANSFER_DST_BIT, false);
        VkCommandPoolCreateInfo pool{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        pool.queueFamilyIndex = graphicsFamily_;
        check(vkCreateCommandPool(device_.device, &pool, nullptr, &benchPool_), "Create benchmark command pool");
        VkCommandBufferAllocateInfo allocate{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        allocate.commandPool = benchPool_;
        allocate.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        allocate.commandBufferCount = 1;
        check(vkAllocateCommandBuffers(device_.device, &allocate, &benchCommand_), "Allocate benchmark command buffer");
        VkFenceCreateInfo fence{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        check(vkCreateFence(device_.device, &fence, nullptr, &benchFence_), "Create benchmark fence");
    }
    // One offscreen frame: [timestamp] render fullscreen pass [timestamp] (+ copy to readback buffer when requested).
    void recordOffscreen(VkExtent2D extent, const FeatherPush& push, bool readback) {
        VkCommandBuffer command = benchCommand_;
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        check(vkBeginCommandBuffer(command, &begin), "Begin benchmark commands");
        vkCmdResetQueryPool(command, queries_, 0, 2);
        VkImageMemoryBarrier2 barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
        // Previous frame may have read the image with a copy; contents are discarded (UNDEFINED) and fully rewritten.
        barrier.srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT | VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
        barrier.dstStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
        barrier.dstAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
        barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        barrier.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.image = offImage_;
        barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
        dependency.imageMemoryBarrierCount = 1;
        dependency.pImageMemoryBarriers = &barrier;
        vkCmdPipelineBarrier2(command, &dependency);

        VkRenderingAttachmentInfo color{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
        color.imageView = offView_;
        color.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        color.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE; // every pixel is written by the fullscreen triangle
        color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        VkRenderingInfo rendering{VK_STRUCTURE_TYPE_RENDERING_INFO};
        rendering.renderArea = {{0, 0}, extent};
        rendering.layerCount = 1;
        rendering.colorAttachmentCount = 1;
        rendering.pColorAttachments = &color;
        vkCmdWriteTimestamp2(command, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, queries_, 0);
        vkCmdBeginRendering(command, &rendering);
        featherPass_.draw(command, kOffscreenFormat, extent, push);
        vkCmdEndRendering(command);
        vkCmdWriteTimestamp2(command, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, queries_, 1);

        if (readback) {
            barrier.srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
            barrier.srcAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
            barrier.dstStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
            barrier.dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT;
            barrier.oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
            vkCmdPipelineBarrier2(command, &dependency);
            VkBufferImageCopy region{};
            region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            region.imageExtent = {extent.width, extent.height, 1};
            vkCmdCopyImageToBuffer(command, offImage_, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback_.buffer, 1, &region);
            VkBufferMemoryBarrier2 toHost{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2};
            toHost.srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
            toHost.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
            toHost.dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT;
            toHost.dstAccessMask = VK_ACCESS_2_HOST_READ_BIT;
            toHost.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            toHost.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            toHost.buffer = readback_.buffer;
            toHost.size = VK_WHOLE_SIZE;
            VkDependencyInfo hostDependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
            hostDependency.bufferMemoryBarrierCount = 1;
            hostDependency.pBufferMemoryBarriers = &toHost;
            vkCmdPipelineBarrier2(command, &hostDependency);
        }
        check(vkEndCommandBuffer(command), "End benchmark commands");
    }
    double submitAndTime() {
        VkCommandBufferSubmitInfo command{VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO};
        command.commandBuffer = benchCommand_;
        VkSubmitInfo2 submit{VK_STRUCTURE_TYPE_SUBMIT_INFO_2};
        submit.commandBufferInfoCount = 1;
        submit.pCommandBufferInfos = &command;
        check(vkQueueSubmit2(graphics_, 1, &submit, benchFence_), "Submit benchmark frame");
        check(vkWaitForFences(device_.device, 1, &benchFence_, VK_TRUE, std::numeric_limits<std::uint64_t>::max()), "Wait benchmark frame");
        check(vkResetFences(device_.device, 1, &benchFence_), "Reset benchmark fence");
        std::array<std::uint64_t, 2> stamps{};
        check(vkGetQueryPoolResults(device_.device, queries_, 0, 2, sizeof(stamps), stamps.data(), sizeof(std::uint64_t),
                                    VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT), "Read benchmark timestamps");
        check(vkResetCommandPool(device_.device, benchPool_, 0), "Reset benchmark command pool");
        return elapsedMs(stamps[0], stamps[1]);
    }
    void runBenchmark() {
        namespace fs = std::filesystem;
        const fs::path dir(options_.benchmarkDir);
        fs::create_directories(dir);
        const VkExtent2D extent{static_cast<std::uint32_t>(options_.width), static_cast<std::uint32_t>(options_.height)};
        createOffscreen(extent);
        const std::string shaderStats = featherPass_.pipelineStatisticsJson(kOffscreenFormat, featherPass_.multilayer());
        std::cout << "Fragment shader statistics: " << shaderStats << '\n';
        std::ostringstream json;
        const auto& props = physical_.properties;
        json << std::setprecision(9) << "{\n"
             << "  \"generator\": \"feather-viewer --benchmark\",\n"
             << "  \"gpu\": \"" << props.deviceName << "\",\n"
             << "  \"vendor_id\": " << props.vendorID << ", \"device_id\": " << props.deviceID << ",\n"
             << "  \"driver_version\": \"" << driverString(props) << "\", \"driver_version_raw\": " << props.driverVersion << ",\n"
             << "  \"vulkan_api\": \"" << VK_API_VERSION_MAJOR(props.apiVersion) << '.' << VK_API_VERSION_MINOR(props.apiVersion) << '.'
             << VK_API_VERSION_PATCH(props.apiVersion) << "\",\n"
             << "  \"build_type\": \"" << FEATHER_BUILD_TYPE << "\",\n"
             << "  \"validation\": " << (options_.validation ? "true" : "false") << ",\n"
             << "  \"model\": \"" << (featherPass_.multilayer() ? "multilayer" : "airy") << "\",\n"
             << "  \"grid\": \"" << gridName(featherPass_.grid()) << "\",\n"
             << "  \"species\": \"" << options_.species << "\",\n"
             << "  \"presentation\": \"none (offscreen R32G32B32A32_SFLOAT, no swapchain, VSync not involved)\",\n"
             << "  \"width\": " << extent.width << ", \"height\": " << extent.height << ",\n"
             << "  \"warmup_frames\": " << options_.warmup << ", \"measured_frames\": " << options_.frames << ",\n"
             << "  \"timestamp_period_ns\": " << timestampPeriodNs_ << ", \"timestamp_valid_bits\": " << timestampValidBits_ << ",\n"
             << "  \"timed_region\": \"vkCmdBeginRendering..vkCmdEndRendering of the fullscreen spectral pass (ALL_COMMANDS timestamps)\",\n"
             << "  \"scene_buffer_device_local\": " << (featherPass_.sceneBufferDeviceLocal() ? "true" : "false") << ",\n"
             << "  \"pipeline_statistics\": " << shaderStats << ",\n"
             << "  \"configs\": [\n";
        const auto& configs = featherPass_.configs();
        for (std::size_t c = 0; c < configs.size(); ++c) {
            const auto& config = configs[c];
            const FeatherPush push = featherPass_.makePush(extent, config, false, 1.0f);
            std::vector<double> ms;
            const std::uint32_t total = options_.warmup + options_.frames;
            for (std::uint32_t i = 0; i < total; ++i) {
                recordOffscreen(extent, push, i + 1 == total);
                const double t = submitAndTime();
                if (i >= options_.warmup) ms.push_back(t);
            }
            Image image{options_.width, options_.height, std::vector<float>(static_cast<std::size_t>(extent.width) * extent.height * 3)};
            const float* src = static_cast<const float*>(readback_.mapped);
            for (std::size_t p = 0; p < static_cast<std::size_t>(extent.width) * extent.height; ++p)
                for (int ch = 0; ch < 3; ++ch) image.rgb[p * 3 + ch] = src[p * 4 + ch];
            const std::string file = "gpu_" + config.name + ".pfm";
            writePfm(dir / file, image);
            const auto stats = summarize(ms);
            std::cout << std::fixed << std::setprecision(4) << "GPU " << std::setw(8) << config.name << ": median " << stats.median
                      << " ms, mean " << stats.mean << " ms, min " << stats.min << " ms, max " << stats.max << " ms -> " << file << '\n';
            json << "    {\"name\": \"" << config.name << "\", \"samples\": " << config.count << ", \"pfm\": \"" << file
                 << "\", \"ms_mean\": " << stats.mean << ", \"ms_median\": " << stats.median << ", \"ms_min\": " << stats.min
                 << ", \"ms_max\": " << stats.max << ", \"ms_stddev\": " << stats.stddev << "}" << (c + 1 < configs.size() ? "," : "") << "\n";
        }
        json << "  ]\n}\n";
        std::ofstream(dir / "gpu_timings.json") << json.str();
        std::cout << "Wrote " << (dir / "gpu_timings.json").string() << '\n';
    }
    // Offscreen turntable for a demo video: same display push as the window (exposure + clamp to [0,1], linear),
    // sRGB OETF applied here (the swapchain does it in window mode), 8 bits per channel, frames appended to one file:
    //   ffmpeg -f rawvideo -pix_fmt rgb24 -s WxH -framerate 60 -i FILE.rgb out.mp4
    void runRecord() {
        const VkExtent2D extent{static_cast<std::uint32_t>(options_.width), static_cast<std::uint32_t>(options_.height)};
        createOffscreen(extent);
        std::ofstream out(options_.recordPath, std::ios::binary);
        if (!out) throw std::runtime_error("Cannot open " + options_.recordPath);
        const std::size_t pixels = static_cast<std::size_t>(extent.width) * extent.height;
        std::vector<unsigned char> frame(pixels * 3);
        auto encode = [](float v) {
            const double c = std::clamp(static_cast<double>(v), 0.0, 1.0);
            const double s = c <= 0.0031308 ? 12.92 * c : 1.055 * std::pow(c, 1.0 / 2.4) - 0.055;
            return static_cast<unsigned char>(std::lround(s * 255.0));
        };
        for (presented_ = 0; presented_ < options_.frames; ++presented_) {
            applyTurntable();
            const FeatherPush push = featherPass_.makePush(extent, featherPass_.config(samples_), true, kDisplayExposure, orbitCamera());
            recordOffscreen(extent, push, true);
            submitAndTime();
            const float* src = static_cast<const float*>(readback_.mapped);
            for (std::size_t p = 0; p < pixels; ++p)
                for (int ch = 0; ch < 3; ++ch) frame[p * 3 + ch] = encode(src[p * 4 + ch]);
            out.write(reinterpret_cast<const char*>(frame.data()), static_cast<std::streamsize>(frame.size()));
        }
        std::cout << "Recorded " << presented_ << " frames " << extent.width << 'x' << extent.height << " rgb24 -> "
                  << options_.recordPath << '\n';
    }
    void cleanup() noexcept {
        if (device_.device) {
            vkDeviceWaitIdle(device_.device);
            for (const auto& frame : frames_) {
                if (frame.fence) vkDestroyFence(device_.device, frame.fence, nullptr);
                if (frame.acquired) vkDestroySemaphore(device_.device, frame.acquired, nullptr);
                if (frame.pool) vkDestroyCommandPool(device_.device, frame.pool, nullptr);
            }
            destroySwapchainResources();
            if (swapchain_.swapchain) vkb::destroy_swapchain(swapchain_);
            destroyOffscreen();
            if (queries_) vkDestroyQueryPool(device_.device, queries_, nullptr);
            featherPass_.destroy(device_.device);
            vkb::destroy_device(device_);
        }
        if (surface_) vkDestroySurfaceKHR(instance_.instance, surface_, nullptr);
        if (instance_.instance) vkb::destroy_instance(instance_);
        if (window_) glfwDestroyWindow(window_);
        if (glfwReady_) glfwTerminate();
    }
    static constexpr float kDisplayExposure = 3.0f;
    Options options_;
    ValidationState& validation_;
    bool glfwReady_ = false, resized_ = false, benchmark_ = false, orbit_ = false, orbitStarted_ = false;
    std::uint32_t samples_ = 16, timestampValidBits_ = 0;
    float timestampPeriodNs_ = 1.0f;
    double orbitAngle_ = 0.0, lastTime_ = 0.0, lastTitle_ = 0.0;
    bool dragging_ = false;
    double lastCursorX_ = 0.0, lastCursorY_ = 0.0;
    double camYaw_ = 0.0, camPitch_ = 0.0, camDistance_ = 1.0; // orbit camera state [rad, rad, feather units]
    double turntableYaw0_ = 0.0;                                // yaw at turntable start [rad] (the reset view)
    FeatherPass featherPass_;
    bool pipelineStatistics_ = false; // VK_KHR_pipeline_executable_properties enabled
    VkQueryPool queries_{};
    VkImage offImage_{};
    VkDeviceMemory offMemory_{};
    VkImageView offView_{};
    GpuBuffer readback_{};
    VkCommandPool benchPool_{};
    VkCommandBuffer benchCommand_{};
    VkFence benchFence_{};
    GLFWwindow* window_{};
    vkb::Instance instance_{};
    VkSurfaceKHR surface_{};
    vkb::PhysicalDevice physical_{};
    vkb::Device device_{};
    vkb::Swapchain swapchain_{};
    VkQueue graphics_{}, present_{};
    std::uint32_t graphicsFamily_ = 0, presented_ = 0, swapchainCount_ = 0;
    std::array<Frame, 2> frames_{};
    std::size_t frameIndex_ = 0;
    std::vector<VkImage> images_;
    std::vector<VkImageView> views_;
    std::vector<VkSemaphore> finished_;
    std::vector<bool> initialized_;
};
}
int runViewer(const Options& options) {
    ValidationState validation;
    {
        Viewer viewer(options, validation);
        viewer.initialize();
        viewer.run();
    }
    std::cout << "Validation errors: " << validation.errors.load() << '\n';
    return validation.errors.load() == 0 ? 0 : 1;
}
}
