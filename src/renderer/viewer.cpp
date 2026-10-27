#include "renderer/viewer.hpp"
#include <vulkan/vulkan.h>
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include <VkBootstrap.h>
#include <array>
#include <atomic>
#include <cstdint>
#include <iostream>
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
struct Frame {
    VkCommandPool pool{};
    VkCommandBuffer command{};
    VkSemaphore acquired{};
    VkFence fence{};
};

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
        window_ = glfwCreateWindow(options_.width, options_.height, "Vulkan Iridescent Feather - Week 1", nullptr, nullptr);
        if (!window_) throw std::runtime_error("Window creation failed");
        glfwSetWindowUserPointer(window_, this);
        glfwSetFramebufferSizeCallback(window_, [](GLFWwindow* window, int, int) {
            static_cast<Viewer*>(glfwGetWindowUserPointer(window))->resized_ = true;
        });
        glfwSetKeyCallback(window_, [](GLFWwindow* window, int key, int, int action, int) {
            if (key == GLFW_KEY_ESCAPE && action == GLFW_PRESS) glfwSetWindowShouldClose(window, GLFW_TRUE);
        });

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
        std::cout << "GPU: " << physical_.properties.deviceName << '\n';
        std::cout << "Validation: " << (options_.validation ? "enabled (including synchronization)" : "disabled") << '\n';
        device_ = take(vkb::DeviceBuilder(physical_).build(), "Create logical device");
        graphics_ = take(device_.get_queue(vkb::QueueType::graphics), "Find graphics queue");
        present_ = take(device_.get_queue(vkb::QueueType::present), "Find present queue");
        graphicsFamily_ = take(device_.get_queue_index(vkb::QueueType::graphics), "Find graphics queue family");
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
    void record(VkCommandBuffer command, std::uint32_t image) {
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        check(vkBeginCommandBuffer(command, &begin), "Begin commands");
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
        std::uint32_t image = 0;
        auto acquired = vkAcquireNextImageKHR(device_.device, swapchain_.swapchain, forever, frame.acquired, VK_NULL_HANDLE, &image);
        if (acquired == VK_ERROR_OUT_OF_DATE_KHR) { createSwapchain(); return; }
        if (acquired != VK_SUBOPTIMAL_KHR) check(acquired, "Acquire swapchain image");
        check(vkResetCommandPool(device_.device, frame.pool, 0), "Reset frame command pool");
        record(frame.command, image);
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
            vkb::destroy_device(device_);
        }
        if (surface_) vkDestroySurfaceKHR(instance_.instance, surface_, nullptr);
        if (instance_.instance) vkb::destroy_instance(instance_);
        if (window_) glfwDestroyWindow(window_);
        if (glfwReady_) glfwTerminate();
    }
    Options options_;
    ValidationState& validation_;
    bool glfwReady_ = false, resized_ = false;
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
