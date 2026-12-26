#pragma once

// The smallest Vulkan host that times the renderer: one device and queue, an offscreen target without a window or
// presentation, and one frame at a time, which it waits for and retires.
#include <kumihimo/vulkan/renderer.hpp>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

class OffscreenHost {
public:
    static constexpr VkFormat format = VK_FORMAT_R8G8B8A8_SRGB;

    // With `validate`, requires the Khronos validation layer and counts its errors.
    explicit OffscreenHost(bool validate) {
        create_instance(validate);
        select_device();
        create_device();
        pass_ = make_pass(false);
        resume_ = make_pass(true);
    }
    OffscreenHost(const OffscreenHost&) = delete;
    OffscreenHost& operator=(const OffscreenHost&) = delete;
    ~OffscreenHost() {
        if (device_) vkDeviceWaitIdle(device_);
        destroy(texture_);
        destroy(target_);
        if (framebuffer_) vkDestroyFramebuffer(device_, framebuffer_, nullptr);
        if (sampler_) vkDestroySampler(device_, sampler_, nullptr);
        for (auto pass : {pass_, resume_})
            if (pass) vkDestroyRenderPass(device_, pass, nullptr);
        if (fence_) vkDestroyFence(device_, fence_, nullptr);
        if (pool_) vkDestroyCommandPool(device_, pool_, nullptr);
        if (device_) vkDestroyDevice(device_, nullptr);
        if (messenger_)
            reinterpret_cast<PFN_vkDestroyDebugUtilsMessengerEXT>(
                vkGetInstanceProcAddr(instance_, "vkDestroyDebugUtilsMessengerEXT"))(instance_, messenger_, nullptr);
        if (instance_) vkDestroyInstance(instance_, nullptr);
    }

    // What the renderer borrows, without its shaders.
    kumihimo::VulkanContext context() const {
        kumihimo::VulkanContext context;
        context.physical_device = physical_;
        context.device = device_;
        context.render_pass = pass_;
        context.format = format;
        context.timestamp_queue_family = family_;
        return context;
    }
    const std::string& device_name() const { return name_; }
    unsigned validation_errors() const { return errors_; }

    // Replaces the target when the size changes. No renderer frame may be unretired.
    void resize(VkExtent2D extent) {
        if (framebuffer_ && extent.width == extent_.width && extent.height == extent_.height) return;
        if (framebuffer_) vkDestroyFramebuffer(device_, framebuffer_, nullptr);
        framebuffer_ = VK_NULL_HANDLE;
        destroy(target_);
        target_ = make_image(extent, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
        VkFramebufferCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
        info.renderPass = pass_;
        info.attachmentCount = 1;
        info.pAttachments = &target_.view;
        info.width = extent.width;
        info.height = extent.height;
        info.layers = 1;
        require(vkCreateFramebuffer(device_, &info, nullptr, &framebuffer_), "create framebuffer");
        extent_ = extent;
    }
    // Creates a sampled image with `rgba` texels in rows from the top, once.
    void upload_texture(VkExtent2D extent, std::span<const std::uint8_t> rgba) {
        if (texture_.view) return;
        texture_ = make_image(extent, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
        VkBufferCreateInfo buffer_info{};
        buffer_info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        buffer_info.size = rgba.size();
        buffer_info.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
        VkBuffer staging;
        require(vkCreateBuffer(device_, &buffer_info, nullptr, &staging), "create staging");
        VkMemoryRequirements requirements;
        vkGetBufferMemoryRequirements(device_, staging, &requirements);
        const auto memory =
            allocate(requirements, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        require(vkBindBufferMemory(device_, staging, memory, 0), "bind staging");
        void* mapped;
        require(vkMapMemory(device_, memory, 0, VK_WHOLE_SIZE, 0, &mapped), "map staging");
        std::memcpy(mapped, rgba.data(), rgba.size());
        vkUnmapMemory(device_, memory);
        record();
        VkImageMemoryBarrier barrier{};
        barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        barrier.image = texture_.image;
        barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        vkCmdPipelineBarrier(layers_, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr,
                             0, nullptr, 1, &barrier);
        VkBufferImageCopy copy{};
        copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        copy.imageExtent = {extent.width, extent.height, 1};
        vkCmdCopyBufferToImage(layers_, staging, texture_.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
        barrier.oldLayout = barrier.newLayout;
        barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        vkCmdPipelineBarrier(layers_, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0,
                             nullptr, 0, nullptr, 1, &barrier);
        execute();
        vkDestroyBuffer(device_, staging, nullptr);
        vkFreeMemory(device_, memory, nullptr);
        VkSamplerCreateInfo sampler{};
        sampler.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
        sampler.addressModeU = sampler.addressModeV = sampler.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        require(vkCreateSampler(device_, &sampler, nullptr, &sampler_), "create sampler");
    }
    VkImageView texture() const { return texture_.view; }
    VkSampler sampler() const { return sampler_; }

    // Starts recording a frame and gives the renderer its target.
    void begin(kumihimo::VulkanRenderer& renderer) {
        record();
        const VkClearValue clear{};
        VkRenderPassBeginInfo begin{};
        begin.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
        begin.renderPass = pass_;
        begin.framebuffer = framebuffer_;
        begin.renderArea = {{0, 0}, extent_};
        begin.clearValueCount = 1;
        begin.pClearValues = &clear;
        vkCmdBeginRenderPass(commands_, &begin, VK_SUBPASS_CONTENTS_INLINE);
        renderer.set_target({commands_,
                             extent_,
                             layers_,
                             {target_.image, framebuffer_, resume_, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL}});
    }
    // Executes the recorded frame and waits for it, so the caller can retire it.
    void finish() {
        vkCmdEndRenderPass(commands_);
        execute();
    }

private:
    struct Image {
        VkImage image = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        VkImageView view = VK_NULL_HANDLE;
    };
    static void require(VkResult result, const char* operation) {
        if (result != VK_SUCCESS)
            throw std::runtime_error("Vulkan benchmark: " + std::string(operation) + " failed with " +
                                     std::to_string(result));
    }
    static VKAPI_ATTR VkBool32 VKAPI_CALL report(VkDebugUtilsMessageSeverityFlagBitsEXT,
                                                 VkDebugUtilsMessageTypeFlagsEXT,
                                                 const VkDebugUtilsMessengerCallbackDataEXT* data, void* host) {
        ++static_cast<OffscreenHost*>(host)->errors_;
        std::cerr << "Vulkan validation: " << data->pMessage << '\n';
        return VK_FALSE;
    }
    void create_instance(bool validate) {
        VkDebugUtilsMessengerCreateInfoEXT debug{};
        debug.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT;
        debug.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
        debug.messageType =
            VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT;
        debug.pfnUserCallback = report;
        debug.pUserData = this;
        VkApplicationInfo app{};
        app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
        app.pApplicationName = "kumihimo_vulkan_benchmark";
        app.apiVersion = VK_API_VERSION_1_1;
        const char* layer = "VK_LAYER_KHRONOS_validation";
        const char* extension = VK_EXT_DEBUG_UTILS_EXTENSION_NAME;
        VkInstanceCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
        info.pApplicationInfo = &app;
        if (validate) {
            info.pNext = &debug;
            info.enabledLayerCount = info.enabledExtensionCount = 1;
            info.ppEnabledLayerNames = &layer;
            info.ppEnabledExtensionNames = &extension;
        }
        require(vkCreateInstance(&info, nullptr, &instance_), "create instance");
        if (validate)
            require(reinterpret_cast<PFN_vkCreateDebugUtilsMessengerEXT>(vkGetInstanceProcAddr(
                        instance_, "vkCreateDebugUtilsMessengerEXT"))(instance_, &debug, nullptr, &messenger_),
                    "create debug messenger");
    }
    // The first Vulkan 1.1 device other than a CPU implementation with a graphics queue.
    void select_device() {
        std::uint32_t count = 0;
        require(vkEnumeratePhysicalDevices(instance_, &count, nullptr), "enumerate GPUs");
        std::vector<VkPhysicalDevice> devices(count);
        require(vkEnumeratePhysicalDevices(instance_, &count, devices.data()), "enumerate GPUs");
        for (auto candidate : devices) {
            VkPhysicalDeviceProperties properties;
            vkGetPhysicalDeviceProperties(candidate, &properties);
            if (properties.apiVersion < VK_API_VERSION_1_1 || properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU)
                continue;
            vkGetPhysicalDeviceQueueFamilyProperties(candidate, &count, nullptr);
            std::vector<VkQueueFamilyProperties> families(count);
            vkGetPhysicalDeviceQueueFamilyProperties(candidate, &count, families.data());
            for (std::uint32_t i = 0; i < count; ++i)
                if (families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) {
                    physical_ = candidate;
                    family_ = i;
                    name_ = std::string(properties.deviceName) + ", driver " + std::to_string(properties.driverVersion);
                    return;
                }
        }
        throw std::runtime_error("Vulkan benchmark: no Vulkan 1.1 GPU with a graphics queue");
    }
    void create_device() {
        const float priority = 1;
        VkDeviceQueueCreateInfo queue{};
        queue.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
        queue.queueFamilyIndex = family_;
        queue.queueCount = 1;
        queue.pQueuePriorities = &priority;
        VkDeviceCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
        info.queueCreateInfoCount = 1;
        info.pQueueCreateInfos = &queue;
        require(vkCreateDevice(physical_, &info, nullptr, &device_), "create device");
        vkGetDeviceQueue(device_, family_, 0, &queue_);
        VkCommandPoolCreateInfo pool{};
        pool.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        pool.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        pool.queueFamilyIndex = family_;
        require(vkCreateCommandPool(device_, &pool, nullptr, &pool_), "create command pool");
        VkCommandBufferAllocateInfo buffers{};
        buffers.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        buffers.commandPool = pool_;
        buffers.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        buffers.commandBufferCount = 1;
        require(vkAllocateCommandBuffers(device_, &buffers, &commands_), "allocate command buffer");
        require(vkAllocateCommandBuffers(device_, &buffers, &layers_), "allocate layer command buffer");
        VkFenceCreateInfo fence{};
        fence.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
        require(vkCreateFence(device_, &fence, nullptr, &fence_), "create fence");
    }
    // `resume` loads the target, which the renderer needs after copying a backdrop.
    VkRenderPass make_pass(bool resume) const {
        VkAttachmentDescription attachment{};
        attachment.format = format;
        attachment.samples = VK_SAMPLE_COUNT_1_BIT;
        attachment.loadOp = resume ? VK_ATTACHMENT_LOAD_OP_LOAD : VK_ATTACHMENT_LOAD_OP_CLEAR;
        attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        attachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        attachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        attachment.initialLayout = resume ? VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED;
        attachment.finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        const VkAttachmentReference reference{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        VkSubpassDescription subpass{};
        subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        subpass.colorAttachmentCount = 1;
        subpass.pColorAttachments = &reference;
        const std::array<VkSubpassDependency, 2> dependencies{
            {{VK_SUBPASS_EXTERNAL, 0, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
              VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, 0},
             {0, VK_SUBPASS_EXTERNAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
              VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT, 0}}};
        VkRenderPassCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
        info.attachmentCount = 1;
        info.pAttachments = &attachment;
        info.subpassCount = 1;
        info.pSubpasses = &subpass;
        info.dependencyCount = std::uint32_t(dependencies.size());
        info.pDependencies = dependencies.data();
        VkRenderPass pass;
        require(vkCreateRenderPass(device_, &info, nullptr, &pass), "create render pass");
        return pass;
    }
    VkDeviceMemory allocate(const VkMemoryRequirements& requirements, VkMemoryPropertyFlags flags) const {
        VkPhysicalDeviceMemoryProperties memory;
        vkGetPhysicalDeviceMemoryProperties(physical_, &memory);
        for (std::uint32_t i = 0; i < memory.memoryTypeCount; ++i) {
            if (!(requirements.memoryTypeBits & (1u << i)) || (memory.memoryTypes[i].propertyFlags & flags) != flags)
                continue;
            VkMemoryAllocateInfo info{};
            info.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
            info.allocationSize = requirements.size;
            info.memoryTypeIndex = i;
            VkDeviceMemory result;
            require(vkAllocateMemory(device_, &info, nullptr, &result), "allocate memory");
            return result;
        }
        throw std::runtime_error("Vulkan benchmark: no memory type for its images");
    }
    Image make_image(VkExtent2D extent, VkImageUsageFlags usage) const {
        VkImageCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        info.imageType = VK_IMAGE_TYPE_2D;
        info.format = format;
        info.extent = {extent.width, extent.height, 1};
        info.mipLevels = info.arrayLayers = 1;
        info.samples = VK_SAMPLE_COUNT_1_BIT;
        info.tiling = VK_IMAGE_TILING_OPTIMAL;
        info.usage = usage;
        Image image;
        require(vkCreateImage(device_, &info, nullptr, &image.image), "create image");
        VkMemoryRequirements requirements;
        vkGetImageMemoryRequirements(device_, image.image, &requirements);
        image.memory = allocate(requirements, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        require(vkBindImageMemory(device_, image.image, image.memory, 0), "bind image");
        VkImageViewCreateInfo view{};
        view.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        view.image = image.image;
        view.viewType = VK_IMAGE_VIEW_TYPE_2D;
        view.format = format;
        view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        require(vkCreateImageView(device_, &view, nullptr, &image.view), "create image view");
        return image;
    }
    void destroy(Image& image) const {
        if (image.view) vkDestroyImageView(device_, image.view, nullptr);
        if (image.image) vkDestroyImage(device_, image.image, nullptr);
        if (image.memory) vkFreeMemory(device_, image.memory, nullptr);
        image = {};
    }
    void record() const {
        VkCommandBufferBeginInfo begin{};
        begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        for (auto buffer : {layers_, commands_}) {
            require(vkResetCommandBuffer(buffer, 0), "reset commands");
            require(vkBeginCommandBuffer(buffer, &begin), "begin commands");
        }
    }
    // The layer commands run first, as VulkanTarget::layers requires.
    void execute() const {
        const VkCommandBuffer buffers[]{layers_, commands_};
        for (auto buffer : buffers) require(vkEndCommandBuffer(buffer), "end commands");
        VkSubmitInfo submit{};
        submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        submit.commandBufferCount = 2;
        submit.pCommandBuffers = buffers;
        require(vkResetFences(device_, 1, &fence_), "reset fence");
        require(vkQueueSubmit(queue_, 1, &submit, fence_), "submit");
        require(vkWaitForFences(device_, 1, &fence_, VK_TRUE, UINT64_MAX), "wait for the frame");
    }

    VkInstance instance_ = VK_NULL_HANDLE;
    VkDebugUtilsMessengerEXT messenger_ = VK_NULL_HANDLE;
    VkPhysicalDevice physical_ = VK_NULL_HANDLE;
    VkDevice device_ = VK_NULL_HANDLE;
    VkQueue queue_ = VK_NULL_HANDLE;
    std::uint32_t family_ = 0;
    std::string name_;
    std::atomic<unsigned> errors_ = 0;
    VkCommandPool pool_ = VK_NULL_HANDLE;
    VkCommandBuffer commands_ = VK_NULL_HANDLE, layers_ = VK_NULL_HANDLE;
    VkFence fence_ = VK_NULL_HANDLE;
    VkRenderPass pass_ = VK_NULL_HANDLE, resume_ = VK_NULL_HANDLE;
    VkFramebuffer framebuffer_ = VK_NULL_HANDLE;
    VkExtent2D extent_{};
    Image target_, texture_;
    VkSampler sampler_ = VK_NULL_HANDLE;
};
