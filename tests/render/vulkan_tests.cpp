#include <kumihimo/vulkan/renderer.hpp>
#include <kumihimo/vulkan/shader_reload.hpp>
#include <kumihimo/inspection/offscreen_runner.hpp>
#include <kumihimo/render/glyph_atlas.hpp>
#include <kumihimo/render/paint.hpp>
#include <kumihimo/render/cpu_renderer.hpp>
#include <kumihimo/render/external_texture.hpp>
#include <kumihimo/replay/replay_serialization.hpp>
#include <kumihimo/ui/serialization.hpp>
#ifdef KUMIHIMO_UI_FIXTURES
#include "latest_ui/fixtures.hpp"
#include "../../backends/vulkan/placeholder_glyph.hpp"
#include "../../src/detail/pixel_snap.hpp"
#include <map>
#include <set>
#endif
#ifdef KUMIHIMO_REAL_GLYPH_FIXTURES
#include <kumihimo/fonts/font_profile_serialization.hpp>
#include <kumihimo/fonts/font_shaper.hpp>
#include <kumihimo/fonts/replay_fonts.hpp>
#endif
#include "../check.hpp"
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <future>
#include <iostream>
#include <limits>
#include <memory>
#include <span>
#include <stdexcept>
#include <thread>

using kumihimo::test::check;
using kumihimo::test::has;
namespace {
std::filesystem::path artifact_directory() {
#ifdef _WIN32
    wchar_t* value = nullptr;
    std::size_t length = 0;
    if (_wdupenv_s(&value, &length, L"KUMIHIMO_GPU_OUTPUT") != 0)
        throw std::runtime_error("Cannot read KUMIHIMO_GPU_OUTPUT");
    const std::unique_ptr<wchar_t, decltype(&std::free)> owner(value, &std::free);
    return value && *value ? std::filesystem::path(value) : std::filesystem::path(KUMIHIMO_GPU_ARTIFACT_DIR);
#else
    const auto* override_path = std::getenv("KUMIHIMO_GPU_OUTPUT");
    return override_path && *override_path ? std::filesystem::path(override_path)
                                           : std::filesystem::path(KUMIHIMO_GPU_ARTIFACT_DIR);
#endif
}
void require(VkResult result, const char* operation) {
    if (result != VK_SUCCESS) throw std::runtime_error(std::string(operation) + ": " + std::to_string(result));
}
std::vector<std::uint32_t> shader(const char* name) {
    std::ifstream file(std::filesystem::path(KUMIHIMO_SHADER_DIR) / name, std::ios::binary | std::ios::ate);
    check(bool(file), "Cannot open compiled shader");
    const auto bytes = file.tellg();
    check(bytes > 0 && bytes % 4 == 0, "Malformed shader artifact");
    std::vector<std::uint32_t> code(std::size_t(bytes) / 4);
    file.seekg(0);
    file.read(reinterpret_cast<char*>(code.data()), bytes);
    check(bool(file), "Cannot read compiled shader");
    return code;
}
// The build-time parameter manifest `name`, which must already be canonical, as written.
kumihimo::ShaderParameters manifest_file(const std::string& name) {
    std::ifstream file(std::filesystem::path(KUMIHIMO_SHADER_DIR) / name, std::ios::binary);
    check(bool(file), "Cannot open shader parameter manifest");
    const std::string text{std::istreambuf_iterator<char>(file), {}};
    auto loaded = kumihimo::load_shader_parameters(text);
    check(bool(loaded), "Generated shader parameter manifests load");
    const auto saved = kumihimo::save_shader_parameters(*loaded.value);
    check(saved && *saved.value == text, "Generated shader parameter manifests are canonical");
    return std::move(*loaded.value);
}
// The artifact a manifest was written beside: <stem>[.shape|.fill].parameters.json -> <stem>.spv.
std::string artifact_of(std::string name) {
    name.erase(name.size() - std::string_view(".parameters.json").size());
    for (const std::string_view part : {".shape", ".fill"})
        if (name.ends_with(part) && name.starts_with("shaped.")) name.erase(name.size() - part.size());
    return name + ".spv";
}
// The reflected declaration of a manifest, which records the digest of its own artifact. The digest is cleared
// so fixtures can pair declarations with other artifacts to reach the checks they exercise.
kumihimo::ShaderParameters parameters(const char* name) {
    auto declaration = manifest_file(name);
    check(declaration.artifact_sha256 &&
              kumihimo::verify_shader_artifact(declaration, shader(artifact_of(name).c_str())).empty(),
          "Generated shader parameter manifests record their own artifact's digest");
    declaration.artifact_sha256.reset();
    return declaration;
}
std::atomic<unsigned> validation_errors = 0;
VKAPI_ATTR VkBool32 VKAPI_CALL debug(VkDebugUtilsMessageSeverityFlagBitsEXT severity, VkDebugUtilsMessageTypeFlagsEXT,
                                     const VkDebugUtilsMessengerCallbackDataEXT* data, void*) {
    if (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT) ++validation_errors;
    std::cerr << "Vulkan validation: " << data->pMessage << '\n';
    return VK_FALSE;
}
struct Image {
    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
};
struct Buffer {
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
};
// This fixture is the host: all devices, commands, targets, fences and images live here.
// Linear premultiplied RGBA8 UNORM texels, every channel at most its alpha, with partial coverage.
constexpr std::array<std::uint8_t, 16> premultiplied_texels{128, 0, 0, 128, 0,  96,  0,   192,
                                                            0,   0, 0, 0,   64, 160, 200, 255};
// sRGB-encoded straight-alpha 4x2 texels for textured procedural fills; one texel is half transparent.
constexpr std::array<std::uint8_t, 32> wide_texels{255, 128, 0,   255, 0,   128, 255, 255, 255, 255, 0,
                                                   255, 128, 0,   255, 255, 0,   0,   0,   255, 64,  64,
                                                   64,  255, 200, 100, 50,  128, 50,  200, 100, 255};
struct Host {
    VkInstance instance = VK_NULL_HANDLE;
    VkDebugUtilsMessengerEXT messenger = VK_NULL_HANDLE;
    VkPhysicalDevice physical = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    VkQueue queue = VK_NULL_HANDLE;
    std::uint32_t queue_family = 0;
    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandBuffer commands = VK_NULL_HANDLE;
    // Recorded outside any render pass for layer passes, and submitted before `commands`.
    VkCommandBuffer layer_commands = VK_NULL_HANDLE;
    bool layering = false;
    VkRenderPass pass = VK_NULL_HANDLE;
    // `pass` again, loading the target, so a renderer can resume it after copying a backdrop.
    VkRenderPass resume = VK_NULL_HANDLE;
    VkFramebuffer framebuffer = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    VkSampler sampler = VK_NULL_HANDLE;
    Image target, texture, premultiplied, wide;
    Buffer readback, staging, premultiplied_staging, wide_staging;
    std::vector<Image> atlas_images;
    std::vector<Buffer> atlas_staging;
    VkExtent2D extent{};
    ~Host() {
        if (device) {
            vkDeviceWaitIdle(device);
            clear_atlas();
            if (sampler) vkDestroySampler(device, sampler, nullptr);
            destroy(texture);
            destroy(premultiplied);
            destroy(wide);
            destroy_target();
            destroy(staging);
            destroy(premultiplied_staging);
            destroy(wide_staging);
            if (fence) vkDestroyFence(device, fence, nullptr);
            if (pool) vkDestroyCommandPool(device, pool, nullptr);
            if (resume) vkDestroyRenderPass(device, resume, nullptr);
            if (pass) vkDestroyRenderPass(device, pass, nullptr);
            vkDestroyDevice(device, nullptr);
        }
        if (messenger) {
            auto destroy_debug = reinterpret_cast<PFN_vkDestroyDebugUtilsMessengerEXT>(
                vkGetInstanceProcAddr(instance, "vkDestroyDebugUtilsMessengerEXT"));
            destroy_debug(instance, messenger, nullptr);
        }
        if (instance) vkDestroyInstance(instance, nullptr);
    }
    void destroy(Image& image) {
        if (image.view) vkDestroyImageView(device, image.view, nullptr);
        if (image.image) vkDestroyImage(device, image.image, nullptr);
        if (image.memory) vkFreeMemory(device, image.memory, nullptr);
        image = {};
    }
    void destroy(Buffer& buffer) {
        if (buffer.buffer) vkDestroyBuffer(device, buffer.buffer, nullptr);
        if (buffer.memory) vkFreeMemory(device, buffer.memory, nullptr);
        buffer = {};
    }
    void clear_atlas() {
        for (auto& image : atlas_images) destroy(image);
        for (auto& buffer : atlas_staging) destroy(buffer);
        atlas_images.clear();
        atlas_staging.clear();
    }
    void upload_atlas(const kumihimo::GlyphAtlasFrame& frame) {
        check(atlas_images.empty(), "Retire/unbind old atlas before upload");
        atlas_images.resize(frame.pages.size());
        atlas_staging.resize(frame.pages.size());
        begin_commands();
        for (std::size_t i = 0; i < frame.pages.size(); ++i) {
            const auto& page = frame.pages[i];
            auto& image = atlas_images[i];
            auto& buffer = atlas_staging[i];
            make_buffer(buffer, page.coverage.size() * 4, VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
            void* mapped;
            require(vkMapMemory(device, buffer.memory, 0, VK_WHOLE_SIZE, 0, &mapped), "map atlas staging");
            auto* destination = static_cast<std::uint8_t*>(mapped);
            for (std::size_t j = 0; j < page.coverage.size(); ++j) {
                destination[j * 4] = destination[j * 4 + 1] = destination[j * 4 + 2] = 255;
                destination[j * 4 + 3] = page.coverage[j];
            }
            vkUnmapMemory(device, buffer.memory);
            make_image(image, {page.size, page.size}, VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
            VkImageMemoryBarrier barrier{};
            barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
            barrier.image = image.image;
            barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0,
                                 nullptr, 0, nullptr, 1, &barrier);
            VkBufferImageCopy copy{};
            copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            copy.imageExtent = {page.size, page.size, 1};
            vkCmdCopyBufferToImage(commands, buffer.buffer, image.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
                                   &copy);
            barrier.oldLayout = barrier.newLayout;
            barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
            vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0,
                                 nullptr, 0, nullptr, 1, &barrier);
        }
        execute(); // Host completion; staging may now be freed. No backend queue ownership.
        for (auto& buffer : atlas_staging) destroy(buffer);
        atlas_staging.clear();
    }
    void destroy_target() {
        if (framebuffer) vkDestroyFramebuffer(device, framebuffer, nullptr);
        framebuffer = VK_NULL_HANDLE;
        destroy(target);
        destroy(readback);
    }
    std::uint32_t memory_type(std::uint32_t bits, VkMemoryPropertyFlags flags) {
        VkPhysicalDeviceMemoryProperties memory;
        vkGetPhysicalDeviceMemoryProperties(physical, &memory);
        for (std::uint32_t i = 0; i < memory.memoryTypeCount; ++i)
            if ((bits & (1u << i)) && (memory.memoryTypes[i].propertyFlags & flags) == flags) return i;
        throw std::runtime_error("No memory type for fixture");
    }
    void make_buffer(Buffer& buffer, VkDeviceSize size, VkBufferUsageFlags usage) {
        VkBufferCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        info.size = size;
        info.usage = usage;
        require(vkCreateBuffer(device, &info, nullptr, &buffer.buffer), "create buffer");
        VkMemoryRequirements requirements;
        vkGetBufferMemoryRequirements(device, buffer.buffer, &requirements);
        VkMemoryAllocateInfo allocation{};
        allocation.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        allocation.allocationSize = requirements.size;
        allocation.memoryTypeIndex = memory_type(requirements.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                                                                  VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        require(vkAllocateMemory(device, &allocation, nullptr, &buffer.memory), "allocate buffer");
        require(vkBindBufferMemory(device, buffer.buffer, buffer.memory, 0), "bind buffer");
    }
    void make_image(Image& image, VkExtent2D size, VkImageUsageFlags usage, VkFormat format = VK_FORMAT_R8G8B8A8_SRGB) {
        VkImageCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        info.imageType = VK_IMAGE_TYPE_2D;
        info.format = format;
        info.extent = {size.width, size.height, 1};
        info.mipLevels = info.arrayLayers = 1;
        info.samples = VK_SAMPLE_COUNT_1_BIT;
        info.tiling = VK_IMAGE_TILING_OPTIMAL;
        info.usage = usage;
        require(vkCreateImage(device, &info, nullptr, &image.image), "create image");
        VkMemoryRequirements requirements;
        vkGetImageMemoryRequirements(device, image.image, &requirements);
        VkMemoryAllocateInfo allocation{};
        allocation.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        allocation.allocationSize = requirements.size;
        allocation.memoryTypeIndex = memory_type(requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        require(vkAllocateMemory(device, &allocation, nullptr, &image.memory), "allocate image");
        require(vkBindImageMemory(device, image.image, image.memory, 0), "bind image");
        VkImageViewCreateInfo view{};
        view.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        view.image = image.image;
        view.viewType = VK_IMAGE_VIEW_TYPE_2D;
        view.format = info.format;
        view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        require(vkCreateImageView(device, &view, nullptr, &image.view), "create view");
    }
    void initialize() {
        std::uint32_t count = 0;
        require(vkEnumerateInstanceLayerProperties(&count, nullptr), "enumerate layers");
        std::vector<VkLayerProperties> layers(count);
        require(vkEnumerateInstanceLayerProperties(&count, layers.data()), "enumerate layers");
        bool validation = false;
        for (const auto& layer : layers)
            if (std::strcmp(layer.layerName, "VK_LAYER_KHRONOS_validation") == 0) validation = true;
        check(validation, "GPU fixtures require VK_LAYER_KHRONOS_validation");
        const char* layer = "VK_LAYER_KHRONOS_validation";
        const char* extensions[]{VK_EXT_DEBUG_UTILS_EXTENSION_NAME, VK_EXT_VALIDATION_FEATURES_EXTENSION_NAME};
        const VkValidationFeatureEnableEXT feature = VK_VALIDATION_FEATURE_ENABLE_SYNCHRONIZATION_VALIDATION_EXT;
        VkValidationFeaturesEXT validation_features{};
        validation_features.sType = VK_STRUCTURE_TYPE_VALIDATION_FEATURES_EXT;
        validation_features.enabledValidationFeatureCount = 1;
        validation_features.pEnabledValidationFeatures = &feature;
        VkDebugUtilsMessengerCreateInfoEXT debug_info{};
        debug_info.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT;
        debug_info.messageSeverity =
            VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
        debug_info.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT |
                                 VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
                                 VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
        debug_info.pfnUserCallback = debug;
        debug_info.pNext = &validation_features;
        VkApplicationInfo app{};
        app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
        app.apiVersion = VK_API_VERSION_1_1;
        VkInstanceCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
        info.pApplicationInfo = &app;
        info.enabledLayerCount = 1;
        info.ppEnabledLayerNames = &layer;
        info.enabledExtensionCount = 2;
        info.ppEnabledExtensionNames = extensions;
        info.pNext = &debug_info;
        require(vkCreateInstance(&info, nullptr, &instance), "create instance");
        debug_info.pNext = nullptr;
        auto create_debug = reinterpret_cast<PFN_vkCreateDebugUtilsMessengerEXT>(
            vkGetInstanceProcAddr(instance, "vkCreateDebugUtilsMessengerEXT"));
        require(create_debug(instance, &debug_info, nullptr, &messenger), "create debug messenger");
        require(vkEnumeratePhysicalDevices(instance, &count, nullptr), "enumerate GPUs");
        std::vector<VkPhysicalDevice> devices(count);
        require(vkEnumeratePhysicalDevices(instance, &count, devices.data()), "enumerate GPUs");
        std::uint32_t family = 0;
        for (auto candidate : devices) {
            VkPhysicalDeviceProperties properties;
            vkGetPhysicalDeviceProperties(candidate, &properties);
            if (properties.apiVersion < VK_API_VERSION_1_1) continue;
            if (properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU) continue;
            VkFormatProperties format;
            vkGetPhysicalDeviceFormatProperties(candidate, VK_FORMAT_R8G8B8A8_SRGB, &format);
            constexpr VkFormatFeatureFlags needed =
                VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT |
                VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_TRANSFER_SRC_BIT |
                VK_FORMAT_FEATURE_TRANSFER_DST_BIT;
            if ((format.optimalTilingFeatures & needed) != needed) continue;
            vkGetPhysicalDeviceQueueFamilyProperties(candidate, &count, nullptr);
            std::vector<VkQueueFamilyProperties> families(count);
            vkGetPhysicalDeviceQueueFamilyProperties(candidate, &count, families.data());
            for (std::uint32_t i = 0; i < count; ++i)
                if (families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) {
                    physical = candidate;
                    family = i;
                    break;
                }
            if (physical) {
                std::cout << "GPU: " << properties.deviceName << ", vendor=" << properties.vendorID
                          << ", driver=" << properties.driverVersion
                          << ", Vulkan=" << VK_VERSION_MAJOR(properties.apiVersion) << '.'
                          << VK_VERSION_MINOR(properties.apiVersion) << '.' << VK_VERSION_PATCH(properties.apiVersion)
                          << '\n';
                break;
            }
        }
        queue_family = family;
        check(bool(physical), "No Vulkan 1.1 graphics device with required sRGB capabilities");
        const float priority = 1;
        VkDeviceQueueCreateInfo queue_info{};
        queue_info.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
        queue_info.queueFamilyIndex = family;
        queue_info.queueCount = 1;
        queue_info.pQueuePriorities = &priority;
        VkDeviceCreateInfo device_info{};
        device_info.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
        device_info.queueCreateInfoCount = 1;
        device_info.pQueueCreateInfos = &queue_info;
        require(vkCreateDevice(physical, &device_info, nullptr, &device), "create device");
        vkGetDeviceQueue(device, family, 0, &queue);
        VkCommandPoolCreateInfo pool_info{};
        pool_info.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        pool_info.queueFamilyIndex = family;
        pool_info.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        require(vkCreateCommandPool(device, &pool_info, nullptr, &pool), "create command pool");
        VkCommandBufferAllocateInfo command_info{};
        command_info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        command_info.commandPool = pool;
        command_info.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        command_info.commandBufferCount = 1;
        require(vkAllocateCommandBuffers(device, &command_info, &commands), "allocate command buffer");
        require(vkAllocateCommandBuffers(device, &command_info, &layer_commands), "allocate layer command buffer");
        VkFenceCreateInfo fence_info{};
        fence_info.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
        require(vkCreateFence(device, &fence_info, nullptr, &fence), "create fence");
        VkAttachmentDescription attachment{};
        attachment.format = VK_FORMAT_R8G8B8A8_SRGB;
        attachment.samples = VK_SAMPLE_COUNT_1_BIT;
        attachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        attachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        attachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        attachment.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        attachment.finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        VkAttachmentReference reference{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        VkSubpassDescription subpass{};
        subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        subpass.colorAttachmentCount = 1;
        subpass.pColorAttachments = &reference;
        VkSubpassDependency dependencies[2]{};
        dependencies[0] = {VK_SUBPASS_EXTERNAL,
                           0,
                           VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                           VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                           0,
                           VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                           0};
        dependencies[1] = {0,
                           VK_SUBPASS_EXTERNAL,
                           VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                           VK_PIPELINE_STAGE_TRANSFER_BIT,
                           VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                           VK_ACCESS_TRANSFER_READ_BIT,
                           0};
        VkRenderPassCreateInfo pass_info{};
        pass_info.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
        pass_info.attachmentCount = 1;
        pass_info.pAttachments = &attachment;
        pass_info.subpassCount = 1;
        pass_info.pSubpasses = &subpass;
        pass_info.dependencyCount = 2;
        pass_info.pDependencies = dependencies;
        require(vkCreateRenderPass(device, &pass_info, nullptr, &pass), "create render pass");
        attachment.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
        attachment.initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        require(vkCreateRenderPass(device, &pass_info, nullptr, &resume), "create resume render pass");
    }
    kumihimo::VulkanTargetBackdrop readable() const {
        return {target.image, framebuffer, resume, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL};
    }
    void begin_commands() {
        require(vkResetCommandBuffer(commands, 0), "reset commands");
        VkCommandBufferBeginInfo info{};
        info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        info.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        require(vkBeginCommandBuffer(commands, &info), "begin commands");
    }
    void execute() {
        require(vkEndCommandBuffer(commands), "end commands");
        if (layering) require(vkEndCommandBuffer(layer_commands), "end layer commands");
        require(vkResetFences(device, 1, &fence), "reset fence");
        const VkCommandBuffer buffers[]{layer_commands, commands};
        VkSubmitInfo submit{};
        submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        submit.commandBufferCount = layering ? 2 : 1;
        submit.pCommandBuffers = layering ? buffers : &commands;
        layering = false;
        require(vkQueueSubmit(queue, 1, &submit, fence), "submit queue");
        require(vkWaitForFences(device, 1, &fence, VK_TRUE, 30'000'000'000ull), "wait fence");
    }
    void upload_texture(Image& image, Buffer& buffer, std::span<const std::uint8_t> pixels, VkFormat format,
                        VkExtent2D size = {2, 2}) {
        check(pixels.size() == std::size_t(size.width) * size.height * 4, "Texture data must cover its extent");
        make_buffer(buffer, pixels.size(), VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
        void* mapped;
        require(vkMapMemory(device, buffer.memory, 0, pixels.size(), 0, &mapped), "map texture staging");
        std::memcpy(mapped, pixels.data(), pixels.size());
        vkUnmapMemory(device, buffer.memory);
        make_image(image, size, VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, format);
        begin_commands();
        VkImageMemoryBarrier barrier{};
        barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        barrier.image = image.image;
        barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr,
                             0, nullptr, 1, &barrier);
        VkBufferImageCopy copy{};
        copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        copy.imageExtent = {size.width, size.height, 1};
        vkCmdCopyBufferToImage(commands, buffer.buffer, image.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
        barrier.oldLayout = barrier.newLayout;
        barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0,
                             nullptr, 0, nullptr, 1, &barrier);
        execute();
    }
    void make_texture() {
        // Procedural test data: red, green / blue, white. No external asset dependency.
        constexpr std::array<std::uint8_t, 16> quadrants{255, 0, 0,   255, 0,   255, 0,   255,
                                                         0,   0, 255, 255, 255, 255, 255, 255};
        upload_texture(texture, staging, quadrants, VK_FORMAT_R8G8B8A8_SRGB);
        upload_texture(premultiplied, premultiplied_staging, premultiplied_texels, VK_FORMAT_R8G8B8A8_UNORM);
        upload_texture(wide, wide_staging, wide_texels, VK_FORMAT_R8G8B8A8_SRGB, {4, 2});
        VkSamplerCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
        info.magFilter = info.minFilter = VK_FILTER_NEAREST;
        info.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        info.addressModeU = info.addressModeV = info.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        require(vkCreateSampler(device, &info, nullptr, &sampler), "create sampler");
    }
    void resize(VkExtent2D size) {
        destroy_target();
        extent = size;
        make_image(target, extent, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
        make_buffer(readback, VkDeviceSize(extent.width) * extent.height * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
        VkFramebufferCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
        info.renderPass = pass;
        info.attachmentCount = 1;
        info.pAttachments = &target.view;
        info.width = extent.width;
        info.height = extent.height;
        info.layers = 1;
        require(vkCreateFramebuffer(device, &info, nullptr, &framebuffer), "create framebuffer");
    }
    void begin(kumihimo::VulkanRenderer& renderer) {
        require(vkResetCommandBuffer(layer_commands, 0), "reset layer commands");
        VkCommandBufferBeginInfo layer_info{};
        layer_info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        layer_info.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        require(vkBeginCommandBuffer(layer_commands, &layer_info), "begin layer commands");
        layering = true;
        begin_commands();
        VkClearValue clear{};
        clear.color.float32[3] = 1;
        VkRenderPassBeginInfo info{};
        info.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
        info.renderPass = pass;
        info.framebuffer = framebuffer;
        info.renderArea = {{0, 0}, extent};
        info.clearValueCount = 1;
        info.pClearValues = &clear;
        vkCmdBeginRenderPass(commands, &info, VK_SUBPASS_CONTENTS_INLINE);
        renderer.set_target({commands, extent, layer_commands, readable()});
    }
    std::vector<std::uint8_t> finish(const char* artifact) {
        vkCmdEndRenderPass(commands);
        VkBufferImageCopy copy{};
        copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        copy.imageExtent = {extent.width, extent.height, 1};
        vkCmdCopyImageToBuffer(commands, target.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback.buffer, 1, &copy);
        VkBufferMemoryBarrier barrier{};
        barrier.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.buffer = readback.buffer;
        barrier.size = VK_WHOLE_SIZE;
        vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 0, nullptr, 1,
                             &barrier, 0, nullptr);
        execute();
        std::vector<std::uint8_t> pixels(std::size_t(extent.width) * extent.height * 4);
        void* mapped;
        require(vkMapMemory(device, readback.memory, 0, pixels.size(), 0, &mapped), "map readback");
        std::memcpy(pixels.data(), mapped, pixels.size());
        vkUnmapMemory(device, readback.memory);
        std::filesystem::create_directories(artifact_directory());
        std::ofstream file(artifact_directory() / artifact, std::ios::binary);
        file << "P6\n" << extent.width << ' ' << extent.height << "\n255\n";
        for (std::size_t i = 0; i < pixels.size(); i += 4)
            file.write(reinterpret_cast<const char*>(pixels.data() + i), 3);
        check(bool(file), "Cannot write GPU image artifact");
        return pixels;
    }
};
void pixel(const std::vector<std::uint8_t>& pixels, unsigned width, unsigned x, unsigned y, std::array<int, 4> expected,
           const char* message) {
    const auto index = (std::size_t(y) * width + x) * 4;
    for (unsigned c = 0; c < 4; ++c)
        if (std::abs(int(pixels.at(index + c)) - expected[c]) > 2) {
            throw std::runtime_error(std::string(message) + " at " + std::to_string(x) + "," + std::to_string(y) +
                                     " channel " + std::to_string(c) + ": got " + std::to_string(pixels[index + c]) +
                                     " expected " + std::to_string(expected[c]));
        }
}
void fixtures(Host& host, bool batched = false) {
    const auto vertex = shader("primitive.vertex.spv"), fragment = shader("primitive.fragment.spv"),
               image = shader("primitive.image.spv");
    const auto batch = shader("primitive.batch.spv");
    kumihimo::VulkanContext context{host.physical, host.device, host.pass, VK_FORMAT_R8G8B8A8_SRGB,
                                    vertex,        fragment,    image,     1};
    if (batched) context.batch_vertex_spirv = batch;
    kumihimo::VulkanRenderer renderer(context);
    host.resize({64, 64});
    check(renderer.bind_image({1}, host.texture.view, host.sampler).empty(), "Image binding failed");
    check(has(renderer.bind_image({2}, host.texture.view, host.sampler), "image_limit", "/image"),
          "Image capacity not enforced");
    const kumihimo::UiDrawList list{{
        kumihimo::DrawRect{{{8, 8}, {28, 28}}, {1, 0, 0, 1}},
        kumihimo::DrawRect{{{20, 20}, {28, 28}}, {0, 0, 1, 0.5f}},
        kumihimo::DrawRect{{{44, 0}, {20, 16}}, {1, 1, 1, 1}, 6},
        kumihimo::DrawBorder{{{0, 40}, {20, 20}}, {2, 4, 3, 1}, {0, 1, 0, 1}},
        kumihimo::PushClip{{{30, 40}, {20, 20}}},
        kumihimo::PushClip{{{36, 44}, {6, 8}}},
        kumihimo::DrawRect{{{0, 0}, {64, 64}}, {1, 1, 1, 1}},
        kumihimo::PopClip{},
        kumihimo::PopClip{},
        kumihimo::PushTransform{{0, 1, -1, 0, 60, 40}},
        kumihimo::DrawRect{{{0, 0}, {8, 12}}, {0, 1, 1, 1}},
        kumihimo::PopTransform{},
        kumihimo::DrawImage{{{48, 48}, {16, 16}}, {1}},
    }};
    host.begin(renderer);
    check(renderer.submit({1, {64, 64}, 1}, list).empty(), "Primitive submission failed");
    check(has(renderer.unbind_image({1}), "resource_in_use", "/image"), "In-flight image unbound");
    check(has(renderer.bind_image({1}, host.texture.view, host.sampler), "resource_in_use", "/image"),
          "In-flight image rebound");
    // Future retirement must not authorize resource mutation in later frames.
    const auto pixels = host.finish("primitives.ppm");
    pixel(pixels, 64, 12, 12, {255, 0, 0, 255}, "Solid rectangle");
    pixel(pixels, 64, 24, 24, {188, 0, 188, 255}, "Ordered linear-light alpha blend");
    pixel(pixels, 64, 40, 24, {0, 0, 188, 255}, "Straight alpha blend over black");
    pixel(pixels, 64, 44, 0, {0, 0, 0, 255}, "Rounded corner outside");
    pixel(pixels, 64, 54, 8, {255, 255, 255, 255}, "Rounded rectangle interior");
    pixel(pixels, 64, 10, 40, {0, 255, 0, 255}, "Top border");
    pixel(pixels, 64, 18, 50, {0, 255, 0, 255}, "Right border");
    pixel(pixels, 64, 10, 58, {0, 255, 0, 255}, "Bottom border");
    pixel(pixels, 64, 0, 50, {0, 255, 0, 255}, "Left border");
    pixel(pixels, 64, 8, 50, {0, 0, 0, 255}, "Border inner hole");
    pixel(pixels, 64, 38, 46, {255, 255, 255, 255}, "Nested clip interior");
    pixel(pixels, 64, 34, 50, {0, 0, 0, 255}, "Nested clip exterior");
    pixel(pixels, 64, 50, 42, {0, 255, 255, 255}, "Rotated primitive");
    pixel(pixels, 64, 47, 42, {0, 0, 188, 255}, "Rotated primitive bounds");
    pixel(pixels, 64, 50, 50, {255, 0, 0, 255}, "Image top left");
    pixel(pixels, 64, 60, 50, {0, 255, 0, 255}, "Image top right");
    pixel(pixels, 64, 50, 60, {0, 0, 255, 255}, "Image bottom left");
    pixel(pixels, 64, 60, 60, {255, 255, 255, 255}, "Image bottom right");
    renderer.retire(999);
    check(renderer.bind_image({1}, host.texture.view, host.sampler).empty(), "Retired image cannot be rebound");

    host.begin(renderer);
    const kumihimo::UiDrawList bad{
        {kumihimo::DrawRect{{{0, 0}, {64, 64}}, {0, 1, 0, 1}}, kumihimo::DrawGlyphRun{{}, {{}, 16}, {1, 1, 1, 1}}}};
    check(has(renderer.submit({2, {64, 64}, 1}, bad), "unsupported_command", "/commands/1"),
          "Unsupported glyph command accepted");
    check(has(renderer.submit({2, {64, 64}, 1}, {{kumihimo::DrawImage{{{0, 0}, {8, 8}}, {2}}}}), "invalid_handle",
              "/commands/0/image"),
          "Unbound image accepted");
    check(has(renderer.submit({2, {64, 64}, 1}, {{kumihimo::DrawImage{{{0, 0}, {8, 8}}, {1}, {{0.8f, 0}, {0.5f, 1}}}}}),
              "out_of_range", "/commands/0/source"),
          "Invalid normalized source accepted");
    check(has(renderer.submit({1, {64, 64}, 1}, {}), "stale_frame", "/frame"), "Stale frame accepted");
    check(has(renderer.submit({2, {63, 64}, 1}, {}), "extent_mismatch", "/target/extent"), "Extent mismatch accepted");
    const float huge = std::numeric_limits<float>::max();
    check(has(renderer.submit({2, {64, 64}, 1}, {{kumihimo::PushTransform{{huge, 0, 0, 1, 0, 0}},
                                                  kumihimo::PushTransform{{2, 0, 0, 1, 0, 0}}, kumihimo::PopTransform{},
                                                  kumihimo::PopTransform{}}}),
              "geometry_overflow", "/commands/1"),
          "Composed overflow accepted");
    const auto rejected = host.finish("rejected.ppm");
    for (unsigned y = 0; y < 64; ++y)
        for (unsigned x = 0; x < 64; ++x)
            pixel(rejected, 64, x, y, {0, 0, 0, 255}, "Rejected submission recorded commands");

    // Same unconsumed frame number is usable after rejection.
    host.begin(renderer);
    check(renderer
              .submit({2, {64, 64}, 1},
                      {{kumihimo::DrawImage{{{0, 0}, {8, 8}}, {1}, {{0.5f, 0}, {0.5f, 0.5f}}, {0.5f, 1, 1, 0.5f}}}})
              .empty(),
          "Cropped image submission failed");
    check(has(renderer.unbind_image({1}), "resource_in_use", "/image"),
          "Future retire incorrectly covered a later frame");
    const auto cropped = host.finish("image-crop.ppm");
    pixel(cropped, 64, 4, 4, {0, 188, 0, 255}, "Cropped image tint/alpha");
    renderer.retire(2);
    check(renderer.unbind_image({1}).empty(), "Retired image cannot be unbound");
    check(has(renderer.unbind_image({1}), "invalid_handle", "/image"), "Unknown unbind accepted");

    check(renderer.bind_image({1}, host.texture.view, host.sampler).empty(), "Image rebind failed");
    host.begin(renderer);
    const kumihimo::UiDrawList transforms{{
        kumihimo::PushTransform{{2, 0, 0, 1, 8, 8}},
        kumihimo::PushTransform{{1, 0, 0, 2, 3, 2}},
        kumihimo::PushClip{{{0, 0}, {4, 4}}},
        kumihimo::DrawRect{{{-10, -10}, {20, 20}}, {1, 1, 1, 1}},
        kumihimo::PopClip{},
        kumihimo::PopTransform{},
        kumihimo::PopTransform{},
        kumihimo::PushTransform{{1, 0, 0.5f, 1, 28, 8}},
        kumihimo::DrawRect{{{0, 0}, {8, 8}}, {0, 0, 1, 1}},
        kumihimo::PopTransform{},
        kumihimo::PushClip{{{0, 0}, {0, 0}}},
        kumihimo::DrawImage{{{0, 0}, {8, 8}}, {1}},
        kumihimo::PopClip{},
    }};
    check(renderer.submit({3, {64, 64}, 1}, transforms).empty(), "Composed transform submission failed");
    check(has(renderer.unbind_image({1}), "resource_in_use", "/image"), "Clipped image lifetime was not retained");
    const auto transformed = host.finish("transforms.ppm");
    pixel(transformed, 64, 16, 12, {255, 255, 255, 255}, "Composed transformed clip");
    pixel(transformed, 64, 13, 12, {0, 0, 0, 255}, "Composed transformed clip left bound");
    pixel(transformed, 64, 22, 12, {0, 0, 0, 255}, "Composed transformed clip right bound");
    pixel(transformed, 64, 34, 12, {0, 0, 255, 255}, "Skewed primitive interior");
    pixel(transformed, 64, 29, 14, {0, 0, 0, 255}, "Skewed primitive exterior");
    renderer.retire(3);
    check(renderer.unbind_image({1}).empty(), "Clipped image retirement failed");

    // Fractional scale, mirrored clips, empty intersection, stack restoration and resize.
    for (float scale : {1.0f, 1.25f, 1.5f, 2.0f}) {
        const unsigned extent = unsigned(std::ceil(32 * scale));
        host.resize({extent, extent});
        host.begin(renderer);
        const kumihimo::UiDrawList scaled{{
            kumihimo::PushTransform{{-1, 0, 0, 1, 24, 0}},
            kumihimo::PushClip{{{4.2f, 4.2f}, {6.4f, 6.4f}}},
            kumihimo::DrawRect{{{0, 0}, {32, 32}}, {1, 0, 0, 1}},
            kumihimo::PushClip{{{28, 28}, {2, 2}}},
            kumihimo::DrawRect{{{0, 0}, {32, 32}}, {0, 1, 0, 1}},
            kumihimo::PopClip{},
            kumihimo::PopClip{},
            kumihimo::PopTransform{},
            kumihimo::DrawRect{{{0, 24}, {8, 8}}, {0.5f, 0.5f, 0.5f, 1}},
            kumihimo::DrawBorder{{{24, 24}, {8, 8}}, {1, 1, 1, 1}, {1, 1, 1, 1}, 3},
        }};
        const auto frame = std::uint64_t(scale * 4); // 4,5,6,8
        check(renderer.submit({frame, {32, 32}, scale}, scaled).empty(), "Fractional scale submission failed");
        const std::string artifact = "scale-" + std::to_string(frame) + ".ppm";
        const auto scaled_pixels = host.finish(artifact.c_str());
        renderer.retire(frame);
        // Pixel-center scissor: the same pixels an unclipped rectangle with these edges would cover.
        const auto edge = [&](double logical) { return unsigned(std::ceil(logical * scale - 0.5)); };
        const auto l = edge(13.4), r = edge(19.8), t = edge(4.2), b = edge(10.6);
        for (unsigned y = 0; y < unsigned(20 * scale); ++y)
            for (unsigned x = 0; x < extent; ++x)
                pixel(scaled_pixels, extent, x, y,
                      x >= l && x < r && y >= t && y < b ? std::array<int, 4>{255, 0, 0, 255}
                                                         : std::array<int, 4>{0, 0, 0, 255},
                      "Fractional mirrored scissor");
        pixel(scaled_pixels, extent, unsigned(4 * scale), unsigned(28 * scale), {128, 128, 128, 255},
              "Scale restoration/sRGB conversion");
        pixel(scaled_pixels, extent, unsigned(28 * scale), unsigned(28 * scale), {0, 0, 0, 255}, "Rounded border hole");
    }
    renderer.set_target({});
    check(has(renderer.submit({9, {32, 32}, 1}, {}), "invalid_target", "/target"), "Null target accepted");
}

void glyph_fixtures(Host& host, bool batched = false) {
    const auto vertex = shader("primitive.vertex.spv"), fragment = shader("primitive.fragment.spv"),
               image = shader("primitive.image.spv");
    const auto batch = shader("primitive.batch.spv");
    kumihimo::VulkanContext context{host.physical, host.device, host.pass, VK_FORMAT_R8G8B8A8_SRGB, vertex, fragment,
                                    image,         1,           true};
    if (batched) context.batch_vertex_spirv = batch;
    kumihimo::VulkanRenderer renderer(context);
    kumihimo::PlaceholderTextShaper shaper;
    kumihimo::TextStyle style;
    style.size = 20;
    style.line_height = 24.0f;
    const auto shaped = shaper.shape("A a\nあ", style);
    check(bool(shaped), "Placeholder shaping failed");
    const kumihimo::DrawGlyphRun glyphs{{}, *shaped.value, {1, 1, 1, 1}};
    check(renderer.bind_image({1}, host.texture.view, host.sampler).empty(), "Glyph fixture image binding failed");

    // Rejected glyphs must not record preceding commands, consume frames or pin images.
    host.resize({48, 56});
    host.begin(renderer);
    auto bad = glyphs;
    bad.run.font = {7};
    kumihimo::UiDrawList rejected{{kumihimo::DrawImage{{{0, 0}, {48, 56}}, {1}}, bad}};
    check(has(renderer.submit({1, {48, 56}, 1}, rejected), "unsupported_font", "/commands/1/run/font"),
          "Real font accepted by placeholder mode");
    bad = glyphs;
    bad.run.glyphs[0].id = 0xd800;
    check(has(renderer.submit({1, {48, 56}, 1}, {{bad}}), "invalid_glyph", "/commands/0/run/glyphs/0/id"),
          "Surrogate glyph accepted");
    bad.run.glyphs[0].id = 0x110000;
    check(has(renderer.submit({1, {48, 56}, 1}, {{bad}}), "invalid_glyph", "/commands/0/run/glyphs/0/id"),
          "Out-of-range scalar accepted");
    bad = glyphs;
    bad.origin.x = bad.run.glyphs[0].position.x = std::numeric_limits<float>::max();
    check(has(renderer.submit({1, {48, 56}, 1}, {{kumihimo::PushClip{{{0, 0}, {0, 0}}}, bad, kumihimo::PopClip{}}}),
              "geometry_overflow", "/commands/1/run/glyphs/0/position"),
          "Clipped glyph overflow accepted");
    bad = glyphs;
    bad.run.glyphs[0].position.x = std::numeric_limits<float>::quiet_NaN();
    check(has(renderer.submit({1, {48, 56}, 1}, {{bad}}), "invalid_number", "/commands/0/run/glyphs/0/position/x"),
          "Nonfinite glyph accepted");
    const auto black = host.finish("glyph-rejected.ppm");
    for (unsigned y = 0; y < 56; ++y)
        for (unsigned x = 0; x < 48; ++x)
            pixel(black, 48, x, y, {0, 0, 0, 255}, "Glyph rejection recorded partial commands");
    check(renderer.unbind_image({1}).empty(), "Rejected glyph submission pinned an image");

    // Exhaustive small images prove baseline, multiline spacing, blank space, missing
    // marks, lowercase policy and device scale against independent A/box masks.
    std::uint64_t frame = 1;
    for (float scale : {1.0f, 1.25f, 1.5f, 2.0f}) {
        const unsigned width = unsigned(48 * scale), height = unsigned(56 * scale);
        host.resize({width, height});
        host.begin(renderer);
        check(renderer.submit({frame, {48, 56}, scale}, {{glyphs}}).empty(), "Placeholder GPU submission failed");
        const std::string artifact = "glyph-scale-" + std::to_string(frame) + ".ppm";
        const auto pixels = host.finish(artifact.c_str());
        renderer.retire(frame++);
        const std::array<unsigned, 7> a{14, 17, 17, 31, 17, 17, 17}, box{31, 17, 17, 17, 17, 17, 31};
        for (unsigned y = 0; y < height; ++y)
            for (unsigned x = 0; x < width; ++x) {
                bool on = false, boundary = false;
                for (unsigned mark = 0; mark < 3; ++mark) {
                    const double gx = mark == 1 ? 21 : 1, gy = mark == 2 ? 26 : 2;
                    const double cx = ((x + 0.5) / scale - gx) / 1.6, cy = ((y + 0.5) / scale - gy) / 2;
                    if (std::abs(cx - std::round(cx)) < 0.00001 || std::abs(cy - std::round(cy)) < 0.00001)
                        boundary = true;
                    if (cx >= 0 && cx < 5 && cy >= 0 && cy < 7)
                        on = on || (((mark == 2 ? box : a)[unsigned(cy)] & (1u << (4 - unsigned(cx)))) != 0);
                }
                if (!boundary)
                    pixel(pixels, width, x, y,
                          on ? std::array<int, 4>{255, 255, 255, 255} : std::array<int, 4>{0, 0, 0, 255},
                          "Placeholder bitmap/scale");
            }
    }

    // Glyphs use the same ordered blending, transform and clip path as primitives.
    auto single = shaper.shape("A", style);
    kumihimo::DrawGlyphRun red{{}, *single.value, {1, 0, 0, 1}};
    kumihimo::DrawGlyphRun blue = red;
    blue.color = {0, 0, 1, 0.5f};
    const kumihimo::UiDrawList transformed{{
        red,
        blue,
        kumihimo::PushTransform{{-1, 0, 0, 1, 24, 0}},
        kumihimo::PushClip{{{1, 2}, {4, 14}}},
        kumihimo::DrawGlyphRun{{}, *single.value, {0, 1, 0, 1}},
        kumihimo::PopClip{},
        kumihimo::PopTransform{},
        kumihimo::PushTransform{{0, 1, -1, 0, 48, 4}},
        red,
        kumihimo::PopTransform{},
        kumihimo::PushClip{{{0, 0}, {0, 0}}},
        red,
        kumihimo::PopClip{},
        kumihimo::DrawRect{{{0, 40}, {4, 4}}, {1, 1, 1, 1}},
    }};
    host.resize({48, 56});
    host.begin(renderer);
    check(renderer.submit({frame, {48, 56}, 1}, transformed).empty(), "Transformed glyph submission failed");
    const auto transformed_pixels = host.finish("glyph-transforms.ppm");
    renderer.retire(frame++);
    pixel(transformed_pixels, 48, 4, 2, {188, 0, 188, 255}, "Ordered glyph alpha");
    pixel(transformed_pixels, 48, 1, 2, {0, 0, 0, 255}, "Glyph transparent cell");
    pixel(transformed_pixels, 48, 20, 2, {0, 255, 0, 255}, "Mirrored glyph and clip");
    pixel(transformed_pixels, 48, 17, 4, {0, 0, 0, 255}, "Mirrored glyph clip exterior");
    pixel(transformed_pixels, 48, 45, 8, {255, 0, 0, 255}, "Rotated glyph");
    pixel(transformed_pixels, 48, 1, 41, {255, 255, 255, 255}, "Clip/transform restoration after glyphs");

    // Placeholder runs pass through the atlas beside a real face's lowered images.
    struct SolidFace : kumihimo::GlyphRasterizer {
        std::uint64_t face_revision(kumihimo::FontId) const override { return 1; }
        kumihimo::Result<kumihimo::GlyphBitmap> rasterize(const kumihimo::GlyphRasterRequest&) override {
            return {kumihimo::GlyphBitmap{4, 4, 0, 4, std::vector<std::uint8_t>(16, 255)}, {}};
        }
    } solid_face;
    kumihimo::GlyphCache solid_cache(solid_face);
    const kumihimo::GlyphRun real{{3}, 20, {{1, 0, {0, 0}, {3}}}, {}};
    kumihimo::GlyphAtlasLimits pass_placeholder;
    pass_placeholder.pass_through_fonts = {{0}};
    const auto mixed = kumihimo::prepare_glyph_atlas({{red, kumihimo::DrawGlyphRun{{30, 30}, real, {0, 1, 0, 1}}}},
                                                     solid_cache, 1, {200}, pass_placeholder);
    check(mixed && mixed.value->pages.size() == 1 &&
              std::holds_alternative<kumihimo::DrawGlyphRun>(mixed.value->draw_list.commands[0]),
          "Mixed atlas preparation failed");
    host.upload_atlas(*mixed.value);
    check(renderer.bind_image({200}, host.atlas_images[0].view, host.sampler).empty(), "Mixed atlas binding failed");
    host.resize({48, 56});
    host.begin(renderer);
    check(renderer.submit({frame, {48, 56}, 1}, mixed.value->draw_list).empty(), "Mixed placeholder/atlas rejected");
    const auto mixed_pixels = host.finish("glyph-mixed.ppm");
    renderer.retire(frame++);
    pixel(mixed_pixels, 48, 4, 2, {255, 0, 0, 255}, "Placeholder run beside atlas");
    pixel(mixed_pixels, 48, 31, 27, {0, 255, 0, 255}, "Atlas glyph beside placeholder run");
    pixel(mixed_pixels, 48, 20, 20, {0, 0, 0, 255}, "Mixed frame background");
    check(renderer.unbind_image({200}).empty(), "Mixed atlas retirement failed");
    host.clear_atlas();

    // Full JSON -> tree -> layout -> paint -> GPU, retaining backend-neutral Text.
    const auto document = kumihimo::load_document(
        R"({"version":1,"root":{"type":"Box","id":"menu","children":[{"type":"Text","id":"start","properties":{"text":"Start"}},{"type":"Text","id":"quit","properties":{"text":"Quit"}}]}})");
    check(bool(document), "GPU menu JSON rejected");
    const auto tree = kumihimo::UiTree::create(*document.value);
    check(bool(tree), "GPU menu tree rejected");
    std::vector<kumihimo::ResolvedStyle> styles((*tree.value)->size());
    styles[0].padding = {4, 4, 4, 4};
    styles[0].gap = 4;
    for (std::size_t i = 1; i < styles.size(); ++i) {
        styles[i].text = style;
        styles[i].color = {1, 1, 1, 1};
    }
    const auto layout = kumihimo::compute_layout({tree.value->get(), styles, {96, 64}, &shaper});
    check(bool(layout), "GPU menu layout rejected");
    const auto paint = kumihimo::build_paint_list({tree.value->get(), styles, &*layout.value, &shaper});
    check(bool(paint), "GPU menu paint rejected");
    const auto repeated = kumihimo::build_paint_list({tree.value->get(), styles, &*layout.value, &shaper});
    check(repeated && *paint.value == *repeated.value, "GPU menu paint is nondeterministic");
    host.resize({96, 64});
    host.begin(renderer);
    check(renderer.submit({frame, {96, 64}, 1}, *paint.value).empty(), "Full document Text paint rejected by Vulkan");
    const auto menu = host.finish("placeholder-menu.ppm");
    renderer.retire(frame++);
    pixel(menu, 96, 8, 6, {255, 255, 255, 255}, "Menu Start first row");
    pixel(menu, 96, 8, 34, {255, 255, 255, 255}, "Menu Quit first row");
    pixel(menu, 96, 0, 0, {0, 0, 0, 255}, "Menu padding");
    host.begin(renderer);
    const auto empty = shaper.shape("", style), spaces = shaper.shape("  ", style);
    check(renderer
              .submit({frame, {96, 64}, 1}, {{kumihimo::DrawGlyphRun{{}, *empty.value, {1, 1, 1, 1}},
                                              kumihimo::DrawGlyphRun{{}, *spaces.value, {1, 1, 1, 1}}}})
              .empty(),
          "Blank placeholder runs rejected");
    const auto blank = host.finish("glyph-blank.ppm");
    renderer.retire(frame);
    for (unsigned y = 0; y < 64; ++y)
        for (unsigned x = 0; x < 96; ++x) pixel(blank, 96, x, y, {0, 0, 0, 255}, "Blank runs drew pixels");
}
#ifdef KUMIHIMO_REAL_GLYPH_FIXTURES
std::vector<std::byte> font_bytes(const char* name) {
    std::ifstream file(std::filesystem::path(KUMIHIMO_FONT_DIR) / name, std::ios::binary | std::ios::ate);
    check(bool(file), "Cannot read fixture font");
    std::vector<std::byte> bytes(static_cast<std::size_t>(file.tellg()));
    file.seekg(0);
    file.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    check(bool(file), "Cannot read fixture font bytes");
    return bytes;
}
// Small independent image oracle: sample original rasters at unsnapped baselines,
// never read atlas coordinates or lowered DrawImages. Only fixture translations/clips.
std::vector<std::uint8_t> glyph_reference(const kumihimo::UiDrawList& list, kumihimo::GlyphCache& cache, float scale,
                                          VkExtent2D extent, std::uint32_t subpixel_bits) {
    struct State {
        double tx = 0, ty = 0, left = 0, top = 0, right = 0, bottom = 0;
    };
    State state{0, 0, 0, 0, double(extent.width), double(extent.height)};
    std::vector<State> stack;
    std::vector<std::array<double, 3>> colors(std::size_t(extent.width) * extent.height, {0, 0, 0});
    const auto linear = [](double c) { return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4); };
    const double precision = std::ldexp(1.0, int(subpixel_bits));
    for (const auto& command : list.commands) {
        if (const auto* transform = std::get_if<kumihimo::PushTransform>(&command)) {
            check(transform->transform.a == 1 && transform->transform.d == 1 && transform->transform.b == 0 &&
                      transform->transform.c == 0,
                  "Reference fixture only supports translations");
            stack.push_back(state);
            state.tx += transform->transform.tx;
            state.ty += transform->transform.ty;
        } else if (const auto* clip = std::get_if<kumihimo::PushClip>(&command)) {
            stack.push_back(state);
            state.left = std::max(state.left, (clip->rect.origin.x + state.tx) * scale);
            state.top = std::max(state.top, (clip->rect.origin.y + state.ty) * scale);
            state.right =
                std::min(state.right, (double(clip->rect.origin.x) + clip->rect.size.width + state.tx) * scale);
            state.bottom =
                std::min(state.bottom, (double(clip->rect.origin.y) + clip->rect.size.height + state.ty) * scale);
        } else if (std::holds_alternative<kumihimo::PopClip>(command) ||
                   std::holds_alternative<kumihimo::PopTransform>(command)) {
            state = stack.back();
            stack.pop_back();
        } else if (const auto* run = std::get_if<kumihimo::DrawGlyphRun>(&command)) {
            for (const auto& glyph : run->run.glyphs) {
                const auto raster =
                    cache.get({glyph.font, glyph.id, std::uint32_t(std::round(double(run->run.size) * scale * 64))});
                check(bool(raster), "Reference glyph raster failed");
                const auto& bitmap = **raster.value;
                if (!bitmap.width) continue;
                const double left = (double(run->origin.x) + glyph.position.x + state.tx) * scale + bitmap.left;
                const double top = (double(run->origin.y) + glyph.position.y + state.ty) * scale - bitmap.top;
                const auto coverage = [&](int x, int y) {
                    return x < 0 || y < 0 || x >= int(bitmap.width) || y >= int(bitmap.height)
                               ? 0.0
                               : double(bitmap.coverage[std::size_t(y) * bitmap.width + x]) / 255;
                };
                for (unsigned y = 0; y < extent.height; ++y)
                    for (unsigned x = 0; x < extent.width; ++x) {
                        const double px = x + 0.5, py = y + 0.5;
                        // Quad coverage uses the declared device rasterizer precision;
                        // texture interpolation retains the continuous baseline phase.
                        const auto edge = [&](double v) { return std::round(v * precision) / precision; };
                        if (px < state.left || px >= state.right || py < state.top || py >= state.bottom ||
                            px < edge(left) || px >= edge(left + bitmap.width) || py < edge(top) ||
                            py >= edge(top + bitmap.height))
                            continue;
                        const double sx = px - left - 0.5, sy = py - top - 0.5;
                        const int ix = int(std::floor(sx)), iy = int(std::floor(sy));
                        const double fx = sx - ix, fy = sy - iy;
                        const double alpha = ((1 - fy) * ((1 - fx) * coverage(ix, iy) + fx * coverage(ix + 1, iy)) +
                                              fy * ((1 - fx) * coverage(ix, iy + 1) + fx * coverage(ix + 1, iy + 1))) *
                                             run->color.a;
                        auto& destination = colors[std::size_t(y) * extent.width + x];
                        const std::array<double, 3> tint{linear(run->color.r), linear(run->color.g),
                                                         linear(run->color.b)};
                        for (unsigned c = 0; c < 3; ++c)
                            destination[c] = tint[c] * alpha + destination[c] * (1 - alpha);
                    }
            }
        } else
            check(false, "Unexpected command in glyph reference fixture");
    }
    std::vector<std::uint8_t> pixels(colors.size() * 4, 255);
    for (std::size_t i = 0; i < colors.size(); ++i)
        for (unsigned c = 0; c < 3; ++c) {
            const auto v = colors[i][c];
            pixels[i * 4 + c] =
                std::uint8_t(std::round(255 * (v <= 0.0031308 ? 12.92 * v : 1.055 * std::pow(v, 1 / 2.4) - 0.055)));
        }
    return pixels;
}
void real_glyph_fixtures(Host& host) {
    kumihimo::FontShaper shaper;
    const auto latin = font_bytes("NotoSans-Regular.ttf");
    check(shaper.set_face({0}, latin).empty() && shaper.set_face({1}, font_bytes("NotoSansJP-Regular.otf")).empty(),
          "Fixture fonts rejected");
    check(shaper.set_fallback({0}, {{1}}).empty(), "Fixture fallback rejected");
    kumihimo::GlyphCache cache(shaper);
    kumihimo::UiDocument document;
    document.root.kind = kumihimo::NodeKind::text;
    document.root.properties.emplace("text", std::string("Start スタート"));
    const auto tree = kumihimo::UiTree::create(document);
    check(bool(tree), "Real Text tree failed");
    kumihimo::ResolvedStyle style;
    style.text.size = 20;
    style.padding = {4, 4, 4, 4};
    style.color = {0.6f, 0.85f, 1, 0.75f};
    const std::vector<kumihimo::ResolvedStyle> styles{style};
    const auto layout = kumihimo::compute_layout({tree.value->get(), styles, {78.1f, 100}, &shaper});
    check(bool(layout), "Real Text layout failed");
    const auto paint = kumihimo::build_paint_list({tree.value->get(), styles, &*layout.value, &shaper});
    check(bool(paint), "Real Text paint failed");
    const auto mixed = shaper.shape("Start スタート", style.text, {70.1f});
    check(mixed && mixed.value->metrics.lines == 2 && mixed.value->glyphs[6].font.value == 1,
          "Mixed wrapped face/metrics differ");
    const auto marks = shaper.shape("j ffi a\xcc\x81", style.text);
    check(bool(marks), "Ligature/mark shaping failed");
    kumihimo::UiDrawList source{
        {kumihimo::PushTransform{{1, 0, 0, 1, 0.2f, 0.3f}}, kumihimo::PushClip{{{7.3f, 6.1f}, {61.2f, 82.2f}}}}};
    source.commands.insert(source.commands.end(), paint.value->commands.begin(), paint.value->commands.end());
    source.commands.push_back(kumihimo::DrawGlyphRun{{5, 64}, *marks.value, {1, 0.7f, 0.3f, 0.65f}});
    source.commands.push_back(kumihimo::PopClip{});
    source.commands.push_back(kumihimo::PopTransform{});
    check(kumihimo::validate(source).empty(), "Real glyph source invalid");
    const auto vertex = shader("primitive.vertex.spv"), fragment = shader("primitive.fragment.spv"),
               image = shader("primitive.image.spv"), batch = shader("primitive.batch.spv");
    // Dedicated linear sampler: coverage lives in alpha, never in encoded RGB.
    VkSamplerCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    info.magFilter = info.minFilter = VK_FILTER_LINEAR;
    info.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    info.addressModeU = info.addressModeV = info.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    VkSampler sampler;
    require(vkCreateSampler(host.device, &info, nullptr, &sampler), "create glyph sampler");
    struct SamplerOwner {
        VkDevice device;
        VkSampler sampler;
        ~SamplerOwner() { vkDestroySampler(device, sampler, nullptr); }
    } sampler_owner{host.device, sampler};
    VkPhysicalDeviceProperties properties;
    vkGetPhysicalDeviceProperties(host.physical, &properties);
    std::cout << "Glyph rasterizer subpixel bits=" << properties.limits.subPixelPrecisionBits << '\n';
    for (float scale : {1.0f, 1.25f, 1.5f, 2.0f}) {
        host.resize({unsigned(100 * scale), unsigned(100 * scale)});
        const auto expected =
            glyph_reference(source, cache, scale, host.extent, properties.limits.subPixelPrecisionBits);
        std::vector<std::uint8_t> reference;
        for (bool batched : {false, true}) {
            kumihimo::VulkanContext context{host.physical, host.device, host.pass, VK_FORMAT_R8G8B8A8_SRGB,
                                            vertex,        fragment,    image,     16};
            if (batched) context.batch_vertex_spirv = batch;
            kumihimo::VulkanRenderer renderer(context);
            auto prepared =
                kumihimo::prepare_glyph_atlas(source, cache, scale, {100}, {batched ? 128u : 64u, 16, 4096});
            check(prepared && prepared.diagnostics.empty(), "Real atlas preparation failed");
            host.upload_atlas(*prepared.value);
            std::vector<kumihimo::ImageHandle> handles;
            for (std::size_t i = 0; i < prepared.value->pages.size(); ++i) {
                handles.push_back(prepared.value->pages[i].image);
                check(renderer.bind_image(handles.back(), host.atlas_images[i].view, sampler).empty(),
                      "Atlas bind failed");
            }
            // GPU copies survive CPU page/cache destruction and face replacement.
            prepared.value->pages.clear();
            cache.clear();
            check(shaper.set_face({0}, latin).empty(), "Face replacement failed");
            host.begin(renderer);
            check(renderer.submit({1, {100, 100}, scale}, prepared.value->draw_list).empty(),
                  "Real glyph image submission failed");
            for (const auto handle : handles) {
                check(has(renderer.unbind_image(handle), "resource_in_use", "/image"), "Live atlas unbound");
                check(has(renderer.bind_image(handle, host.texture.view, host.sampler), "resource_in_use", "/image"),
                      "Live atlas replaced");
            }
            renderer.retire(0);
            const auto actual = host.finish(("real-glyph-" + std::string(batched ? "batch-" : "reference-") +
                                             std::to_string(int(scale * 4)) + ".ppm")
                                                .c_str());
            double max_linear_error = 0;
            unsigned max_encoded_error = 0;
            const auto decode = [](std::uint8_t v) {
                const double c = double(v) / 255;
                return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
            };
            for (std::size_t i = 0; i < actual.size(); ++i) {
                max_encoded_error = std::max(max_encoded_error, unsigned(std::abs(int(actual[i]) - int(expected[i]))));
                max_linear_error = std::max(max_linear_error, std::abs(decode(actual[i]) - decode(expected[i])));
                if (batched)
                    check(std::abs(int(actual[i]) - int(reference[i])) <= 2,
                          "Atlas placement/batch altered glyph pixels");
            }
            std::cout << "Real glyph scale=" << scale << " batch=" << batched
                      << " max linear error=" << max_linear_error << " max encoded error=" << max_encoded_error << '\n';
            check(max_linear_error <= 2.0 / 255,
                  "Real glyph image differs from independent bilinear raster sampling (linear tolerance 2/255)");
            if (!batched) reference = actual;
            renderer.retire(1);
            check(renderer.pending_uploads() == 0, "Glyph batch upload retained after completion");
            for (const auto handle : handles) check(renderer.unbind_image(handle).empty(), "Atlas retirement failed");
            host.clear_atlas();
        }
    }
}
#endif
void batch_fixtures(Host& host) {
    const auto vertex = shader("primitive.vertex.spv"), fragment = shader("primitive.fragment.spv"),
               image = shader("primitive.image.spv");
    const auto batch = shader("primitive.batch.spv");
    kumihimo::VulkanContext context{host.physical, host.device, host.pass, VK_FORMAT_R8G8B8A8_SRGB, vertex, fragment,
                                    image,         2,           true};
    kumihimo::VulkanRenderer reference(context);
    context.batch_vertex_spirv = batch;
    kumihimo::VulkanRenderer renderer(context);
    for (auto* current : {&reference, &renderer}) {
        check(current->bind_image({1}, host.texture.view, host.sampler).empty(), "Batch image binding failed");
        check(current->bind_image({2}, host.texture.view, host.sampler).empty(), "Second batch image binding failed");
    }
    kumihimo::PlaceholderTextShaper shaper;
    kumihimo::TextStyle style;
    style.size = 20;
    const auto run = shaper.shape("Aa", style);
    check(bool(run), "Batch glyph shaping failed");
    const kumihimo::UiDrawList list{{
        kumihimo::DrawRect{{{0, 0}, {64, 64}}, {1, 0, 0, 1}},
        kumihimo::DrawRect{{{8, 8}, {48, 48}}, {0, 0, 1, 0.5f}, 4},
        kumihimo::DrawImage{{{12, 12}, {32, 32}}, {1}},
        kumihimo::DrawImage{{{16, 16}, {32, 32}}, {1}, {{0.5f, 0}, {0.5f, 1}}, {1, 1, 1, 0.5f}},
        kumihimo::DrawImage{{{24, 24}, {32, 32}}, {2}},
        kumihimo::DrawRect{{{4, 4}, {32, 32}}, {0, 1, 0, 0.25f}},
        kumihimo::PushTransform{{0, 1, -1, 0, 48, 4}},
        kumihimo::DrawGlyphRun{{}, *run.value, {1, 1, 1, 0.5f}},
        kumihimo::PopTransform{},
        kumihimo::PushTransform{{-1, 0, 0, 1, 64, 0}},
        kumihimo::PushClip{{{5.2f, 5.2f}, {30.4f, 30.4f}}},
        kumihimo::DrawRect{{{0, 0}, {64, 64}}, {1, 1, 0, 0.25f}},
        kumihimo::DrawBorder{{{4, 4}, {40, 40}}, {2, 3, 4, 1}, {0, 1, 1, 0.5f}, 5},
        kumihimo::PopClip{},
        kumihimo::PopTransform{},
        kumihimo::DrawImage{{{0, 40}, {24, 24}}, {1}},
        kumihimo::DrawRect{{{8, 48}, {16, 16}}, {1, 1, 1, 0.25f}},
    }};
    const kumihimo::UiDrawList overlay{{kumihimo::DrawRect{{{0, 0}, {64, 64}}, {0, 0, 1, 0.125f}}}};
    std::uint64_t frame = 1;
    auto profiler = std::move(*kumihimo::FrameProfiler::create({.enabled = true}).value);
    renderer.set_profiler(&profiler);
    for (float scale : {1.0f, 1.25f, 1.5f, 2.0f}) {
        host.resize({unsigned(64 * scale), unsigned(64 * scale)});
        host.begin(reference);
        check(reference.submit({frame, {64, 64}, scale}, list).empty(), "Batch reference submission failed");
        check(reference.submission_stats().primitives == 12 && reference.submission_stats().draw_calls == 12 &&
                  reference.submission_stats().upload_bytes == 0 && reference.pending_uploads() == 0,
              "Reference counters disagree");
        check(reference.submit({frame + 1, {64, 64}, scale}, overlay).empty(), "Reference overlay failed");
        const auto expected = host.finish(("batch-reference-" + std::to_string(frame) + ".ppm").c_str());
        reference.retire(frame + 1);

        host.begin(renderer);
        profiler.begin(frame);
        check(renderer.submit({frame, {64, 64}, scale}, list).empty(), "Adjacent batch submission failed");
        profiler.end(kumihimo::FrameOutcome::unchanged);
        const auto stats = renderer.submission_stats();
        check(stats.primitives == 12 && stats.draw_calls == 7 && stats.upload_bytes == 12 * 112,
              "Adjacent batches must split at scissor, pipeline and image changes without sorting");
        check(renderer.pending_uploads() == 1, "Batch upload was not retained");
        const kumihimo::UiDrawList bad{
            {kumihimo::DrawRect{{{0, 0}, {64, 64}}, {1, 1, 1, 1}}, kumihimo::DrawImage{{{0, 0}, {64, 64}}, {3}}}};
        profiler.begin(frame + 1);
        check(has(renderer.submit({frame + 1, {64, 64}, scale}, bad), "invalid_handle", "/commands/1/image"),
              "Invalid batched image accepted");
        profiler.end(kumihimo::FrameOutcome::unchanged);
        {
            const auto profiled = profiler.snapshot(2);
            const auto& accepted = profiled.frames.at(0);
            const auto& rejected = profiled.frames.at(1);
            using kumihimo::WorkCounter;
            check(accepted.submission == frame && accepted.counter(WorkCounter::submissions) == 1u &&
                      accepted.counter(WorkCounter::draw_calls) == stats.draw_calls &&
                      accepted.counter(WorkCounter::primitives) == stats.primitives &&
                      accepted.counter(WorkCounter::upload_bytes) == stats.upload_bytes &&
                      accepted.counter(WorkCounter::pending_uploads) == 1u &&
                      accepted.counter(WorkCounter::retiring_shaders) == 0u &&
                      accepted.counter(WorkCounter::render_passes) == 0u &&
                      accepted.counter(WorkCounter::surfaces) == 0u &&
                      accepted.counter(WorkCounter::surface_bytes) == 0u &&
                      accepted.stage(kumihimo::CpuStage::command_record).exclusive.status ==
                          kumihimo::SampleStatus::available,
                  "A profiled submission records its frame, statistics, resources and recording time");
            check(!rejected.submission && !rejected.counter(WorkCounter::draw_calls) &&
                      rejected.stage(kumihimo::CpuStage::command_record).calls == 1,
                  "A rejected submission records its time and never the last successful statistics");
        }
        check(renderer.pending_uploads() == 1 && renderer.submission_stats().draw_calls == stats.draw_calls &&
                  renderer.submission_stats().upload_bytes == stats.upload_bytes,
              "Rejected batch changed uploads/counters");
        check(renderer.submit({frame + 1, {64, 64}, scale}, overlay).empty(), "Rejected batch consumed frame number");
        check(renderer.pending_uploads() == 2, "Multiple submissions reused in-flight upload memory");
        check(has(renderer.unbind_image({2}), "resource_in_use", "/image"), "Batch image unbound before completion");
        renderer.retire(frame - 1);
        check(renderer.pending_uploads() == 2, "Early retirement freed live uploads");
        const auto actual = host.finish(("batch-adjacent-" + std::to_string(frame) + ".ppm").c_str());
        for (std::size_t i = 0; i < actual.size(); ++i)
            check(std::abs(int(actual[i]) - int(expected[i])) <= 2, "Batched pixels differ from ordered reference");
        renderer.retire(frame);
        check(renderer.pending_uploads() == 1, "Partial retirement did not free only the completed upload");
        renderer.retire(UINT64_MAX);
        check(renderer.pending_uploads() == 0, "Completed batch uploads leaked");
        check(renderer.bind_image({2}, host.texture.view, host.sampler).empty(),
              "Retired batch image cannot be replaced");
        frame += 2;
    }
    host.begin(renderer);
    check(renderer.submit({frame, {64, 64}, 2}, {}).empty(), "Empty batched submission failed");
    check(renderer.pending_uploads() == 0 && renderer.submission_stats().draw_calls == 0 &&
              renderer.submission_stats().upload_bytes == 0,
          "Empty batch allocated upload memory");
    host.finish("batch-empty.ppm");
    renderer.retire(frame);
}
// Offscreen runner adapter: this host owns the target, submission, completion, retirement and readback.
// With a glyph cache, each generation's atlas pages are prepared, uploaded and bound before submission, then
// unbound and destroyed after completion and retirement; no atlas outlives its generation.
class VulkanCapture final : public kumihimo::FrameCapture {
public:
    VulkanCapture(Host& host, kumihimo::VulkanRenderer& renderer, kumihimo::CaptureBackend backend)
        : host_(host), renderer_(renderer), backend_(std::move(backend)) {}
    kumihimo::CaptureBackend backend() const override { return backend_; }
    kumihimo::Result<kumihimo::CapturedImage> capture(const kumihimo::CaptureRequest& request) override {
        const kumihimo::UiDrawList* paint = request.paint;
        std::optional<kumihimo::GlyphAtlasFrame> atlas;
        std::vector<kumihimo::Diagnostic> warnings;
        std::size_t bound = 0;
        if (glyphs) {
            auto prepared = kumihimo::prepare_glyph_atlas(*request.paint, *glyphs, request.device_scale, {1});
            if (!prepared) return {std::nullopt, std::move(prepared.diagnostics)};
            warnings = std::move(prepared.diagnostics);
            atlas = std::move(*prepared.value);
            host_.upload_atlas(*atlas);
            for (; bound < atlas->pages.size(); ++bound) {
                auto errors =
                    renderer_.bind_image(atlas->pages[bound].image, host_.atlas_images[bound].view, glyph_sampler);
                if (!errors.empty()) {
                    release(*atlas, bound);
                    return {std::nullopt, std::move(errors)};
                }
            }
            paint = &atlas->draw_list;
        }
        host_.resize({request.extent.width, request.extent.height});
        host_.begin(renderer_);
        // Renderer frame numbers stay strictly increasing across runs; the generation is the run's identity.
        auto errors = renderer_.submit({frame_ + 1, request.logical_size, request.device_scale}, *paint);
        const auto artifact =
            artifacts + "-" + std::to_string(runs) + "-" + std::to_string(request.generation) + ".ppm";
        auto pixels = host_.finish(artifact.c_str());
        if (errors.empty()) renderer_.retire(++frame_);
        if (atlas) release(*atlas, bound);
        if (!errors.empty()) return {std::nullopt, std::move(errors)};
        return {kumihimo::CapturedImage{request.extent, kumihimo::CaptureFormat::rgba8_srgb, std::move(pixels)},
                std::move(warnings)};
    }
    unsigned runs = 0;
    std::string artifacts = "runner";
    kumihimo::GlyphCache* glyphs = nullptr; // Borrowed; its service must outlive the run.
    VkSampler glyph_sampler = VK_NULL_HANDLE;

private:
    // A completed (or rejected, hence unpinned) frame no longer references its pages.
    void release(const kumihimo::GlyphAtlasFrame& atlas, std::size_t bound) {
        for (std::size_t i = 0; i < bound; ++i)
            check(renderer_.unbind_image(atlas.pages[i].image).empty(), "Generation atlas page still in use");
        host_.clear_atlas();
    }
    Host& host_;
    kumihimo::VulkanRenderer& renderer_;
    kumihimo::CaptureBackend backend_;
    std::uint64_t frame_ = 0;
};
void runner_fixtures(Host& host) {
    const auto vertex = shader("primitive.vertex.spv"), fragment = shader("primitive.fragment.spv"),
               image = shader("primitive.image.spv");
    kumihimo::VulkanContext context{host.physical, host.device, host.pass, VK_FORMAT_R8G8B8A8_SRGB, vertex, fragment,
                                    image,         1,           true};
    kumihimo::VulkanRenderer renderer(context);
    VkPhysicalDeviceProperties properties;
    vkGetPhysicalDeviceProperties(host.physical, &properties);
    const kumihimo::CaptureBackend declared{"vulkan-reference-placeholder", properties.deviceName};
    VulkanCapture frames(host, renderer, declared);
    // A scrolled placeholder menu at a fractional scale, resized; restored through Replay JSON v1.
    kumihimo::ReplayRecording recording;
    recording.context = {{"start", "quit"}};
    recording.environment.scale = 1.25f;
    recording.viewport = {120, 80};
    recording.document.root.id = "menu";
    for (const char* id : {"start", "quit"}) {
        kumihimo::UiNode label;
        label.kind = kumihimo::NodeKind::text;
        label.properties["text"] = std::string(id);
        kumihimo::UiNode button;
        button.id = id;
        button.properties["focusable"] = true;
        button.events["activate"] = id;
        button.children.push_back(std::move(label));
        recording.document.root.children.push_back(std::move(button));
    }
    recording.styles.resize(5);
    recording.styles[0].height = kumihimo::Dimension::points(48);
    recording.styles[0].overflow = kumihimo::Overflow::scroll;
    recording.styles[0].padding = {4, 4, 4, 4};
    recording.styles[0].gap = 4;
    recording.styles[0].background = {0.5f, 0.5f, 0.5f, 1};
    for (const std::size_t i : {1, 3}) {
        recording.styles[i].padding = {4, 4, 4, 4};
        recording.styles[i].background = {0, 0, 1, 1};
    }
    for (const std::size_t i : {2, 4}) recording.styles[i].color = {1, 1, 1, 1};
    recording.steps = {kumihimo::InputEvent{std::chrono::microseconds{0}, kumihimo::Scroll{{10, 10}, {0, 20}}},
                       kumihimo::ReplayResize{{100.3f, 72}},
                       kumihimo::ReplaySemanticAction{kumihimo::AuthorIdTarget{"quit"}}, kumihimo::ReplayScale{1.5f},
                       kumihimo::ReplayScale{2}};
    const auto saved = kumihimo::save_replay(recording);
    const auto loaded = kumihimo::load_replay(*saved.value);
    check(saved && loaded && *loaded.value == recording, "Runner recording JSON round trip failed");
    kumihimo::PlaceholderTextShaper text;
    const auto result = kumihimo::run_offscreen({&*loaded.value, &text, declared, &frames});
    for (const auto& diagnostic : result.diagnostics)
        std::cerr << diagnostic.code << ' ' << diagnostic.path << ' ' << diagnostic.message << '\n';
    check(result && result.diagnostics.empty(), "Vulkan offscreen run rejected");
    const auto& run = *result.value;
    check(run.manifest.capture == declared && run.frames.size() == 5 && run.output.actions.size() == 1,
          "Vulkan run lost its declaration, generations or actions");
    const kumihimo::CaptureExtent extents[]{{150, 100}, {150, 100}, {126, 90}, {151, 108}, {201, 144}};
    for (std::size_t g = 0; g < run.frames.size(); ++g) {
        const auto& frame = run.frames[g];
        check(frame.status == kumihimo::FrameStatus::captured && frame.extent == extents[g] && frame.image,
              "Vulkan frame extent/status differs");
        const auto& boxes = run.output.generations[g].boxes;
        const auto at = [&](float x, float y) {
            return std::array<unsigned, 2>{unsigned((x + 0.5f) * frame.device_scale),
                                           unsigned((y + 0.5f) * frame.device_scale)};
        };
        // Panel padding, each visible button's top-left padding, and the clear below the fixed-height panel.
        const auto panel = at(1, 1);
        pixel(frame.image->pixels, frame.extent.width, panel[0], panel[1], {128, 128, 128, 255},
              "Runner panel background");
        for (const std::size_t node : {1, 3}) {
            const auto& box = boxes[node].border_box;
            const auto& clip = *boxes[node].clip;
            if (box.origin.y + 1 < clip.origin.y || box.origin.y + 2 > clip.origin.y + clip.size.height) continue;
            const auto inside = at(box.origin.x + 1, box.origin.y + 1);
            pixel(frame.image->pixels, frame.extent.width, inside[0], inside[1], {0, 0, 255, 255},
                  "Runner button padding");
        }
        const auto below = at(1, 60);
        pixel(frame.image->pixels, frame.extent.width, below[0], below[1], {0, 0, 0, 255},
              "Runner clear outside panel");
    }
    check(run.output.generations[1].boxes[1].border_box.origin.y <
              run.output.generations[0].boxes[1].border_box.origin.y,
          "Scroll generation did not move the captured menu");
    // Repeated runs on the same declared device reproduce every observation and image byte.
    ++frames.runs;
    const auto repeated = kumihimo::run_offscreen({&recording, &text, declared, &frames});
    check(repeated && repeated.value == result.value, "Repeated Vulkan offscreen run differs");
    // A different declaration fails before submission; no CPU or other backend substitutes.
    auto other = declared;
    other.backend = "cpu-reference";
    check(has(kumihimo::run_offscreen({&recording, &text, other, &frames}).diagnostics, "capture_mismatch", "/capture"),
          "Mismatched capture backend accepted");
}
#ifdef KUMIHIMO_REAL_GLYPH_FIXTURES
// Real-font capture: the recording declares the grayscale fixture profile by digest, the host verifies its
// profile before running, and the adapter prepares atlas pages per generation. Mixed Latin/Japanese frames
// are compared with the independent raster oracle across wrapping, scroll clipping and resize.
void real_runner_fixtures(Host& host) {
    kumihimo::FontProfile profile;
    profile.assets = {{"noto-latin", "2.015", font_bytes("NotoSans-Regular.ttf")},
                      {"noto-jp", "2.004", font_bytes("NotoSansJP-Regular.otf")}};
    profile.faces = {{{0}, "noto-latin"}, {{1}, "noto-jp"}};
    profile.fallbacks = {{{0}, {{1}}}};
    const auto digest = kumihimo::font_profile_sha256(profile);
    check(digest && digest.diagnostics.empty(), "Fixture profile digest failed");

    kumihimo::ReplayRecording recording;
    recording.environment = {1.25f, "ja-JP", {kumihimo::ReplayText::Kind::font_profile, "menu-fonts", *digest.value}};
    recording.viewport = {78.1f, 72};
    recording.document.root.id = "menu";
    for (const char* text : {"Start スタート", "終了 Quit"}) {
        kumihimo::UiNode label;
        label.kind = kumihimo::NodeKind::text;
        label.properties["text"] = std::string(text);
        recording.document.root.children.push_back(std::move(label));
    }
    recording.styles.resize(3);
    recording.styles[0].height = kumihimo::Dimension::points(56);
    recording.styles[0].overflow = kumihimo::Overflow::scroll;
    recording.styles[0].padding = {4, 4, 4, 4};
    recording.styles[0].gap = 4;
    for (const std::size_t i : {1, 2}) recording.styles[i].text.size = 20;
    recording.styles[1].color = {0.6f, 0.85f, 1, 0.75f};
    recording.styles[2].color = {1, 0.7f, 0.3f, 0.65f};
    recording.steps = {kumihimo::InputEvent{std::chrono::microseconds{0}, kumihimo::Scroll{{10, 10}, {0, 20}}},
                       kumihimo::ReplayResize{{180.6f, 72}}, kumihimo::ReplayScale{1.5f}, kumihimo::ReplayScale{2},
                       kumihimo::ReplayTick{std::chrono::microseconds{16000}}};
    recording.version = kumihimo::replay_host_version;
    recording.environment.host = {{"menu-ready", "menu"}};
    recording.steps.push_back(kumihimo::ReplayScale{1.75f});
    recording.steps.push_back(kumihimo::ReplayScale{2.25f});
    auto loading = kumihimo::ReplayReload{recording.document, recording.styles};
    loading.document.root.children[0].properties["text"] = std::string("Loading 読み込み中");
    loading.styles[0].padding = {4.25f, 4.5f, 4.75f, 4.125f};
    recording.steps.push_back(
        kumihimo::ReplayHostUpdate{{"menu-ready", "menu", 1, kumihimo::ReplayReadiness::loading, false}, loading});
    auto ready = loading;
    ready.document.root.children[0].properties["text"] = std::string("Ready 準備完了");
    recording.steps.push_back(
        kumihimo::ReplayHostUpdate{{"menu-ready", "menu", 1, kumihimo::ReplayReadiness::ready, true}, ready});

    // The host restores both inputs and verifies the declared profile before running; core checks neither.
    const auto saved = kumihimo::save_replay(recording);
    const auto loaded = kumihimo::load_replay(*saved.value);
    const auto saved_profile = kumihimo::save_font_profile(profile);
    const auto restored = kumihimo::load_font_profile(*saved_profile.value);
    check(saved && loaded && *loaded.value == recording && saved_profile && restored,
          "Real runner inputs did not round trip");
    check(kumihimo::verify_replay_fonts(*loaded.value, *restored.value).empty(),
          "Declared fixture profile did not verify");
    auto service = kumihimo::ProfileFontShaper::create(*restored.value);
    check(service && service.diagnostics.empty(), "Fixture profile service rejected");
    kumihimo::GlyphCache cache(*service.value);

    const auto vertex = shader("primitive.vertex.spv"), fragment = shader("primitive.fragment.spv"),
               image = shader("primitive.image.spv");
    kumihimo::VulkanContext context{host.physical, host.device, host.pass, VK_FORMAT_R8G8B8A8_SRGB,
                                    vertex,        fragment,    image,     16};
    kumihimo::VulkanRenderer renderer(context);
    VkSamplerCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    info.magFilter = info.minFilter = VK_FILTER_LINEAR;
    info.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    info.addressModeU = info.addressModeV = info.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    VkSampler sampler;
    require(vkCreateSampler(host.device, &info, nullptr, &sampler), "create runner glyph sampler");
    struct SamplerOwner {
        VkDevice device;
        VkSampler sampler;
        ~SamplerOwner() { vkDestroySampler(device, sampler, nullptr); }
    } sampler_owner{host.device, sampler};
    VkPhysicalDeviceProperties properties;
    vkGetPhysicalDeviceProperties(host.physical, &properties);
    const kumihimo::CaptureBackend declared{"vulkan-reference-atlas", properties.deviceName};
    VulkanCapture frames(host, renderer, declared);
    frames.artifacts = "runner-real";
    frames.glyphs = &cache;
    frames.glyph_sampler = sampler;

    const auto result = kumihimo::run_offscreen({&*loaded.value, &*service.value, declared, &frames});
    check(result && result.diagnostics.empty(), "Real-font offscreen run rejected");
    const auto& run = *result.value;
    check(run.manifest.environment == recording.environment && run.manifest.capture == declared &&
              run.frames.size() == 10,
          "Real-font run lost its profile, declaration or generations");
    check(host.atlas_images.empty() && renderer.pending_uploads() == 0, "Generation atlas outlived its frame");
    const auto& generations = run.output.generations;
    check(generations[1].boxes[1].border_box.origin.y < generations[0].boxes[1].border_box.origin.y,
          "Scroll generation did not move the wrapped text");
    check(generations[2].boxes[1].border_box.size.height < generations[0].boxes[1].border_box.size.height,
          "Resize generation did not unwrap the mixed text");
    const kumihimo::CaptureExtent extents[]{{98, 90},   {98, 90},   {226, 90},  {271, 108}, {362, 144},
                                            {362, 144}, {317, 126}, {407, 162}, {407, 162}, {407, 162}};
    check(generations[8].host[0].readiness == kumihimo::ReplayReadiness::loading && generations[9].host[0].value &&
              run.frames[8].image != run.frames[9].image,
          "Real-font capture lost its coherent loading/ready state or changed no pixels");
    for (std::size_t g = 0; g < run.frames.size(); ++g) {
        const auto& frame = run.frames[g];
        check(frame.status == kumihimo::FrameStatus::captured && frame.extent == extents[g] && frame.image,
              "Real-font frame extent/status differs");
        const auto expected =
            glyph_reference(generations[g].paint, cache, frame.device_scale, {frame.extent.width, frame.extent.height},
                            properties.limits.subPixelPrecisionBits);
        const auto& actual = frame.image->pixels;
        const auto decode = [](std::uint8_t v) {
            const double c = double(v) / 255;
            return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
        };
        double max_linear_error = 0;
        bool ink = false;
        for (std::size_t i = 0; i < actual.size(); ++i) {
            max_linear_error = std::max(max_linear_error, std::abs(decode(actual[i]) - decode(expected[i])));
            ink = ink || (i % 4 != 3 && actual[i] != 0);
        }
        std::cout << "Real runner generation=" << g << " max linear error=" << max_linear_error << '\n';
        check(ink, "Real-font frame drew no glyphs");
        check(max_linear_error <= 2.0 / 255,
              "Real-font runner frame differs from independent raster sampling (linear tolerance 2/255)");
    }
    // A second service and cache from the same declared profile reproduce every observation and image byte.
    ++frames.runs;
    auto again = kumihimo::ProfileFontShaper::create(profile);
    check(again && again.diagnostics.empty(), "Original fixture profile service rejected");
    kumihimo::GlyphCache repeated_cache(*again.value);
    frames.glyphs = &repeated_cache;
    const auto repeated = kumihimo::run_offscreen({&recording, &*again.value, declared, &frames});
    check(repeated && repeated.value == result.value, "Repeated real-font offscreen run differs");
}
#endif
}
// Both GPU paths consume the same primitive/atlas list as the scalar backend.
void cpu_reference_fixtures(Host& host) {
    struct Rasterizer : kumihimo::GlyphRasterizer {
        std::uint64_t face_revision(kumihimo::FontId) const override { return 1; }
        kumihimo::Result<kumihimo::GlyphBitmap> rasterize(const kumihimo::GlyphRasterRequest&) override {
            return {kumihimo::GlyphBitmap{3, 3, 0, 3, {0, 64, 0, 128, 255, 128, 0, 64, 0}}, {}};
        }
    } rasterizer;
    kumihimo::GlyphCache cache(rasterizer);
    kumihimo::CpuFrameCapture cpu(&cache);
    const std::array<std::uint8_t, 16> texture{255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 255, 255, 255, 255};
    check(cpu.bind_image({1}, {{2, 2}, texture}).empty(), "CPU comparison image binding failed");
    check(cpu.bind_image({2}, {{2, 2},
                               premultiplied_texels,
                               kumihimo::CpuImageEncoding::rgba8_unorm,
                               kumihimo::ImageAlpha::premultiplied})
              .empty(),
          "CPU premultiplied comparison image binding failed");
    const auto vertex = shader("primitive.vertex.spv"), fragment = shader("primitive.fragment.spv"),
               image = shader("primitive.image.spv"), batch = shader("primitive.batch.spv");
    VkSamplerCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    info.magFilter = info.minFilter = VK_FILTER_LINEAR;
    info.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    info.addressModeU = info.addressModeV = info.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    VkSampler sampler;
    require(vkCreateSampler(host.device, &info, nullptr, &sampler), "CPU comparison sampler");
    struct Owner {
        VkDevice device;
        VkSampler sampler;
        ~Owner() { vkDestroySampler(device, sampler, nullptr); }
    } owner{host.device, sampler};
    kumihimo::GlyphRun run{{0}, 16, {{1, 0, {2, 6}, {0}}, {1, 1, {7, 6}, {0}}}, {}};
    const kumihimo::UiDrawList source{
        {kumihimo::DrawRect{{{0, 0}, {32, 32}}, {0.15f, 0.2f, 0.3f, 1}},
         kumihimo::DrawRect{{{4, 4}, {24, 24}}, {0.7f, 0.2f, 0.1f, 0.5f}, 4},
         // Inner fragment-discard edges avoid pixel centers: interpolation at an
         // exact inner boundary may round to either side on a GPU.
         kumihimo::DrawBorder{{{4, 4}, {24, 24}}, {4, 8, 4, 4}, {0.1f, 0.8f, 0.4f, 0.75f}, 4},
         kumihimo::DrawImage{{{4, 4}, {12, 12}}, {1}, {{0.125f, 0}, {0.75f, 1}}, {0.8f, 1, 1, 0.5f}},
         kumihimo::PushTransform{{-1, 0, 0, 1, 32, 0}}, kumihimo::PushClip{{{2.25f, 1.25f}, {12.5f, 22.5f}}},
         kumihimo::DrawRect{{{0, 0}, {24, 24}}, {0.1f, 0.2f, 1, 0.25f}}, kumihimo::PopClip{}, kumihimo::PopTransform{},
         kumihimo::PushTransform{{0, 1, -1, 0, 30, 17}}, kumihimo::DrawRect{{{0, 0}, {6, 4}}, {1, 1, 0, 0.75f}},
         kumihimo::PopTransform{},
         // Keep bitmap quad edges away from pixel centers at these scales; GPU
         // subpixel raster precision is a separate comparison condition.
         kumihimo::DrawGlyphRun{{4.125f, 18.125f}, run, {1, 1, 1, 0.75f}}}};
    // Premultiplied images get their own scene: the mixed scene above already approaches the tolerance.
    const kumihimo::UiDrawList premultiplied{
        {kumihimo::DrawRect{{{0, 0}, {32, 32}}, {0.15f, 0.2f, 0.3f, 1}}, kumihimo::DrawImage{{{2, 2}, {14, 28}}, {2}},
         kumihimo::DrawImage{{{16, 2}, {14, 28}}, {2}, {{0, 0}, {1, 1}}, {1, 0.8f, 1, 0.6f}}}};
    const kumihimo::UiDrawList gradients{
        {kumihimo::DrawRect{{{0, 0}, {32, 32}}, {.15f, .2f, .3f, 1}},
         kumihimo::DrawRect{{{2.125f, 2.125f}, {27.75f, 15.75f}},
                            {},
                            4,
                            kumihimo::LinearGradient{{.25f, 0}, {.75f, 0}, {1, 0, 0, 0}, {0, 0, 1, .75f}}},
         kumihimo::DrawBorder{{{2.125f, 2.125f}, {27.75f, 15.75f}}, {1, 2, 1, 2}, {.6f, .7f, .8f, .5f}, 4},
         kumihimo::PushTransform{{-1, 0, 0, 1, 32, 0}}, kumihimo::PushClip{{{3.125f, 17.125f}, {24.75f, 12.75f}}},
         kumihimo::DrawRect{{{2.125f, 16.125f}, {27.75f, 13.75f}},
                            {},
                            3,
                            kumihimo::LinearGradient{{1, 1}, {0, 0}, {.1f, 1, .2f, .8f}, {1, .2f, .1f, .25f}}},
         kumihimo::PopClip{}, kumihimo::PopTransform{},
         kumihimo::DrawRect{
             {{0, 0}, {0, 32}}, {}, 0, kumihimo::LinearGradient{{0, 0}, {0, 1}, {1, 0, 0, 1}, {0, 0, 1, 1}}}}};
    const kumihimo::UiDrawList shadows{
        {kumihimo::DrawRect{{{0, 0}, {32, 32}}, {.15f, .2f, .3f, 1}},
         kumihimo::DrawShadow{{{5.125f, 4.125f}, {20, 12}}, {.05f, .1f, .2f, .5f}, 4, 3},
         kumihimo::DrawRect{{{5.125f, 3.125f}, {20, 12}}, {.8f, .85f, .95f, 1}, 4},
         kumihimo::DrawBorder{{{5.125f, 3.125f}, {20, 12}}, {1, 1, 1, 1}, {.4f, .5f, .6f, .5f}, 4},
         kumihimo::PushClip{{{1.125f, 18.125f}, {29.75f, 12.75f}}},
         kumihimo::PushTransform{{-1, 0, .25f, 1, 28.125f, 18.125f}},
         kumihimo::DrawShadow{{{0, 0}, {12, 8}}, {.1f, .4f, .2f, .5f}, 100, 3}, kumihimo::PopTransform{},
         kumihimo::PopClip{}, kumihimo::PushTransform{{0, 1, -1, .25f, 12.125f, 19.125f}},
         kumihimo::DrawShadow{{{0, 0}, {7, 5}}, {.6f, .1f, .2f, .4f}, 1, 2}, kumihimo::PopTransform{},
         kumihimo::DrawShadow{{{26.125f, 20.125f}, {3, 5}}, {.7f, .6f, .2f, .5f}, 0, 0},
         kumihimo::DrawShadow{{{0, 0}, {0, 32}}, {1, 0, 0, 1}, 0, 4}}};
    const kumihimo::UiDrawList inset_shadows{
        {kumihimo::DrawRect{{{0, 0}, {32, 32}}, {.15f, .2f, .3f, 1}},
         kumihimo::DrawRect{{{5.125f, 3.125f}, {20, 12}}, {204.f / 255, 217.f / 255, 229.f / 255, 1}, 4},
         kumihimo::DrawShadow{{{5.125f, 3.125f}, {20, 12}}, {.05f, .1f, .2f, .5f}, 4, 3, true, {1, 2}},
         kumihimo::DrawBorder{{{5.125f, 3.125f}, {20, 12}}, {1, 1, 1, 1}, {.4f, .5f, .6f, .5f}, 4},
         kumihimo::PushClip{{{1.125f, 18.125f}, {29.75f, 12.75f}}},
         kumihimo::PushTransform{{-1, 0, .25f, 1, 28.125f, 18.125f}},
         kumihimo::DrawShadow{{{0, 0}, {12, 8}}, {.1f, .4f, .2f, .5f}, 100, 3, true, {-1, 1}}, kumihimo::PopTransform{},
         kumihimo::PopClip{}, kumihimo::PushTransform{{0, 1, -1, .25f, 12.125f, 19.125f}},
         kumihimo::DrawShadow{{{0, 0}, {7, 5}}, {.6f, .1f, .2f, .4f}, 1, 2, true, {1, -1}}, kumihimo::PopTransform{},
         kumihimo::DrawShadow{{{26.125f, 20.125f}, {3, 5}}, {.7f, .6f, .2f, .5f}, 0, 0, true, {1, 1}},
         kumihimo::DrawShadow{{{26.125f, 26.125f}, {3, 3}}, {.7f, .6f, .2f, .5f}, 100, 2, true, {100, -100}},
         kumihimo::DrawShadow{{{0, 0}, {0, 32}}, {1, 0, 0, 1}, 0, 4, true, {1, 1}}}};
    // Smooth borders over the fills that share their edges, then the hard and inset shadows of such boxes, snapped
    // upright and turned. Few translucent layers overlap: every blend rounds to eight bits, on each renderer its own way.
    const auto bordered = [](bool shadows) {
        using namespace kumihimo;
        UiDrawList list{{DrawRect{{{0, 0}, {32, 32}}, {.15f, .2f, .3f, 1}}}};
        const auto card = [&](Rect rect, float radius, Edges widths, float alpha, bool shaded) {
            const BorderOver over{widths, alpha};
            if (shadows) {
                DrawShadow shadow{rect, {.9f, .7f, .1f, .6f}, radius, 0, shaded};
                shadow.spread = 1.2f;
                shadow.antialias = true;
                if (shaded) shadow.offset = {1.3f, 1.7f};
                if (shaded) shadow.border = over;
                list.commands.push_back(shadow);
                if (!shaded) return;
                shadow.color = {.05f, .1f, .2f, .5f};
                shadow.offset = {};
                shadow.spread = 0;
                shadow.softness = 2;
                list.commands.push_back(shadow);
                return;
            }
            DrawRect fill{rect, {.8f, .85f, .95f, 1}, radius, {}, FillShape::rectangle, true};
            if (shaded && radius < 100)
                fill.gradient = LinearGradient{{0, 0}, {1, 1}, {1, .2f, .1f, 1}, {.1f, .2f, 1, 1}};
            fill.border = over;
            list.commands.push_back(std::move(fill));
            list.commands.push_back(DrawBorder{rect, widths, {.1f, .8f, .4f, alpha}, radius, true});
        };
        card({{2.37f, 2.21f}, {12.71f, 9.43f}}, 4, {1, 1, 1, 1}, 1, false);
        card({{17.13f, 2.37f}, {11.47f, 9.71f}}, 100, {2, 1, 3, 1.4f}, .4f, true);
        list.commands.push_back(PushTransform{{-1, 0, 0, 1, 32, 0}});
        card({{17.37f, 15.21f}, {12.3f, 6.43f}}, 2.3f, {1, 4, 1, 2}, .7f, true);
        list.commands.push_back(PopTransform{});
        list.commands.push_back(PushTransform{{.8f, .6f, -.6f, .8f, 23.137f, 14.137f}});
        card({{0, 0}, {8.71f, 7.43f}}, 2.3f, {1, 1, 1, 1}, .8f, false);
        list.commands.push_back(PopTransform{});
        list.commands.push_back(DrawBorder{{{3.13f, 24.37f}, {9.3f, 5.3f}}, {1, 1, 1, 1}, {1, 1, 1, .7f}, 0});
        list.commands.push_back(PushLayer{1, std::nullopt, LayerClip{{{14.13f, 25.37f}, {5.3f, 5.3f}}, 1.7f}});
        list.commands.push_back(DrawRect{{{0, 0}, {32, 32}}, {1, 1, 0, 1}});
        list.commands.push_back(PopLayer{});
        return list;
    };
    const kumihimo::UiDrawList borders = bordered(false), bordered_shadows = bordered(true);
    // Gaussian shadows: outer and inset, with growing and shrinking spread, transformed, clipped and degenerate.
    const auto blurred = [](kumihimo::Rect rect, kumihimo::Color color, float radius, float blur, float spread,
                            bool inset = false, kumihimo::Point offset = {}) {
        kumihimo::DrawShadow shadow{rect, color, radius, 0, inset, offset};
        shadow.blur = blur;
        shadow.spread = spread;
        return shadow;
    };
    const kumihimo::UiDrawList blurred_shadows{
        {kumihimo::DrawRect{{{0, 0}, {32, 32}}, {.15f, .2f, .3f, 1}},
         blurred({{5.137f, 4.137f}, {13.71f, 8.71f}}, {.05f, .1f, .2f, .6f}, 3.3f, 3.7f, 1.3f),
         kumihimo::DrawRect{{{5.137f, 3.137f}, {13.71f, 8.71f}}, {.8f, .85f, .95f, 1}, 3.3f},
         blurred({{20.137f, 3.137f}, {9.71f, 9.71f}}, {.6f, .1f, .2f, .7f}, 2.1f, 2.3f, -1.7f, true, {.7f, 1.3f}),
         kumihimo::PushClip{{{1.125f, 16.125f}, {29.75f, 14.75f}}},
         kumihimo::PushTransform{{-1, 0, .25f, 1, 28.137f, 18.137f}},
         blurred({{0, 0}, {11.71f, 7.71f}}, {.1f, .4f, .2f, .5f}, 100, 1.9f, -.7f), kumihimo::PopTransform{},
         kumihimo::PopClip{}, kumihimo::PushTransform{{0, 1, -1, .25f, 12.137f, 19.137f}},
         blurred({{0, 0}, {7.71f, 5.71f}}, {.6f, .1f, .2f, .4f}, 1.1f, .9f, .6f, true, {1, -1}),
         kumihimo::PopTransform{}, blurred({{26.137f, 24.137f}, {3.71f, 5.71f}}, {.7f, .6f, .2f, .5f}, 0, 1.3f, -2.5f),
         blurred({{26.137f, 18.137f}, {3.71f, 4.71f}}, {.7f, .6f, .2f, .5f}, 1, 1.3f, 2.5f, true),
         blurred({{0, 0}, {0, 32}}, {1, 0, 0, 1}, 0, 4, 0)}};
    const kumihimo::UiDrawList strokes{
        {kumihimo::DrawRect{{{0, 0}, {32, 32}}, {.15f, .2f, .3f, 1}},
         kumihimo::DrawStroke{{{2.137f, 2.137f}, {27.71f, 12.71f}}, {.1f, .4f, .8f, 1}, .63f, 4.3f},
         kumihimo::PushClip{{{1.125f, 16.125f}, {29.75f, 14.75f}}},
         kumihimo::PushTransform{{-1, 0, .25f, 1, 28.137f, 17.137f}},
         kumihimo::DrawStroke{{{0, 0}, {12.71f, 8.71f}}, {.1f, .4f, .8f, .75f}, 1.3f, 3.7f, 3.3f, 2.1f, -1.3f},
         kumihimo::PopTransform{}, kumihimo::PopClip{}, kumihimo::PushTransform{{0, 1, -1, .25f, 12.137f, 19.137f}},
         kumihimo::DrawStroke{{{0, 0}, {7.71f, 5.71f}}, {.1f, .4f, .8f, .5f}, .7f, 0, 2.7f, 1.3f, 1.1f},
         kumihimo::PopTransform{},
         kumihimo::DrawStroke{{{26.137f, 20.137f}, {3.71f, 5.71f}}, {.1f, .4f, .8f, 1}, 100, 100},
         kumihimo::DrawStroke{{{26.137f, 27.137f}, {3.71f, 2.71f}}, {.1f, .4f, .8f, 1}, .3f, 0},
         kumihimo::DrawStroke{{{0, 0}, {0, 32}}, {1, 0, 0, 1}, 1, 4, 3, 2},
         kumihimo::DrawStroke{{{0, 0}, {32, 32}}, {1, 0, 0, 1}, 0}}};
    // Outlines that follow their boxes to whole pixels: solid, dashed, square, a pill, mirrored and turned.
    const auto outlined_boxes = [] {
        using namespace kumihimo;
        UiDrawList list{{DrawRect{{{0, 0}, {32, 32}}, {.15f, .2f, .3f, 1}}}};
        const auto ring = [&](Rect box, float radius, float offset, float width, float dash = 0, float gap = 0) {
            const float grow = offset + width;
            DrawStroke stroke{
                {{box.origin.x - grow, box.origin.y - grow}, {box.size.width + 2 * grow, box.size.height + 2 * grow}},
                {.1f, .4f, .8f, .8f},
                width,
                radius > 0 ? std::min(radius, std::min(box.size.width, box.size.height) / 2) + grow : 0,
                dash,
                gap};
            stroke.around = StrokeAround{box, radius, offset};
            list.commands.push_back(DrawRect{box, {.8f, .85f, .95f, 1}, radius, {}, FillShape::rectangle, true});
            list.commands.push_back(stroke);
        };
        ring({{4.37f, 4.21f}, {9.71f, 5.43f}}, 2.3f, 1, 2);
        ring({{20.13f, 4.37f}, {8.47f, 5.71f}}, 100, .7f, 1.3f);
        list.commands.push_back(PushTransform{{-1, 0, 0, 1, 32, 0}});
        // On whole pixels a round dash length can end exactly on a sample, which each precision takes its own way.
        ring({{18.37f, 17.21f}, {9.3f, 3.43f}}, 0, 1.4f, .6f, 2.674f, 1.325f);
        list.commands.push_back(PopTransform{});
        list.commands.push_back(PushTransform{{.8f, .6f, -.6f, .8f, 23.137f, 16.137f}});
        ring({{0, 0}, {5.71f, 4.43f}}, 1.3f, 1, 1);
        list.commands.push_back(PopTransform{});
        return list;
    }();
    // Borders with gradients, hard and smooth, over fills that give way by their alpha: upright, mirrored and turned.
    const auto gradient_borders = [] {
        using namespace kumihimo;
        UiDrawList list{{DrawRect{{{0, 0}, {32, 32}}, {.15f, .2f, .3f, 1}}}};
        const auto card = [&](Rect rect, float radius, Edges widths, Gradient gradient, bool smooth, bool shaded) {
            const BorderOver over{widths, 1, gradient};
            DrawRect fill{rect, {.8f, .85f, .95f, 1}, radius, {}, FillShape::rectangle, smooth};
            if (smooth) fill.border = over;
            list.commands.push_back(std::move(fill));
            if (shaded) {
                DrawShadow shadow{rect, {.05f, .1f, .2f, .5f}, radius, 2, true};
                shadow.antialias = true;
                shadow.border = over;
                list.commands.push_back(shadow);
            }
            list.commands.push_back(DrawBorder{rect, widths, {}, radius, smooth, std::move(gradient)});
        };
        const Color red{1, .2f, .1f, 1}, blue{.1f, .2f, 1, .3f}, green{.1f, .8f, .4f, .7f};
        card({{2.37f, 2.21f}, {12.71f, 9.43f}}, 4, {2, 2, 2, 2}, LinearGradient{{0, 0}, {1, 1}, red, blue}, true,
             false);
        card({{17.13f, 2.37f}, {11.47f, 11.47f}}, 100, {3, 3, 3, 3},
             ConicGradient{.start_angle = 37, .stops = {{0, red}, {.4f, blue}, {.7f, green}, {1, red}}}, true, false);
        card({{2.37f, 14.21f}, {8.3f, 6.43f}}, 0, {1, 2, 3, 1},
             RadialGradient{.center = {.3f, .4f}, .start_color = green, .end_color = red}, false, false);
        list.commands.push_back(PushTransform{{-1, 0, 0, 1, 32, 0}});
        card({{2.37f, 16.21f}, {12.3f, 6.43f}}, 2.3f, {1, 4, 1, 2},
             LinearGradient{{0, .5f}, {1, .2f}, {}, {}, {{.1f, blue}, {.5f, red}, {.9f, green}}}, true, true);
        list.commands.push_back(PopTransform{});
        list.commands.push_back(PushTransform{{.8f, .6f, -.6f, .8f, 14.137f, 21.137f}});
        card({{0, 0}, {8.71f, 5.43f}}, 1.3f, {1, 1, 1, 1},
             RadialGradient{.radius = {.7f, .6f}, .start_color = red, .end_color = blue}, true, false);
        list.commands.push_back(PopTransform{});
        return list;
    }();
    // Strokes with gradients over their outer rectangle: solid, dashed, around a box, upright, mirrored and turned.
    const auto gradient_strokes = [] {
        using namespace kumihimo;
        const Color red{1, .2f, .1f, 1}, blue{.1f, .2f, 1, .3f}, green{.1f, .8f, .4f, .7f};
        DrawStroke rounded{{{2.37f, 2.21f}, {12.71f, 9.43f}}, {}, 2, 4};
        rounded.gradient = LinearGradient{{0, 0}, {1, 1}, red, blue};
        DrawStroke ring{{{17.13f, 2.37f}, {11.47f, 11.47f}}, {}, 1.7f, 100};
        ring.around = StrokeAround{{{19.83f, 5.07f}, {6.07f, 6.07f}}, 100, 1};
        ring.gradient =
            ConicGradient{.start_angle = 37, .stops = {{0, red}, {.4f, red}, {.4f, blue}, {.7f, green}, {1, red}}};
        DrawStroke mirrored{{{2.37f, 16.21f}, {12.3f, 8.43f}}, {}, 1.3f, 2.3f, 3.3f, 2.1f, -1.3f};
        mirrored.gradient = LinearGradient{{0, .5f}, {1, .2f}, {}, {}, {{.1f, blue}, {.5f, red}, {.9f, green}}};
        DrawStroke turned{{{0, 0}, {8.71f, 6.43f}}, {}, 1.1f, 1.3f};
        turned.gradient = RadialGradient{.radius = {.7f, .6f}, .start_color = red, .end_color = blue};
        return UiDrawList{{DrawRect{{{0, 0}, {32, 32}}, {.15f, .2f, .3f, 1}}, rounded, ring,
                           PushTransform{{-1, 0, 0, 1, 32, 0}}, mirrored, PopTransform{},
                           PushTransform{{.8f, .6f, -.6f, .8f, 7.137f, 16.137f}}, turned, PopTransform{}}};
    }();
    // Nested borders and what meets them from inside: hard and smooth fills, a clip, a masked layer and a mirrored box.
    const auto bordered_content = [] {
        using namespace kumihimo;
        UiDrawList list{{DrawRect{{{0, 0}, {32, 32}}, {.15f, .2f, .3f, 1}}}};
        auto& out = list.commands;
        const auto inset = [](const Rect& r, float by) {
            return Rect{{r.origin.x + by, r.origin.y + by}, {r.size.width - 2 * by, r.size.height - 2 * by}};
        };
        const auto framed = [&](Rect box, std::vector<DrawCommand> content) {
            const Edges widths{1, 1, 1, 1};
            const auto inner = inset(box, 1);
            out.insert(out.end(),
                       {DrawBorder{box, widths, {.8f, .85f, .95f, 1}}, PushBorderBox{box, widths},
                        DrawBorder{inner, widths, {.2f, .6f, .4f, 1}, 2.3f, true}, PushBorderBox{inner, widths}});
            out.insert(out.end(), content.begin(), content.end());
            out.insert(out.end(), {PopBorderBox{}, PopBorderBox{}});
        };
        const Color blue{.1f, .4f, .8f, .8f};
        const DrawRect over{{{0, 0}, {32, 32}}, blue};
        Rect box{{2.37f, 2.21f}, {11.71f, 10.43f}};
        framed(box, {DrawRect{inset(box, 2), blue}});
        box.origin = {17.13f, 2.37f};
        framed(box, {DrawRect{inset(box, 2), blue, 1.3f, {}, FillShape::rectangle, true}});
        box.origin = {2.21f, 17.13f};
        framed(box, {PushLayer{1, std::nullopt, LayerClip{inset(box, 2), 1.3f}}, over, PopLayer{}});
        out.push_back(PushTransform{{-1, 0, 0, 1, 32, 0}});
        framed(box, {PushClip{inset(box, 2)}, over, PopClip{}});
        out.push_back(PopTransform{});
        return list;
    }();
    // Images that meet a border, upright and mirrored, and one that does not ask to.
    const auto bordered_image = [] {
        using namespace kumihimo;
        UiDrawList list{{DrawRect{{{0, 0}, {32, 32}}, {.15f, .2f, .3f, 1}}}};
        auto& out = list.commands;
        const auto framed = [&](Point at, bool joins) {
            const Rect box{at, {11.71f, 10.43f}};
            const Edges widths{1, 1, 1, 1};
            out.insert(out.end(), {DrawBorder{box, widths, {.8f, .85f, .95f, 1}}, PushBorderBox{box, widths},
                                   DrawImage{{{at.x + 1, at.y + 1}, {box.size.width - 2, box.size.height - 2}},
                                             {1},
                                             {{.125f, 0}, {.75f, 1}},
                                             {.8f, 1, 1, .5f},
                                             joins},
                                   PopBorderBox{}});
        };
        framed({2.37f, 2.21f}, true);
        framed({17.13f, 2.37f}, false);
        out.push_back(PushTransform{{-1, 0, 0, 1, 32, 0}});
        framed({2.21f, 17.13f}, true);
        out.push_back(PopTransform{});
        return list;
    }();
    const kumihimo::UiDrawList stroke_grid{
        {kumihimo::DrawRect{{{0, 0}, {32, 32}}, {.15f, .2f, .3f, 1}},
         kumihimo::DrawStroke{{{3.25f, 3.25f}, {25.5f, 9.5f}}, {.1f, .4f, .8f, 1}, .5f},
         kumihimo::DrawStroke{{{3.25f, 18.25f}, {25.5f, 9.5f}}, {.1f, .4f, .8f, 1}, .25f, 0, 3, 2, -2}}};
    const kumihimo::UiDrawList analytic_fills{
        {kumihimo::DrawRect{{{0, 0}, {32, 32}}, {.15f, .2f, .3f, 1}},
         kumihimo::DrawRect{
             {{2.137f, 2.137f}, {12.71f, 8.71f}}, {.1f, .4f, .8f, .75f}, 100, {}, kumihimo::FillShape::ellipse, true},
         kumihimo::DrawRect{{{17.137f, 2.137f}, {11.71f, 10.71f}},
                            {},
                            3.7f,
                            kumihimo::LinearGradient{{0, 0}, {1, 1}, {.1f, .4f, .8f, 0}, {.2f, .6f, .4f, .75f}},
                            kumihimo::FillShape::rectangle,
                            true},
         kumihimo::PushClip{{{1.125f, 16.125f}, {29.75f, 14.75f}}},
         kumihimo::PushTransform{{-1, 0, .25f, 1, 28.137f, 17.137f}},
         kumihimo::DrawRect{
             {{0, 0}, {12.71f, 8.71f}},
             {},
             0,
             kumihimo::RadialGradient{.start_color = {.1f, .4f, .8f, .5f}, .end_color = {.2f, .6f, .4f, .75f}},
             kumihimo::FillShape::ellipse,
             true},
         kumihimo::PopTransform{}, kumihimo::PopClip{}, kumihimo::PushTransform{{0, 1, -1, .25f, 12.137f, 19.137f}},
         kumihimo::DrawRect{
             {{0, 0}, {7.71f, 5.71f}}, {.1f, .4f, .8f, .5f}, 100, {}, kumihimo::FillShape::rectangle, true},
         kumihimo::PopTransform{},
         kumihimo::DrawRect{
             {{26.137f, 27.137f}, {3.71f, 2.71f}}, {.1f, .4f, .8f, 1}, 0, {}, kumihimo::FillShape::ellipse, false},
         kumihimo::DrawRect{{{0, 0}, {0, 32}}, {1, 0, 0, 1}, 0, {}, kumihimo::FillShape::ellipse, true}}};
    const kumihimo::UiDrawList fill_grid{
        {kumihimo::DrawRect{{{0, 0}, {32, 32}}, {.15f, .2f, .3f, 1}},
         kumihimo::DrawRect{{{3.5f, 3.5f}, {12, 4}}, {.1f, .4f, .8f, 1}, 0, {}, kumihimo::FillShape::rectangle, true},
         kumihimo::DrawRect{
             {{3.25f, 10.25f}, {.25f, 12}}, {.1f, .4f, .8f, 1}, 0, {}, kumihimo::FillShape::rectangle, true},
         kumihimo::DrawRect{{{8, 12}, {4, 4}}, {.1f, .4f, .8f, 1}, 0, {}, kumihimo::FillShape::ellipse, true},
         kumihimo::DrawRect{{{16, 12}, {8, 4}}, {.1f, .4f, .8f, .5f}, 0, {}, kumihimo::FillShape::ellipse, true}}};
    auto analytic_multi = analytic_fills;
    std::get<kumihimo::LinearGradient>(*std::get<kumihimo::DrawRect>(analytic_multi.commands[2]).gradient).stops = {
        {0, {.1f, .4f, .8f, 0}}, {.4f, {.2f, .6f, .4f, .5f}}, {.4f, {.4f, .2f, .6f, .75f}}, {1, {.2f, .6f, .4f, .75f}}};
    std::get<kumihimo::RadialGradient>(*std::get<kumihimo::DrawRect>(analytic_multi.commands[5]).gradient).stops = {
        {0, {.1f, .4f, .8f, .5f}}, {.35f, {.2f, .6f, .4f, .75f}}, {1, {.4f, .2f, .6f, .5f}}};
    auto multi_gradients = gradients;
    std::get<kumihimo::LinearGradient>(*std::get<kumihimo::DrawRect>(multi_gradients.commands[1]).gradient).stops = {
        {.1f, {1, 0, 0, 0}},
        {.35f, {0, 1, 0, .5f}},
        {.6f, {0, 0, 1, .75f}},
        {.6f, {1, 0, 1, .75f}},
        {.9f, {.8f, .85f, .9f, 1}}};
    auto& many =
        std::get<kumihimo::LinearGradient>(*std::get<kumihimo::DrawRect>(multi_gradients.commands[5]).gradient).stops;
    for (unsigned i = 0; i <= 64; ++i) many.push_back({float(i) / 64, {float(i) / 64, float(64 - i) / 64, .5f, .5f}});
    const kumihimo::UiDrawList hard_gradients{
        {kumihimo::DrawRect{{{0, 0}, {32, 32}}, {.15f, .2f, .3f, 1}},
         kumihimo::DrawRect{{{0, 0}, {32, 16}},
                            {},
                            0,
                            kumihimo::LinearGradient{.start = {0, 0},
                                                     .end = {1, 0},
                                                     .stops = {{0, {1, 0, 0, 1}},
                                                               {0, {0, 1, 0, .5f}},
                                                               {.515625f, {0, 1, 0, .5f}},
                                                               {.515625f, {0, 0, 1, .75f}},
                                                               {1, {0, 0, 1, .75f}},
                                                               {1, {1, 1, 1, 1}}}}},
         kumihimo::DrawRect{
             {{0, 16}, {32, 16}},
             {},
             0,
             kumihimo::LinearGradient{
                 .start = {0, 0}, .end = {1, 0}, .stops = {{.515625f, {1, 0, 0, .5f}}, {.515625f, {0, 0, 1, .75f}}}}}}};
    auto radial_gradients = gradients;
    std::get<kumihimo::DrawRect>(radial_gradients.commands[1]).gradient =
        kumihimo::RadialGradient{{.25f, .3f}, {.65f, .8f}, {1, 0, 0, 0}, {0, 0, 1, .75f}};
    std::get<kumihimo::DrawRect>(radial_gradients.commands[5]).gradient =
        kumihimo::RadialGradient{{.7f, .4f}, {1.2f, .6f}, {.1f, .8f, .2f, .8f}, {.8f, .2f, .1f, .25f}};
    std::get<kumihimo::DrawRect>(radial_gradients.commands[8]).gradient = kumihimo::RadialGradient{};
    const kumihimo::UiDrawList radial_transform{
        {kumihimo::DrawRect{{{0, 0}, {32, 32}}, {.15f, .2f, .3f, 1}},
         kumihimo::PushTransform{{0, 1, -1, .25f, 29.125f, 2.125f}},
         kumihimo::DrawRect{{{0, 0}, {20, 12}},
                            {},
                            2,
                            kumihimo::RadialGradient{{.3f, .4f}, {.7f, .5f}, {.6f, .7f, 0, .5f}, {0, .7f, .6f, .75f}}},
         kumihimo::PopTransform{}}};
    auto radial_multi = radial_gradients;
    std::get<kumihimo::RadialGradient>(*std::get<kumihimo::DrawRect>(radial_multi.commands[1]).gradient).stops =
        std::get<kumihimo::LinearGradient>(*std::get<kumihimo::DrawRect>(multi_gradients.commands[1]).gradient).stops;
    std::get<kumihimo::RadialGradient>(*std::get<kumihimo::DrawRect>(radial_multi.commands[5]).gradient).stops = many;
    const kumihimo::UiDrawList radial_hard{
        {kumihimo::DrawRect{{{0, 0}, {32, 32}}, {.15f, .2f, .3f, 1}},
         kumihimo::DrawRect{{{0, 0}, {32, 32}},
                            {},
                            0,
                            kumihimo::RadialGradient{.center = {.015625f, .015625f},
                                                     .radius = {.5f, .25f},
                                                     .stops = {{0, {1, 0, 0, 1}},
                                                               {0, {0, 1, 0, .5f}},
                                                               {.5f, {0, 1, 0, .5f}},
                                                               {.5f, {0, 0, 1, .75f}},
                                                               {1, {0, 0, 1, .75f}},
                                                               {1, {1, 1, 1, 1}}}}},
         kumihimo::DrawRect{{{16.125f, 16.125f}, {13.75f, 13.75f}},
                            {},
                            0,
                            kumihimo::RadialGradient{.stops = {{.5f, {1, 0, 0, .5f}}, {.5f, {0, 0, 1, .75f}}}}}}};
    // Conic centers, angles and hard stops sit away from pixel centers at every scale, so the seam
    // and hard transitions compare without single-precision ties. The lower fill's clip starts below the
    // upper fill and border: three stacked translucent draws can round to two 8-bit steps on the GPU.
    auto conic_gradients = gradients;
    conic_gradients.commands[4] = kumihimo::PushClip{{{3.125f, 18.125f}, {24.75f, 11.75f}}};
    std::get<kumihimo::DrawRect>(conic_gradients.commands[1]).gradient =
        kumihimo::ConicGradient{{.37f, .43f}, 37, {1, 0, 0, 0}, {0, 0, 1, .75f}};
    std::get<kumihimo::DrawRect>(conic_gradients.commands[5]).gradient =
        kumihimo::ConicGradient{{.62f, .35f}, -100, {.1f, .8f, .2f, .8f}, {.8f, .2f, .1f, .25f}};
    std::get<kumihimo::DrawRect>(conic_gradients.commands[8]).gradient = kumihimo::ConicGradient{};
    const kumihimo::UiDrawList conic_transform{
        {kumihimo::DrawRect{{{0, 0}, {32, 32}}, {.15f, .2f, .3f, 1}},
         kumihimo::PushTransform{{0, 1, -1, .25f, 29.125f, 2.125f}},
         kumihimo::DrawRect{{{0, 0}, {20, 12}},
                            {},
                            2,
                            kumihimo::ConicGradient{{.41f, .37f}, 211, {.6f, .7f, 0, .5f}, {0, .7f, .6f, .75f}}},
         kumihimo::PopTransform{}}};
    auto conic_multi = conic_gradients;
    std::get<kumihimo::ConicGradient>(*std::get<kumihimo::DrawRect>(conic_multi.commands[1]).gradient).stops =
        std::get<kumihimo::LinearGradient>(*std::get<kumihimo::DrawRect>(multi_gradients.commands[1]).gradient).stops;
    std::get<kumihimo::ConicGradient>(*std::get<kumihimo::DrawRect>(conic_multi.commands[5]).gradient).stops = many;
    const kumihimo::UiDrawList conic_hard{
        {kumihimo::DrawRect{{{0, 0}, {32, 32}}, {.15f, .2f, .3f, 1}},
         kumihimo::DrawRect{{{0, 0}, {32, 32}},
                            {},
                            0,
                            kumihimo::ConicGradient{.center = {.371f, .293f},
                                                    .start_angle = 23,
                                                    .stops = {{0, {1, 0, 0, 1}},
                                                              {0, {0, 1, 0, .5f}},
                                                              {.5f, {0, 1, 0, .5f}},
                                                              {.5f, {0, 0, 1, .75f}},
                                                              {1, {0, 0, 1, .75f}},
                                                              {1, {1, 1, 1, 1}}}}},
         kumihimo::DrawRect{{{16.125f, 16.125f}, {13.75f, 13.75f}},
                            {},
                            0,
                            kumihimo::ConicGradient{.center = {.47f, .53f},
                                                    .start_angle = 71,
                                                    .stops = {{.3f, {1, 0, 0, .5f}}, {.3f, {0, 0, 1, .75f}}}}}}};
    // Turned arcs over a fill that gives way to them, a sector thinner than a pixel and the seam of two colors.
    const kumihimo::ConicGradient gauge{
        .start_angle = 23,
        .stops = {{0, {1, .8f, 0, 1}}, {.7f, {1, .2f, 0, .8f}}, {.7f, {0, 1, 0, 0}}, {1, {0, 1, 0, 0}}}};
    kumihimo::DrawRect gauge_fill{
        {{2, 2}, {15, 15}}, {.1f, .1f, .4f, 1}, 100, {}, kumihimo::FillShape::rectangle, true};
    gauge_fill.border = kumihimo::BorderOver{{3, 3, 3, 3}, 1, gauge};
    const kumihimo::UiDrawList conic_edges{
        {kumihimo::DrawRect{{{0, 0}, {32, 32}}, {.15f, .2f, .3f, 1}},
         kumihimo::PushTransform{{.92f, .39f, -.39f, .92f, 4.3f, -2.1f}}, gauge_fill,
         kumihimo::DrawBorder{gauge_fill.rect, {3, 3, 3, 3}, {}, 100, true, gauge}, kumihimo::PopTransform{},
         kumihimo::DrawRect{{{17.31f, 1.13f}, {13, 13}},
                            {},
                            0,
                            kumihimo::ConicGradient{.center = {.23f, .81f},
                                                    .stops = {{0, {1, 1, 1, 1}},
                                                              {.13f, {1, 1, 1, 1}},
                                                              {.13f, {1, 0, 0, 1}},
                                                              {.132f, {1, 0, 0, 1}},
                                                              {.132f, {0, 0, 1, .5f}},
                                                              {1, {0, 0, 1, .5f}}}}},
         kumihimo::PushTransform{{1, .2f, -.3f, .9f, 12, 13}},
         kumihimo::DrawRect{
             {{4, 1}, {14, 12}}, {}, 0, kumihimo::ConicGradient{{.31f, .43f}, 77, {1, .5f, 0, 1}, {0, .5f, 1, .25f}}},
         kumihimo::PopTransform{}}};
    const auto compare = [](const std::vector<std::uint8_t>& actual, const std::vector<std::uint8_t>& expected,
                            VkExtent2D extent, const char* name, float scale) {
        double error = 0;
        std::size_t worst = 0;
        const auto decode = [](std::uint8_t byte) {
            const double c = byte / 255.0;
            return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
        };
        for (std::size_t i = 0; i < actual.size(); ++i) {
            const auto a = i % 4 == 3 ? actual[i] / 255.0 : decode(actual[i]);
            const auto b = i % 4 == 3 ? expected[i] / 255.0 : decode(expected[i]);
            if (std::abs(a - b) > error) {
                error = std::abs(a - b);
                worst = i;
            }
        }
        std::cout << "CPU comparison path=" << name << " scale=" << scale << " max linear error=" << error << " at ("
                  << (worst / 4) % extent.width << ',' << (worst / 4) / extent.width << ") channel=" << worst % 4
                  << " gpu=" << int(actual[worst]) << " cpu=" << int(expected[worst]) << '\n';
        // Within 2/255 in linear light, or within 2 of the 8-bit codes: every blend rounds to them on each renderer in its
        // own way, and one code of a bright channel is wider than 2/255 in linear light.
        for (std::size_t i = 0; i < actual.size() && error > 2.0 / 255; ++i)
            check(std::abs(int(actual[i]) - int(expected[i])) <= 2 ||
                      (i % 4 == 3 ? std::abs(actual[i] - expected[i]) / 255.0
                                  : std::abs(decode(actual[i]) - decode(expected[i]))) <= 2.0 / 255,
                  "GPU differs from CPU scalar reference (linear tolerance 2/255 or two 8-bit codes)");
    };
    for (bool batched : {false, true}) {
        kumihimo::VulkanContext context{host.physical, host.device, host.pass, VK_FORMAT_R8G8B8A8_SRGB,
                                        vertex,        fragment,    image,     32};
        if (batched) context.batch_vertex_spirv = batch;
        kumihimo::VulkanRenderer gpu(context);
        check(gpu.bind_image({1}, host.texture.view, sampler).empty(), "GPU comparison image binding failed");
        check(gpu.bind_image({2}, host.premultiplied.view, sampler, kumihimo::ImageAlpha::premultiplied).empty(),
              "GPU premultiplied comparison image binding failed");
        check(has(gpu.bind_image({3}, host.premultiplied.view, sampler, static_cast<kumihimo::ImageAlpha>(9)),
                  "unknown_value", "/image/alpha"),
              "Unknown image alpha accepted");
        std::uint64_t frame = 1;
        for (float scale : {1.0f, 1.25f, 1.5f, 2.0f}) {
            const auto extent = *kumihimo::capture_extent({32, 32}, scale).value;
            const auto expected = cpu.capture({0, {32, 32}, scale, extent, &source});
            check(bool(expected), "CPU comparison capture rejected");
            check(expected.value == cpu.capture({0, {32, 32}, scale, extent, &source}).value,
                  "Scalar capture is not deterministic");
            const auto atlas = kumihimo::prepare_glyph_atlas(source, cache, scale, {10});
            check(bool(atlas), "Comparison atlas failed");
            host.upload_atlas(*atlas.value);
            for (std::size_t i = 0; i < atlas.value->pages.size(); ++i)
                check(gpu.bind_image(atlas.value->pages[i].image, host.atlas_images[i].view, sampler).empty(),
                      "Comparison atlas binding failed");
            host.resize({extent.width, extent.height});
            host.begin(gpu);
            check(gpu.submit({frame, {32, 32}, scale}, atlas.value->draw_list).empty(),
                  "GPU comparison submission rejected");
            const auto index = std::to_string(extent.width);
            const auto actual =
                host.finish(("cpu-compare-" + std::string(batched ? "batch-" : "reference-") + index + ".ppm").c_str());
            compare(actual, expected.value->pixels, {extent.width, extent.height}, batched ? "batch" : "reference",
                    scale);
            gpu.retire(frame++);
            const std::array<std::pair<const char*, const kumihimo::UiDrawList*>, 27> gradient_scenes{
                {{"gradient", &gradients},
                 {"multi-gradient", &multi_gradients},
                 {"hard-gradient", &hard_gradients},
                 {"radial", &radial_gradients},
                 {"radial-multi", &radial_multi},
                 {"radial-hard", &radial_hard},
                 {"radial-transform", &radial_transform},
                 {"conic", &conic_gradients},
                 {"conic-multi", &conic_multi},
                 {"conic-hard", &conic_hard},
                 {"conic-transform", &conic_transform},
                 {"conic-edges", &conic_edges},
                 {"shadow", &shadows},
                 {"inset-shadow", &inset_shadows},
                 {"blurred-shadow", &blurred_shadows},
                 {"border", &borders},
                 {"bordered-shadow", &bordered_shadows},
                 {"gradient-border", &gradient_borders},
                 {"stroke", &strokes},
                 {"gradient-stroke", &gradient_strokes},
                 {"stroke-grid", &stroke_grid},
                 {"outline", &outlined_boxes},
                 {"bordered-content", &bordered_content},
                 {"bordered-image", &bordered_image},
                 {"analytic-fill", &analytic_fills},
                 {"fill-grid", &fill_grid},
                 {"analytic-multi", &analytic_multi}}};
            for (const auto& [name, scene] : gradient_scenes) {
                const auto gradient_pixels = cpu.capture({0, {32, 32}, scale, extent, scene});
                check(bool(gradient_pixels), "CPU gradient comparison capture rejected");
                std::vector<std::uint8_t> previous;
                const bool retained =
                    batched || (scene != &gradients && scene != &radial_gradients && scene != &radial_transform &&
                                scene != &conic_gradients && scene != &conic_transform && scene != &shadows &&
                                scene != &inset_shadows && scene != &blurred_shadows && scene != &strokes &&
                                scene != &stroke_grid && scene != &outlined_boxes && scene != &bordered_image &&
                                scene != &analytic_fills && scene != &fill_grid);
                for (int repeat = 0; repeat < 2; ++repeat) {
                    host.begin(gpu);
                    const auto pending = gpu.pending_uploads();
                    kumihimo::DrawRect invalid{
                        {{0, 0}, {8, 8}}, {}, 0, kumihimo::LinearGradient{{0, 0}, {0, 0}, {}, {}}};
                    check(has(gpu.submit({frame, {32, 32}, scale}, {{invalid}}), "degenerate_gradient",
                              "/commands/0/gradient/end"),
                          "Vulkan must reject an invalid gradient before recording a frame");
                    auto& invalid_linear = std::get<kumihimo::LinearGradient>(*invalid.gradient);
                    invalid_linear.end.x = std::numeric_limits<float>::denorm_min();
                    check(has(gpu.submit({frame, {32, 32}, scale}, {{invalid}}), "geometry_overflow",
                              "/commands/0/gradient"),
                          "Unrepresentable shader projection must reject explicitly");
                    invalid_linear.end = {1, 0};
                    invalid_linear.stops = {{.8f, {}}, {.2f, {}}};
                    check(has(gpu.submit({frame, {32, 32}, scale}, {{invalid}}), "invalid_gradient_stops",
                              "/commands/0/gradient/stops/1/offset") &&
                              gpu.pending_uploads() == pending,
                          "Invalid stop data must reject before allocation or recording");
                    invalid_linear.stops = {{std::numeric_limits<float>::denorm_min(), {}}, {1, {}}};
                    check(has(gpu.submit({frame, {32, 32}, scale}, {{invalid}}), "gradient_stop_precision",
                              "/commands/0/gradient/stops/0/offset") &&
                              gpu.pending_uploads() == pending,
                          "Subnormal stop positions must reject explicitly rather than silently flush to zero");
                    invalid.gradient = kumihimo::RadialGradient{.radius = {0, .5f}};
                    check(has(gpu.submit({frame, {32, 32}, scale}, {{invalid}}), "out_of_range",
                              "/commands/0/gradient/radius/width"),
                          "Vulkan must reject degenerate radial geometry before recording");
                    for (float radius : {std::numeric_limits<float>::denorm_min(), std::numeric_limits<float>::max()}) {
                        std::get<kumihimo::RadialGradient>(*invalid.gradient).radius.width = radius;
                        check(
                            has(gpu.submit({frame, {32, 32}, scale}, {{invalid}}), "geometry_overflow",
                                "/commands/0/gradient") &&
                                gpu.pending_uploads() == pending,
                            "Unrepresentable radial reciprocal radii must reject without consuming a frame or upload");
                    }
                    kumihimo::DrawShadow invalid_shadow{{{0, 0}, {8, 8}}, {}, 0, -1};
                    check(has(gpu.submit({frame, {32, 32}, scale}, {{invalid_shadow}}), "out_of_range",
                              "/commands/0/softness") &&
                              gpu.pending_uploads() == pending,
                          "Invalid shadow must reject before recording or changing uploads");
                    invalid_shadow.softness = std::numeric_limits<float>::denorm_min();
                    check(has(gpu.submit({frame, {32, 32}, scale}, {{invalid_shadow}}), "geometry_overflow",
                              "/commands/0/softness") &&
                              gpu.pending_uploads() == pending,
                          "Unrepresentable shadow softness must reject without consuming the frame");
                    invalid_shadow.inset = true;
                    check(has(gpu.submit({frame, {32, 32}, scale}, {{invalid_shadow}}), "geometry_overflow",
                              "/commands/0/softness") &&
                              gpu.pending_uploads() == pending,
                          "Unrepresentable inset softness must preserve frame and upload state");
                    invalid_shadow.softness = 2;
                    invalid_shadow.offset = {std::numeric_limits<float>::max(), std::numeric_limits<float>::max()};
                    check(has(gpu.submit({frame, {32, 32}, scale}, {{invalid_shadow}}), "geometry_overflow",
                              "/commands/0/softness") &&
                              gpu.pending_uploads() == pending,
                          "Unrepresentable inset distances must reject before GPU recording");
                    auto invalid_blur = blurred({{0, 0}, {8, 8}}, {}, 0, std::numeric_limits<float>::denorm_min(), 0);
                    check(has(gpu.submit({frame, {32, 32}, scale}, {{invalid_blur}}), "geometry_overflow",
                              "/commands/0/blur") &&
                              gpu.pending_uploads() == pending,
                          "A Gaussian deviation without a normal reciprocal must reject before GPU recording");
                    invalid_blur.blur = 2;
                    invalid_blur.softness = 2;
                    check(has(gpu.submit({frame, {32, 32}, scale}, {{invalid_blur}}), "unsupported_combination",
                              "/commands/0/blur") &&
                              gpu.pending_uploads() == pending,
                          "Softness and blur together must reject before GPU recording");
                    kumihimo::DrawStroke invalid_stroke{{{0, 0}, {8, 8}}, {}, 1, 4, 0, 2};
                    check(has(gpu.submit({frame, {32, 32}, scale}, {{invalid_stroke}}), "invalid_dash",
                              "/commands/0/dash_length") &&
                              gpu.pending_uploads() == pending,
                          "Invalid stroke patterns must reject without consuming a frame or changing uploads");
                    invalid_stroke.dash_length = std::numeric_limits<float>::denorm_min();
                    check(has(gpu.submit({frame, {32, 32}, scale}, {{invalid_stroke}}), "geometry_overflow",
                              "/commands/0") &&
                              gpu.pending_uploads() == pending,
                          "Subnormal dash arithmetic must reject explicitly before GPU recording");
                    invalid_stroke.dash_length = 3;
                    const kumihimo::UiDrawList singular_stroke{
                        {kumihimo::PushTransform{{1e-20f, 0, 0, 1e-20f}}, invalid_stroke, kumihimo::PopTransform{}}};
                    check(has(gpu.submit({frame, {32, 32}, scale}, singular_stroke), "geometry_overflow",
                              "/commands/1") &&
                              gpu.pending_uploads() == pending,
                          "Unrepresentable shader inverse transforms must reject stroke coverage without fallback");
                    kumihimo::DrawRect invalid_fill{{{0, 0}, {8, 8}}, {}, 0, {}, kumihimo::FillShape::ellipse, true};
                    invalid_fill.shape = static_cast<kumihimo::FillShape>(255);
                    check(has(gpu.submit({frame, {32, 32}, scale}, {{invalid_fill}}), "unknown_value",
                              "/commands/0/shape") &&
                              gpu.pending_uploads() == pending,
                          "Unsupported fill shapes must not consume a frame or change uploads");
                    invalid_fill.shape = kumihimo::FillShape::ellipse;
                    invalid_fill.rect.size.width = std::numeric_limits<float>::denorm_min();
                    check(has(gpu.submit({frame, {32, 32}, scale}, {{invalid_fill}}), "geometry_overflow",
                              "/commands/0/shape") &&
                              gpu.pending_uploads() == pending,
                          "Subnormal ellipse dimensions must reject without a rectangle fallback");
                    invalid_fill.rect.size.width = 8;
                    const kumihimo::UiDrawList singular_fill{
                        {kumihimo::PushTransform{{1e-20f, 0, 0, 1e-20f}}, invalid_fill, kumihimo::PopTransform{}}};
                    check(
                        has(gpu.submit({frame, {32, 32}, scale}, singular_fill), "geometry_overflow", "/commands/1") &&
                            gpu.pending_uploads() == pending,
                        "Smooth fill inverse-transform precision must reject atomically");
                    invalid_fill.rect.size.width = std::numeric_limits<float>::min();
                    const kumihimo::UiDrawList overflow_fill{
                        {kumihimo::PushTransform{{1e-10f, 0, 0, 1e-10f}}, invalid_fill, kumihimo::PopTransform{}}};
                    check(
                        has(gpu.submit({frame, {32, 32}, scale}, overflow_fill), "geometry_overflow", "/commands/1") &&
                            gpu.pending_uploads() == pending,
                        "Unrepresentable normalized fill fringes must reject instead of producing shader NaNs");
                    check(gpu.submit({frame, {32, 32}, scale}, *scene).empty(), "GPU visual submission rejected");
                    check(gpu.pending_uploads() == (retained ? std::size_t(repeat + 1) : 0),
                          "Both paths must retain independent per-frame stop uploads until retirement");
                    const auto pixels = host.finish(("cpu-compare-" + std::string(name) + "-" +
                                                     std::string(batched ? "batch-" : "reference-") + index + "-" +
                                                     std::to_string(repeat) + ".ppm")
                                                        .c_str());
                    compare(pixels, gradient_pixels.value->pixels, {extent.width, extent.height}, name, scale);
                    if (repeat) {
                        check(pixels == previous, "Repeated GPU gradient rendering must be deterministic");
                        gpu.retire(frame - 1);
                        check(gpu.pending_uploads() == (retained ? 1u : 0u),
                              "Partial retirement must keep the later frame's stop buffer");
                        gpu.retire(frame);
                        check(gpu.pending_uploads() == 0, "Completed gradient uploads must be released");
                    }
                    previous = pixels;
                    ++frame;
                }
            }
            for (const auto& page : atlas.value->pages)
                check(gpu.unbind_image(page.image).empty(), "Comparison atlas retirement failed");
            host.clear_atlas();
            const auto straight_over = cpu.capture({0, {32, 32}, scale, extent, &premultiplied});
            check(bool(straight_over), "CPU premultiplied comparison capture rejected");
            host.resize({extent.width, extent.height});
            host.begin(gpu);
            check(gpu.submit({frame, {32, 32}, scale}, premultiplied).empty(),
                  "GPU premultiplied comparison submission rejected");
            const auto blended = host.finish(
                ("cpu-compare-premultiplied-" + std::string(batched ? "batch-" : "reference-") + index + ".ppm")
                    .c_str());
            compare(blended, straight_over.value->pixels, {extent.width, extent.height},
                    batched ? "premultiplied-batch" : "premultiplied-reference", scale);
            gpu.retire(frame++);
        }
        check(gpu.unbind_image({1}).empty() && gpu.unbind_image({2}).empty(), "Comparison texture retirement failed");
    }
}
double srgb_encode(double linear) {
    return linear <= 0.0031308 ? linear * 12.92 : 1.055 * std::pow(linear, 1 / 2.4) - 0.055;
}
// Procedural fills: a constant fill must reproduce solid DrawRect pixels for every shape/coverage
// mode; a probe fill reports the ABI's local position, size, time and typed parameters.
void procedural_fixtures(Host& host) {
    const auto vertex = shader("primitive.vertex.spv"), fragment = shader("primitive.fragment.spv"),
               image = shader("primitive.image.spv"), batch = shader("primitive.batch.spv");
    const auto solid = shader("procedural.solid.spv"), probe = shader("procedural.probe.spv");
    using Kind = kumihimo::ProceduralValueKind;
    using kumihimo::ShaderProfile;
    const auto solid_kinds = parameters("procedural.solid.parameters.json"),
               probe_kinds = parameters("procedural.probe.parameters.json");
    const kumihimo::ShaderParameterEditorMetadata alpha_editor{
        .label = "Probe opacity", .default_value = .5f, .range = kumihimo::ShaderParameterRange{.25f, .5f}};
    check(solid_kinds == kumihimo::ShaderParameters{ShaderProfile::fill_v1, {{"color", Kind::color}}} &&
              probe_kinds ==
                  kumihimo::ShaderParameters{ShaderProfile::fill_v1,
                                             {{"offset", Kind::point}, {"alpha", Kind::number, alpha_editor}}},
          "Fill manifests preserve reflected order and join editor metadata by name");
    const auto max_difference = [](const std::vector<std::uint8_t>& a, const std::vector<std::uint8_t>& b) {
        check(a.size() == b.size(), "Procedural comparison sizes differ");
        int result = 0;
        for (std::size_t i = 0; i < a.size(); ++i) result = std::max(result, std::abs(int(a[i]) - int(b[i])));
        return result;
    };
    const kumihimo::Color blue{.1f, .4f, .8f, 1}, translucent{.2f, .6f, .4f, .75f}, red{1, 0, 0, 1};
    const auto fill = [](kumihimo::DrawRect rect, kumihimo::Color color, float opacity = 1) {
        rect.procedural = kumihimo::ProceduralFill{"test.solid", {color}, 0, opacity};
        rect.color = {1, 0, 0, 1}; // A visible fallback would fail the comparison.
        return rect;
    };
    const std::vector<std::pair<kumihimo::DrawRect, kumihimo::Color>> shapes{
        {{{{2.137f, 2.137f}, {12.71f, 8.71f}}, blue, 3.5f}, blue},
        {{{{17.137f, 2.137f}, {12.71f, 8.71f}}, translucent, 100, {}, kumihimo::FillShape::ellipse, true}, translucent},
        {{{{2.5f, 13.25f}, {11.5f, 7.75f}}, blue, 4, {}, kumihimo::FillShape::rectangle, true}, blue},
        {{{{26.137f, 27.137f}, {3.71f, 2.71f}}, blue, 0, {}, kumihimo::FillShape::ellipse, false}, blue}};
    kumihimo::UiDrawList solid_list{{kumihimo::DrawRect{{{0, 0}, {32, 32}}, {.15f, .2f, .3f, 1}}}};
    kumihimo::UiDrawList procedural_list = solid_list;
    for (const auto& [rect, color] : shapes) {
        solid_list.commands.push_back(rect);
        procedural_list.commands.push_back(fill(rect, color));
    }
    // Clipped/transformed fill and an opacity-scaled one.
    const kumihimo::DrawRect turned{{{0, 0}, {9.71f, 6.71f}}, translucent, 0, {}, kumihimo::FillShape::ellipse, true};
    for (auto* list : {&solid_list, &procedural_list}) {
        list->commands.push_back(kumihimo::PushClip{{{1.125f, 16.125f}, {29.75f, 14.75f}}});
        list->commands.push_back(kumihimo::PushTransform{{0, 1, -1, .25f, 28.137f, 19.137f}});
        list->commands.push_back(list == &solid_list ? kumihimo::DrawCommand{turned}
                                                     : kumihimo::DrawCommand{fill(turned, translucent)});
        list->commands.push_back(kumihimo::PopTransform{});
        list->commands.push_back(kumihimo::PopClip{});
    }
    kumihimo::DrawRect faded{
        {{15.25f, 21.5f}, {8.5f, 6.25f}}, {.1f, .4f, .8f, .5f}, 2, {}, kumihimo::FillShape::rectangle, true};
    solid_list.commands.push_back(faded);
    procedural_list.commands.push_back(fill(faded, blue, .5f));

    for (bool batched : {false, true}) {
        kumihimo::VulkanContext context{host.physical, host.device, host.pass, VK_FORMAT_R8G8B8A8_SRGB,
                                        vertex,        fragment,    image,     1};
        if (batched) context.batch_vertex_spirv = batch;
        kumihimo::VulkanRenderer gpu(context);
        const char* path = batched ? "batch" : "reference";
        // Registration failures are diagnostics, not exceptions, and register nothing.
        check(has(gpu.register_procedural_fill({"", solid, solid_kinds}), "invalid_identifier", "/shader"),
              "Empty procedural identities must be rejected");
        check(
            has(gpu.register_procedural_fill({"test.solid", vertex, solid_kinds}), "procedural_abi", "/fragment_spirv"),
            "Artifacts without fragment proceduralMain must be rejected");
        check(
            has(gpu.register_procedural_fill({"test.solid", image, solid_kinds}), "procedural_abi", "/fragment_spirv"),
            "Image-sampling artifacts are outside fill-v1");
        const std::array<std::uint32_t, 5> garbage{1, 2, 3, 4, 5};
        check(has(gpu.register_procedural_fill({"test.solid", garbage, solid_kinds}), "invalid_shader",
                  "/fragment_spirv"),
              "Non-SPIR-V words must be rejected");
        auto unknown = solid_kinds;
        unknown.parameters[0].kind = static_cast<Kind>(255);
        check(has(gpu.register_procedural_fill({"test.solid", solid, unknown}), "unknown_value",
                  "/declaration/parameters/0/kind"),
              "Unknown parameter kinds must be rejected");
        auto renamed = solid_kinds;
        renamed.parameters.push_back({"color", Kind::number});
        check(has(gpu.register_procedural_fill({"test.solid", solid, renamed}), "duplicate_parameter",
                  "/declaration/parameters/1/name"),
              "Declarations are validated at registration");
        auto invalid_editor = probe_kinds;
        invalid_editor.parameters[1].editor->default_value = 2.f;
        check(has(gpu.register_procedural_fill({"test.probe", probe, invalid_editor}), "out_of_range",
                  "/declaration/parameters/1/editor/default") &&
                  !gpu.procedural_fill_parameters("test.probe"),
              "Invalid editor metadata is rejected at registration");
        auto shape_manifest = solid_kinds;
        shape_manifest.profile = ShaderProfile::sdf_v1;
        check(has(gpu.register_procedural_fill({"test.solid", solid, shape_manifest}), "procedural_abi",
                  "/declaration/profile"),
              "A custom shape manifest cannot declare a procedural fill");
        // A manifest records the digest of the artifact it was written with.
        const auto probe_manifest = manifest_file("procedural.probe.parameters.json");
        check(has(gpu.register_procedural_fill({"test.probe", solid, probe_manifest}), "shader_artifact_mismatch",
                  "/declaration/artifact/sha256") &&
                  !gpu.procedural_fill_parameters("test.probe"),
              "A manifest written for another artifact must be rejected");
        check(has(gpu.unregister_procedural_fill("test.solid"), "unknown_shader", "/shader") &&
                  !gpu.procedural_fill_parameters("test.solid"),
              "Rejected registration must not register the fill");
        check(gpu.register_procedural_fill({"test.solid", solid, solid_kinds}).empty(), "Solid fill registration");
        check(gpu.register_procedural_fill({"test.probe", probe, probe_manifest}).empty() &&
                  gpu.procedural_fill_parameters("test.probe")->artifact_sha256 == probe_manifest.artifact_sha256 &&
                  gpu.register_procedural_fill({"test.probe", probe, probe_kinds}).empty(),
              "Probe fill registration with and without its artifact digest");
        check(gpu.procedural_fill_parameters("test.probe") == probe_kinds && !gpu.custom_shape_parameters("test.probe"),
              "Registered declarations are observable in their own identity space");

        std::uint64_t frame = 1;
        for (float scale : {1.0f, 1.25f, 1.5f, 2.0f}) {
            const auto extent = *kumihimo::capture_extent({32, 32}, scale).value;
            host.resize({extent.width, extent.height});
            const auto render = [&](const kumihimo::UiDrawList& list, const std::string& name) {
                host.begin(gpu);
                const auto diagnostics = gpu.submit({frame, {32, 32}, scale}, list);
                check(diagnostics.empty(), ("Procedural scene rejected: " + name).c_str());
                auto pixels = host.finish(
                    ("procedural-" + name + "-" + path + "-" + std::to_string(extent.width) + ".ppm").c_str());
                gpu.retire(frame++);
                return pixels;
            };
            const auto expected = render(solid_list, "solid");
            const auto actual = render(procedural_list, "fill");
            check(gpu.submission_stats().procedural_fills == 6 && gpu.submission_stats().procedural_fallbacks == 0,
                  "Registered fills must execute without fallback");
            check(max_difference(actual, expected) <= 1,
                  "Constant procedural fill must match solid coverage, clipping, transform and opacity");

            // The ABI probe renders the explicit alpha outside its suggested editor range.
            kumihimo::DrawRect probed{{{4, 4}, {16, 8}}, red};
            probed.procedural = kumihimo::ProceduralFill{"test.probe", {kumihimo::Point{2, 1}, .75f}, 2.25f, 1};
            const auto probe_pixels = render({{probed}}, "probe");
            for (const auto [x, y] :
                 std::array<std::pair<float, float>, 4>{{{0.f, 0.f}, {15.f, 7.f}, {7.5f, 3.f}, {11.f, 6.5f}}}) {
                const auto px = unsigned(std::floor((4 + x + .25) * scale)),
                           py = unsigned(std::floor((4 + y + .25) * scale));
                const double lx = (px + .5) / scale - 4, ly = (py + .5) / scale - 4;
                const std::array<double, 3> linear{(lx + 2) / 16, (ly + 1) / 8, .25};
                std::array<int, 4> expect{};
                for (int c = 0; c < 3; ++c)
                    expect[c] = int(std::lround(srgb_encode(std::clamp(linear[c], 0.0, 1.0) * .75) * 255));
                expect[3] = 255;
                pixel(probe_pixels, extent.width, px, py, expect, "Procedural ABI probe mismatch");
            }

            // Unregistered shaders draw the declared fallback (or nothing) and report it.
            kumihimo::DrawRect missing{{{4, 4}, {16, 8}}, translucent, 3, {}, kumihimo::FillShape::ellipse, true};
            const auto plain = render({{missing}}, "fallback-expected");
            missing.procedural = kumihimo::ProceduralFill{"test.missing"};
            const auto fallback = render({{missing}}, "fallback");
            check(gpu.submission_stats().procedural_fallbacks == 1 && gpu.submission_stats().procedural_fills == 0,
                  "Unregistered fills must be reported as fallbacks");
            check(max_difference(fallback, plain) == 0, "Fallback must draw exactly the declared fill");
            missing.color = {};
            const auto omitted = render({{missing}}, "omitted");
            pixel(omitted, extent.width, unsigned(12 * scale), unsigned(8 * scale), {0, 0, 0, 255},
                  "Transparent fallback must omit the fill");
            missing.color = translucent;
            missing.gradient = kumihimo::LinearGradient{{0, 0}, {1, 1}, blue, translucent};
            const auto gradient_plain = render(
                {{kumihimo::DrawRect{missing.rect, {}, 3, missing.gradient, kumihimo::FillShape::ellipse, true}}},
                "gradient-expected");
            check(max_difference(render({{missing}}, "gradient-fallback"), gradient_plain) == 0,
                  "Gradient fallback must draw the declared gradient");
        }

        // Kind/count mismatches reject the frame atomically.
        host.resize({32, 32});
        host.begin(gpu);
        const auto pending = gpu.pending_uploads();
        kumihimo::DrawRect wrong{{{0, 0}, {8, 8}}, red};
        wrong.procedural = kumihimo::ProceduralFill{"test.solid", {kumihimo::Point{1, 1}}};
        const auto kind_errors = gpu.submit({frame, {32, 32}, 1}, {{wrong}});
        check(has(kind_errors, "procedural_parameter_mismatch", "/commands/0/procedural/parameters/0") &&
                  kind_errors.front().message == "Parameter color takes a color." && gpu.pending_uploads() == pending,
              "Parameter kind mismatch must reject without uploads, naming the declared parameter");
        wrong.procedural->parameters = {blue, blue};
        check(has(gpu.submit({frame, {32, 32}, 1}, {{wrong}}), "procedural_parameter_mismatch",
                  "/commands/0/procedural/parameters"),
              "Parameter count mismatch must reject");
        wrong.procedural->shader = "bad id";
        check(has(gpu.submit({frame, {32, 32}, 1}, {{wrong}}), "invalid_identifier", "/commands/0/procedural/shader"),
              "Draw-list validation must reject malformed identities");
        // Preparation runs beside frames and changes nothing until its result is registered.
        {
            const kumihimo::CompiledShader compiled{"", "test.solid", {solid.begin(), solid.end()}, {}, solid_kinds};
            auto preparing = std::async(std::launch::async, [&gpu, &compiled] {
                std::vector<kumihimo::VulkanPreparedShader> shaders;
                for (int i = 0; i < 4; ++i) shaders.push_back(std::move(*gpu.prepare_shader(compiled).value));
                return shaders;
            });
            kumihimo::DrawRect drawn{{{0, 0}, {8, 8}}, red};
            drawn.procedural = kumihimo::ProceduralFill{"test.solid", {blue}};
            for (int i = 0; i < 4; ++i) {
                if (i) host.begin(gpu);
                check(gpu.submit({frame, {32, 32}, 1}, {{drawn}}).empty() &&
                          gpu.submission_stats().procedural_fills == 1,
                      "Frames draw the registered fill while another thread prepares");
                host.finish("procedural-prepare.ppm");
                if (i < 3) gpu.retire(frame++);
            }
            auto prepared = preparing.get();
            check(gpu.retiring_shaders() == 0, "Preparing must not replace the registered fill");
            check(gpu.register_prepared(std::move(prepared[0])).empty() && !prepared[0] &&
                      gpu.retiring_shaders() == 1 && gpu.procedural_fill_parameters("test.solid") == solid_kinds,
                  "A prepared fill replaces one that a frame in flight uses");
            check(has(gpu.register_prepared(std::move(prepared[0])), "invalid_handle", "/shader"),
                  "A prepared shader registers once");
            gpu.retire(frame++);
            check(gpu.retiring_shaders() == 0, "Retiring the frame must release the replaced pipelines");
            host.begin(gpu);
            check(gpu.submit({frame, {32, 32}, 1}, {{drawn}}).empty() && gpu.submission_stats().procedural_fills == 1,
                  "The prepared fill draws");
            pixel(host.finish("procedural-prepared.ppm"), 32, 4, 4, {26, 102, 204, 255}, "Prepared fill pixels");
            gpu.retire(frame++);
            // Every rejection of registration but capacity comes from preparation, without a shader.
            auto broken = compiled;
            broken.fill_declaration = manifest_file("procedural.probe.parameters.json");
            const auto refused = gpu.prepare_shader(broken);
            check(!refused && has(refused.diagnostics, "shader_artifact_mismatch", "/declaration/artifact/sha256") &&
                      gpu.procedural_fill_parameters("test.solid") == solid_kinds,
                  "A refused candidate must keep the registered fill");
            // Capacity and the renderer are checked at registration, and a refused shader stays prepared.
            auto added = compiled;
            added.fill = "test.added";
            auto waiting = gpu.prepare_shader(added);
            check(bool(waiting), "Preparation of a new identity");
            kumihimo::VulkanRenderer other(context);
            check(has(other.register_prepared(std::move(*waiting.value)), "invalid_handle", "/shader") &&
                      *waiting.value,
                  "Another renderer must refuse a prepared fill");
            std::vector<std::string> fillers;
            for (std::size_t i = 0; i <= kumihimo::max_vulkan_procedural_fills; ++i) {
                fillers.push_back("test.filler" + std::to_string(i));
                if (!gpu.register_procedural_fill({fillers.back(), solid, solid_kinds}).empty()) {
                    fillers.pop_back();
                    break;
                }
            }
            check(has(gpu.register_prepared(std::move(*waiting.value)), "procedural_fill_limit", "/shader") &&
                      *waiting.value && !gpu.procedural_fill_parameters("test.added"),
                  "A full renderer refuses a prepared fill, which stays prepared");
            for (const auto& filler : fillers) check(gpu.unregister_procedural_fill(filler).empty(), "Filler removal");
            check(gpu.register_prepared(std::move(*waiting.value)).empty() && !*waiting.value &&
                      gpu.procedural_fill_parameters("test.added") == solid_kinds &&
                      gpu.unregister_procedural_fill("test.added").empty(),
                  "A prepared fill registers once there is room");
            host.begin(gpu);
        }
        // Retirement: an in-flight fill is replaced at once and its pipelines stay until the frame retires.
        wrong.procedural = kumihimo::ProceduralFill{"test.solid", {blue}};
        const kumihimo::UiDrawList adjacent{{wrong, wrong, wrong}};
        check(gpu.submit({frame, {32, 32}, 1}, adjacent).empty(), "Procedural submission rejected");
        check(gpu.submission_stats().draw_calls == (batched ? 1u : 3u),
              "Adjacent fills with one shader must batch like solid fills");
        host.finish("procedural-retire.ppm");
        check(gpu.register_procedural_fill({"test.solid", solid, solid_kinds}).empty() && gpu.retiring_shaders() == 1 &&
                  gpu.procedural_fill_parameters("test.solid"),
              "An in-flight fill must be replaced, keeping its pipelines for the frame");
        check(gpu.unregister_procedural_fill("test.solid").empty() && gpu.retiring_shaders() == 1 &&
                  !gpu.procedural_fill_parameters("test.solid"),
              "An unused replacement must be destroyed when unregistered");
        gpu.retire(frame++);
        check(gpu.retiring_shaders() == 0, "Retiring the frame must release its replaced pipelines");
        host.begin(gpu);
        check(gpu.submit({frame, {32, 32}, 1}, {{wrong}}).empty() && gpu.submission_stats().procedural_fallbacks == 1,
              "Unregistered fills fall back after removal");
        host.finish("procedural-unregistered.ppm");
        gpu.retire(frame++);
    }
}
// VulkanShaderReloader: a set's files register at load, and later changes are read once they settle, prepared on a
// worker thread and registered only when the renderer and the host accept them. The clock is the test's own.
void shader_reload_fixtures(Host& host) {
    using namespace kumihimo;
    using Outcome = VulkanShaderOutcome;
    const auto vertex = shader("primitive.vertex.spv"), fragment = shader("primitive.fragment.spv"),
               image = shader("primitive.image.spv");
    VulkanRenderer gpu({host.physical, host.device, host.pass, VK_FORMAT_R8G8B8A8_SRGB, vertex, fragment, image, 1});
    const std::filesystem::path built = KUMIHIMO_SHADER_DIR;
    const auto directory = artifact_directory() / "shader-reload";
    std::filesystem::create_directories(directory);
    // Later copies get their own write time, however coarse the file system's clock is.
    int written = 0;
    const auto touch = [&](const std::string& name) {
        std::filesystem::last_write_time(directory / name, std::filesystem::file_time_type::clock::now() +
                                                               std::chrono::seconds(++written));
    };
    const auto put = [&](const std::string& from, const std::string& to) {
        std::filesystem::copy_file(built / from, directory / to, std::filesystem::copy_options::overwrite_existing);
        touch(to);
    };
    const auto put_fill = [&](const std::string& stem) {
        put("procedural." + stem + ".spv", "fill.spv");
        put("procedural." + stem + ".parameters.json", "fill.json");
    };
    put_fill("solid");
    put("shape.ellipse.spv", "shape.spv");
    put("shape.ellipse.parameters.json", "shape.json");
    const auto solid = manifest_file("procedural.solid.parameters.json"),
               probe = manifest_file("procedural.probe.parameters.json");
    const ShaderSetEntry fill{"", "test.fill", "fill.spv", "", "fill.json"},
        shape{"test.shape", "", "shape.spv", "shape.json", ""};

    auto now = std::chrono::steady_clock::time_point{} + std::chrono::hours(1);
    VulkanShaderReloader reloader(gpu, {{fill, shape}}, directory);
    const auto loaded = reloader.load();
    check(loaded.size() == 2 && loaded[0].shader == fill && loaded[0].outcome == Outcome::registered &&
              loaded[1].shader == shape && loaded[1].outcome == Outcome::registered &&
              gpu.procedural_fill_parameters("test.fill") == solid && gpu.custom_shape_parameters("test.shape") &&
              reloader.declarations().fills.at("test.fill") == solid &&
              reloader.declarations().shapes.contains("test.shape"),
          "Loading registers and declares every shader of the set");

    std::vector<Diagnostic> answer; // The host's.
    std::vector<ShaderCatalog> asked;
    const VulkanShaderReloader::Accept accept = [&](const ShaderCatalog& next) {
        asked.push_back(next);
        return answer;
    };
    // Polls past the settle interval and the worker; returns what was decided.
    const auto settle = [&] {
        std::vector<VulkanShaderReport> reports;
        const auto poll = [&] {
            for (auto& report : reloader.poll(now += std::chrono::milliseconds(200), accept))
                reports.push_back(std::move(report));
        };
        for (int i = 0; i < 4; ++i) poll();
        for (int i = 0; reloader.preparing(); ++i) {
            check(i < 6000, "A candidate must be prepared within a minute");
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            poll();
        }
        return reports;
    };
    check(settle().empty() && asked.empty(), "Unchanged files offer nothing");
    touch("fill.spv");
    check(settle().empty() && asked.empty(), "Identical bytes offer nothing");

    // A frame in flight uses the fill that the first reload replaces.
    host.resize({32, 32});
    host.begin(gpu);
    DrawRect drawn{{{0, 0}, {8, 8}}, {1, 0, 0, 1}};
    drawn.procedural = ProceduralFill{"test.fill", {Color{.1f, .4f, .8f, 1}}};
    check(gpu.submit({1, {32, 32}, 1}, {{drawn}}).empty() && gpu.submission_stats().procedural_fills == 1,
          "The loaded fill draws");
    host.finish("shader-reload.ppm");

    put_fill("probe");
    check(reloader.poll(now += std::chrono::milliseconds(200), accept).empty() && !reloader.preparing() &&
              reloader.poll(now += std::chrono::milliseconds(200), accept).empty() && !reloader.preparing(),
          "Files that may still be written are not read");
    auto reports = settle();
    check(reports.size() == 1 && reports[0].shader == fill && reports[0].outcome == Outcome::registered &&
              reports[0].diagnostics.empty() && asked.size() == 1 && asked[0] == reloader.declarations() &&
              asked[0].fills.at("test.fill") == probe && asked[0].shapes.contains("test.shape") &&
              gpu.procedural_fill_parameters("test.fill") == probe && gpu.retiring_shaders() == 1,
          "A changed shader is offered with the others' declarations and replaces the one in flight");
    gpu.retire(1);
    check(gpu.retiring_shaders() == 0, "The replaced fill retires with its frame");

    const auto accepted = reloader.declarations();
    const auto kept = [&] {
        return reloader.declarations() == accepted && gpu.procedural_fill_parameters("test.fill") == probe;
    };
    // The renderer refuses a half-written pair, and the host never sees it.
    asked.clear();
    put("procedural.solid.spv", "fill.spv");
    reports = settle();
    check(reports.size() == 1 && reports[0].outcome == Outcome::refused_by_renderer &&
              has(reports[0].diagnostics, "shader_artifact_mismatch", "/declaration/artifact/sha256") &&
              asked.empty() && kept(),
          "A manifest of another artifact must keep the accepted shader");
    // The host refuses the finished pair.
    answer = {{"view_property", Severity::error, "/parameters/offset", "Refused.", {}}};
    put("procedural.solid.parameters.json", "fill.json");
    reports = settle();
    check(reports.size() == 1 && reports[0].outcome == Outcome::refused_by_host && reports[0].diagnostics == answer &&
              asked.size() == 1 && asked[0].fills.at("test.fill") == solid && kept(),
          "A shader that the host refuses must keep the accepted one");
    answer.clear();
    check(settle().empty() && asked.size() == 1, "A rejected shader is offered again only after a change");
    // A missing file and a malformed manifest do not load.
    std::filesystem::remove(directory / "fill.json");
    reports = settle();
    check(reports.size() == 1 && reports[0].outcome == Outcome::invalid &&
              has(reports[0].diagnostics, "missing_shader_file", "/fill_parameters") && kept(),
          "A missing manifest must keep the accepted shader");
    put("procedural.solid.spv", "fill.json");
    reports = settle();
    check(reports.size() == 1 && reports[0].outcome == Outcome::invalid && !reports[0].diagnostics.empty() && kept(),
          "A malformed manifest must keep the accepted shader");

    // A full renderer: the host takes the candidate and then its previous declarations back.
    check(gpu.unregister_procedural_fill("test.fill").empty(), "Reloaded fill removal");
    const auto code = shader("procedural.solid.spv");
    for (std::size_t i = 0; i < max_vulkan_procedural_fills; ++i)
        check(gpu.register_procedural_fill({"test.filler" + std::to_string(i), code, solid}).empty(), "Filler");
    asked.clear();
    put_fill("solid");
    reports = settle();
    check(reports.size() == 1 && reports[0].outcome == Outcome::refused_by_renderer &&
              has(reports[0].diagnostics, "procedural_fill_limit", "/shader") && asked.size() == 2 &&
              asked[0].fills.at("test.fill") == solid && asked[1] == accepted && reloader.declarations() == accepted,
          "The host takes its declarations back when the renderer has no room");
    // Destroying the reloader waits for a preparation, whose pipelines are then freed.
    put_fill("probe");
    for (int i = 0; i < 4 && !reloader.preparing(); ++i) reloader.poll(now += std::chrono::milliseconds(200), accept);
    check(reloader.preparing(), "A candidate is prepared when the reloader goes");
}
// Textured procedural fills (fill-texture-v1): sampling a bound image must reproduce DrawImage pixels for straight
// and premultiplied images, under clips, transforms and layers; a numeric probe checks two textures, the host
// sampler's addressing, tint, straight alpha and size(). Lifetime, batching, registration and rejection are explicit.
void texture_fill_fixtures(Host& host) {
    using namespace kumihimo;
    const auto vertex = shader("primitive.vertex.spv"), fragment = shader("primitive.fragment.spv"),
               image = shader("primitive.image.spv"), batch = shader("primitive.batch.spv");
    const auto artifact = shader("procedural.texture.spv");
    using Kind = ProceduralValueKind;
    const auto declaration = parameters("procedural.texture.parameters.json");
    check(declaration == ShaderParameters{ShaderProfile::fill_texture_v1,
                                          {{"image", Kind::texture},
                                           {"tint", Kind::color},
                                           {"overlay", Kind::texture},
                                           {"weight", Kind::number},
                                           {"repeat", Kind::point},
                                           {"probe", Kind::number}}},
          "Texture fill manifests reflect ProceduralTexture fields as fill-texture-v1");
    VkSamplerCreateInfo sampler_info{};
    sampler_info.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    sampler_info.magFilter = sampler_info.minFilter = VK_FILTER_NEAREST;
    sampler_info.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    sampler_info.addressModeU = sampler_info.addressModeV = sampler_info.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    struct Sampler {
        VkDevice device;
        VkSampler sampler = VK_NULL_HANDLE;
        ~Sampler() {
            if (sampler) vkDestroySampler(device, sampler, nullptr);
        }
    } repeat{host.device};
    require(vkCreateSampler(host.device, &sampler_info, nullptr, &repeat.sampler), "create repeat sampler");
    const auto max_difference = [](const std::vector<std::uint8_t>& a, const std::vector<std::uint8_t>& b) {
        check(a.size() == b.size(), "Texture fill comparison sizes differ");
        int result = 0;
        for (std::size_t i = 0; i < a.size(); ++i) result = std::max(result, std::abs(int(a[i]) - int(b[i])));
        return result;
    };
    const auto decode = [](double c) { return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4); };
    const Color white{1, 1, 1, 1};
    // image * tint + overlay-weighted overlay, with texture coordinates scaled by `tiles`.
    const auto textured = [](DrawRect rect, std::uint64_t base, Color tint, std::uint64_t overlay, float weight,
                             Point tiles, float probe = 0) {
        rect.color = {1, 0, 0, 1}; // A visible fallback would fail the comparisons.
        rect.procedural =
            ProceduralFill{"test.texture", {ImageHandle{base}, tint, ImageHandle{overlay}, weight, tiles, probe}};
        return rect;
    };
    // Handles: 1 the 2x2 straight sRGB texture, 2 the premultiplied UNORM one (both clamped), 3 the 4x2 texture
    // with a repeating sampler.
    const Rect first{{2.137f, 2.137f}, {12.71f, 8.71f}}, second{{17.25f, 3.5f}, {11.5f, 7.25f}},
        turned{{0, 0}, {9.71f, 6.71f}}, grouped{{4.5f, 21.25f}, {10.25f, 7.5f}};
    UiDrawList images{{DrawRect{{{0, 0}, {32, 32}}, {.15f, .2f, .3f, 1}}}};
    UiDrawList fills = images;
    const auto shared = [&](DrawCommand command) {
        images.commands.push_back(command);
        fills.commands.push_back(std::move(command));
    };
    const auto pair = [&](const Rect& rect, std::uint64_t handle) {
        images.commands.push_back(DrawImage{rect, {handle}});
        fills.commands.push_back(textured(DrawRect{rect}, handle, white, handle, 0, {1, 1}));
    };
    pair(first, 1);
    pair(second, 2);
    shared(PushClip{{{1.125f, 12.125f}, {29.75f, 18.75f}}});
    shared(PushTransform{{0, 1, -1, .25f, 28.137f, 19.137f}});
    pair(turned, 1);
    shared(PopTransform{});
    shared(PopClip{});
    shared(PushLayer{.6f});
    pair(grouped, 1);
    shared(PopLayer{});
    const Rect probe_rect{{4, 4}, {16, 8}};
    const Color tint{1, .5f, 1, 1};
    const DrawRect mixed{.rect = probe_rect,
                         .color = {1, 0, 0, 1},
                         .procedural =
                             ProceduralFill{.shader = "test.texture",
                                            .named_parameters = NamedShaderParameters{{"overlay", ImageHandle{2}},
                                                                                      {"repeat", Point{2, 1}},
                                                                                      {"probe", 0.f},
                                                                                      {"weight", .5f},
                                                                                      {"tint", tint},
                                                                                      {"image", ImageHandle{3}}}}};
    const DrawRect sized = textured(DrawRect{probe_rect}, 3, white, 1, 0, {1, 1}, 1);

    for (bool batched : {false, true}) {
        VulkanContext context{host.physical, host.device, host.pass, VK_FORMAT_R8G8B8A8_SRGB,
                              vertex,        fragment,    image,     8};
        if (batched) context.batch_vertex_spirv = batch;
        VulkanRenderer gpu(context);
        const char* path = batched ? "batch" : "reference";
        // Registration: the declaration, artifact and profile must agree.
        auto plain = declaration;
        plain.profile = ShaderProfile::fill_v1;
        check(has(gpu.register_procedural_fill({"test.texture", artifact, plain}), "texture_profile",
                  "/declaration/parameters/0/kind"),
              "Texture parameters require a fill-texture-v1 declaration");
        auto crowded = declaration;
        for (const char* name : {"a", "b"}) crowded.parameters.push_back({name, Kind::texture});
        check(has(gpu.register_procedural_fill({"test.texture", artifact, crowded}), "texture_limit",
                  "/declaration/parameters"),
              "fill-texture-v1 declares at most three textures");
        const auto untextured =
            gpu.register_procedural_fill({"test.texture", artifact, parameters("procedural.solid.parameters.json")});
        check(has(untextured, "procedural_abi", "/fragment_spirv") &&
                  untextured.front().message == "Profile fill-v1 does not permit image or sampler access.",
              "A sampling artifact registered as fill-v1 must be rejected");
        check(has(gpu.register_custom_shape({"test.texture", artifact, declaration}), "shape_abi",
                  "/declaration/profile"),
              "Custom shapes cannot register a fill-texture-v1 declaration");
        const auto patched = [&](auto change) {
            auto words = artifact;
            for (std::size_t i = 5; i < words.size(); i += words[i] >> 16) change(words, i, words[i] & 0xffff);
            return words;
        };
        // OpTypeImage's Sampled operand 2 declares a storage image; DescriptorSet 2 moved to set 5.
        const auto storage = patched([](auto& w, std::size_t i, std::uint32_t op) {
            if (op == 25) w[i + 7] = 2;
        });
        const auto stray = patched([](auto& w, std::size_t i, std::uint32_t op) {
            if (op == 71 && w[i + 2] == 34 && w[i + 3] == 2) w[i + 3] = 5;
        });
        check(has(gpu.register_procedural_fill({"test.texture", storage, declaration}), "procedural_abi",
                  "/fragment_spirv"),
              "Storage images are outside fill-texture-v1");
        check(has(gpu.register_procedural_fill({"test.texture", stray, declaration}), "procedural_abi",
                  "/fragment_spirv"),
              "Descriptor sets outside the profile must be rejected");
        check(!gpu.procedural_fill_parameters("test.texture"), "Rejected registrations register nothing");
        check(gpu.register_procedural_fill({"test.texture", artifact, declaration}).empty(),
              "Texture fill registration");
        check(gpu.procedural_fill_parameters("test.texture") == declaration, "Registered texture declaration");
        check(gpu.bind_image({1}, host.texture.view, host.sampler).empty() &&
                  gpu.bind_image({2}, host.premultiplied.view, host.sampler, ImageAlpha::premultiplied).empty() &&
                  gpu.bind_image({3}, host.wide.view, repeat.sampler).empty(),
              "Texture fill image binding failed");

        std::uint64_t frame = 1;
        for (float scale : {1.0f, 1.25f, 1.5f, 2.0f}) {
            const auto extent = *capture_extent({32, 32}, scale).value;
            host.resize({extent.width, extent.height});
            const auto render = [&](const UiDrawList& list, const std::string& name) {
                host.begin(gpu);
                const auto diagnostics = gpu.submit({frame, {32, 32}, scale}, list);
                check(diagnostics.empty(), ("Texture fill scene rejected: " + name).c_str());
                auto pixels = host.finish(
                    ("texture-fill-" + name + "-" + path + "-" + std::to_string(extent.width) + ".ppm").c_str());
                gpu.retire(frame++);
                return pixels;
            };
            const auto expected = render(images, "image");
            const auto actual = render(fills, "fill");
            check(gpu.submission_stats().procedural_fills == 4 && gpu.submission_stats().procedural_fallbacks == 0 &&
                      gpu.submission_stats().layers == 1,
                  "Registered texture fills must execute without fallback");
            check(max_difference(actual, expected) <= 1,
                  "Texture fills must sample straight and premultiplied images like DrawImage under clips, transforms "
                  "and layers");

            // Probe: repeating 4x2 texels tinted, plus the clamped premultiplied overlay at half weight, over black.
            // Texel centers of both textures lie at least half a physical pixel from every probed pixel center.
            const auto mixed_pixels = render({{mixed}}, "probe");
            for (const double lx : {1.0, 3.0, 5.0, 9.0, 15.0})
                for (const double ly : {2.0, 6.0}) {
                    const auto px = unsigned(std::floor((4 + lx) * scale)), py = unsigned(std::floor((4 + ly) * scale));
                    const double x = (px + .5) / scale - 4, y = (py + .5) / scale - 4;
                    const auto row = std::size_t(std::floor(y / 4));
                    const auto* base = &wide_texels[(row * 4 + std::size_t(std::floor(x / 2)) % 4) * 4];
                    const auto* over =
                        &premultiplied_texels[(row * 2 + std::min<std::size_t>(1, std::size_t(x / 4))) * 4];
                    const double tints[3]{1, decode(.5), 1}, alpha = base[3] / 255.0, weight = .5;
                    std::array<int, 4> want{0, 0, 0, 255};
                    for (int c = 0; c < 3; ++c) {
                        const double straight = over[3] ? double(over[c]) / over[3] : 0;
                        const double value = std::clamp(decode(base[c] / 255.0) * tints[c] +
                                                            straight * weight * over[3] / 255.0 * weight,
                                                        0.0, 1.0);
                        want[c] = int(std::lround(srgb_encode(value * alpha) * 255));
                    }
                    pixel(mixed_pixels, extent.width, px, py, want, "Texture fill sampling probe mismatch");
                }
            const auto sized_pixels = render({{sized}}, "size");
            const int half = int(std::lround(srgb_encode(.5) * 255)),
                      quarter = int(std::lround(srgb_encode(.25) * 255));
            pixel(sized_pixels, extent.width, unsigned(12 * scale), unsigned(8 * scale), {half, quarter, quarter, 255},
                  "Texture size probe mismatch");

            // Unregistered texture fills draw the fallback without needing their textures bound.
            DrawRect missing = mixed;
            missing.procedural->shader = "test.missing";
            missing.procedural->named_parameters->at("image") = ImageHandle{9};
            missing.color = {.2f, .6f, .4f, 1};
            const auto plain_pixels = render({{DrawRect{probe_rect, missing.color}}}, "fallback-expected");
            check(max_difference(render({{missing}}, "fallback"), plain_pixels) == 0 &&
                      gpu.submission_stats().procedural_fallbacks == 1,
                  "Unregistered texture fills must draw the declared fallback");
        }

        // Rejections consume no frame or upload and name the parameter.
        host.resize({32, 32});
        host.begin(gpu);
        const auto pending = gpu.pending_uploads();
        auto wrong = textured(DrawRect{{{0, 0}, {8, 8}}}, 1, white, 9, 0, {1, 1});
        check(
            has(gpu.submit({frame, {32, 32}, 1}, {{wrong}}), "invalid_handle", "/commands/0/procedural/parameters/2") &&
                gpu.pending_uploads() == pending,
            "Unbound textures must reject the frame");
        wrong.procedural->parameters[2] = ImageHandle{};
        check(has(gpu.submit({frame, {32, 32}, 1}, {{wrong}}), "invalid_handle", "/commands/0/procedural/parameters/2"),
              "Zero texture handles are invalid draw data");
        wrong.procedural->parameters[2] = white;
        const auto kind = gpu.submit({frame, {32, 32}, 1}, {{wrong}});
        check(has(kind, "procedural_parameter_mismatch", "/commands/0/procedural/parameters/2") &&
                  kind.front().message == "Parameter overlay takes a texture.",
              "A color where a texture is declared must reject");
        wrong.procedural->parameters[2] = ImageHandle{1};
        wrong.procedural->parameters[1] = ImageHandle{1};
        check(has(gpu.submit({frame, {32, 32}, 1}, {{wrong}}), "procedural_parameter_mismatch",
                  "/commands/0/procedural/parameters/1"),
              "A texture where a color is declared must reject");
        auto named = mixed;
        auto& values = *named.procedural->named_parameters;
        values.erase("overlay");
        check(has(gpu.submit({frame, {32, 32}, 1}, {{named}}), "procedural_parameter_mismatch",
                  "/commands/0/procedural/parameters/overlay"),
              "Missing parameters must report the declared name");
        values["Overlay"] = ImageHandle{2};
        check(has(gpu.submit({frame, {32, 32}, 1}, {{named}}), "procedural_parameter_mismatch",
                  "/commands/0/procedural/parameters/Overlay"),
              "Parameter names are case sensitive");
        values.erase("Overlay");
        values["overlay"] = white;
        const auto named_kind = gpu.submit({frame, {32, 32}, 1}, {{named}});
        check(has(named_kind, "procedural_parameter_mismatch", "/commands/0/procedural/parameters/overlay") &&
                  named_kind.front().message == "Parameter overlay takes a texture.",
              "Wrong named kinds must name the parameter and its type");
        values["overlay"] = ImageHandle{9};
        check(has(gpu.submit({frame, {32, 32}, 1}, {{named}}), "invalid_handle",
                  "/commands/0/procedural/parameters/overlay") &&
                  gpu.pending_uploads() == pending,
              "Unbound named textures must reject before uploading and report the parameter name");
        DrawRect shaped{{{0, 0}, {8, 8}}, white};
        shaped.custom_shape = CustomShape{"test.shape", {ImageHandle{1}}};
        check(has(gpu.submit({frame, {32, 32}, 1}, {{shaped}}), "unsupported_combination",
                  "/commands/0/custom_shape/parameters/0"),
              "Custom shapes take no textures");

        // Adjacent fills batch only with equal textures; textures stay bound until their frame retires.
        const auto one = textured(DrawRect{{{0, 0}, {8, 8}}}, 1, white, 1, 0, {1, 1});
        const auto other = textured(DrawRect{{{8, 0}, {8, 8}}}, 3, white, 1, 0, {1, 1});
        check(gpu.submit({frame, {32, 32}, 1}, {{one, one, other}}).empty(), "Texture fill batch rejected");
        check(gpu.submission_stats().draw_calls == (batched ? 2u : 3u),
              "Texture fills must batch only with the same textures");
        host.finish("texture-fill-retire.ppm");
        for (const auto& [handle, view, sampler] : {std::tuple{ImageHandle{1}, host.texture.view, host.sampler},
                                                    std::tuple{ImageHandle{3}, host.wide.view, repeat.sampler}})
            check(has(gpu.unbind_image(handle), "resource_in_use", "/image") &&
                      has(gpu.bind_image(handle, view, sampler), "resource_in_use", "/image"),
                  "Textures of an in-flight fill must not be rebound or unbound");
        check(gpu.unbind_image({2}).empty(), "Unreferenced textures stay unbindable");
        gpu.retire(frame++);
        check(gpu.unbind_image({1}).empty() && gpu.unbind_image({3}).empty(), "Retired textures may be unbound");
    }
}
// The samplers a fill names itself: each filters and addresses like an independent evaluation, whatever sampler the
// host bound the image with, and like the host's own sampler of the same modes.
void fill_sampler_fixtures(Host& host) {
    using namespace kumihimo;
    const auto vertex = shader("primitive.vertex.spv"), fragment = shader("primitive.fragment.spv"),
               image = shader("primitive.image.spv"), batch = shader("primitive.batch.spv"),
               artifact = shader("procedural.sampler.spv");
    const auto declaration = parameters("procedural.sampler.parameters.json");
    struct Samplers {
        VkDevice device;
        std::array<VkSampler, 4> all{}; // In the order of ProceduralSampler.
        ~Samplers() {
            for (auto sampler : all)
                if (sampler) vkDestroySampler(device, sampler, nullptr);
        }
    } samplers{host.device};
    const auto linear = [](int mode) { return mode >= 2; };
    const auto repeats = [](int mode) { return mode % 2 == 1; };
    for (int mode = 0; mode < 4; ++mode) {
        VkSamplerCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
        info.magFilter = info.minFilter = linear(mode) ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
        info.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        info.addressModeU = info.addressModeV = info.addressModeW =
            repeats(mode) ? VK_SAMPLER_ADDRESS_MODE_REPEAT : VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        require(vkCreateSampler(host.device, &info, nullptr, &samplers.all[mode]), "create fill comparison sampler");
    }
    const auto decode = [](double c) { return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4); };
    // The filtered texel of the straight sRGB 4x2 image, or of the premultiplied UNORM 2x2 one, over black.
    const auto expected = [&](bool premultiplied, int mode, double u, double v) {
        const int width = premultiplied ? 2 : 4, height = 2;
        const auto texel = [&](int x, int y, int channel) {
            const auto wrap = [&](int i, int size) {
                return repeats(mode) ? ((i % size) + size) % size : std::clamp(i, 0, size - 1);
            };
            const auto at = std::size_t(wrap(y, height) * width + wrap(x, width)) * 4 + channel;
            if (premultiplied) return premultiplied_texels[at] / 255.0;
            return channel == 3 ? wide_texels[at] / 255.0 : decode(wide_texels[at] / 255.0);
        };
        const double x = u * width - (linear(mode) ? .5 : 0), y = v * height - (linear(mode) ? .5 : 0);
        const int left = int(std::floor(x)), top = int(std::floor(y));
        std::array<double, 4> sample{};
        for (int c = 0; c < 4; ++c) {
            if (!linear(mode)) {
                sample[c] = texel(left, top, c);
                continue;
            }
            const double fx = x - left, fy = y - top;
            sample[c] = (texel(left, top, c) * (1 - fx) + texel(left + 1, top, c) * fx) * (1 - fy) +
                        (texel(left, top + 1, c) * (1 - fx) + texel(left + 1, top + 1, c) * fx) * fy;
        }
        // Blended over black: a straight sample is multiplied by its alpha, a premultiplied one already is.
        if (!premultiplied)
            for (int c = 0; c < 3; ++c) sample[c] *= sample[3];
        return sample;
    };
    const Rect rect{{2, 2}, {28, 28}};
    const Point scale{2.2f, 2.4f}, offset{-.6f, -.7f}; // Past both ends on each axis.
    for (bool batched : {false, true}) {
        VulkanContext context{host.physical, host.device, host.pass, VK_FORMAT_R8G8B8A8_SRGB,
                              vertex,        fragment,    image,     8};
        if (batched) context.batch_vertex_spirv = batch;
        VulkanRenderer gpu(context);
        // The renderer's samplers end at set 1, binding 4.
        auto stray = artifact;
        for (std::size_t i = 5; i < stray.size(); i += stray[i] >> 16)
            if ((stray[i] & 0xffff) == 71 && stray[i + 2] == 33 && stray[i + 3] == 4) stray[i + 3] = 5;
        const auto rejected = gpu.register_procedural_fill({"test.sampler", stray, declaration});
        check(has(rejected, "procedural_abi", "/fragment_spirv") &&
                  rejected.front().message == "Descriptor set 1 binding 5 is not part of the profile's ABI.",
              "Samplers outside the profile must be rejected");
        check(gpu.register_procedural_fill({"test.sampler", artifact, declaration}).empty(),
              "Sampler fill registration");
        // Handles 1-4 are the straight image and 5-8 the premultiplied one, bound with each sampler.
        for (std::uint64_t mode = 0; mode < 4; ++mode)
            check(gpu.bind_image({1 + mode}, host.wide.view, samplers.all[mode]).empty() &&
                      gpu.bind_image({5 + mode}, host.premultiplied.view, samplers.all[mode], ImageAlpha::premultiplied)
                          .empty(),
                  "Sampler fill image binding failed");
        std::uint64_t frame = 1;
        for (float device_scale : {1.0f, 1.5f}) {
            const auto extent = *capture_extent({32, 32}, device_scale).value;
            host.resize({extent.width, extent.height});
            const auto render = [&](bool premultiplied, int bound, int with, const std::string& name) {
                DrawRect fill{rect, {1, 0, 0, 1}};
                fill.procedural =
                    ProceduralFill{"test.sampler",
                                   {ImageHandle{std::uint64_t(1 + bound)}, ImageHandle{std::uint64_t(5 + bound)},
                                    premultiplied ? 1.f : 0.f, float(with), scale, offset}};
                host.begin(gpu);
                check(gpu.submit({frame, {32, 32}, device_scale}, {{DrawRect{{{0, 0}, {32, 32}}, {0, 0, 0, 1}}, fill}})
                          .empty(),
                      "Sampler fill scene rejected");
                auto pixels = host.finish(("fill-sampler-" + name + "-" + (batched ? "batch" : "reference") + "-" +
                                           std::to_string(extent.width) + ".ppm")
                                              .c_str());
                gpu.retire(frame++);
                return pixels;
            };
            for (const bool premultiplied : {false, true})
                for (int mode = 0; mode < 4; ++mode) {
                    const auto name = std::to_string(mode) + (premultiplied ? "-premultiplied" : "-straight");
                    // Bound with the other filter and the other addressing.
                    const auto pixels = render(premultiplied, 3 - mode, mode, name);
                    check(pixels == render(premultiplied, mode, -1, name + "-host"),
                          "A named sampler must equal the host's sampler of its modes");
                    for (unsigned py = unsigned(3 * device_scale); py < unsigned(29 * device_scale); ++py)
                        for (unsigned px = unsigned(3 * device_scale); px < unsigned(29 * device_scale); ++px) {
                            const double u = ((px + .5) / device_scale - 2) / 28 * scale.x + offset.x,
                                         v = ((py + .5) / device_scale - 2) / 28 * scale.y + offset.y;
                            const auto near_edge = [](double t) { return std::abs(t - std::round(t)) < .01; };
                            if (!linear(mode) && (near_edge(u * (premultiplied ? 2 : 4)) || near_edge(v * 2))) continue;
                            const auto want = expected(premultiplied, mode, u, v);
                            for (int c = 0; c < 3; ++c) {
                                // Linear light: filter weights have 8 bits, and the target rounds its encoding.
                                const double got = decode(pixels[(py * extent.width + px) * 4 + c] / 255.0);
                                check(std::abs(got - want[c]) <= .012,
                                      "A named sampler must filter and address as its name says");
                            }
                        }
                }
        }
    }
}
// Custom shapes: distance shaders equal to the built-in ellipse and rounded rectangle must reproduce
// their coverage and paint; a probe shape reports the ABI's position, size, scale, time and parameters.
// Offscreen layers against the scalar reference: group opacity over overlapping content, nested layers under
// fractional clips and transforms, images and glyph atlas pages inside layers, and surface retirement.
void layer_fixtures(Host& host) {
    using namespace kumihimo;
    struct Rasterizer : GlyphRasterizer {
        std::uint64_t face_revision(FontId) const override { return 1; }
        Result<GlyphBitmap> rasterize(const GlyphRasterRequest&) override {
            return {GlyphBitmap{3, 3, 0, 3, {0, 64, 0, 128, 255, 128, 0, 64, 0}}, {}};
        }
    } rasterizer;
    GlyphCache cache(rasterizer);
    CpuFrameCapture cpu(&cache);
    const std::array<std::uint8_t, 16> texture{255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 255, 255, 255, 255};
    check(cpu.bind_image({1}, {{2, 2}, texture}).empty(), "CPU layer image binding failed");
    const auto vertex = shader("primitive.vertex.spv"), fragment = shader("primitive.fragment.spv"),
               image = shader("primitive.image.spv"), batch = shader("primitive.batch.spv");
    VkSamplerCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    info.magFilter = info.minFilter = VK_FILTER_LINEAR;
    info.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    info.addressModeU = info.addressModeV = info.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    VkSampler sampler;
    require(vkCreateSampler(host.device, &info, nullptr, &sampler), "Layer comparison sampler");
    struct Owner {
        VkDevice device;
        VkSampler sampler;
        ~Owner() { vkDestroySampler(device, sampler, nullptr); }
    } owner{host.device, sampler};
    const DrawRect backdrop{{{0, 0}, {32, 32}}, {.15f, .2f, .3f, 1}};
    GlyphRun run{{0}, 16, {{1, 0, {2, 6}, {0}}, {1, 1, {7, 6}, {0}}}, {}};
    const UiDrawList scene{{
        backdrop,
        PushLayer{.6f},
        DrawRect{{{4, 4}, {24, 24}}, {.7f, .2f, .1f, 1}, 4},
        DrawBorder{{{4, 4}, {24, 24}}, {4, 8, 4, 4}, {.1f, .8f, .4f, .75f}, 4},
        DrawImage{{{4, 4}, {12, 12}}, {1}, {{.125f, 0}, {.75f, 1}}, {.8f, 1, 1, .5f}},
        DrawRect{{{14.137f, 10.137f}, {12.71f, 8.71f}}, {.1f, .4f, .8f, .75f}, 0, {}, FillShape::ellipse, true},
        PushClip{{{2.25f, 1.25f}, {12.5f, 22.5f}}},
        PushLayer{.5f},
        PushTransform{{0, 1, -1, .25f, 13.137f, 3.137f}},
        DrawRect{{{0, 0}, {12, 8}}, {1, 1, 0, 1}},
        PopTransform{},
        DrawStroke{{{3.137f, 6.137f}, {9.71f, 9.71f}}, {.1f, .4f, .8f, 1}, 1.3f, 3.7f},
        PopLayer{},
        PopClip{},
        DrawGlyphRun{{4.125f, 18.125f}, run, {1, 1, 1, .75f}},
        PopLayer{},
        PushClip{{{16.125f, 16.125f}, {13.75f, 13.75f}}},
        PushLayer{.8f},
        DrawShadow{{{18.125f, 19.125f}, {10, 8}}, {.05f, .1f, .2f, .5f}, 4, 3},
        DrawRect{{{18.125f, 18.125f}, {10, 8}},
                 {},
                 3,
                 LinearGradient{{0, 0}, {1, 1}, {.9f, .3f, .2f, 1}, {.2f, .6f, .9f, .5f}},
                 FillShape::rectangle,
                 true},
        PopLayer{},
        PopClip{},
    }};
    // Layers clipped to a rounded rectangle and, under rotation and their own transform, an ellipse.
    LayerClip oval{{{1.33f, 2.2f}, {9.51f, 6.73f}}, 0, FillShape::ellipse, {{1.5f, .75f}, {1.5f, 1.25f}}};
    const UiDrawList clipped{{
        backdrop,
        PushLayer{.8f, std::nullopt, LayerClip{{{3.137f, 2.137f}, {25.71f, 26.71f}}, 7}},
        DrawRect{{{0, 0}, {32, 16}}, {.9f, .7f, .2f, 1}},
        DrawRect{{{0, 16}, {32, 16}}, {.2f, .6f, .9f, .75f}},
        DrawRect{{{14.137f, 10.137f}, {12.71f, 8.71f}}, {.1f, .4f, .8f, .75f}, 0, {}, FillShape::ellipse, true},
        PopLayer{},
        PushTransform{{.8f, .6f, -.6f, .8f, 16.137f, 3.137f}},
        PushLayer{1, std::nullopt, oval},
        DrawRect{{{0, 0}, {20, 14}}, {1, 1, 1, 1}},
        DrawStroke{{{2.137f, 1.137f}, {12.71f, 9.71f}}, {.8f, .1f, .3f, 1}, 1.3f, 2},
        PopLayer{},
        PopTransform{},
    }};
    // Layers masked by each kind of gradient, alone, turned, and beside a clip.
    const Color solid{0, 0, 0, 1}, clear{1, 1, 1, 0};
    const Rect whole{{2.137f, 1.137f}, {26.71f, 28.71f}};
    const UiDrawList masked{{
        backdrop,
        PushLayer{.9f, std::nullopt, std::nullopt, LayerMask{whole, LinearGradient{{0, 0}, {1, 1}, solid, clear}}},
        DrawRect{{{0, 0}, {32, 16}}, {.9f, .7f, .2f, 1}},
        DrawRect{{{0, 8}, {32, 16}}, {.2f, .6f, .9f, .75f}},
        PopLayer{},
        PushTransform{{.8f, .6f, -.6f, .8f, 16.137f, 3.137f}},
        PushLayer{1, std::nullopt, oval,
                  LayerMask{{{1, 1}, {14, 10}},
                            ConicGradient{.start_angle = 25,
                                          .stops = {{0, solid}, {.3f, clear}, {.7f, clear}, {.7f, solid}, {1, solid}}},
                            {1.1f, .2f, -.3f, .9f, .5f, 1.5f}}},
        DrawRect{{{0, 0}, {20, 14}}, {1, 1, 1, 1}},
        PopLayer{},
        PopTransform{},
        PushLayer{1, std::nullopt, std::nullopt,
                  LayerMask{{{16, 16}, {14, 14}}, RadialGradient{.start_color = solid, .end_color = {0, 0, 0, .25f}}}},
        DrawRect{{{14, 18}, {18, 12}}, {.8f, .1f, .3f, 1}},
        PopLayer{},
    }};
    // Recolored layers: alone, beside a turned clip and a mask, and nested, where offsets and clamping show.
    PushLayer dimmed{1, std::nullopt, oval,
                     LayerMask{{{1, 1}, {14, 10}}, LinearGradient{{0, 0}, {1, 0}, solid, {0, 0, 0, .25f}}},
                     ColorMatrix::saturation(.3f).then(ColorMatrix::brightness(.6f))};
    const auto matrix = [](const ColorMatrix& m) {
        return PushLayer{.9f, std::nullopt, std::nullopt, std::nullopt, m};
    };
    const UiDrawList recolored{{
        backdrop,
        matrix(ColorMatrix::saturation(0)),
        DrawRect{{{2.137f, 1.137f}, {18.71f, 14.71f}}, {.9f, .3f, .2f, .75f}, 5, {}, FillShape::rectangle, true},
        DrawRect{{{8, 6}, {16, 6}}, {.2f, .6f, .9f, 1}},
        PopLayer{},
        PushTransform{{.8f, .6f, -.6f, .8f, 16.137f, 3.137f}},
        dimmed,
        DrawRect{{{0, 0}, {20, 14}}, {.9f, .7f, .2f, 1}},
        PopLayer{},
        PopTransform{},
        matrix({{-1, 0, 0, 1, 0, -1, 0, 1, 0, 0, -1, 1}}),
        DrawRect{{{2, 18}, {12, 12}}, {.8f, .1f, .3f, .5f}},
        matrix(ColorMatrix::saturation(3)),
        DrawRect{{{6, 20}, {18, 8}}, {.7f, .4f, .3f, .8f}},
        PopLayer{},
        PopLayer{},
    }};
    // The same commands without the layers, opacities aside: the content's own GPU/CPU difference.
    UiDrawList flat = scene;
    std::erase_if(flat.commands, [](const DrawCommand& command) {
        return std::holds_alternative<PushLayer>(command) || std::holds_alternative<PopLayer>(command);
    });
    const auto max_difference = [](const std::vector<std::uint8_t>& a, const std::vector<std::uint8_t>& b) {
        check(a.size() == b.size(), "Layer comparison sizes differ");
        const auto decode = [](std::uint8_t byte) {
            const double c = byte / 255.0;
            return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
        };
        double error = 0;
        for (std::size_t i = 0; i < a.size(); ++i)
            error = std::max(error, i % 4 == 3 ? std::abs(a[i] - b[i]) / 255.0 : std::abs(decode(a[i]) - decode(b[i])));
        return error;
    };
    for (bool batched : {false, true}) {
        VulkanContext context{host.physical, host.device, host.pass, VK_FORMAT_R8G8B8A8_SRGB,
                              vertex,        fragment,    image,     32};
        if (batched) context.batch_vertex_spirv = batch;
        VulkanRenderer gpu(context);
        check(gpu.bind_image({1}, host.texture.view, sampler).empty(), "GPU layer image binding failed");
        const char* path = batched ? "batch" : "reference";
        std::uint64_t frame = 1;
        // GPU-versus-CPU error of one scene, with both images kept as artifacts.
        const auto compare = [&](const UiDrawList& list, float scale, const std::string& name) {
            const auto extent = *capture_extent({32, 32}, scale).value;
            const auto expected = cpu.capture({0, {32, 32}, scale, extent, &list});
            check(bool(expected), "CPU layer capture rejected");
            const auto atlas = prepare_glyph_atlas(list, cache, scale, {10});
            check(bool(atlas), "Layer atlas failed");
            host.upload_atlas(*atlas.value);
            for (std::size_t i = 0; i < atlas.value->pages.size(); ++i)
                check(gpu.bind_image(atlas.value->pages[i].image, host.atlas_images[i].view, sampler).empty(),
                      "Layer atlas binding failed");
            host.resize({extent.width, extent.height});
            host.begin(gpu);
            const auto diagnostics = gpu.submit({frame, {32, 32}, scale}, atlas.value->draw_list);
            for (const auto& d : diagnostics) std::cerr << d.code << ' ' << d.path << ' ' << d.message << '\n';
            check(diagnostics.empty(), "GPU layer submission rejected");
            const auto layers = gpu.submission_stats().layers;
            const auto actual = host.finish((name + ".ppm").c_str());
            std::ofstream file(artifact_directory() / (name + "-cpu.ppm"), std::ios::binary);
            file << "P6\n" << extent.width << ' ' << extent.height << "\n255\n";
            for (std::size_t i = 0; i < expected.value->pixels.size(); i += 4)
                file.write(reinterpret_cast<const char*>(expected.value->pixels.data() + i), 3);
            gpu.retire(frame++);
            for (const auto& page : atlas.value->pages) check(gpu.unbind_image(page.image).empty(), "Atlas unbind");
            host.clear_atlas();
            return std::pair{max_difference(actual, expected.value->pixels), layers};
        };
        for (float scale : {1.0f, 1.25f, 1.5f, 2.0f}) {
            const auto suffix = std::string(path) + "-" + std::to_string(capture_extent({32, 32}, scale).value->width);
            const auto [layered, layers] = compare(scene, scale, "layer-" + suffix);
            const auto [baseline, none] = compare(flat, scale, "layer-flat-" + suffix);
            std::cout << "Layer comparison path=" << path << " scale=" << scale << " max linear error=" << layered
                      << " (same content without layers: " << baseline << ")\n";
            check(layers == 3 && none == 0, "Every visible layer must record its own pass");
            // The primitives themselves differ by up to a few steps on this mixed content; composition through
            // half-float surfaces may add at most one more.
            check(layered <= 3.0 / 255 && layered <= baseline + 1.0 / 255,
                  "GPU layers differ from the CPU scalar reference beyond their content's own difference");
            const auto [shaped, clip_layers] = compare(clipped, scale, "layer-clip-" + suffix);
            std::cout << "Layer clip comparison path=" << path << " scale=" << scale << " max linear error=" << shaped
                      << '\n';
            check(clip_layers == 2 && shaped <= 3.0 / 255,
                  "GPU layer clips differ from the CPU scalar reference beyond 3/255");
            const auto [faded, mask_layers] = compare(masked, scale, "layer-mask-" + suffix);
            std::cout << "Layer mask comparison path=" << path << " scale=" << scale << " max linear error=" << faded
                      << '\n';
            check(mask_layers == 3 && faded <= 3.0 / 255,
                  "GPU layer masks differ from the CPU scalar reference beyond 3/255");
            const auto [colored, matrix_layers] = compare(recolored, scale, "layer-matrix-" + suffix);
            std::cout << "Layer color matrix comparison path=" << path << " scale=" << scale
                      << " max linear error=" << colored << '\n';
            check(matrix_layers == 4 && colored <= 3.0 / 255,
                  "GPU layer color matrices differ from the CPU scalar reference beyond 3/255");
        }
        // A one-command layer composes like that command at the layer's opacity.
        const auto render = [&](const UiDrawList& list, const char* name) {
            host.begin(gpu);
            const auto diagnostics = gpu.submit({frame, {32, 32}, 2}, list);
            check(diagnostics.empty(), (std::string("Layer scene rejected: ") + name).c_str());
            auto pixels = host.finish((std::string("layer-") + name + "-" + path + ".ppm").c_str());
            gpu.retire(frame++);
            return pixels;
        };
        const DrawRect blue{{{3.125f, 5.375f}, {20.5f, 11.25f}}, {.1f, .4f, .8f, 1}, 4, {}, FillShape::rectangle, true};
        auto faded = blue;
        faded.color.a = .5f;
        const auto single = render({{backdrop, PushLayer{.5f}, blue, PopLayer{}}}, "single"),
                   direct = render({{backdrop, faded}}, "single-direct");
        int steps = 0;
        for (std::size_t i = 0; i < single.size(); ++i) steps = std::max(steps, std::abs(single[i] - direct[i]));
        check(steps <= 1, "A single-command layer must match direct alpha within one encoded step");
        // Fully clipped layers record no pass and compose nothing.
        const auto plain = render({{backdrop}}, "empty-expected");
        check(max_difference(render({{backdrop, PushClip{{{40, 0}, {4, 4}}}, PushLayer{}, blue, PopLayer{}, PopClip{},
                                      PushLayer{}, PopLayer{}}},
                                    "empty"),
                             plain) == 0 &&
                  gpu.submission_stats().layers == 0,
              "Layers without visible content must record no pass");

        // Rejections are atomic and explain the missing capability or capacity.
        host.begin(gpu);
        gpu.set_target({host.commands, host.extent});
        const UiDrawList one{{PushLayer{}, blue, PopLayer{}}};
        check(has(gpu.submit({frame, {32, 32}, 2}, one), "invalid_target", "/target/layers"),
              "Layers without a layer command buffer must reject");
        gpu.set_target({host.commands, host.extent, host.layer_commands});
        const UiDrawList blurred{{PushLayer{1, LayerBackdropBlur{blue.rect, 4}}, blue, PopLayer{}}};
        check(has(gpu.submit({frame, {32, 32}, 2}, blurred), "unsupported_command", "/commands/0/backdrop_blur") &&
                  gpu.submission_stats().layers == 0,
              "Backdrop blur without the backdrop shader must reject before recording");
        UiDrawList many{{backdrop}};
        for (std::size_t i = 0; i <= max_vulkan_layers; ++i)
            many.commands.insert(many.commands.end(), {PushLayer{}, blue, PopLayer{}});
        check(has(gpu.submit({frame, {32, 32}, 2}, many), "layer_limit", "/commands"),
              "More than max_vulkan_layers layers per submission must reject");
        many.commands.resize(many.commands.size() - 3);
        check(gpu.submit({frame, {32, 32}, 2}, many).empty() && gpu.submission_stats().layers == max_vulkan_layers,
              "Sixteen layers fit one submission");
        // Every surface now belongs to an unretired frame.
        const auto pending = gpu.pending_uploads();
        const auto held = gpu.submission_stats();
        // Each surface holds at least one 64x64 image of four half floats.
        check(held.render_passes == max_vulkan_layers && held.surfaces == max_vulkan_layers &&
                  held.surface_bytes >= std::uint64_t(max_vulkan_layers) * 64 * 64 * 8,
              "Layer passes, surfaces and their memory must be counted");
        check(has(gpu.submit({frame + 1, {32, 32}, 2}, one), "layer_limit", "/commands") &&
                  gpu.pending_uploads() == pending && gpu.submission_stats().layers == max_vulkan_layers,
              "Layers must not reuse surfaces of unretired frames");
        host.finish((std::string("layer-many-") + path + ".ppm").c_str());
        gpu.retire(frame++);
        // Retired surfaces are reused, including after a resize to a smaller target.
        check(max_difference(render(many, "many-again"), render(many, "many-repeat")) == 0,
              "Reused layer surfaces must reproduce the frame");
        host.resize({16, 16});
        host.begin(gpu);
        check(gpu.submit({frame, {16, 16}, 1}, one).empty() && gpu.submission_stats().layers == 1,
              "Layers reuse retired surfaces after resize");
        check(gpu.submission_stats().render_passes == 1 && gpu.submission_stats().surfaces == held.surfaces &&
                  gpu.submission_stats().surface_bytes == held.surface_bytes,
              "Retired surfaces stay held, and counted, beyond what a submission uses");
        host.finish("layer-resized.ppm");
        gpu.retire(frame++);
        host.resize({64, 64});
        host.begin(gpu);
        check(gpu.submit({frame, {32, 32}, 2}, one).empty() && gpu.submission_stats().layers == 1,
              "Layers replace surfaces that no longer fit");
        host.finish("layer-grown.ppm");
        gpu.retire(frame++);
        check(gpu.unbind_image({1}).empty(), "Layer image unbind");
    }
}

// VulkanContext::max_surface_bytes bounds the surfaces of layers and blurs.
void surface_budget_fixtures(Host& host) {
    using namespace kumihimo;
    const auto vertex = shader("primitive.vertex.spv"), fragment = shader("primitive.fragment.spv"),
               image = shader("primitive.image.spv"), backdrop = shader("primitive.backdrop.spv");
    const DrawRect ground{{{0, 0}, {64, 64}}, {.9f, .8f, .7f, 1}};
    const DrawRect small{{{2, 3}, {20, 11}}, {.1f, .4f, .8f, 1}, 4, {}, FillShape::rectangle, true};
    const DrawRect large{{{1, 1}, {62, 62}}, {.7f, .2f, .3f, 1}, 9, {}, FillShape::rectangle, true};
    const auto layers = [&](std::initializer_list<DrawRect> rects) {
        UiDrawList list{{ground}};
        for (const auto& rect : rects) list.commands.insert(list.commands.end(), {PushLayer{.5f}, rect, PopLayer{}});
        return list;
    };
    const auto none = layers({}), one = layers({small}), two = layers({small, small}),
               three = layers({small, small, small}), big = layers({large});
    host.resize({128, 128});
    std::uint64_t frame = 1;
    const auto renderer = [&](std::uint64_t budget) {
        frame = 1;
        VulkanContext context{host.physical, host.device, host.pass, VK_FORMAT_R8G8B8A8_SRGB,
                              vertex,        fragment,    image,     1};
        context.backdrop_spirv = backdrop;
        context.max_surface_bytes = budget;
        return std::make_unique<VulkanRenderer>(context);
    };
    const auto draw = [&](VulkanRenderer& gpu, const UiDrawList& list, const char* name) {
        host.begin(gpu);
        check(gpu.submit({frame, {64, 64}, 2}, list).empty(), (std::string("Budget scene rejected: ") + name).c_str());
        auto pixels = host.finish((std::string("budget-") + name + ".ppm").c_str());
        gpu.retire(frame++);
        return pixels;
    };
    const auto says = [](const std::vector<Diagnostic>& errors, const char* text) {
        return errors.size() == 1 && errors[0].code == "layer_limit" && errors[0].path == "/commands" &&
               errors[0].message.find(text) != std::string::npos;
    };
    auto free = renderer(default_vulkan_surface_bytes);
    const auto two_pixels = draw(*free, two, "two-expected");
    check(free->submission_stats().used_surface_bytes == free->submission_stats().surface_bytes,
          "A first submission uses every surface it created");
    const auto small_bytes = free->submission_stats().surface_bytes / 2;
    const auto big_pixels = draw(*free, big, "big-expected");
    const auto big_bytes = free->submission_stats().used_surface_bytes;
    check(big_bytes >= 2 * small_bytes && free->submission_stats().surfaces == 3 &&
              free->submission_stats().surface_bytes == 2 * small_bytes + big_bytes,
          "Used surfaces are told from those kept for reuse");
    free.reset();

    // Exactly the budget fits. One surface more rejects without recording or changing anything.
    auto gpu = renderer(2 * small_bytes);
    host.begin(*gpu);
    check(gpu->submit({frame, {64, 64}, 2}, two).empty(), "Surfaces that equal the budget fit");
    const auto accepted = gpu->submission_stats();
    const auto unchanged = [&] {
        const auto stats = gpu->submission_stats();
        return stats.layers == 2 && stats.surfaces == 2 && stats.surface_bytes == accepted.surface_bytes &&
               gpu->pending_uploads() == 0;
    };
    check(says(gpu->submit({frame + 1, {64, 64}, 2}, three), "more than VulkanContext::max_surface_bytes") &&
              unchanged(),
          "More surfaces than the budget reject atomically");
    check(says(gpu->submit({frame + 1, {64, 64}, 2}, one), "retire completed frames first") && unchanged(),
          "Surfaces of unretired frames count against the budget");
    check(host.finish("budget-rejected.ppm") == two_pixels, "Rejected submissions keep the accepted drawing");
    gpu->retire(frame++);
    check(draw(*gpu, two, "two-after") == two_pixels && gpu->submission_stats().surface_bytes == 2 * small_bytes,
          "Retiring the frame frees its surfaces for the next one");
    host.begin(*gpu);
    UiDrawList blurred{{ground, PushLayer{1, LayerBackdropBlur{small.rect, 4}}, small, PopLayer{}}};
    check(says(gpu->submit({frame, {64, 64}, 2}, blurred), "more than VulkanContext::max_surface_bytes"),
          "A blur's two surfaces count beside its layer's");
    host.finish("budget-blur.ppm");
    gpu.reset();

    // A kept surface gives way to what a submission needs, also when reusing it would be what exceeds the budget.
    gpu = renderer(big_bytes);
    check(draw(*gpu, big, "big") == big_pixels, "A large surface fits its budget");
    check(draw(*gpu, two, "two-small") == two_pixels && gpu->submission_stats().surfaces == 2 &&
              gpu->submission_stats().surface_bytes == 2 * small_bytes,
          "Smaller surfaces replace a larger one that leaves them no room");
    check(draw(*gpu, big, "big-again") == big_pixels && gpu->submission_stats().surfaces == 1 &&
              gpu->submission_stats().surface_bytes == big_bytes,
          "A larger surface replaces the smaller ones");
    gpu.reset();

    gpu = renderer(0);
    host.begin(*gpu);
    check(says(gpu->submit({frame, {64, 64}, 2}, one), "more than VulkanContext::max_surface_bytes") &&
              gpu->submit({frame, {64, 64}, 2}, none).empty(),
          "A zero budget draws only lists without layers");
    host.finish("budget-zero.ppm");
    gpu->retire(frame++);
}

// Layer effects (effect-v1): an effect that moves nothing must reproduce the layer it redraws between everything else a
// layer does, and one that moves it the same content drawn elsewhere; a probe reports the ABI's inputs. The region,
// what repeats past a clip, the shared surface, the fallback, registration and rejection are explicit.
void layer_effect_fixtures(Host& host) {
    using namespace kumihimo;
    using Kind = ProceduralValueKind;
    const auto vertex = shader("primitive.vertex.spv"), fragment = shader("primitive.fragment.spv"),
               image = shader("primitive.image.spv"), batch = shader("primitive.batch.spv"),
               backdrop = shader("primitive.backdrop.spv"), shift = shader("effect.shift.spv"),
               probe = shader("effect.probe.spv");
    const auto shift_kinds = parameters("effect.shift.parameters.json"),
               probe_kinds = parameters("effect.probe.parameters.json");
    check(shift_kinds == ShaderParameters{ShaderProfile::effect_v1, {{"offset", Kind::point}}} &&
              probe_kinds == ShaderParameters{ShaderProfile::effect_v1,
                                              {{"what", Kind::number}, {"point", Kind::point}, {"color", Kind::color}}},
          "Effect manifests preserve reflected order");
    const auto difference = [](const std::vector<std::uint8_t>& a, const std::vector<std::uint8_t>& b) {
        check(a.size() == b.size(), "Effect comparison sizes differ");
        int result = 0;
        for (std::size_t i = 0; i < a.size(); ++i) result = std::max(result, std::abs(int(a[i]) - int(b[i])));
        return result;
    };
    const Rect box{{6, 5}, {20, 18}};
    const auto moved = [&](Point offset, float reach = 0, Rect rect = Rect{{6, 5}, {20, 18}}) {
        LayerEffect request{"test.shift", {offset}};
        request.reach = reach;
        return LayerEffectPass{request, rect, {}};
    };
    // The same list without its effects.
    const auto without = [](UiDrawList list) {
        for (auto& command : list.commands)
            if (auto* layer = std::get_if<PushLayer>(&command)) layer->effect.reset();
        return list;
    };
    UiDrawList ground{{DrawRect{{{0, 0}, {32, 32}}, {.9f, .85f, .7f, 1}}}};
    for (int x = 0; x < 32; x += 4) ground.commands.push_back(DrawRect{{{float(x), 0}, {2, 32}}, {.1f, .3f, .7f, 1}});
    const auto scene = [&](std::initializer_list<DrawCommand> commands) {
        auto list = ground;
        list.commands.insert(list.commands.end(), commands);
        return list;
    };
    const DrawRect tint{box, {.9f, .2f, .1f, .6f}, 5, {}, FillShape::rectangle, true};
    const DrawRect chip{{{10.3f, 9.2f}, {6.4f, 7.1f}}, {.1f, .6f, .3f, 1}, 2, {}, FillShape::rectangle, true};
    const auto layer = [&](LayerEffectPass effect, float opacity = 1) {
        PushLayer made{opacity};
        made.effect = std::move(effect);
        return made;
    };
    auto shaped = layer(moved({0, 0}, 4), .8f);
    shaped.clip = LayerClip{{{8.3f, 6.2f}, {15.1f, 12.4f}}, 5};
    shaped.mask = LayerMask{box, LinearGradient{{0, 0}, {1, .5f}, {0, 0, 0, 1}, {0, 0, 0, .3f}}};
    shaped.color_matrix = ColorMatrix::saturation(.4f);
    auto soft = shaped;
    soft.blur = 2.6f;
    auto frosted = layer(moved({0, 0}, 12), .9f);
    frosted.backdrop_blur = LayerBackdropBlur{box, 3, 4};
    auto hosting = layer(moved({0, 0}, 8));
    PushLayer inner{1, LayerBackdropBlur{{{9, 8}, {12, 9}}, 2}};
    inner.effect = moved({0, 0}, 8);
    struct Scene {
        const char* name;
        UiDrawList list;
        std::uint64_t layers, effects, passes;
    };
    const std::vector<Scene> scenes{
        {"alone", scene({layer(moved({0, 0}), .7f), tint, chip, PopLayer{}}), 1, 1, 2},
        {"shaped", scene({shaped, tint, chip, PopLayer{}}), 1, 1, 2},
        {"blurred", scene({soft, tint, chip, PopLayer{}}), 1, 1, 4},
        {"clipped", scene({PushClip{{{9.25f, 3.5f}, {12.5f, 13}}}, soft, tint, chip, PopLayer{}, PopClip{}}), 1, 1, 4},
        {"frosted", scene({frosted, tint, chip, PopLayer{}}), 1, 1, 4},
        // An effect around another over a backdrop: the outer layer's pass is interrupted while it paints into the
        // shared surface that its child used before it.
        {"nested", scene({hosting, tint, inner, chip, PopLayer{}, PopLayer{}}), 2, 2, 6},
        {"turned",
         scene({PushTransform{{.8253356f, .5646425f, -.5646425f, .8253356f, 14.3f, 2.2f}},
                layer(moved({0, 0}, 3, {{2, 2}, {14, 10}}), .9f),
                DrawRect{{{1, 1}, {16, 12}}, {.9f, .2f, .1f, .6f}, 3, {}, FillShape::rectangle, true}, PopLayer{},
                PopTransform{}}),
         1, 1, 2},
    };
    for (bool batched : {false, true}) {
        VulkanContext context{host.physical, host.device, host.pass, VK_FORMAT_R8G8B8A8_SRGB,
                              vertex,        fragment,    image,     1};
        if (batched) context.batch_vertex_spirv = batch;
        context.backdrop_spirv = backdrop;
        VulkanRenderer gpu(context);
        const std::string path = batched ? "batch" : "reference";
        check(has(gpu.register_layer_effect({"", shift, shift_kinds}), "invalid_identifier", "/shader") &&
                  has(gpu.register_layer_effect({"test.shift", vertex, shift_kinds}), "effect_abi", "/fragment_spirv"),
              "An effect needs an identity and its own entry point");
        const auto sampling = gpu.register_layer_effect({"test.shift", image, shift_kinds});
        check(has(sampling, "effect_abi", "/fragment_spirv") &&
                  sampling.front().message.find("does not permit samplers") != std::string::npos,
              "Sampling artifacts are outside effect-v1");
        check(has(gpu.register_procedural_fill({"test.shift", shift, {ShaderProfile::fill_v1, {}}}), "procedural_abi",
                  "/fragment_spirv") &&
                  has(gpu.register_layer_effect({"test.shift", shift, {ShaderProfile::fill_v1, {}}}), "effect_abi",
                      "/declaration/profile"),
              "Effects and fills do not stand in for each other");
        check(has(gpu.register_layer_effect({"test.shift", shift, manifest_file("effect.probe.parameters.json")}),
                  "shader_artifact_mismatch", "/declaration/artifact/sha256") &&
                  has(gpu.unregister_layer_effect("test.shift"), "unknown_shader", "/shader") &&
                  !gpu.layer_effect_parameters("test.shift"),
              "Rejected registrations register nothing");
        CompiledShader compiled{"", "", {probe.begin(), probe.end()}, {}, {}, "test.probe", probe_kinds};
        auto combined = compiled;
        combined.fill = "test.fill";
        check(has(gpu.register_shader(combined), "unsupported_combination", "/shader"),
              "An effect combines with no fill");
        check(gpu.register_layer_effect({"test.shift", shift, shift_kinds}).empty() &&
                  gpu.register_shader(compiled).empty() && gpu.layer_effect_parameters("test.shift") == shift_kinds &&
                  gpu.layer_effect_parameters("test.probe") == probe_kinds &&
                  !gpu.procedural_fill_parameters("test.probe"),
              "Effects register in their own identity space, alone or from a set");

        std::uint64_t frame = 1;
        const auto render = [&](const UiDrawList& list, float scale, const std::string& name) {
            const auto extent = *capture_extent({32, 32}, scale).value;
            host.resize({extent.width, extent.height});
            host.begin(gpu);
            check(gpu.submit({frame, {32, 32}, scale}, list).empty(), ("Effect scene rejected: " + name).c_str());
            auto pixels =
                host.finish(("effect-" + name + "-" + path + "-" + std::to_string(extent.width) + ".ppm").c_str());
            gpu.retire(frame++);
            return pixels;
        };
        for (float scale : {1.0f, 1.25f, 1.5f, 2.0f}) {
            for (const auto& [name, list, layers, effects, passes] : scenes) {
                const auto actual = render(list, scale, name);
                const auto stats = gpu.submission_stats();
                check(stats.layers == layers && stats.layer_effects == effects && stats.layer_effect_fallbacks == 0 &&
                          stats.render_passes == passes,
                      (std::string("An effect adds one pass: ") + name).c_str());
                // The turned scene's paint reaches past its region only where a pixel's corner does.
                check(difference(actual, render(without(list), scale, std::string(name) + "-expected")) == 0,
                      (std::string("An effect that moves nothing must keep its layer: ") + name).c_str());
            }
            // Whole device pixels at every scale, and the same directions under a quarter turn.
            const Affine2D away{1, 0, 0, 1, -4, 8};
            const auto shifted = render(scene({layer(moved({4, -8}, 9)), tint, chip, PopLayer{}}), scale, "shifted");
            check(difference(shifted, render(scene({PushClip{{{-3, -4}, {38, 36}}}, PushLayer{}, PushTransform{away},
                                                    tint, chip, PopTransform{}, PopLayer{}, PopClip{}}),
                                             scale, "shifted-expected")) <= 1,
                  "An effect reads the layer at logical offsets");
            const Affine2D quarter{0, 1, -1, 0, 28, 2};
            check(difference(render(scene({PushTransform{quarter}, layer(moved({4, -8}, 9)), tint, chip, PopLayer{},
                                           PopTransform{}}),
                                    scale, "quarter"),
                             render(scene({PushTransform{quarter}, PushLayer{}, PushTransform{away}, tint, chip,
                                           PopTransform{}, PopLayer{}, PopTransform{}}),
                                    scale, "quarter-expected")) <= 1,
                  "Offsets turn with the box");
            // The probe over the box widened by 4 units; its result covers that region and nothing else.
            const auto probed = [&](float what, float time = 0) {
                LayerEffect request{"test.probe", {what, Point{.25f, .625f}, Color{.8f, .4f, .2f, .5f}}};
                request.time = time;
                request.reach = 4;
                return render({{layer({request, box, {}}), chip, PopLayer{}}}, scale,
                              "probe-" + std::to_string(int(what)));
            };
            const auto width = unsigned(32 * scale);
            const auto rgb = [](std::array<double, 3> linear) {
                std::array<int, 4> result{0, 0, 0, 255};
                for (int c = 0; c < 3; ++c) result[c] = int(std::lround(srgb_encode(linear[c]) * 255));
                return result;
            };
            const auto positions = probed(0, 3.25f);
            const auto first_x = unsigned(std::floor(2 * scale)), last_x = unsigned(std::ceil(30 * scale)) - 1,
                       first_y = unsigned(std::floor(1 * scale)), last_y = unsigned(std::ceil(27 * scale)) - 1;
            for (const auto x : {first_x, width / 2, last_x})
                for (const auto y : {first_y, width / 2, last_y})
                    pixel(positions, width, x, y,
                          rgb({((x + .5) / scale - 6 + 16) / 64, ((y + .5) / scale - 5 + 16) / 64, .25}),
                          "Effect positions and time");
            for (const auto [x, y] : {std::pair{first_x - 1, width / 2},
                                      {last_x + 1, width / 2},
                                      {width / 2, first_y - 1},
                                      {width / 2, last_y + 1}})
                pixel(positions, width, x, y, {0, 0, 0, 255}, "An effect draws its region alone");
            pixel(probed(1), width, width / 2, width / 2, rgb({20 / 64., 18 / 64., scale / 4.}),
                  "Effect size and device scale");
            pixel(probed(2), width, width / 2, width / 2, rgb({4 / 64., .25, .625}), "Effect reach and point");
            // Linear light, and no channel above the alpha of a premultiplied result.
            const auto linear = [](double c) { return std::pow((c + .055) / 1.055, 2.4); };
            pixel(probed(3), width, width / 2, width / 2, rgb({.5, linear(.4), linear(.2)}), "Effect color and clamp");
        }
        // What the layer paints outside the region is cut, before the effect reads it.
        const Rect small{{10, 9}, {8, 6}};
        check(difference(render(scene({layer(moved({0, 0}, 2, small)), tint, PopLayer{}}), 2, "cut"),
                         render(scene({PushClip{{{8, 7}, {12, 10}}}, PushLayer{}, tint, PopLayer{}, PopClip{}}), 2,
                                "cut-expected")) == 0,
              "An effect cuts its layer at its region");
        const auto before = render(ground, 2, "empty-expected");
        LayerEffect flood{"test.probe", {3.f, Point{}, Color{1, 1, 1, 1}}};
        check(difference(render(scene({layer({flood, small, {}}), PopLayer{}}), 2, "empty"), before) == 0 &&
                  difference(
                      render(scene({layer({flood, small, {}}), DrawRect{{{0, 0}, {4, 4}}, {1, 0, 0, 1}}, PopLayer{}}),
                             2, "elsewhere"),
                      before) == 0,
              "Nothing painted in the region composes nothing");
        // Past the clip its last pixels repeat, on every side.
        const Rect pane{{4, 4}, {16, 16}};
        const DrawRect left{{{0, 0}, {5, 32}}, {1, 0, 0, 1}}, right{{{5, 0}, {27, 32}}, {0, 0, 1, 1}};
        const auto past = [&](float x) {
            return render({{PushClip{pane}, layer(moved({x, x}, 0, pane)), left, right, PopLayer{}, PopClip{}}}, 1,
                          "past");
        };
        const auto repeated = past(-100), forth = past(1e30f);
        for (const unsigned at : {4u, 11u, 19u}) {
            pixel(repeated, 32, at, at, {255, 0, 0, 255}, "Pixels before the clip repeat its first");
            pixel(forth, 32, at, at, {0, 0, 255, 255}, "Pixels past the clip repeat its last");
        }
        // A backend without the shader composes the layer as it was painted.
        auto missing = scenes.front().list;
        for (auto& command : missing.commands)
            if (auto* pushed = std::get_if<PushLayer>(&command)) pushed->effect->request.shader = "test.missing";
        check(difference(render(missing, 2, "fallback"), render(without(missing), 2, "fallback-expected")) == 0,
              "An unregistered effect keeps its layer");
        render(missing, 2, "fallback");
        check(gpu.submission_stats().layer_effect_fallbacks == 1 && gpu.submission_stats().layer_effects == 0 &&
                  gpu.submission_stats().render_passes == 1,
              "A fallback is counted and costs no pass");
        render(scene({layer(moved({0, 0}), 0), chip, PopLayer{}}), 1, "invisible");
        check(gpu.submission_stats().layer_effect_fallbacks == 0 && gpu.submission_stats().layer_effects == 0,
              "An invisible layer runs no effect");

        // Fifteen layers with effects or blurs share one more surface.
        auto many = ground;
        for (int i = 0; i < 15; ++i) {
            auto pushed = layer(moved({1, 0}, 2));
            if (i % 2) pushed.blur = 1;
            many.commands.insert(many.commands.end(), {pushed, chip, PopLayer{}});
        }
        render(many, 1, "many");
        check(gpu.submission_stats().layer_effects == 15 && gpu.submission_stats().layer_blurs == 7 &&
                  gpu.submission_stats().surfaces <= max_vulkan_layers,
              "Layers with effects must share their scratch surface");
        many.commands.insert(many.commands.end(), {layer(moved({1, 0})), chip, PopLayer{}});
        host.resize({32, 32});
        host.begin(gpu);
        const auto pending = gpu.pending_uploads();
        check(has(gpu.submit({frame, {32, 32}, 1}, many), "layer_limit", "/commands"),
              "The shared surface counts toward the limit");
        const auto rejected = [&](LayerEffectPass effect, const char* code, const char* where) {
            const auto errors = gpu.submit({frame, {32, 32}, 1}, {{layer(std::move(effect)), chip, PopLayer{}}});
            return has(errors, code, std::string("/commands/0/effect") + where) && gpu.pending_uploads() == pending;
        };
        auto wrong = moved({0, 0});
        wrong.request.parameters = {1.f};
        check(rejected(wrong, "effect_parameter_mismatch", "/parameters/0"), "An effect's parameters are typed");
        wrong.request.parameters.clear();
        wrong.request.named_parameters = NamedShaderParameters{{"offsets", Point{}}};
        check(!gpu.submit({frame, {32, 32}, 1}, {{layer(wrong), chip, PopLayer{}}}).empty(),
              "An effect's named parameters are checked");
        auto far = moved({0, 0});
        far.rect = {{3e38f, 0}, {3e38f, 4}};
        check(!gpu.submit({frame, {32, 32}, 1}, {{layer(far), chip, PopLayer{}}}).empty(),
              "Unrepresentable effect boxes reject");

        // An effect in flight is replaced at once and its pipeline stays until the frame retires.
        check(gpu.submit({frame, {32, 32}, 1}, scenes.front().list).empty(), "Effect submission rejected");
        host.finish(("effect-retire-" + path + ".ppm").c_str());
        check(gpu.register_layer_effect({"test.shift", shift, shift_kinds}).empty() && gpu.retiring_shaders() == 1 &&
                  gpu.unregister_layer_effect("test.shift").empty() && gpu.retiring_shaders() == 1,
              "An effect in flight keeps its pipeline for the frame");
        gpu.retire(frame++);
        check(gpu.retiring_shaders() == 0, "Retiring the frame must release its replaced pipeline");
        for (std::size_t i = 1; i < max_vulkan_layer_effects; ++i)
            check(gpu.register_layer_effect({"test.filler" + std::to_string(i), shift, shift_kinds}).empty(), "Filler");
        check(has(gpu.register_layer_effect({"test.shift", shift, shift_kinds}), "layer_effect_limit", "/shader"),
              "Effects have their own capacity");
    }
}
void path_fixtures(Host& host) {
    using namespace kumihimo;
    CpuFrameCapture cpu;
    const auto vertex = shader("primitive.vertex.spv"), fragment = shader("primitive.fragment.spv"),
               image = shader("primitive.image.spv"), batch = shader("primitive.batch.spv");
    const auto path = [](const char* data) {
        auto parsed = parse_svg_path(data);
        check(bool(parsed), "Fixture path data must parse");
        return *parsed.value;
    };
    const auto ring = path("M12 2a10 10 0 1 0 .01 0zM12 6a6 6 0 1 1-.01 0z");
    const auto star = path("M12 1l3 9h9l-7 6 3 9-8-6-8 6 3-9-7-6h9z");
    const auto squiggle = path("M2 12c4-10 6 10 10 0s6 10 10 0");
    const auto zigzag = path("M3 20l5-14 5 14 5-14 4 10");
    const auto dots = path("M4 4zM10 4h0M16 4z");
    // An irrational rotation keeps samples off most edges, where float and double evaluations could disagree.
    const Affine2D rotated{.8253356f, .5646425f, -.5646425f, .8253356f, 14.3f, -4.1f};
    const DrawRect backdrop{{{0, 0}, {48, 48}}, {.92f, .9f, .85f, 1}};
    // Gradients run along, across and beyond their paths, with a hard edge and a translucent stop.
    const PathGradient warm{
        {3, 4}, {20, 18}, {{0, {.9f, .2f, .1f, 1}}, {.6f, {1, .8f, .2f, 1}}, {1, {.2f, .1f, .4f, 1}}}};
    const PathGradient cool{{2, 0},
                            {24, 6},
                            {{.1f, {.1f, .8f, .9f, 1}},
                             {.5f, {.2f, .3f, .9f, .4f}},
                             {.5f, {.9f, .9f, .2f, 1}},
                             {.9f, {.1f, .4f, .1f, .8f}}}};
    const auto shaded = [&](const VectorPath& shape, const PathGradient& gradient) {
        PathFill fill{{}, FillRule::even_odd};
        fill.gradient = gradient;
        return DrawPath{shape, fill, {}};
    };
    const auto traced = [&](const VectorPath& shape, const PathGradient& gradient, float width) {
        PathStroke stroke{{}, width, StrokeCap::round, StrokeJoin::round};
        stroke.gradient = gradient;
        return DrawPath{shape, {}, stroke};
    };
    const UiDrawList scene{{
        backdrop,
        PushTransform{{1, 0, 0, 1, 24.6f, 23.7f}},
        shaded(ring, warm),
        traced(squiggle, cool, 3.1f),
        PopTransform{},
        PushTransform{{.5f, .1f, -.2f, .6f, 5.2f, 30.4f}},
        shaded(star, cool),
        traced(star, warm, 2.3f),
        PopTransform{},
        DrawPath{ring, PathFill{{.1f, .3f, .8f, 1}, FillRule::even_odd}, {}},
        DrawPath{star, PathFill{{.9f, .6f, .1f, .8f}},
                 PathStroke{{.2f, .1f, .1f, 1}, 1.3f, StrokeCap::butt, StrokeJoin::miter, 4}},
        PushTransform{{1, 0, 0, 1, 22.37f, 1.13f}},
        DrawPath{squiggle, {}, PathStroke{{.1f, .6f, .3f, 1}, 2.5f, StrokeCap::round, StrokeJoin::round}},
        DrawPath{zigzag, {}, PathStroke{{.6f, .1f, .5f, .7f}, 1.7f, StrokeCap::square, StrokeJoin::bevel}},
        DrawPath{dots, {}, PathStroke{{0, 0, 0, 1}, 2.2f, StrokeCap::round}},
        PopTransform{},
        PushClip{{{3.25f, 24.5f}, {40.5f, 21.25f}}},
        PushTransform{rotated},
        DrawPath{star, PathFill{{.3f, .7f, .9f, 1}},
                 PathStroke{{.1f, .1f, .3f, .6f}, 1.1f, StrokeCap::butt, StrokeJoin::round}},
        PopTransform{},
        PushLayer{.55f},
        PushTransform{{.7f, 0, .35f, 1.2f, 18.6f, 22.8f}},
        shaded(star, warm),
        traced(zigzag, cool, 1.4f),
        DrawPath{ring, PathFill{{.8f, .2f, .2f, 1}}, PathStroke{{.1f, .1f, .1f, 1}, 1.6f}},
        PopTransform{},
        PopLayer{},
        PopClip{},
    }};
    for (bool batched : {false, true}) {
        VulkanContext context{host.physical, host.device, host.pass, VK_FORMAT_R8G8B8A8_SRGB,
                              vertex,        fragment,    image,     8};
        if (batched) context.batch_vertex_spirv = batch;
        VulkanRenderer gpu(context);
        const char* pipeline = batched ? "batch" : "reference";
        std::uint64_t frame = 1;
        for (float scale : {1.0f, 1.25f, 1.5f, 2.0f}) {
            const auto extent = *capture_extent({48, 48}, scale).value;
            const auto expected = cpu.capture({0, {48, 48}, scale, extent, &scene});
            check(bool(expected), "CPU path capture rejected");
            host.resize({extent.width, extent.height});
            host.begin(gpu);
            const auto diagnostics = gpu.submit({frame, {48, 48}, scale}, scene);
            for (const auto& d : diagnostics) std::cerr << d.code << ' ' << d.path << ' ' << d.message << '\n';
            check(diagnostics.empty(), "GPU path submission rejected");
            const auto stats = gpu.submission_stats();
            const auto name = std::string("path-") + pipeline + "-" + std::to_string(extent.width);
            const auto actual = host.finish((name + ".ppm").c_str());
            gpu.retire(frame++);
            std::ofstream file(artifact_directory() / (name + "-cpu.ppm"), std::ios::binary);
            file << "P6\n" << extent.width << ' ' << extent.height << "\n255\n";
            for (std::size_t i = 0; i < expected.value->pixels.size(); i += 4)
                file.write(reinterpret_cast<const char*>(expected.value->pixels.data() + i), 3);
            // Both renderers count the same samples (the shared device edges make the shader's single-precision
            // comparisons exact), so pixels differ only by blending rounding: up to two encoded steps where
            // translucent paints stack and the half-float layer composes. A sample decided differently would move
            // its pixel by a sixteenth of the paint, several steps here.
            int largest = 0;
            std::size_t flipped = 0;
            for (std::size_t i = 0; i < actual.size(); i += 4) {
                int steps = 0;
                for (std::size_t c = 0; c < 4; ++c)
                    steps = std::max(steps, std::abs(int(actual[i + c]) - int(expected.value->pixels[i + c])));
                largest = std::max(largest, steps);
                if (steps > 2) {
                    ++flipped;
                    std::cerr << name << " pixel " << i / 4 % extent.width << ',' << i / 4 / extent.width
                              << " differs by " << steps << " steps\n";
                }
            }
            std::cout << "Path comparison path=" << pipeline << " scale=" << scale << " tiles=" << stats.path_tiles
                      << " largest step difference=" << largest << " pixels beyond two steps=" << flipped << '\n';
            check(flipped == 0,
                  "GPU paths must cover the CPU reference's samples, differing only by blending rounding");
            check(stats.path_tiles > 0 && stats.layers == 1 && stats.render_passes == 1,
                  "Path tiles must be drawn and counted");
        }
        // Rejections are atomic: nothing is recorded or retained.
        host.resize({48, 48});
        host.begin(gpu);
        const auto pending = gpu.pending_uploads();
        check(has(gpu.submit({frame, {48, 48}, 1},
                             {{backdrop, PushTransform{{1e30f, 0, 0, 1e30f, 0, 0}},
                               DrawPath{path("M0 0H1e10V1Z"), PathFill{{1, 0, 0, 1}}, {}}, PopTransform{}}}),
                  "geometry_overflow", "/commands/2/path") &&
                  gpu.pending_uploads() == pending,
              "A path beyond float range must reject before recording");
        const PathGradient still{{1, 1}, {1, 1}, warm.stops};
        check(has(gpu.submit({frame, {48, 48}, 1}, {{backdrop, shaded(ring, still)}}), "degenerate_gradient",
                  "/commands/1/fill/gradient/end") &&
                  gpu.pending_uploads() == pending,
              "An invalid path gradient must reject before recording");
        VectorPath dense;
        dense.move_to({0, 0});
        for (int i = 0; i < 3000; ++i) dense.cubic_to({1e6f, -1e6f}, {-1e6f, 1e6f}, {0, 0});
        check(has(gpu.submit({frame, {48, 48}, 1}, {{DrawPath{dense, PathFill{{0, 0, 0, 1}}, {}}}}), "path_limit",
                  "/commands/0/path"),
              "A path flattening past the segment limit must reject");
        // Fully clipped and transparent paths draw nothing and need no fill data.
        check(gpu.submit({frame, {48, 48}, 1},
                         {{backdrop, PushClip{{{60, 0}, {4, 4}}}, DrawPath{star, PathFill{{0, 0, 0, 1}}, {}}, PopClip{},
                           DrawPath{star, PathFill{{0, 0, 0, 0}}, PathStroke{{0, 0, 0, 0}, 2}}}})
                      .empty() &&
                  gpu.submission_stats().path_tiles == 0 && gpu.submission_stats().primitives == 1,
              "Invisible paths must emit no tiles");
        host.finish((std::string("path-empty-") + pipeline + ".ppm").c_str());
        gpu.retire(frame++);
    }
}

void backdrop_fixtures(Host& host) {
    using namespace kumihimo;
    CpuFrameCapture cpu;
    const auto vertex = shader("primitive.vertex.spv"), fragment = shader("primitive.fragment.spv"),
               image = shader("primitive.image.spv"), batch = shader("primitive.batch.spv"),
               backdrop_words = shader("primitive.backdrop.spv");
    // Hard stripes and blocks give the filter detail. Whole encoded bytes leave no quantization ties, so both
    // renderers start from the same backdrop wherever the blocks cover whole pixels.
    const auto bytes = [](int r, int g, int b) { return Color{r / 255.f, g / 255.f, b / 255.f, 1}; };
    UiDrawList stripes{{DrawRect{{{0, 0}, {32, 32}}, bytes(230, 217, 178)}}};
    for (int x = 0; x < 32; x += 4) stripes.commands.push_back(DrawRect{{{float(x), 0}, {2, 32}}, bytes(26, 77, 178)});
    stripes.commands.push_back(DrawRect{{{8, 10}, {14, 6}}, bytes(230, 51, 26)});
    const auto scene = [&](std::initializer_list<DrawCommand> commands) {
        UiDrawList list = stripes;
        list.commands.insert(list.commands.end(), commands);
        return list;
    };
    const DrawRect tint{{{6, 5}, {20, 18}}, {1, 1, 1, .3f}, 4, {}, FillShape::rectangle, true};
    const DrawRect chip{{{10, 9}, {6, 4}}, {.1f, .6f, .3f, 1}};
    const LayerBackdropBlur panel{{{6, 5}, {20, 18}}, 3, 4};
    struct Scene {
        const char* name;
        UiDrawList list;
        std::uint64_t blurs, layers;
    };
    const std::vector<Scene> scenes{
        // A translucent panel blurs the target behind it; its content and later drawing stay sharp.
        {"panel", scene({PushLayer{1, panel}, tint, chip, PopLayer{}, DrawRect{{{20, 20}, {6, 6}}, {.8f, 0, .5f, 1}}}),
         1, 1},
        // A blur without foreground, under a fractional clip, at group opacity.
        {"clipped", scene({PushClip{{{4.25f, 3.5f}, {17.5f, 24}}}, PushLayer{.6f, panel}, PopLayer{}, PopClip{}}), 1,
         0},
        // The mask follows a rotated, scaled transform and its own box transform. An irrational angle keeps
        // coverage samples off the mask edges, where float and double evaluations could disagree.
        {"rotated",
         scene({PushTransform{{.8253356f, .5646425f, -.5646425f, .8253356f, 14.3f, 2.2f}},
                PushLayer{.9f, LayerBackdropBlur{{{2, 2}, {14, 10}}, 2.5f, 3, {{1.3f, .7f}, {1.1f, 1.9f}}}},
                DrawRect{{{4, 4}, {6, 4}}, {1, 1, 1, .5f}, 1, {}, FillShape::rectangle, true}, PopLayer{},
                PopTransform{}}),
         1, 1},
        // A mask fades the blur and the foreground together, back to the sharp backdrop.
        {"masked",
         scene({PushLayer{.9f, panel, std::nullopt,
                          LayerMask{panel.rect, LinearGradient{{0, 0}, {1, .5f}, {0, 0, 0, 1}, {0, 0, 0, 0}}}},
                tint, chip, PopLayer{}}),
         1, 1},
        // A color matrix recolors the foreground and leaves the blur alone.
        {"recolored",
         scene({PushLayer{.9f, panel, std::nullopt, std::nullopt, ColorMatrix::saturation(0)}, tint, chip, PopLayer{}}),
         1, 1},
        // A blur inside an isolated layer reads only that layer's earlier pixels, clamped at its clip.
        {"nested",
         scene({PushClip{{{2, 2}, {28, 26}}}, PushLayer{.8f}, DrawRect{{{4, 4}, {12, 20}}, {.2f, .8f, .9f, 1}},
                PushLayer{1, LayerBackdropBlur{{{8, 6}, {16, 16}}, 4, 6}}, tint, PopLayer{},
                DrawRect{{{18, 18}, {6, 6}}, {.9f, .9f, .1f, 1}}, PopLayer{}, PopClip{}}),
         1, 2},
        // Two blurs at the root, the second reading the first's composed result; one radius reaches the cap.
        {"sequence",
         scene({PushLayer{1, LayerBackdropBlur{{{2, 2}, {12, 28}}, 2}}, tint, PopLayer{},
                PushLayer{.7f, LayerBackdropBlur{{{10, 8}, {20, 12}}, 64, 2}}, chip, PopLayer{}}),
         2, 2},
    };
    const auto max_difference = [](const std::vector<std::uint8_t>& a, const std::vector<std::uint8_t>& b) {
        check(a.size() == b.size(), "Backdrop comparison sizes differ");
        const auto decode = [](std::uint8_t byte) {
            const double c = byte / 255.0;
            return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
        };
        double error = 0;
        for (std::size_t i = 0; i < a.size(); ++i)
            error = std::max(error, i % 4 == 3 ? std::abs(a[i] - b[i]) / 255.0 : std::abs(decode(a[i]) - decode(b[i])));
        return error;
    };
    const auto max_steps = [](const std::vector<std::uint8_t>& a, const std::vector<std::uint8_t>& b) {
        int steps = 0;
        for (std::size_t i = 0; i < a.size(); ++i) steps = std::max(steps, std::abs(a[i] - b[i]));
        return steps;
    };
    for (bool batched : {false, true}) {
        VulkanContext context{host.physical, host.device, host.pass, VK_FORMAT_R8G8B8A8_SRGB,
                              vertex,        fragment,    image,     32};
        if (batched) context.batch_vertex_spirv = batch;
        context.backdrop_spirv = backdrop_words;
        VulkanRenderer gpu(context);
        const char* path = batched ? "batch" : "reference";
        std::uint64_t frame = 1;
        const auto render = [&](const UiDrawList& list, float scale, const std::string& name) {
            const auto extent = *capture_extent({32, 32}, scale).value;
            host.resize({extent.width, extent.height});
            host.begin(gpu);
            const auto diagnostics = gpu.submit({frame, {32, 32}, scale}, list);
            for (const auto& d : diagnostics) std::cerr << d.code << ' ' << d.path << ' ' << d.message << '\n';
            check(diagnostics.empty(), ("GPU backdrop submission rejected: " + name).c_str());
            const auto stats = gpu.submission_stats();
            auto pixels = host.finish((name + ".ppm").c_str());
            gpu.retire(frame++);
            return std::pair{std::move(pixels), stats};
        };
        for (const auto& [name, list, blurs, layers] : scenes) {
            // The same scene without blur radii: the content's own GPU/CPU difference.
            UiDrawList sharp = list;
            for (auto& command : sharp.commands)
                if (auto* layer = std::get_if<PushLayer>(&command); layer && layer->backdrop_blur)
                    layer->backdrop_blur->radius = 0;
            for (float scale : {1.0f, 1.25f, 1.5f, 2.0f}) {
                const auto extent = *capture_extent({32, 32}, scale).value;
                const auto suffix = std::string(name) + "-" + path + "-" + std::to_string(extent.width);
                const auto expected = cpu.capture({0, {32, 32}, scale, extent, &list});
                const auto expected_sharp = cpu.capture({0, {32, 32}, scale, extent, &sharp});
                check(expected && expected_sharp, "CPU backdrop capture rejected");
                std::ofstream file(artifact_directory() / ("backdrop-" + suffix + "-cpu.ppm"), std::ios::binary);
                file << "P6\n" << extent.width << ' ' << extent.height << "\n255\n";
                for (std::size_t i = 0; i < expected.value->pixels.size(); i += 4)
                    file.write(reinterpret_cast<const char*>(expected.value->pixels.data() + i), 3);
                const auto [actual, stats] = render(list, scale, "backdrop-" + suffix);
                const auto [actual_sharp, sharp_stats] = render(sharp, scale, "backdrop-sharp-" + suffix);
                const auto error = max_difference(actual, expected.value->pixels);
                const auto steps = max_steps(actual, expected.value->pixels);
                const auto baseline = max_steps(actual_sharp, expected_sharp.value->pixels);
                const auto effect = max_difference(expected.value->pixels, expected_sharp.value->pixels);
                std::cout << "Backdrop comparison scene=" << name << " path=" << path << " scale=" << scale
                          << " max linear error=" << error << " steps=" << steps << " (without blur: " << baseline
                          << " steps, blur effect: " << effect << ")\n";
                check(stats.backdrop_blurs == blurs && sharp_stats.backdrop_blurs == 0 && stats.layers == layers,
                      "Each visible blur must filter its backdrop once");
                check(stats.render_passes == layers + 2 * blurs && sharp_stats.render_passes == sharp_stats.layers,
                      "A blur adds its filter pass and the resumed pass");
                check(effect > 8.0 / 255, "The scene must make the blur visible");
                // Half-float surfaces and float sums may round the filtered result one step differently.
                check(error <= 3.0 / 255 && steps <= baseline + 1,
                      "GPU backdrop blur differs from the CPU scalar reference beyond its content's own difference");
            }
        }
        // Layers that blur themselves: at group opacity and a radius that is not whole; between a clip around the layer,
        // its own clip, a mask and a matrix; over a blurred backdrop; around another blurred layer and a blurred
        // backdrop; and at the largest radius.
        const auto soft = [](float radius, float opacity = 1) {
            return PushLayer{opacity, std::nullopt, std::nullopt, std::nullopt, std::nullopt, radius};
        };
        PushLayer shaped{.9f,
                         std::nullopt,
                         LayerClip{{{8.3f, 6.2f}, {15.1f, 12.4f}}, 5},
                         LayerMask{panel.rect, LinearGradient{{0, 0}, {1, .5f}, {0, 0, 0, 1}, {0, 0, 0, .3f}}},
                         ColorMatrix::saturation(.4f),
                         2.6f};
        auto frosted = soft(1.7f, .9f);
        frosted.backdrop_blur = panel;
        struct Softened {
            const char* name;
            UiDrawList list;
            std::uint64_t layers, blurred, backdrops;
        };
        const std::vector<Softened> softened{
            {"alone", scene({soft(2.3f, .8f), tint, chip, PopLayer{}}), 1, 1, 0},
            {"shaped", scene({PushClip{{{9.25f, 3.5f}, {17.5f, 13}}}, shaped, tint, chip, PopLayer{}, PopClip{}}), 1, 1,
             0},
            {"frosted", scene({frosted, tint, chip, PopLayer{}}), 1, 1, 1},
            {"nested",
             scene(
                 {soft(1.5f), tint, soft(3, .7f), chip, PopLayer{}, PushLayer{1, panel}, chip, PopLayer{}, PopLayer{}}),
             3, 2, 1},
            // It reaches the target's edge, whose pixels repeat past it.
            {"largest", scene({soft(64, .9f), DrawRect{{{0, 0}, {16, 32}}, {.9f, .2f, .1f, 1}}, PopLayer{}}), 1, 1, 0},
        };
        for (const auto& [name, list, layers, blurred, backdrops] : softened)
            for (float scale : {1.0f, 1.25f, 1.5f, 2.0f}) {
                const auto extent = *capture_extent({32, 32}, scale).value;
                const auto suffix = std::string(name) + "-" + path + "-" + std::to_string(extent.width);
                const auto expected = cpu.capture({0, {32, 32}, scale, extent, &list});
                check(bool(expected), "CPU layer blur capture rejected");
                std::ofstream file(artifact_directory() / ("layer-blur-" + suffix + "-cpu.ppm"), std::ios::binary);
                file << "P6\n" << extent.width << ' ' << extent.height << "\n255\n";
                for (std::size_t i = 0; i < expected.value->pixels.size(); i += 4)
                    file.write(reinterpret_cast<const char*>(expected.value->pixels.data() + i), 3);
                file.close();
                const auto [actual, stats] = render(list, scale, "layer-blur-" + suffix);
                const auto error = max_difference(actual, expected.value->pixels);
                std::cout << "Layer blur comparison scene=" << name << " path=" << path << " scale=" << scale
                          << " max linear error=" << error << '\n';
                check(stats.layers == layers && stats.layer_blurs == blurred && stats.backdrop_blurs == backdrops &&
                          stats.render_passes == layers + 2 * blurred + 2 * backdrops,
                      "A layer's own blur adds two passes");
                check(error <= 3.0 / 255 && max_steps(actual, expected.value->pixels) <= 2,
                      "GPU layer blurs differ from the CPU scalar reference beyond 3/255 or two encoded steps");
            }
        check(max_difference(render(softened.back().list, 2, "layer-blur-again-" + std::string(path)).first,
                             render(softened.back().list, 2, "layer-blur-repeat-" + std::string(path)).first) == 0,
              "Reused surfaces must reproduce a blurred layer");
        // Fifteen blurred layers share one more surface; without the backdrop shader none is drawn.
        {
            UiDrawList many = stripes;
            for (int i = 0; i < 15; ++i) many.commands.insert(many.commands.end(), {soft(1), chip, PopLayer{}});
            check(render(many, 1, "layer-blur-many-" + std::string(path)).second.layer_blurs == 15,
                  "Blurred layers must share their scratch surface");
            many.commands.insert(many.commands.end(), {soft(1), chip, PopLayer{}});
            host.resize({32, 32});
            host.begin(gpu);
            check(has(gpu.submit({frame, {32, 32}, 1}, many), "layer_limit", "/commands"),
                  "The shared surface counts toward the limit");
            auto bare_context = context;
            bare_context.backdrop_spirv = {};
            VulkanRenderer bare(bare_context);
            bare.set_target({host.commands, host.extent, host.layer_commands});
            check(has(bare.submit({1, {32, 32}, 1}, softened.front().list), "unsupported_command",
                      "/commands/" + std::to_string(stripes.commands.size()) + "/blur"),
                  "A layer's blur without its shader must reject");
            auto invisible = stripes;
            invisible.commands.insert(invisible.commands.end(), {soft(2, 0), chip, PopLayer{}});
            check(bare.submit({1, {32, 32}, 1}, invisible).empty(), "An invisible layer needs no blur");
            host.finish(("layer-blur-rejected-" + std::string(path) + ".ppm").c_str());
            bare.retire(1);
        }
        // Retired backdrop surfaces are reused and reproduce the frame.
        const auto& panel_scene = scenes.front().list;
        check(max_difference(render(panel_scene, 2, "backdrop-again-" + std::string(path)).first,
                             render(panel_scene, 2, "backdrop-repeat-" + std::string(path)).first) == 0,
              "Reused backdrop surfaces must reproduce the frame");

        // Rejections are atomic and name the missing capability or capacity.
        host.resize({64, 64});
        host.begin(gpu);
        gpu.set_target({host.commands, host.extent, host.layer_commands});
        const auto pending = gpu.pending_uploads();
        check(has(gpu.submit({frame, {32, 32}, 2}, panel_scene), "invalid_target", "/target/backdrop") &&
                  gpu.pending_uploads() == pending,
              "A blur outside layers must reject without a readable target");
        const auto& nested = scenes[5].list;
        check(gpu.submit({frame, {32, 32}, 2}, nested).empty() && gpu.submission_stats().backdrop_blurs == 1,
              "A blur inside a layer needs no readable target");
        host.finish(("backdrop-nested-unreadable-" + std::string(path) + ".ppm").c_str());
        gpu.retire(frame++);
        host.begin(gpu);
        UiDrawList crowded = stripes;
        for (int i = 0; i < 9; ++i) crowded.commands.insert(crowded.commands.end(), {PushLayer{1, panel}, PopLayer{}});
        check(has(gpu.submit({frame, {32, 32}, 2}, crowded), "layer_limit", "/commands"),
              "Each blur needs two surfaces within the per-submission limit");
        crowded.commands.resize(crowded.commands.size() - 2);
        check(gpu.submit({frame, {32, 32}, 2}, crowded).empty() && gpu.submission_stats().backdrop_blurs == 8 &&
                  gpu.submission_stats().layers == 0,
              "Eight blurs without foreground fill the sixteen surfaces");
        host.finish(("backdrop-crowded-" + std::string(path) + ".ppm").c_str());
        gpu.retire(frame++);
        host.begin(gpu);
        UiDrawList huge = stripes;
        huge.commands.insert(
            huge.commands.end(),
            {PushLayer{1, LayerBackdropBlur{{{0, 0}, {1e10f, 1e10f}}, 2, 0, {{}, {1e30f, 1e30f}}}}, PopLayer{}});
        check(has(gpu.submit({frame, {32, 32}, 2}, huge), "geometry_overflow", "/commands/10/backdrop_blur/rect"),
              "An unrepresentable mask must reject");
        huge.commands[10] =
            PushLayer{1, std::nullopt, std::nullopt,
                      LayerMask{{{0, 0}, {1e10f, 1e10f}}, LinearGradient{{0, 0}, {1, 0}}, {1e30f, 0, 0, 1e30f, 0, 0}}};
        check(has(gpu.submit({frame, {32, 32}, 2}, huge), "geometry_overflow", "/commands/10/mask/rect"),
              "An unrepresentable gradient mask must reject");
        // An empty mask composes neither its foreground nor its blur.
        UiDrawList nothing = stripes;
        nothing.commands.insert(
            nothing.commands.end(),
            {PushLayer{1, panel, std::nullopt, LayerMask{{{4, 4}, {0, 8}}, LinearGradient{}}}, chip, PopLayer{}});
        check(gpu.submit({frame, {32, 32}, 2}, nothing).empty() && gpu.submission_stats().layers == 0 &&
                  gpu.submission_stats().backdrop_blurs == 0,
              "An empty mask composes nothing");
        host.finish(("backdrop-rejected-" + std::string(path) + ".ppm").c_str());
    }
}

void custom_shape_fixtures(Host& host) {
    const auto vertex = shader("primitive.vertex.spv"), fragment = shader("primitive.fragment.spv"),
               image = shader("primitive.image.spv"), batch = shader("primitive.batch.spv");
    const auto ellipse = shader("shape.ellipse.spv"), rounded = shader("shape.rounded.spv"),
               probe = shader("shape.probe.spv"), procedural = shader("procedural.solid.spv");
    using Kind = kumihimo::ProceduralValueKind;
    using kumihimo::ShaderProfile;
    const auto ellipse_kinds = parameters("shape.ellipse.parameters.json"),
               rounded_kinds = parameters("shape.rounded.parameters.json"),
               probe_kinds = parameters("shape.probe.parameters.json");
    check(ellipse_kinds == kumihimo::ShaderParameters{ShaderProfile::sdf_v1} &&
              rounded_kinds == kumihimo::ShaderParameters{ShaderProfile::sdf_v1, {{"radius", Kind::number}}} &&
              probe_kinds == kumihimo::ShaderParameters{ShaderProfile::sdf_v1,
                                                        {{"extent", Kind::number}, {"expected", Kind::point}}},
          "Shape manifests reflect the declared Parameters structs, including an empty one");
    const auto max_difference = [](const std::vector<std::uint8_t>& a, const std::vector<std::uint8_t>& b) {
        check(a.size() == b.size(), "Custom shape comparison sizes differ");
        int result = 0;
        for (std::size_t i = 0; i < a.size(); ++i) result = std::max(result, std::abs(int(a[i]) - int(b[i])));
        return result;
    };
    const kumihimo::Color blue{.1f, .4f, .8f, 1}, translucent{.2f, .6f, .4f, .75f}, red{1, 0, 0, 1};
    // The custom version keeps the paint and coverage mode but declares a plain rectangle fallback,
    // so drawing the fallback instead of the shader would fail the comparison.
    const auto custom = [](kumihimo::DrawRect rect) {
        if (rect.shape == kumihimo::FillShape::ellipse)
            rect.custom_shape = kumihimo::CustomShape{"test.ellipse"};
        else
            rect.custom_shape = kumihimo::CustomShape{"test.rounded", {rect.corner_radius}};
        rect.shape = kumihimo::FillShape::rectangle;
        rect.corner_radius = 0;
        return rect;
    };
    using kumihimo::FillShape;
    const kumihimo::LinearGradient diagonal{{0, 0}, {1, 1}, blue, translucent};
    kumihimo::LinearGradient banded{{0, .2f}, {1, .8f}, {}, {}, {{0, red}, {.4f, translucent}, {1, blue}}};
    kumihimo::RadialGradient glow{{.3f, .4f}, {.6f, .8f}, {}, {}, {{0, {1, 1, 1, 1}}, {.5f, translucent}, {1, blue}}};
    const kumihimo::RadialGradient spot{{.5f, .5f}, {.5f, .5f}, red, {0, 0, 1, .25f}};
    // The first and last stops match, so the seam cannot separate the two paths' local positions.
    const kumihimo::ConicGradient sweep{{.43f, .57f}, 29, {}, {}, {{0, red}, {.45f, translucent}, {1, red}}};
    const std::vector<kumihimo::DrawRect> shapes{
        {{{2.137f, 2.137f}, {12.71f, 8.71f}}, translucent, 0, {}, FillShape::ellipse, false},
        {{{17.137f, 2.137f}, {12.71f, 8.71f}}, translucent, 0, {}, FillShape::ellipse, true},
        {{{2.5f, 13.25f}, {11.5f, 7.75f}}, blue, 4, {}, FillShape::rectangle, true},
        {{{26.137f, 27.137f}, {3.71f, 2.71f}}, blue, 100, {}, FillShape::rectangle, true},
        {{{15.25f, 12.5f}, {8.5f, 6.25f}}, {}, 0, diagonal, FillShape::ellipse, true},
        {{{2.25f, 23.5f}, {10.5f, 6.25f}}, {}, 3, banded, FillShape::rectangle, true},
        {{{24.125f, 12.5f}, {6.5f, 9.5f}}, {}, 0, glow, FillShape::ellipse, false},
        {{{13.5f, 25.25f}, {6.75f, 5.5f}}, {}, 0, spot, FillShape::ellipse, true},
        {{{20.25f, 22.5f}, {7.5f, 5.25f}}, {}, 2, sweep, FillShape::rectangle, true}};
    kumihimo::UiDrawList builtin_list{{kumihimo::DrawRect{{{0, 0}, {32, 32}}, {.15f, .2f, .3f, 1}}}};
    // Upright built-in boxes snap to device pixels and custom shapes do not: an invisible skew keeps both continuous.
    builtin_list.commands.push_back(kumihimo::PushTransform{{1, 1e-9f, 0, 1, 0, 0}});
    kumihimo::UiDrawList custom_list = builtin_list;
    for (const auto& rect : shapes) {
        builtin_list.commands.push_back(rect);
        custom_list.commands.push_back(custom(rect));
    }
    for (auto* list : {&builtin_list, &custom_list}) list->commands.push_back(kumihimo::PopTransform{});
    // Clipped/transformed coverage.
    const kumihimo::DrawRect turned{{{0, 0}, {9.71f, 6.71f}}, translucent, 0, {}, FillShape::ellipse, true};
    for (auto* list : {&builtin_list, &custom_list}) {
        list->commands.push_back(kumihimo::PushClip{{{1.125f, 16.125f}, {29.75f, 14.75f}}});
        list->commands.push_back(kumihimo::PushTransform{{0, 1, -1, .25f, 28.137f, 19.137f}});
        list->commands.push_back(list == &builtin_list ? kumihimo::DrawCommand{turned}
                                                       : kumihimo::DrawCommand{custom(turned)});
        list->commands.push_back(kumihimo::PopTransform{});
        list->commands.push_back(kumihimo::PopClip{});
    }
    const std::uint64_t custom_count = shapes.size() + 1;

    for (bool batched : {false, true}) {
        kumihimo::VulkanContext context{host.physical, host.device, host.pass, VK_FORMAT_R8G8B8A8_SRGB,
                                        vertex,        fragment,    image,     1};
        if (batched) context.batch_vertex_spirv = batch;
        kumihimo::VulkanRenderer gpu(context);
        const char* path = batched ? "batch" : "reference";
        // Registration failures are diagnostics, not exceptions, and register nothing.
        check(has(gpu.register_custom_shape({"", ellipse, ellipse_kinds}), "invalid_identifier", "/shader"),
              "Empty custom shape identities must be rejected");
        check(
            has(gpu.register_custom_shape({"test.ellipse", procedural, ellipse_kinds}), "shape_abi", "/fragment_spirv"),
            "Procedural fill artifacts lack fragment shapeMain");
        check(has(gpu.register_custom_shape({"test.ellipse", image, ellipse_kinds}), "shape_abi", "/fragment_spirv"),
              "Image-sampling artifacts are outside sdf-v1");
        const std::array<std::uint32_t, 5> garbage{1, 2, 3, 4, 5};
        check(has(gpu.register_custom_shape({"test.ellipse", garbage, ellipse_kinds}), "invalid_shader",
                  "/fragment_spirv"),
              "Non-SPIR-V words must be rejected");
        auto unknown = rounded_kinds;
        unknown.parameters[0].kind = static_cast<Kind>(255);
        check(has(gpu.register_custom_shape({"test.ellipse", ellipse, unknown}), "unknown_value",
                  "/declaration/parameters/0/kind"),
              "Unknown parameter kinds must be rejected");
        kumihimo::ShaderParameters too_many{ShaderProfile::sdf_v1};
        for (int i = 0; i < 17; ++i) too_many.parameters.push_back({"p" + std::to_string(i), Kind::number});
        check(has(gpu.register_custom_shape({"test.ellipse", ellipse, too_many}), "parameter_limit",
                  "/declaration/parameters"),
              "More than 16 declared parameters must be rejected");
        check(has(gpu.register_custom_shape({"test.ellipse", ellipse, {}}), "shape_abi", "/declaration/profile"),
              "A procedural fill manifest cannot declare a custom shape");
        check(has(gpu.register_procedural_fill({"test.ellipse", ellipse, {}}), "procedural_abi", "/fragment_spirv"),
              "Custom shape artifacts lack fragment proceduralMain");
        check(has(gpu.unregister_custom_shape("test.ellipse"), "unknown_shader", "/shader"),
              "Rejected registration must not register the shape");
        check(gpu.register_custom_shape({"test.ellipse", ellipse, ellipse_kinds}).empty(),
              "Ellipse shape registration");
        check(gpu.register_custom_shape({"test.rounded", rounded, rounded_kinds}).empty(),
              "Rounded shape registration");
        check(gpu.register_custom_shape({"test.probe", probe, probe_kinds}).empty(), "Probe shape registration");
        check(gpu.register_custom_shape(
                     {"test.legacy", shader("shape.legacy.spv"), parameters("shape.legacy.parameters.json")})
                  .empty(),
              "Fill-only shapeMain artifacts must still register");
        check(gpu.custom_shape_parameters("test.probe") == probe_kinds && !gpu.procedural_fill_parameters("test.probe"),
              "Registered shape declarations are observable in their own identity space");
        check(has(gpu.unregister_procedural_fill("test.ellipse"), "unknown_shader", "/shader"),
              "Custom shapes and procedural fills have separate identity spaces");

        std::uint64_t frame = 1;
        for (float scale : {1.0f, 1.25f, 1.5f, 2.0f}) {
            const auto extent = *kumihimo::capture_extent({32, 32}, scale).value;
            host.resize({extent.width, extent.height});
            const auto render = [&](const kumihimo::UiDrawList& list, const std::string& name) {
                host.begin(gpu);
                const auto diagnostics = gpu.submit({frame, {32, 32}, scale}, list);
                check(diagnostics.empty(), ("Custom shape scene rejected: " + name).c_str());
                auto pixels =
                    host.finish(("shape-" + name + "-" + path + "-" + std::to_string(extent.width) + ".ppm").c_str());
                gpu.retire(frame++);
                return pixels;
            };
            const auto expected = render(builtin_list, "builtin");
            const auto actual = render(custom_list, "custom");
            const auto decode = [](std::uint8_t byte) {
                const double c = double(byte) / 255;
                return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
            };
            check(gpu.submission_stats().custom_shapes == custom_count &&
                      gpu.submission_stats().custom_shape_fallbacks == 0,
                  "Registered custom shapes must execute without fallback");
            // Both sample ellipses alike. A built-in rounded box covers its exact share of a pixel, which the custom
            // shape's 4x4 samples miss by up to about a sixth.
            for (unsigned y = 0; y < extent.height; ++y)
                for (unsigned x = 0; x < extent.width; ++x) {
                    const double lx = (x + .5) / scale, ly = (y + .5) / scale, near = 1 / scale;
                    const bool rounded_box = std::ranges::any_of(shapes, [&](const kumihimo::DrawRect& s) {
                        return s.shape == FillShape::rectangle && lx > s.rect.origin.x - near &&
                               ly > s.rect.origin.y - near && lx < s.rect.origin.x + s.rect.size.width + near &&
                               ly < s.rect.origin.y + s.rect.size.height + near;
                    });
                    for (std::size_t i = (std::size_t(y) * extent.width + x) * 4, end = i + 4; i < end; ++i)
                        check(rounded_box ? std::abs(decode(actual[i]) - decode(expected[i])) <= .17
                                          : std::abs(int(actual[i]) - int(expected[i])) <= 1,
                              "Distance shapes must match built-in coverage, gradients, clipping and transforms");
                }

            // Exact box SDF: check a hard effects-only shape and a smooth, mirrored/skewed clipped fill.
            for (bool smooth : {false, true}) {
                kumihimo::DrawRect effects{{{10.1875f, 10.3125f}, {6, 8}}, {0, 0, 1, smooth ? .6f : 0}};
                effects.antialias = smooth;
                effects.custom_shape = kumihimo::CustomShape{"test.rounded",
                                                             {0.f},
                                                             0,
                                                             0,
                                                             kumihimo::SdfStroke{2.25f, {1, 0, 0, .5f}},
                                                             kumihimo::SdfGlow{4, {0, 1, 0, .75f}}};
                const kumihimo::PushClip clip{{{0, 0}, {24.375f, 32}}};
                const kumihimo::UiDrawList scene =
                    smooth ? kumihimo::UiDrawList{{clip, kumihimo::PushTransform{{-1, 0, .25f, 1, 31, 0}}, effects,
                                                   kumihimo::PopTransform{}, kumihimo::PopClip{}}}
                           : kumihimo::UiDrawList{{effects}};
                const auto pixels = render(scene, smooth ? "effects-smooth" : "effects-hard");
                int outside = 0, clipped = 0;
                const int count = smooth ? 4 : 1;
                for (unsigned py = 0; py < extent.height; ++py)
                    for (unsigned px = 0; px < extent.width; ++px) {
                        std::array<double, 3> result{};
                        bool stable = true;
                        for (int y = 0; y < count; ++y)
                            for (int x = 0; x < count; ++x) {
                                const double sy = (py + (y + .5) / count) / scale;
                                const double sample_x = (px + (x + .5) / count) / scale;
                                const double sx = smooth ? 31 + sy * .25 - sample_x : sample_x;
                                const double lx = sx - effects.rect.origin.x, ly = sy - effects.rect.origin.y;
                                const double dx = std::max(-lx, lx - 6), dy = std::max(-ly, ly - 8);
                                const double d = dx <= 0 && dy <= 0 ? std::max(dx, dy)
                                                                    : std::hypot(std::max(dx, 0.0), std::max(dy, 0.0));
                                stable &= std::abs(d) > 1e-5 && std::abs(std::abs(d) - 1.125) > 1e-5;
                                const double stroke = std::abs(d) <= 1.125 ? .5 : 0;
                                const double halo = d > 0 ? .75 * std::max(0.0, 1 - d / 4) : 0;
                                result[0] += stroke;
                                result[1] += halo * (1 - stroke);
                                if (d < 0) result[2] += effects.color.a * (1 - stroke);
                            }
                        if (!stable) continue;
                        if (smooth && (px + .5) / scale >= clip.rect.size.width) {
                            clipped += result[1] > 0;
                            result = {};
                        }
                        outside += result[1] > 0 && result[2] == 0;
                        const auto at = (std::size_t(py) * extent.width + px) * 4;
                        check(pixels[at + 3] == 255, "SDF effects over opaque black must preserve opacity");
                        for (int c = 0; c < 3; ++c) {
                            const double want = result[c] / (count * count);
                            const double got = decode(pixels[at + c]);
                            // Compare in linear light so sRGB encoding does not amplify blend rounding near black.
                            if ((want == 0 && got != 0) || std::abs(got - want) > 2.0 / 255)
                                throw std::runtime_error("SDF stroke/glow at " + std::to_string(px) + "," +
                                                         std::to_string(py) + " channel " + std::to_string(c) +
                                                         ": got " + std::to_string(got) + " expected " +
                                                         std::to_string(want));
                        }
                    }
                check(outside > 0 && (!smooth || clipped > 0), "Probe must exercise outset and ancestor clipping");
            }

            // ABI probe over opaque black: red where x < 5.5 + time and y < size.y * 0.5, and
            // nothing unless the shader receives this device scale.
            kumihimo::DrawRect probed{{{4, 4}, {16, 8}}, red};
            probed.custom_shape =
                kumihimo::CustomShape{.shader = "test.probe",
                                      .time = 2.25f,
                                      .named_parameters = kumihimo::NamedShaderParameters{
                                          {"expected", kumihimo::Point{scale, .5f}}, {"extent", 5.5f}}};
            const auto probe_pixels = render({{probed}}, "probe");
            for (const float x : {1.f, 6.f, 9.f, 14.f})
                for (const float y : {1.f, 2.5f, 5.5f, 7.f}) {
                    const auto px = unsigned(std::floor((4 + x + .25) * scale)),
                               py = unsigned(std::floor((4 + y + .25) * scale));
                    const double lx = (px + .5) / scale - 4, ly = (py + .5) / scale - 4;
                    const bool inside = lx < 7.75 && ly < 4;
                    pixel(probe_pixels, extent.width, px, py,
                          inside ? std::array{255, 0, 0, 255} : std::array{0, 0, 0, 255},
                          "Custom shape ABI probe mismatch");
                }

            // Unregistered shapes draw the declared built-in shape and report it.
            kumihimo::DrawRect missing{{{4, 4}, {16, 8}}, translucent, 3, {}, FillShape::ellipse, true};
            const auto plain = render({{missing}}, "fallback-expected");
            missing.custom_shape = kumihimo::CustomShape{"test.missing"};
            missing.custom_shape->glow = kumihimo::SdfGlow{3, {1, 0, 0, 1}};
            const auto fallback = render({{missing}}, "fallback");
            check(gpu.submission_stats().custom_shape_fallbacks == 1 && gpu.submission_stats().custom_shapes == 0,
                  "Unregistered shapes must be reported as fallbacks");
            check(max_difference(fallback, plain) == 0, "Fallback must draw exactly the built-in shape");
            missing.color = {};
            missing.gradient = banded;
            missing.custom_shape.reset();
            const auto gradient_plain = render({{missing}}, "gradient-fallback-expected");
            missing.custom_shape = kumihimo::CustomShape{"test.missing"};
            check(max_difference(render({{missing}}, "gradient-fallback"), gradient_plain) == 0,
                  "Gradient fallback must draw the declared gradient in the built-in shape");
        }

        // Kind/count mismatches reject the frame atomically.
        host.resize({32, 32});
        host.begin(gpu);
        const auto pending = gpu.pending_uploads();
        kumihimo::DrawRect wrong{{{0, 0}, {8, 8}}, red};
        wrong.custom_shape = kumihimo::CustomShape{"test.legacy", {}, 4};
        wrong.custom_shape->stroke = kumihimo::SdfStroke{1, red};
        check(has(gpu.submit({frame, {32, 32}, 1}, {{wrong}}), "shape_effects_abi", "/commands/0/custom_shape") &&
                  gpu.pending_uploads() == pending,
              "A visible effect requires an effect-capable artifact");
        wrong.custom_shape->stroke->width = 0;
        check(gpu.submit({frame, {32, 32}, 1}, {{wrong}}).empty(), "A fill-only artifact must draw without effects");
        const auto legacy = host.finish((std::string("shape-legacy-") + path + ".ppm").c_str());
        pixel(legacy, 32, 2, 4, {255, 0, 0, 255}, "Legacy shape header");
        pixel(legacy, 32, 5, 4, {0, 0, 0, 255}, "Legacy shape coverage");
        gpu.retire(frame++);
        host.begin(gpu);
        wrong.custom_shape = kumihimo::CustomShape{"test.rounded", {0.f}};
        wrong.custom_shape->glow = kumihimo::SdfGlow{std::numeric_limits<float>::max(), red};
        check(has(gpu.submit({frame, {32, 32}, 1}, {{wrong}}), "geometry_overflow", "/commands/0") &&
                  gpu.pending_uploads() == pending,
              "An unrepresentable effect outset must reject before uploading anything");
        wrong.custom_shape = kumihimo::CustomShape{"test.rounded", {kumihimo::Point{1, 1}}};
        const auto kind_errors = gpu.submit({frame, {32, 32}, 1}, {{wrong}});
        check(has(kind_errors, "shape_parameter_mismatch", "/commands/0/custom_shape/parameters/0") &&
                  kind_errors.front().message == "Parameter radius takes a number." && gpu.pending_uploads() == pending,
              "Parameter kind mismatch must reject without uploads, naming the declared parameter");
        wrong.custom_shape->parameters = {1.f, 2.f};
        check(has(gpu.submit({frame, {32, 32}, 1}, {{wrong}}), "shape_parameter_mismatch",
                  "/commands/0/custom_shape/parameters"),
              "Parameter count mismatch must reject");
        wrong.custom_shape->parameters = {2.f};
        wrong.custom_shape->shader = "bad id";
        check(has(gpu.submit({frame, {32, 32}, 1}, {{wrong}}), "invalid_identifier", "/commands/0/custom_shape/shader"),
              "Draw-list validation must reject malformed identities");
        // Retirement: an in-flight shape is replaced at once and its pipelines stay until the frame retires.
        wrong.custom_shape->shader = "test.rounded";
        const kumihimo::UiDrawList adjacent{{wrong, wrong, wrong}};
        check(gpu.submit({frame, {32, 32}, 1}, adjacent).empty(), "Custom shape submission rejected");
        check(gpu.submission_stats().draw_calls == (batched ? 1u : 3u),
              "Adjacent custom shapes with one shader must batch like solid fills");
        host.finish("shape-retire.ppm");
        check(gpu.unregister_custom_shape("test.rounded").empty() && gpu.retiring_shaders() == 1 &&
                  !gpu.custom_shape_parameters("test.rounded"),
              "An in-flight shape must be unregistered, keeping its pipelines for the frame");
        gpu.retire(frame++);
        check(gpu.retiring_shaders() == 0 &&
                  gpu.register_custom_shape({"test.rounded", rounded, rounded_kinds}).empty() &&
                  gpu.unregister_custom_shape("test.rounded").empty(),
              "Retired shapes may be replaced and unregistered");
        host.begin(gpu);
        check(gpu.submit({frame, {32, 32}, 1}, {{wrong}}).empty() && gpu.submission_stats().custom_shape_fallbacks == 1,
              "Unregistered shapes fall back after removal");
        host.finish("shape-unregistered.ppm");
        gpu.retire(frame++);
    }
}
// Shaped fills: one pass of a custom shape painted with a procedural fill. An ellipse distance painted with the
// solid or texture fill must reproduce that fill in the built-in ellipse; a probe pair reports each source's own
// inputs; without the pair each part falls back on its own.
void shaped_fill_fixtures(Host& host) {
    using namespace kumihimo;
    using Kind = ProceduralValueKind;
    const auto vertex = shader("primitive.vertex.spv"), fragment = shader("primitive.fragment.spv"),
               image = shader("primitive.image.spv"), batch = shader("primitive.batch.spv");
    const auto solid_pair = shader("shaped.ellipse-solid.spv"), texture_pair = shader("shaped.ellipse-texture.spv"),
               probe_pair = shader("shaped.probe-probe.spv");
    const auto solid = shader("procedural.solid.spv"), texture = shader("procedural.texture.spv"),
               probe_shape = shader("shape.probe.spv"), ellipse = shader("shape.ellipse.spv");
    const auto manifest = [](const std::string& pair, const char* part) {
        return parameters(("shaped." + pair + "." + part + ".parameters.json").c_str());
    };
    const auto ellipse_kinds = parameters("shape.ellipse.parameters.json"),
               probe_shape_kinds = parameters("shape.probe.parameters.json"),
               solid_kinds = parameters("procedural.solid.parameters.json"),
               texture_kinds = parameters("procedural.texture.parameters.json"),
               probe_fill_kinds = parameters("procedural.probe.parameters.json");
    check(manifest("ellipse-solid", "shape") == ellipse_kinds && manifest("ellipse-solid", "fill") == solid_kinds &&
              manifest("ellipse-texture", "shape") == ellipse_kinds &&
              manifest("ellipse-texture", "fill") == texture_kinds &&
              manifest("probe-probe", "shape") == probe_shape_kinds &&
              manifest("probe-probe", "fill") == probe_fill_kinds,
          "Shaped fill manifests reflect each source's Parameters struct with its own profile");
    const auto max_difference = [](const std::vector<std::uint8_t>& a, const std::vector<std::uint8_t>& b) {
        check(a.size() == b.size(), "Shaped fill comparison sizes differ");
        int result = 0;
        for (std::size_t i = 0; i < a.size(); ++i) result = std::max(result, std::abs(int(a[i]) - int(b[i])));
        return result;
    };
    const Color blue{.1f, .4f, .8f, 1}, translucent{.2f, .6f, .4f, .75f}, red{1, 0, 0, 1}, white{1, 1, 1, 1};
    // The built-in version runs the fill in the built-in ellipse; the shaped version declares a plain rectangle as
    // the shape's fallback and a red fallback paint, so drawing either fallback would fail the comparison.
    const auto solid_fill = [&](DrawRect rect, Color color, float opacity) {
        rect.color = red;
        rect.shape = FillShape::ellipse;
        rect.procedural = ProceduralFill{"test.solid", {color}, 0, opacity};
        return rect;
    };
    const auto texture_fill = [&](DrawRect rect, std::uint64_t handle) {
        rect.color = red;
        rect.shape = FillShape::ellipse;
        rect.procedural =
            ProceduralFill{"test.texture", {ImageHandle{handle}, white, ImageHandle{handle}, 0.f, Point{1, 1}, 0.f}};
        return rect;
    };
    const auto shaped = [](DrawRect rect) {
        rect.shape = FillShape::rectangle;
        rect.custom_shape = CustomShape{"test.ellipse"};
        return rect;
    };
    const std::vector<DrawRect> fills{
        solid_fill({{{2.137f, 2.137f}, {12.71f, 8.71f}}}, translucent, 1),
        solid_fill({{{17.137f, 2.137f}, {12.71f, 8.71f}}, {}, 0, {}, FillShape::rectangle, true}, blue, .6f),
        texture_fill({{{2.5f, 12.25f}, {11.5f, 7.75f}}, {}, 0, {}, FillShape::rectangle, true}, 1),
        texture_fill({{{17.25f, 12.5f}, {11.5f, 7.25f}}}, 2)};
    UiDrawList builtin_list{{DrawRect{{{0, 0}, {32, 32}}, {.15f, .2f, .3f, 1}}}};
    UiDrawList shaped_list = builtin_list;
    const auto both = [&](const DrawCommand& command) {
        builtin_list.commands.push_back(command);
        shaped_list.commands.push_back(command);
    };
    const auto add = [&](const DrawRect& rect) {
        builtin_list.commands.push_back(rect);
        shaped_list.commands.push_back(shaped(rect));
    };
    for (const auto& rect : fills) add(rect);
    // Clipped/transformed coverage, and a group.
    both(PushClip{{{1.125f, 16.125f}, {29.75f, 14.75f}}});
    both(PushTransform{{0, 1, -1, .25f, 28.137f, 19.137f}});
    add(solid_fill({{{0, 0}, {9.71f, 6.71f}}, {}, 0, {}, FillShape::rectangle, true}, translucent, 1));
    both(PopTransform{});
    both(PopClip{});
    both(PushLayer{.6f});
    add(texture_fill({{{4.5f, 22.25f}, {10.25f, 7.5f}}, {}, 0, {}, FillShape::rectangle, true}, 1));
    both(PopLayer{});
    const std::uint64_t shaped_count = fills.size() + 2;

    for (bool batched : {false, true}) {
        VulkanContext context{host.physical, host.device, host.pass, VK_FORMAT_R8G8B8A8_SRGB,
                              vertex,        fragment,    image,     8};
        if (batched) context.batch_vertex_spirv = batch;
        VulkanRenderer gpu(context);
        const char* path = batched ? "batch" : "reference";
        // Registration failures are diagnostics and register nothing.
        const auto pair_of = [](std::string_view shape, std::string_view fill, std::span<const std::uint32_t> words,
                                ShaderParameters shape_kinds, ShaderParameters fill_kinds) {
            return VulkanShapedFill{shape, fill, words, std::move(shape_kinds), std::move(fill_kinds)};
        };
        const auto empty = gpu.register_shaped_fill(pair_of("", "bad id", solid_pair, ellipse_kinds, solid_kinds));
        check(has(empty, "invalid_identifier", "/shape") && has(empty, "invalid_identifier", "/fill"),
              "Shaped fill identities follow the shape and fill identity rules");
        check(has(gpu.register_shaped_fill(pair_of("test.ellipse", "test.solid", ellipse, ellipse_kinds, solid_kinds)),
                  "shaped_fill_abi", "/fragment_spirv"),
              "Custom shape artifacts lack fragment shapedFillMain");
        check(has(gpu.register_shaped_fill(pair_of("test.ellipse", "test.solid", solid, ellipse_kinds, solid_kinds)),
                  "shaped_fill_abi", "/fragment_spirv"),
              "Procedural fill artifacts lack fragment shapedFillMain");
        const std::array<std::uint32_t, 5> garbage{1, 2, 3, 4, 5};
        check(has(gpu.register_shaped_fill(pair_of("test.ellipse", "test.solid", garbage, ellipse_kinds, solid_kinds)),
                  "invalid_shader", "/fragment_spirv"),
              "Non-SPIR-V words must be rejected");
        const auto swapped =
            gpu.register_shaped_fill(pair_of("test.ellipse", "test.solid", solid_pair, solid_kinds, ellipse_kinds));
        check(has(swapped, "shaped_fill_abi", "/shape_declaration/profile") &&
                  has(swapped, "shaped_fill_abi", "/fill_declaration/profile"),
              "Each declaration must have its part's profile");
        auto unknown = solid_kinds;
        unknown.parameters[0].kind = static_cast<Kind>(255);
        check(has(gpu.register_shaped_fill(pair_of("test.ellipse", "test.solid", solid_pair, ellipse_kinds, unknown)),
                  "unknown_value", "/fill_declaration/parameters/0/kind"),
              "Declarations are validated under their own paths");
        const auto untextured =
            gpu.register_shaped_fill(pair_of("test.ellipse", "test.texture", texture_pair, ellipse_kinds, solid_kinds));
        check(has(untextured, "shaped_fill_abi", "/fragment_spirv") &&
                  untextured.front().message == "Profile fill-v1 does not permit image or sampler access.",
              "A sampling pair registered with a fill-v1 declaration must be rejected");
        // Each manifest of a pair records the pair's artifact, not that of a standalone shape or fill.
        const auto foreign = gpu.register_shaped_fill(pair_of("test.ellipse", "test.solid", solid_pair,
                                                              manifest_file("shape.ellipse.parameters.json"),
                                                              manifest_file("procedural.solid.parameters.json")));
        check(has(foreign, "shader_artifact_mismatch", "/shape_declaration/artifact/sha256") &&
                  has(foreign, "shader_artifact_mismatch", "/fill_declaration/artifact/sha256"),
              "Each shaped fill manifest must belong to the pair's artifact");
        check(!gpu.shaped_fill_parameters("test.ellipse", "test.solid") &&
                  has(gpu.unregister_shaped_fill("test.ellipse", "test.solid"), "unknown_shader", "/shape"),
              "Rejected registrations register nothing");
        // A shader of a set registers as the kind its identities make it, under the same checks.
        check(has(gpu.register_shader({}), "invalid_identifier", "/shader") &&
                  has(gpu.register_shader({"set.ellipse", "set.solid", ellipse, ellipse_kinds, solid_kinds}),
                      "shaped_fill_abi", "/fragment_spirv"),
              "A set's shader is checked as its kind");
        check(gpu.register_shader({"", "set.solid", solid, {}, solid_kinds}).empty() &&
                  gpu.register_shader({"set.ellipse", "", ellipse, ellipse_kinds, {}}).empty() &&
                  gpu.register_shader({"set.ellipse", "set.solid", solid_pair, ellipse_kinds, solid_kinds}).empty() &&
                  gpu.procedural_fill_parameters("set.solid") == solid_kinds &&
                  gpu.custom_shape_parameters("set.ellipse") == ellipse_kinds &&
                  gpu.shaped_fill_parameters("set.ellipse", "set.solid") ==
                      VulkanShapedFillParameters{ellipse_kinds, solid_kinds},
              "A set's shaders register in their own identity spaces");
        // The pairs need neither part registered on its own; the built-in comparison needs the fills.
        check(gpu.register_shaped_fill(pair_of("test.ellipse", "test.solid", solid_pair, ellipse_kinds, solid_kinds))
                      .empty() &&
                  gpu.register_shaped_fill(
                         pair_of("test.ellipse", "test.texture", texture_pair, ellipse_kinds, texture_kinds))
                      .empty() &&
                  gpu.register_shaped_fill(
                         pair_of("test.probe", "test.probe", probe_pair, probe_shape_kinds, probe_fill_kinds))
                      .empty(),
              "Shaped fill registration");
        check(gpu.register_procedural_fill({"test.solid", solid, solid_kinds}).empty() &&
                  gpu.register_procedural_fill({"test.texture", texture, texture_kinds}).empty() &&
                  gpu.register_custom_shape({"test.probe", probe_shape, probe_shape_kinds}).empty(),
              "Part registration");
        check(gpu.shaped_fill_parameters("test.ellipse", "test.texture") ==
                      VulkanShapedFillParameters{ellipse_kinds, texture_kinds} &&
                  !gpu.shaped_fill_parameters("test.texture", "test.ellipse") &&
                  !gpu.custom_shape_parameters("test.ellipse"),
              "Shaped fills have their own identity space keyed by the ordered pair");
        check(gpu.bind_image({1}, host.texture.view, host.sampler).empty() &&
                  gpu.bind_image({2}, host.premultiplied.view, host.sampler, ImageAlpha::premultiplied).empty(),
              "Shaped fill image binding failed");

        std::uint64_t frame = 1;
        for (float scale : {1.0f, 1.25f, 1.5f, 2.0f}) {
            const auto extent = *capture_extent({32, 32}, scale).value;
            host.resize({extent.width, extent.height});
            const auto render = [&](const UiDrawList& list, const std::string& name) {
                host.begin(gpu);
                const auto diagnostics = gpu.submit({frame, {32, 32}, scale}, list);
                check(diagnostics.empty(), ("Shaped fill scene rejected: " + name).c_str());
                auto pixels = host.finish(
                    ("shaped-fill-" + name + "-" + path + "-" + std::to_string(extent.width) + ".ppm").c_str());
                gpu.retire(frame++);
                return pixels;
            };
            const auto expected = render(builtin_list, "builtin");
            const auto actual = render(shaped_list, "shaped");
            const auto stats = gpu.submission_stats();
            check(stats.shaped_fills == shaped_count && stats.custom_shapes == shaped_count &&
                      stats.procedural_fills == shaped_count && stats.custom_shape_fallbacks == 0 &&
                      stats.procedural_fallbacks == 0 && stats.layers == 1,
                  "Registered shaped fills must execute both requests without fallback");
            check(max_difference(actual, expected) <= 1,
                  "Shaped fills must reproduce the fill in the built-in shape under clips, transforms and layers");

            // ABI probe over opaque black. Coverage: x < 5.5 + shape time 2.25 and y < size.y * 0.5, and nothing
            // unless the shape receives this device scale. Paint: ((x + 1) / 16, y / 8, fill time .375) at alpha
            // .75 * opacity .8. Swapped times or parameters move the edge or change the color.
            DrawRect probed{{{4, 4}, {16, 8}}, red};
            probed.custom_shape = CustomShape{
                .shader = "test.probe",
                .time = 2.25f,
                .named_parameters = NamedShaderParameters{{"expected", Point{scale, .5f}}, {"extent", 5.5f}}};
            probed.procedural =
                ProceduralFill{.shader = "test.probe",
                               .time = 2.375f,
                               .opacity = .8f,
                               .named_parameters = NamedShaderParameters{{"alpha", .75f}, {"offset", Point{1, 0}}}};
            const auto probe_pixels = render({{DrawRect{{{0, 0}, {32, 32}}, {0, 0, 0, 1}}, probed}}, "probe");
            for (const float x : {1.f, 6.f, 7.f, 9.f, 14.f})
                for (const float y : {1.f, 2.5f, 5.5f, 7.f}) {
                    const auto px = unsigned(std::floor((4 + x + .25) * scale)),
                               py = unsigned(std::floor((4 + y + .25) * scale));
                    const double lx = (px + .5) / scale - 4, ly = (py + .5) / scale - 4;
                    std::array<int, 4> want{0, 0, 0, 255};
                    if (lx < 7.75 && ly < 4) {
                        const double alpha = .75 * .8, channels[3]{(lx + 1) / 16, ly / 8, .375};
                        for (int c = 0; c < 3; ++c) want[c] = int(std::lround(srgb_encode(channels[c] * alpha) * 255));
                    }
                    pixel(probe_pixels, extent.width, px, py, want, "Shaped fill ABI probe mismatch");
                }
        }

        // Without the pair each part falls back on its own: a registered shape paints the fill's fallback, a
        // registered fill paints inside the built-in fallback shape, and otherwise both fall back.
        host.resize({32, 32});
        const auto frame_of = [&](const UiDrawList& list, const char* name) {
            host.begin(gpu);
            check(gpu.submit({frame, {32, 32}, 1}, list).empty(), name);
            auto pixels = host.finish((std::string("shaped-fill-") + name + "-" + path + ".ppm").c_str());
            gpu.retire(frame++);
            return pixels;
        };
        DrawRect partial{{{4, 4}, {16, 8}}, translucent, 3, {}, FillShape::ellipse, true};
        partial.custom_shape = CustomShape{"test.probe", {5.5f, Point{1, .5f}}};
        const auto shape_only = frame_of({{partial}}, "shape-only");
        partial.procedural = ProceduralFill{"test.solid", {blue}};
        const auto shape_fallback = frame_of({{partial}}, "shape-fallback");
        auto stats = gpu.submission_stats();
        check(stats.custom_shapes == 1 && stats.procedural_fallbacks == 1 && stats.shaped_fills == 0 &&
                  stats.procedural_fills == 0 && max_difference(shape_fallback, shape_only) == 0,
              "A registered shape without the pair must paint the fill's declared fallback");
        partial.custom_shape->shader = "test.missing";
        auto fill_only = partial;
        fill_only.custom_shape.reset();
        const auto fill_expected = frame_of({{fill_only}}, "fill-only");
        const auto fill_fallback = frame_of({{partial}}, "fill-fallback");
        stats = gpu.submission_stats();
        check(stats.procedural_fills == 1 && stats.custom_shape_fallbacks == 1 && stats.custom_shapes == 0 &&
                  max_difference(fill_fallback, fill_expected) == 0,
              "A registered fill without the pair must paint inside the built-in fallback shape");
        partial.procedural->shader = "test.missing";
        auto plain = partial;
        plain.procedural.reset();
        plain.custom_shape.reset();
        const auto plain_expected = frame_of({{plain}}, "plain");
        check(max_difference(frame_of({{partial}}, "both-fallback"), plain_expected) == 0 &&
                  gpu.submission_stats().procedural_fallbacks == 1 &&
                  gpu.submission_stats().custom_shape_fallbacks == 1,
              "Without the pair or either part both requests must fall back");

        // Each request's parameters must match its declaration in the pair, before recording.
        host.begin(gpu);
        const auto pending = gpu.pending_uploads();
        DrawRect wrong{{{0, 0}, {8, 8}}, red};
        wrong.custom_shape = CustomShape{"test.ellipse", {1.f}};
        wrong.procedural = ProceduralFill{"test.solid", {blue}};
        check(has(gpu.submit({frame, {32, 32}, 1}, {{wrong}}), "shape_parameter_mismatch",
                  "/commands/0/custom_shape/parameters") &&
                  gpu.pending_uploads() == pending,
              "A shape parameter count mismatch must reject without uploads");
        wrong.custom_shape->parameters.clear();
        wrong.custom_shape->named_parameters.emplace();
        wrong.custom_shape->named_parameters->emplace("radius", 1.f);
        check(has(gpu.submit({frame, {32, 32}, 1}, {{wrong}}), "shape_parameter_mismatch",
                  "/commands/0/custom_shape/parameters/radius"),
              "A shaped fill must validate names on the shape side");
        wrong.custom_shape->named_parameters->clear();
        wrong.procedural->parameters = {1.f};
        const auto kind_errors = gpu.submit({frame, {32, 32}, 1}, {{wrong}});
        check(has(kind_errors, "procedural_parameter_mismatch", "/commands/0/procedural/parameters/0") &&
                  kind_errors.front().message == "Parameter color takes a color.",
              "A fill parameter kind mismatch must name the declared parameter");
        auto unbound = texture_fill(shaped(DrawRect{{{0, 0}, {8, 8}}}), 3);
        unbound.shape = FillShape::rectangle;
        check(
            has(gpu.submit({frame, {32, 32}, 1}, {{unbound}}), "invalid_handle", "/commands/0/procedural/parameters/0"),
            "A shaped fill's textures must be bound");
        // Adjacent requests of one pair batch; an in-flight pair is replaced at once and kept until it retires.
        wrong.procedural->parameters = {blue};
        check(gpu.submit({frame, {32, 32}, 1}, {{wrong, wrong, wrong}}).empty(), "Shaped fill batch rejected");
        check(gpu.submission_stats().draw_calls == (batched ? 1u : 3u),
              "Adjacent shaped fills of one pair must batch like other fills");
        host.finish("shaped-fill-retire.ppm");
        const auto again = pair_of("test.ellipse", "test.solid", solid_pair, ellipse_kinds, solid_kinds);
        check(gpu.register_shaped_fill(again).empty() && gpu.retiring_shaders() == 1,
              "An in-flight shaped fill must be replaced, keeping its pipelines for the frame");
        gpu.retire(frame++);
        check(gpu.retiring_shaders() == 0 && gpu.unregister_shaped_fill("test.ellipse", "test.solid").empty(),
              "Retired shaped fills may be unregistered");
        host.begin(gpu);
        check(gpu.submit({frame, {32, 32}, 1}, {{wrong}}).empty() && gpu.submission_stats().shaped_fills == 0 &&
                  gpu.submission_stats().procedural_fills == 1 && gpu.submission_stats().custom_shape_fallbacks == 1,
              "After removal the registered fill paints inside the fallback shape");
        host.finish("shaped-fill-unregistered.ppm");
        gpu.retire(frame++);
    }
}
// A host-owned producer renders each frame into its own image, at the extent external_texture_requests reports,
// with its own render pass recorded before the UI in the same submission. The UI samples it through an ordinary
// external_texture slot under an overlay, and must match the CPU reference given the producer's texels.
void external_texture_fixtures(Host& host) {
    using namespace kumihimo;
    UiDocument document;
    UiNode view;
    view.id = "view";
    view.properties["external_texture"] = std::string("scene");
    view.children.emplace_back().id = "badge";
    document.root.children.push_back(std::move(view));
    const auto tree = std::move(*UiTree::create(document).value);
    std::vector<ResolvedStyle> styles(tree->size());
    styles[0].padding = {8, 8, 8, 8};
    styles[0].align = Align::start;
    styles[0].background = {1, 1, 1, 1};
    styles[1].display = Display::stack;
    styles[1].width = Dimension::points(32);
    styles[1].height = Dimension::points(16);
    styles[1].background = {0, 0, 0, 1};
    styles[2].width = styles[2].height = Dimension::points(4);
    styles[2].stack_horizontal = Align::end;
    styles[2].stack_vertical = Align::start;
    styles[2].background = {1, 0, 0, 1};
    PlaceholderTextShaper text;
    const Size size{48, 32};
    const auto layout = std::move(*compute_layout({tree.get(), styles, size, &text}).value);

    VkAttachmentDescription attachment{};
    attachment.format = VK_FORMAT_R8G8B8A8_SRGB;
    attachment.samples = VK_SAMPLE_COUNT_1_BIT;
    attachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    attachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    attachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    attachment.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    attachment.finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    VkAttachmentReference reference{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = 1;
    subpass.pColorAttachments = &reference;
    // The previous frame's sampling finished before the clear; the frame is visible to the UI's fragment shader.
    VkSubpassDependency dependencies[2]{};
    dependencies[0] = {VK_SUBPASS_EXTERNAL,
                       0,
                       VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                       VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                       0,
                       VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                       0};
    dependencies[1] = {0,
                       VK_SUBPASS_EXTERNAL,
                       VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                       VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                       VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                       VK_ACCESS_SHADER_READ_BIT,
                       0};
    VkRenderPassCreateInfo pass_info{};
    pass_info.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
    pass_info.attachmentCount = 1;
    pass_info.pAttachments = &attachment;
    pass_info.subpassCount = 1;
    pass_info.pSubpasses = &subpass;
    pass_info.dependencyCount = 2;
    pass_info.pDependencies = dependencies;
    using Texel = std::array<std::uint8_t, 4>;
    struct Producer {
        Host& host;
        VkRenderPass pass = VK_NULL_HANDLE;
        VkFramebuffer framebuffer = VK_NULL_HANDLE;
        Image image;
        VkExtent2D extent{};
        void release() {
            if (framebuffer) vkDestroyFramebuffer(host.device, framebuffer, nullptr);
            framebuffer = VK_NULL_HANDLE;
            host.destroy(image);
        }
        ~Producer() {
            vkDeviceWaitIdle(host.device);
            release();
            if (pass) vkDestroyRenderPass(host.device, pass, nullptr);
        }
        void resize(VkExtent2D size) {
            release();
            extent = size;
            host.make_image(image, extent, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
            VkFramebufferCreateInfo info{};
            info.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
            info.renderPass = pass;
            info.attachmentCount = 1;
            info.pAttachments = &image.view;
            info.width = extent.width;
            info.height = extent.height;
            info.layers = 1;
            require(vkCreateFramebuffer(host.device, &info, nullptr, &framebuffer), "create producer framebuffer");
        }
        // The producer's scene: blue sky, a green ground band and a yellow object that moves with `step`.
        VkRect2D object(unsigned step) const {
            return {{std::int32_t(extent.width / 8 * (1 + step)), std::int32_t(extent.height / 4)},
                    {extent.width / 4, extent.height / 2}};
        }
        VkRect2D ground() const {
            return {{0, std::int32_t(extent.height * 3 / 4)}, {extent.width, extent.height - extent.height * 3 / 4}};
        }
        void record(VkCommandBuffer commands, unsigned step) const {
            VkClearValue sky{};
            sky.color.float32[2] = sky.color.float32[3] = 1;
            VkRenderPassBeginInfo info{};
            info.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
            info.renderPass = pass;
            info.framebuffer = framebuffer;
            info.renderArea = {{0, 0}, extent};
            info.clearValueCount = 1;
            info.pClearValues = &sky;
            vkCmdBeginRenderPass(commands, &info, VK_SUBPASS_CONTENTS_INLINE);
            VkClearAttachment green{VK_IMAGE_ASPECT_COLOR_BIT, 0, {}};
            VkClearAttachment yellow = green;
            green.clearValue.color.float32[1] = green.clearValue.color.float32[3] = 1;
            yellow.clearValue.color.float32[0] = yellow.clearValue.color.float32[1] = 1;
            yellow.clearValue.color.float32[3] = 1;
            const VkClearRect band{ground(), 0, 1};
            const VkClearRect mark{object(step), 0, 1};
            vkCmdClearAttachments(commands, 1, &green, 1, &band);
            vkCmdClearAttachments(commands, 1, &yellow, 1, &mark);
            vkCmdEndRenderPass(commands);
        }
        // The same texels on the CPU, sRGB-encoded with straight alpha.
        std::vector<std::uint8_t> texels(unsigned step) const {
            std::vector<std::uint8_t> bytes(std::size_t(extent.width) * extent.height * 4);
            const auto inside = [](VkRect2D r, unsigned x, unsigned y) {
                return x >= unsigned(r.offset.x) && x < r.offset.x + r.extent.width && y >= unsigned(r.offset.y) &&
                       y < r.offset.y + r.extent.height;
            };
            for (unsigned y = 0; y < extent.height; ++y)
                for (unsigned x = 0; x < extent.width; ++x) {
                    Texel color{0, 0, 255, 255};
                    if (inside(ground(), x, y)) color = {0, 255, 0, 255};
                    if (inside(object(step), x, y)) color = {255, 255, 0, 255};
                    std::memcpy(&bytes[(std::size_t(y) * extent.width + x) * 4], color.data(), 4);
                }
            return bytes;
        }
    } producer{host};
    require(vkCreateRenderPass(host.device, &pass_info, nullptr, &producer.pass), "create producer render pass");

    const auto vertex = shader("primitive.vertex.spv"), fragment = shader("primitive.fragment.spv"),
               image = shader("primitive.image.spv");
    VulkanContext context{host.physical, host.device, host.pass, VK_FORMAT_R8G8B8A8_SRGB, vertex, fragment, image, 8};
    VulkanRenderer gpu(context);
    std::uint64_t frame = 0, handle = 40;
    for (float scale : {1.0f, 1.25f, 1.5f, 2.0f}) {
        const auto requests = external_texture_requests({tree.get(), styles, &layout, scale});
        check(requests && requests.value->size() == 1 && requests.value->front().visible, "Producer request missing");
        const auto& request = requests.value->front();
        check(request.extent.width == std::uint32_t(std::ceil(32 * scale)) &&
                  request.extent.height == std::uint32_t(std::ceil(16 * scale)),
              "Producer extent follows the content box at this scale");
        // A new extent needs a new image: the old handle is released only after its last frame retired.
        if (handle != 40) check(gpu.unbind_image({handle}).empty(), "Retired producer image unbinds");
        producer.resize({request.extent.width, request.extent.height});
        check(gpu.bind_image({++handle}, producer.image.view, host.sampler).empty(), "Producer image binds");
        const ExternalTexture binding{"scene", {handle}, request.extent};
        PaintInput input{tree.get(), styles, &layout, &text};
        input.external_textures = {&binding, 1};
        const auto list = build_paint_list(input);
        check(bool(list), "External texture paint rejected");
        const auto extent = *capture_extent(size, scale).value;
        std::vector<std::uint8_t> previous;
        for (unsigned step : {0u, 2u}) {
            const auto texels = producer.texels(step);
            CpuFrameCapture cpu;
            check(cpu.bind_image({handle}, {{request.extent.width, request.extent.height}, texels}).empty(),
                  "CPU producer image binds");
            const auto expected = cpu.capture({0, size, scale, extent, &*list.value});
            check(bool(expected), "CPU external texture capture rejected");
            host.resize({extent.width, extent.height});
            host.begin(gpu);
            producer.record(host.layer_commands, step);
            const auto diagnostics = gpu.submit({++frame, size, scale}, *list.value);
            for (const auto& d : diagnostics) std::cerr << d.code << ' ' << d.path << ' ' << d.message << '\n';
            check(diagnostics.empty(), "GPU external texture submission rejected");
            check(has(gpu.bind_image({handle}, producer.image.view, host.sampler), "resource_in_use", "/image"),
                  "A producer image in flight cannot be rebound");
            const auto name = "external-texture-" + std::to_string(extent.width) + "-" + std::to_string(step);
            const auto actual = host.finish((name + ".ppm").c_str());
            gpu.retire(frame);
            check(actual.size() == expected.value->pixels.size(), "External texture capture extent differs");
            int error = 0;
            for (std::size_t i = 0; i < actual.size(); ++i)
                error = std::max(error, std::abs(int(actual[i]) - int(expected.value->pixels[i])));
            std::cout << name << ": CPU encoded error=" << error << '\n';
            check(error <= 2, "GPU producer frame differs from the CPU reference");
            const auto at = [&](float x, float y) {
                const auto index = (std::size_t(y * scale) * extent.width + std::size_t(x * scale)) * 4;
                return std::array<int, 3>{actual[index], actual[index + 1], actual[index + 2]};
            };
            const auto object = producer.object(step);
            const float object_x = 8 + (object.offset.x + object.extent.width / 2.f) / scale;
            check(at(object_x, 16) == std::array<int, 3>{255, 255, 0}, "The producer's object shows in the view");
            check(at(10, 22.5f) == std::array<int, 3>{0, 255, 0}, "The producer's ground shows in the view");
            check(at(38.5f, 9.5f) == std::array<int, 3>{255, 0, 0}, "The overlay paints above the producer frame");
            check(at(4, 4) == std::array<int, 3>{255, 255, 255}, "Outside the view keeps the UI background");
            check(previous.empty() || previous != actual, "A new producer frame changes the view");
            previous = actual;
        }
    }
    // A view of fractional size and place, inside a border or not, shows the producer's texels one to a pixel. The CPU
    // renderer samples linearly, so a stretched or shifted frame would blend at the object's edges.
    const auto linear = [&] {
        VkSamplerCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
        info.magFilter = info.minFilter = VK_FILTER_LINEAR;
        info.addressModeU = info.addressModeV = info.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        VkSampler sampler;
        require(vkCreateSampler(host.device, &info, nullptr, &sampler), "create linear producer sampler");
        return sampler;
    }();
    struct SamplerOwner {
        VkDevice device;
        VkSampler sampler;
        ~SamplerOwner() { vkDestroySampler(device, sampler, nullptr); }
    } owner{host.device, linear};
    styles[1].width = Dimension::points(31.6f);
    styles[1].height = Dimension::points(15.640625f);
    styles[1].border_color = {1, 1, 1, 1};
    for (const float border : {0.f, 1.f})
        for (const float scale : {1.f, 1.25f, 1.5f})
            for (const VkSampler sampler : {host.sampler, linear}) {
                styles[0].padding = {7.71875f, 8, 8, 8.3f};
                styles[1].border = {border, border, border, border};
                const auto moved = std::move(*compute_layout({tree.get(), styles, size, &text}).value);
                const auto request = external_texture_requests({tree.get(), styles, &moved, scale}).value->front();
                check(gpu.unbind_image({handle}).empty(), "Retired producer image unbinds");
                producer.resize({request.extent.width, request.extent.height});
                check(gpu.bind_image({++handle}, producer.image.view, sampler).empty(), "Producer image binds");
                const ExternalTexture binding{"scene", {handle}, request.extent};
                PaintInput input{tree.get(), styles, &moved, &text};
                input.external_textures = {&binding, 1};
                const auto list = std::move(*build_paint_list(input).value);
                const auto extent = *capture_extent(size, scale).value;
                const auto texels = producer.texels(1);
                CpuFrameCapture cpu;
                check(cpu.bind_image({handle}, {{request.extent.width, request.extent.height}, texels}).empty(),
                      "CPU producer image binds");
                const auto expected = cpu.capture({0, size, scale, extent, &list});
                check(bool(expected), "CPU external texture capture rejected");
                host.resize({extent.width, extent.height});
                host.begin(gpu);
                producer.record(host.layer_commands, 1);
                check(gpu.submit({++frame, size, scale}, list).empty(), "GPU external texture submission rejected");
                const auto actual = host.finish("external-texture-fractional.ppm");
                gpu.retire(frame);
                int error = 0;
                for (std::size_t i = 0; i < actual.size(); ++i)
                    error = std::max(error, std::abs(int(actual[i]) - int(expected.value->pixels[i])));
                check(error <= 2, "A fractional GPU producer frame differs from the CPU reference");
                unsigned wrong = 0;
                for (unsigned y = 0; y < extent.height; ++y)
                    for (unsigned x = 0; x < extent.width; ++x) {
                        const Point center{(x + .5f) / scale, (y + .5f) / scale};
                        const auto texel = external_texture_texel(request, binding, center);
                        if (!texel || (center.x > 34 && center.y < 14)) continue; // Outside, or under the overlay.
                        const auto* from =
                            &texels[(std::size_t(texel->y) * request.extent.width + std::size_t(texel->x)) * 4];
                        const auto* to = &actual[(std::size_t(y) * extent.width + x) * 4];
                        for (int c = 0; c < 3; ++c) wrong += std::abs(int(from[c]) - int(to[c])) > 2;
                    }
                check(wrong == 0, "Each pixel must show the texel external_texture_texel names, unblended");
            }
    check(gpu.unbind_image({handle}).empty(), "Final producer image unbinds");
    std::cout << "External texture producer frames passed at four scales (RGBA8 sRGB, tolerance 2/255).\n";
}
#ifdef KUMIHIMO_UI_FIXTURES
template<class T> T ui_take(kumihimo::Result<T> result) {
    if (!result) {
        std::string message;
        for (const auto& error : result.diagnostics)
            message += error.code + " at " + error.path + ": " + error.message + "\n";
        throw std::runtime_error(message);
    }
    return std::move(*result.value);
}
std::vector<std::uint8_t> ui_boundary_mask(const kumihimo::UiDrawList& list, kumihimo::CaptureExtent extent,
                                           float scale, unsigned subpixel_bits) {
    check(subpixel_bits >= 4 && subpixel_bits <= 32, "UI comparison requires declared raster subpixel precision");
    const double epsilon = std::ldexp(1.0, -static_cast<int>(subpixel_bits));
    std::vector<std::uint8_t> mask(std::size_t(extent.width) * extent.height);
    struct Clip {
        double left, top, right, bottom;
    };
    Clip clip{0, 0, double(extent.width), double(extent.height)};
    std::vector<Clip> clips;
    const auto mark = [&](kumihimo::Rect rect) {
        const double left = double(rect.origin.x) * scale, top = double(rect.origin.y) * scale;
        const double right = (double(rect.origin.x) + rect.size.width) * scale;
        const double bottom = (double(rect.origin.y) + rect.size.height) * scale;
        const auto limit = [](double value, std::uint32_t maximum) {
            return static_cast<std::uint32_t>(std::clamp(std::ceil(value - 0.5), 0.0, double(maximum)));
        };
        const auto x0 = limit(std::max(clip.left, left - epsilon), extent.width);
        const auto x1 = limit(std::min(clip.right, right + epsilon), extent.width);
        const auto y0 = limit(std::max(clip.top, top - epsilon), extent.height);
        const auto y1 = limit(std::min(clip.bottom, bottom + epsilon), extent.height);
        for (auto y = y0; y < y1; ++y) {
            const double py = y + 0.5;
            const bool horizontal = std::abs(py - top) <= epsilon || std::abs(py - bottom) <= epsilon;
            for (auto x = x0; x < x1; ++x)
                if (horizontal || std::abs(x + 0.5 - left) <= epsilon || std::abs(x + 0.5 - right) <= epsilon)
                    mask[std::size_t(y) * extent.width + x] = 255;
        }
    };
    // Hard rounded coverage keeps a pixel whose center has signed distance <= 0 from the clamped
    // rounded box (CPU in double, GPU in float). Centers within `tolerance` device pixels of that
    // boundary can round either way; straight edges remain covered by `mark`.
    const double tolerance = std::max(epsilon, std::ldexp(1.0, -10));
    const auto mark_rounded = [&](kumihimo::Rect rect, double radius) {
        const double w = rect.size.width, h = rect.size.height, r = std::min(radius, std::min(w, h) * 0.5);
        if (r <= 0 || w <= 0 || h <= 0) return;
        const double left = double(rect.origin.x) * scale, top = double(rect.origin.y) * scale;
        const auto limit = [](double value, std::uint32_t maximum) {
            return static_cast<std::uint32_t>(std::clamp(std::ceil(value - 0.5), 0.0, double(maximum)));
        };
        const auto x0 = limit(std::max(clip.left, left - tolerance), extent.width);
        const auto x1 = limit(std::min(clip.right, left + w * scale + tolerance), extent.width);
        const auto y0 = limit(std::max(clip.top, top - tolerance), extent.height);
        const auto y1 = limit(std::min(clip.bottom, top + h * scale + tolerance), extent.height);
        for (auto y = y0; y < y1; ++y)
            for (auto x = x0; x < x1; ++x) {
                const double lx = (x + 0.5) / scale - rect.origin.x, ly = (y + 0.5) / scale - rect.origin.y;
                const double qx = std::abs(lx - w * 0.5) - (w * 0.5 - r), qy = std::abs(ly - h * 0.5) - (h * 0.5 - r);
                const double distance =
                    std::hypot(std::max(qx, 0.0), std::max(qy, 0.0)) + std::min(std::max(qx, qy), 0.0) - r;
                if (std::abs(distance) * scale <= tolerance) mask[std::size_t(y) * extent.width + x] = 255;
            }
    };
    // Snapped straight edges lie between pixels, away from every sample. On the arcs of smooth shapes a sample can
    // round either way, so mark the pixels whose samples come that near.
    const auto mark_smooth = [&](kumihimo::Rect rect, double radius) {
        const double w = rect.size.width, h = rect.size.height, r = std::min(radius, std::min(w, h) * 0.5);
        if (r <= 0 || w <= 0 || h <= 0) return;
        for (std::uint32_t y = 0; y < extent.height; ++y)
            for (std::uint32_t x = 0; x < extent.width; ++x)
                for (unsigned sample = 0; sample < 16; ++sample) {
                    const double lx = (x + (sample % 4 + .5) / 4) / scale - rect.origin.x;
                    const double ly = (y + (sample / 4 + .5) / 4) / scale - rect.origin.y;
                    const double qx = std::abs(lx - w * 0.5) - (w * 0.5 - r);
                    const double qy = std::abs(ly - h * 0.5) - (h * 0.5 - r);
                    if (qx > 0 && qy > 0 && std::abs(std::hypot(qx, qy) - r) * scale <= tolerance)
                        mask[std::size_t(y) * extent.width + x] = 255;
                }
    };
    // Translations, such as those that place icons, move a command's rectangle. Others change what an edge is.
    std::vector<kumihimo::Affine2D> moves{{}};
    kumihimo::detail::BorderBoxes borders;
    const auto shown = [&](kumihimo::Rect rect) { return moves.back().bounds(rect); };
    for (const auto& original : list.commands) {
        const auto command = std::visit(
            [&](const auto& value) -> kumihimo::DrawCommand {
                const auto aligned = kumihimo::detail::snapped(value, moves.back(), scale, borders);
                borders.apply(value, moves.back(), scale);
                if (aligned) return *aligned;
                return value;
            },
            original);
        if (const auto* pushed = std::get_if<kumihimo::PushClip>(&command)) {
            const auto rect = shown(pushed->rect);
            clips.push_back(clip);
            clip = {std::max(clip.left, double(rect.origin.x) * scale),
                    std::max(clip.top, double(rect.origin.y) * scale),
                    std::min(clip.right, (double(rect.origin.x) + rect.size.width) * scale),
                    std::min(clip.bottom, (double(rect.origin.y) + rect.size.height) * scale)};
        } else if (std::holds_alternative<kumihimo::PopClip>(command)) {
            check(!clips.empty(), "Unbalanced UI comparison clips");
            clip = clips.back();
            clips.pop_back();
        } else if (const auto* image = std::get_if<kumihimo::DrawImage>(&command))
            mark(shown(image->rect));
        else if (const auto* rect = std::get_if<kumihimo::DrawRect>(&command)) {
            check(rect->shape == kumihimo::FillShape::rectangle && !rect->procedural && !rect->custom_shape,
                  "Extend the UI comparison oracle before adding ellipse, procedural or custom-shape fills");
            if (rect->antialias) {
                mark_smooth(shown(rect->rect), rect->corner_radius);
            } else {
                mark(shown(rect->rect));
                mark_rounded(shown(rect->rect), rect->corner_radius);
            }
        } else if (const auto* border = std::get_if<kumihimo::DrawBorder>(&command)) {
            const auto mark_edges = [&](kumihimo::Rect edges, double radius) {
                if (border->antialias) return mark_smooth(edges, radius);
                mark(edges);
                mark_rounded(edges, radius);
            };
            mark_edges(shown(border->rect), border->corner_radius);
            const auto& w = border->widths;
            const kumihimo::Rect inner{
                {border->rect.origin.x + w.left, border->rect.origin.y + w.top},
                {border->rect.size.width - w.left - w.right, border->rect.size.height - w.top - w.bottom}};
            if (inner.size.width > 0 && inner.size.height > 0)
                mark_edges(shown(inner),
                           std::max(0.0, double(border->corner_radius) - std::max({w.top, w.right, w.bottom, w.left})));
        } else if (const auto* pushed = std::get_if<kumihimo::PushTransform>(&command)) {
            const auto& t = pushed->transform;
            check(t.a == 1 && t.b == 0 && t.c == 0 && t.d == 1,
                  "Extend the UI comparison oracle before adding transforms beyond translation");
            auto moved = moves.back();
            moved.tx += t.tx;
            moved.ty += t.ty;
            moves.push_back(moved);
        } else if (std::holds_alternative<kumihimo::PopTransform>(command)) {
            check(moves.size() > 1, "Unbalanced UI comparison transforms");
            moves.pop_back();
        } else if (const auto* shadow = std::get_if<kumihimo::DrawShadow>(&command)) {
            // A soft outer shadow has no edge that a sample could fall on either side of, so it excludes no pixel.
            check(!shadow->inset && shadow->softness > 0,
                  "Extend the UI comparison oracle before adding inset or hard shadows");
        } else if (std::holds_alternative<kumihimo::PushBorderBox>(command) ||
                   std::holds_alternative<kumihimo::PopBorderBox>(command)) {
        } else if (std::holds_alternative<kumihimo::DrawPath>(command) ||
                   std::holds_alternative<kumihimo::DrawStroke>(command)) {
            // Vector outlines and strokes stay compared to their edges: they exclude no pixel.
        } else
            check(false, "UI comparison supports atlas-lowered paint only");
    }
    check(clips.empty() && moves.size() == 1, "Unbalanced UI comparison clips or transforms");
    return mask;
}
void latest_ui_fixtures(Host& host) {
    const kumihimo::UiDrawList boundary_probe{{kumihimo::DrawRect{{{0.5f, 0}, {2, 4}}, {1, 1, 1, 1}}}};
    const auto probe = ui_boundary_mask(boundary_probe, {4, 4}, 1, 8);
    check(std::count(probe.begin(), probe.end(), 255) == 8 && probe[0] == 255 && probe[1] == 0 && probe[2] == 255,
          "UI boundary oracle must exclude only pixel centers on subpixel-ambiguous edges");
    const auto separated = ui_boundary_mask({{kumihimo::DrawRect{{{0.51f, 0}, {2, 4}}, {1, 1, 1, 1}}}}, {4, 4}, 1, 8);
    check(std::count(separated.begin(), separated.end(), 255) == 0, "UI boundary oracle masks stable pixels");
    // Rounded geometry masks only pixel centers near its arcs. A 4x4 circle has none; a radius-5
    // corner centered at (5.5, 5.5) passes through pixel (2, 1)'s center (a 3-4-5 offset), while
    // pixel (2, 2) lies inside and (3, 3) deeper inside, away from the straight edges.
    const auto circle = ui_boundary_mask({{kumihimo::DrawRect{{{0, 0}, {4, 4}}, {1, 1, 1, 1}, 2}}}, {4, 4}, 1, 8);
    check(std::count(circle.begin(), circle.end(), 255) == 0,
          "UI rounded oracle must keep pixel centers away from the arc");
    const auto arc =
        ui_boundary_mask({{kumihimo::DrawRect{{{0.5f, 0.5f}, {20, 20}}, {1, 1, 1, 1}, 5}}}, {12, 12}, 1, 8);
    check(arc[1 * 12 + 2] == 255 && arc[2 * 12 + 2] == 0 && arc[3 * 12 + 3] == 0,
          "UI rounded oracle must mask pixel centers on the arc only");
    VkPhysicalDeviceProperties properties;
    vkGetPhysicalDeviceProperties(host.physical, &properties);
    std::cout << "UI raster subpixel precision bits=" << properties.limits.subPixelPrecisionBits << '\n';
    struct Rasterizer final : kumihimo::GlyphRasterizer {
        std::uint64_t face_revision(kumihimo::FontId font) const override { return font.value == 0 ? 1 : 0; }
        kumihimo::Result<kumihimo::GlyphBitmap> rasterize(const kumihimo::GlyphRasterRequest& request) override {
            if (request.glyph == ' ') return {kumihimo::GlyphBitmap{}, {}};
            const float em = request.pixel_size_64 / 64.f;
            const auto width = static_cast<std::uint32_t>(std::ceil(0.4f * em));
            const auto height = static_cast<std::uint32_t>(std::ceil(0.7f * em));
            kumihimo::GlyphBitmap bitmap{width, height, static_cast<std::int32_t>(std::round(0.05f * em)),
                                         static_cast<std::int32_t>(std::round(0.8f * em)),
                                         std::vector<std::uint8_t>(width * height)};
            const auto rows = kumihimo::detail::placeholder_glyph(request.glyph);
            for (std::uint32_t y = 0; y < height; ++y)
                for (std::uint32_t x = 0; x < width; ++x)
                    bitmap.coverage[y * width + x] = rows[y * 7 / height] & (1u << (4 - x * 5 / width)) ? 255 : 0;
            return {std::move(bitmap), {}};
        }
    } rasterizer;
    kumihimo::GlyphCache cache(rasterizer);
    kumihimo::CpuFrameCapture cpu(&cache);
    const auto vertex = shader("primitive.vertex.spv"), fragment = shader("primitive.fragment.spv");
    const auto image = shader("primitive.image.spv"), batch = shader("primitive.batch.spv");
    kumihimo::VulkanContext context{host.physical, host.device, host.pass, VK_FORMAT_R8G8B8A8_SRGB,
                                    vertex,        fragment,    image,     32};
    kumihimo::VulkanRenderer reference(context);
    context.batch_vertex_spirv = batch;
    kumihimo::VulkanRenderer adjacent(context);
    VkSamplerCreateInfo sampler_info{};
    sampler_info.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    sampler_info.magFilter = sampler_info.minFilter = VK_FILTER_LINEAR;
    sampler_info.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    sampler_info.addressModeU = sampler_info.addressModeV = sampler_info.addressModeW =
        VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    VkSampler sampler;
    require(vkCreateSampler(host.device, &sampler_info, nullptr, &sampler), "UI regression sampler");
    struct SamplerOwner {
        VkDevice device;
        VkSampler sampler;
        ~SamplerOwner() { vkDestroySampler(device, sampler, nullptr); }
    } owner{host.device, sampler};
    std::set<std::string, std::less<>> remaining{"stack-initial",
                                                 "stack-zoomed",
                                                 "stack-resized",
                                                 "grid-initial",
                                                 "grid-edited",
                                                 "grid-narrow",
                                                 "grid-restored",
                                                 "popup-initial",
                                                 "popup-tooltip",
                                                 "popup-open",
                                                 "popup-scrolled",
                                                 "popup-resized",
                                                 "modal-initial",
                                                 "modal-open",
                                                 "modal-confirmed",
                                                 "modal-narrow-scrolled",
                                                 "tree-initial",
                                                 "tree-expanded",
                                                 "tree-selected",
                                                 "tree-collapsed",
                                                 "tree-narrow-scrolled",
                                                 "menu-initial",
                                                 "menu-open",
                                                 "menu-context",
                                                 "menu-resized",
                                                 "settings-initial",
                                                 "settings-dropdown",
                                                 "settings-slider",
                                                 "settings-split-dragged",
                                                 "settings-narrow",
                                                 "settings-restored"};
    std::map<std::string, std::vector<std::uint8_t>> initial_pixels;
    std::filesystem::create_directories(artifact_directory());
    std::ofstream summary(artifact_directory() / "latest-ui.tsv");
    summary
        << "state\tscale\twidth\theight\tboundary_pixels\tmax_cpu_linear_error\tmax_cpu_encoded_error\tmax_batch_encoded_error\tmax_layer_encoded_error\n";
    check(bool(summary), "Cannot create latest UI comparison summary");
    const auto decode = [](std::uint8_t byte) {
        const double value = byte / 255.0;
        return value <= 0.04045 ? value / 12.92 : std::pow((value + 0.055) / 1.055, 2.4);
    };
    std::uint64_t reference_frame = 0, batch_frame = 0;
    std::size_t captures = 0;
    const kumihimo::examples::FrameObserver observe = [&](std::string_view name, kumihimo::Size size,
                                                          const kumihimo::UiDrawList& paint) {
        check(remaining.erase(std::string(name)) == 1, "Unexpected or repeated latest UI state");
        kumihimo::UiDrawList source = paint;
        source.commands.insert(source.commands.begin(), kumihimo::DrawRect{{{0, 0}, size}, {1, 1, 1, 1}});
        for (float scale : {1.f, 1.25f, 1.5f, 2.f}) {
            const auto extent = ui_take(kumihimo::capture_extent(size, scale));
            const auto expected = ui_take(cpu.capture({captures, size, scale, extent, &source}));
            check(expected == ui_take(cpu.capture({captures, size, scale, extent, &source})),
                  "Repeated latest UI CPU capture differs");
            const auto prefix = "ui-" + std::string(name) + "-" + std::to_string(static_cast<int>(scale * 100));
            const auto atlas = ui_take(kumihimo::prepare_glyph_atlas(source, cache, scale, {1}));
            const auto boundary =
                ui_boundary_mask(atlas.draw_list, extent, scale, properties.limits.subPixelPrecisionBits);
            const auto boundary_count = std::count(boundary.begin(), boundary.end(), 255);
            check(boundary_count * 20 < static_cast<std::ptrdiff_t>(boundary.size()),
                  "UI comparison must retain more than 95% of CPU reference pixels");
            host.upload_atlas(atlas);
            for (std::size_t i = 0; i < atlas.pages.size(); ++i) {
                check(reference.bind_image(atlas.pages[i].image, host.atlas_images[i].view, sampler).empty(),
                      "UI reference atlas binding failed");
                check(adjacent.bind_image(atlas.pages[i].image, host.atlas_images[i].view, sampler).empty(),
                      "UI batch atlas binding failed");
            }
            host.resize({extent.width, extent.height});
            auto render = [&](kumihimo::VulkanRenderer& renderer, std::uint64_t& frame, const char* suffix,
                              const kumihimo::UiDrawList& list) {
                host.begin(renderer);
                const auto diagnostics = renderer.submit({++frame, size, scale}, list);
                for (const auto& error : diagnostics)
                    std::cerr << name << ": " << error.code << " at " << error.path << ": " << error.message << '\n';
                check(diagnostics.empty(), "Latest UI GPU submission failed");
                auto pixels = host.finish((prefix + suffix + ".ppm").c_str());
                renderer.retire(frame);
                return pixels;
            };
            // An sRGB attachment is encoded and rounded after every blend, by the CPU to the nearest code and by a
            // device within its own precision, so what overlaps adds up their differences. One layer around the frame
            // blends in unquantized linear light and encodes once, which leaves what the commands cover to compare.
            const auto layered = [](kumihimo::UiDrawList list) {
                list.commands.insert(list.commands.begin(), kumihimo::PushLayer{});
                list.commands.push_back(kumihimo::PopLayer{});
                return list;
            };
            const auto layered_source = layered(source), layered_atlas = layered(atlas.draw_list);
            const auto layer_expected = ui_take(cpu.capture({captures, size, scale, extent, &layered_source}));
            const auto layer_actual = render(reference, reference_frame, "-layer", layered_atlas);
            const auto actual = render(reference, reference_frame, "-reference", atlas.draw_list);
            const auto batched = render(adjacent, batch_frame, "-batch", atlas.draw_list);
            check(batched == render(adjacent, batch_frame, "-repeat", atlas.draw_list),
                  "Repeated latest UI GPU capture differs");
            double cpu_error = 0;
            int cpu_encoded_error = 0, batch_error = 0, layer_error = 0;
            std::size_t worst = 0;
            check(actual.size() == expected.pixels.size() && batched.size() == actual.size() &&
                      layer_actual.size() == layer_expected.pixels.size() && layer_actual.size() == actual.size(),
                  "UI capture extent differs");
            for (std::size_t i = 0; i < actual.size(); ++i) {
                const double a = i % 4 == 3 ? actual[i] / 255.0 : decode(actual[i]);
                const double b = i % 4 == 3 ? expected.pixels[i] / 255.0 : decode(expected.pixels[i]);
                if (!boundary[i / 4]) {
                    if (std::abs(a - b) > cpu_error) {
                        cpu_error = std::abs(a - b);
                        worst = i;
                    }
                    cpu_encoded_error = std::max(cpu_encoded_error, std::abs(int(actual[i]) - int(expected.pixels[i])));
                    layer_error = std::max(layer_error, std::abs(int(layer_actual[i]) - int(layer_expected.pixels[i])));
                }
                batch_error = std::max(batch_error, std::abs(int(actual[i]) - int(batched[i])));
            }
            std::ofstream cpu_image(artifact_directory() / (prefix + "-cpu.ppm"), std::ios::binary);
            cpu_image << "P6\n" << extent.width << ' ' << extent.height << "\n255\n";
            for (std::size_t i = 0; i < expected.pixels.size(); i += 4)
                cpu_image.write(reinterpret_cast<const char*>(expected.pixels.data() + i), 3);
            check(bool(cpu_image), "Cannot write UI CPU artifact");
            std::ofstream mask_image(artifact_directory() / (prefix + "-boundary.pgm"), std::ios::binary);
            mask_image << "P5\n" << extent.width << ' ' << extent.height << "\n255\n";
            mask_image.write(reinterpret_cast<const char*>(boundary.data()),
                             static_cast<std::streamsize>(boundary.size()));
            check(bool(mask_image), "Cannot write UI boundary mask");
            summary << name << '\t' << scale << '\t' << extent.width << '\t' << extent.height << '\t' << boundary_count
                    << '\t' << cpu_error << '\t' << cpu_encoded_error << '\t' << batch_error << '\t' << layer_error
                    << std::endl;
            check(bool(summary), "Cannot write latest UI comparison summary");
            std::cout << prefix << ": CPU linear error=" << cpu_error << " at (" << (worst / 4) % extent.width << ','
                      << (worst / 4) / extent.width << ") channel=" << worst % 4
                      << ", CPU encoded error=" << cpu_encoded_error << ", batch encoded error=" << batch_error
                      << ", layer encoded error=" << layer_error << ", boundary pixels=" << boundary_count << '\n';
            check(layer_error <= 1, "Latest UI GPU differs from scalar CPU in one layer (encoded tolerance 1/255)");
            check(cpu_encoded_error <= 3, "Latest UI GPU differs from scalar CPU (encoded tolerance 3/255)");
            check(batch_error <= 2, "Latest UI batch differs from reference (encoded tolerance 2/255)");
            const auto initial_key =
                std::string(name.substr(0, name.find('-'))) + "-" + std::to_string(static_cast<int>(scale * 100));
            if (name.ends_with("-initial"))
                initial_pixels.emplace(initial_key, actual);
            else {
                const auto initial = initial_pixels.find(initial_key);
                check(initial != initial_pixels.end(), "Capture the initial UI state before its operations");
                check(actual != initial->second, "Latest UI operation did not change captured pixels");
            }
            for (const auto& page : atlas.pages) {
                check(reference.unbind_image(page.image).empty(), "UI reference atlas retirement failed");
                check(adjacent.unbind_image(page.image).empty(), "UI batch atlas retirement failed");
            }
            host.clear_atlas();
            ++captures;
        }
    };
    using namespace kumihimo::examples;
    check(run_viewport_toolbar(observe) == 0, "Viewport toolbar GPU regression failed");
    check(run_grid_inspector(observe) == 0, "Grid Inspector GPU regression failed");
    check(run_popup_tooltip(observe) == 0, "Popup/Tooltip GPU regression failed");
    check(run_modal_dialog(observe) == 0, "Modal/Dialog GPU regression failed");
    check(run_tree_list(observe) == 0, "TreeView/ListView GPU regression failed");
    check(run_menu_context(observe) == 0, "Menu/ContextMenu GPU regression failed");
    check(run_settings_starter(observe) == 0, "Settings/SplitPane GPU regression failed");
    check(remaining.empty() && captures == 124, "Latest UI regression did not capture all 31 states at four scales");
    std::cout
        << "Latest UI GPU regression passed: 31 states, 124 scale cases, reference/batch/repeat, scalar CPU comparisons.\n";
}
#endif
// GPU intervals arrive at the retire that covers their frame, join that frame and never wait, and measuring changes no
// pixel. Durations are compared only with the wall time around their execution.
void timing_fixtures(Host& host) {
    using kumihimo::FrameOutcome;
    using kumihimo::SampleStatus;
    const auto vertex = shader("primitive.vertex.spv"), fragment = shader("primitive.fragment.spv"),
               image = shader("primitive.image.spv"), batch = shader("primitive.batch.spv"),
               backdrop = shader("primitive.backdrop.spv");
    std::uint32_t count = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(host.physical, &count, nullptr);
    std::vector<VkQueueFamilyProperties> families(count);
    vkGetPhysicalDeviceQueueFamilyProperties(host.physical, &count, families.data());
    const bool supported = families.at(host.queue_family).timestampValidBits > 0;

    auto profiler = std::move(*kumihimo::FrameProfiler::create({.enabled = true}).value);
    auto other = std::move(*kumihimo::FrameProfiler::create({.enabled = true}).value);
    kumihimo::VulkanContext context{host.physical, host.device, host.pass, VK_FORMAT_R8G8B8A8_SRGB,
                                    vertex,        fragment,    image,     1};
    context.batch_vertex_spirv = batch;
    context.backdrop_spirv = backdrop;
    kumihimo::VulkanRenderer untimed(context);
    context.timestamp_queue_family = count;
    bool rejected = false;
    try {
        kumihimo::VulkanRenderer invalid(context);
    } catch (const std::invalid_argument&) {
        rejected = true;
    }
    check(rejected, "A queue family the device does not have was accepted");
    context.timestamp_queue_family = host.queue_family;
    kumihimo::VulkanRenderer timed(context);

    constexpr unsigned side = 512;
    host.resize({side, side});
    const kumihimo::Rect all{{0, 0}, {float(side), float(side)}};
    kumihimo::UiDrawList plain, layered;
    for (int i = 0; i < 64; ++i) plain.commands.push_back(kumihimo::DrawRect{all, {0.2f, 0.4f, 0.8f, 0.1f}, 20});
    layered.commands.push_back(kumihimo::DrawRect{{{0, 0}, {256, 512}}, {1, 0.5f, 0, 1}});
    kumihimo::PushLayer blurred{0.5f};
    blurred.backdrop_blur = kumihimo::LayerBackdropBlur{{{64, 64}, {384, 384}}, 8};
    layered.commands.push_back(blurred);
    layered.commands.insert(layered.commands.end(), plain.commands.begin(), plain.commands.end());
    layered.commands.push_back(kumihimo::PopLayer{});
    const auto submit = [&](kumihimo::VulkanRenderer& renderer, kumihimo::FrameProfiler& into, std::uint64_t frame,
                            const kumihimo::UiDrawList& list) {
        into.begin(frame);
        const auto errors = renderer.submit({frame, {float(side), float(side)}, 1}, list);
        into.end(FrameOutcome::unchanged);
        for (const auto& error : errors) std::cerr << error.code << ' ' << error.path << ' ' << error.message << '\n';
        check(errors.empty(), "Timed submission failed");
    };
    const auto gpu = [](const kumihimo::FrameProfiler& from, std::uint64_t frame) {
        for (const auto& profile : from.snapshot().frames)
            if (profile.submission == frame) return profile.gpu;
        throw std::runtime_error("No profile for a submitted frame");
    };

    untimed.set_profiler(&profiler);
    host.begin(untimed);
    submit(untimed, profiler, 1, layered);
    const auto expected = host.finish("timing-off.ppm");
    untimed.retire(1);
    check(gpu(profiler, 1).status == SampleStatus::unsupported, "A renderer without a queue family measured");
    untimed.set_profiler(nullptr);
    profiler.clear();

    // Without a profiler, or with one that is off, nothing is measured.
    host.begin(timed);
    check(timed.submit({1, {float(side), float(side)}, 1}, layered).empty(), "Unprofiled submission failed");
    timed.set_profiler(&profiler);
    profiler.enable(false);
    submit(timed, profiler, 2, plain);
    profiler.enable(true);
    (void)host.finish("timing-none.ppm");
    timed.retire(2);
    check(profiler.snapshot().recorded == 0 && profiler.snapshot().discarded_gpu == 0, "Disabled profiling measured");
    if (!supported) {
        host.begin(timed);
        submit(timed, profiler, 3, plain);
        (void)host.finish("timing-unsupported.ppm");
        timed.retire(3);
        check(gpu(profiler, 3).status == SampleStatus::unsupported, "A queue without timestamps measured");
        std::cout << "GPU timing: the queue family has no timestamps.\n";
        return;
    }

    const auto started = std::chrono::steady_clock::now();
    host.begin(timed);
    submit(timed, profiler, 3, layered);
    check(host.finish("timing-on.ppm") == expected, "Measuring changed pixels");
    const auto wall = std::uint64_t(
        std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - started).count());
    check(gpu(profiler, 3).status == SampleStatus::pending, "A result arrived before its frame retired");
    timed.retire(2);
    check(gpu(profiler, 3).status == SampleStatus::pending, "Retiring an earlier frame read a later one");
    timed.retire(3);
    const auto measured = gpu(profiler, 3);
    check(measured.status == SampleStatus::available && *measured.nanoseconds > 0 && *measured.nanoseconds <= wall,
          "A layered GPU interval must be positive and within the wall time around it");
    std::cout << "GPU timing: " << *measured.nanoseconds << " ns of " << wall << " ns wall time.\n";

    // Every slot in flight, one frame more, then partial retirement and reuse of the freed slots.
    constexpr auto slots = std::uint64_t(kumihimo::max_vulkan_timed_submissions);
    host.begin(timed);
    for (std::uint64_t i = 0; i <= slots; ++i) submit(timed, profiler, 4 + i, plain);
    check(gpu(profiler, 4 + slots - 1).status == SampleStatus::pending &&
              gpu(profiler, 4 + slots).status == SampleStatus::dropped,
          "A submission without a free slot must drop its measurement and draw");
    (void)host.finish("timing-slots.ppm");
    timed.retire(5);
    check(gpu(profiler, 4).status == SampleStatus::available && gpu(profiler, 5).status == SampleStatus::available &&
              gpu(profiler, 6).status == SampleStatus::pending,
          "Partial retirement reads only the frames it covers");
    host.begin(timed);
    submit(timed, profiler, 20, plain);
    submit(timed, profiler, 21, layered);
    submit(timed, profiler, 22, plain);
    check(gpu(profiler, 21).status == SampleStatus::pending && gpu(profiler, 22).status == SampleStatus::dropped,
          "Only retired frames free their slots");
    (void)host.finish("timing-reuse.ppm");
    timed.retire(UINT64_MAX);
    for (const std::uint64_t frame : {6, 11, 20, 21})
        check(gpu(profiler, frame).status == SampleStatus::available, "A completed frame has no GPU interval");
    check(profiler.snapshot().discarded_gpu == 0, "A joined result was discarded");

    // Abandoned commands never write their queries, in slots used before and not, and free the slots at once.
    kumihimo::VulkanRenderer unused(context);
    unused.set_profiler(&other);
    host.begin(unused);
    submit(unused, other, 1, layered);
    timed.set_target({host.commands, host.extent, host.layer_commands, host.readable()});
    submit(timed, profiler, 30, layered);
    // The host resets both buffers without executing them.
    host.begin(unused);
    unused.abandon(1);
    timed.abandon(30);
    check(gpu(other, 1).status == SampleStatus::dropped && gpu(profiler, 30).status == SampleStatus::dropped,
          "An abandoned frame keeps waiting for its interval");
    for (std::uint64_t i = 0; i < slots; ++i) submit(unused, other, 2 + i, plain);
    check(gpu(other, 1 + slots).status == SampleStatus::pending, "An abandoned frame kept its slot");
    // Results the previous profiler waited for are dropped, and never reach the next one.
    unused.set_profiler(&profiler);
    check(gpu(other, 2).status == SampleStatus::dropped, "A replaced profiler keeps waiting");
    submit(unused, profiler, 40, plain);
    check(gpu(profiler, 40).status == SampleStatus::dropped, "A replaced profiler's slots were reused in flight");
    (void)host.finish("timing-abandoned.ppm");
    unused.retire(UINT64_MAX);
    timed.retire(UINT64_MAX);
    check(profiler.snapshot().discarded_gpu == 0 && other.snapshot().discarded_gpu == 0,
          "A result reached the wrong profiler");

    // The queries are reset outside a render pass, so a target without that buffer cannot be measured.
    host.begin(timed);
    timed.set_target({host.commands, host.extent});
    submit(timed, profiler, 50, plain);
    (void)host.finish("timing-no-layers.ppm");
    timed.retire(50);
    check(gpu(profiler, 50).status == SampleStatus::unsupported, "A target without a layers buffer measured");
}
int main(int argc, char** argv) {
    try {
        const bool latest_ui = argc == 2 && std::string_view(argv[1]) == "--latest-ui";
        check(argc == 1 || latest_ui, "Usage: kumihimo_vulkan_tests [--latest-ui]");
        {
            Host host;
            host.initialize();
            host.make_texture();
            if (latest_ui) {
#ifdef KUMIHIMO_UI_FIXTURES
                latest_ui_fixtures(host);
#else
                throw std::runtime_error("--latest-ui requires KUMIHIMO_BUILD_EXAMPLES=ON");
#endif
            } else {
                fixtures(host);
                glyph_fixtures(host);
                fixtures(host, true);
                glyph_fixtures(host, true);
                batch_fixtures(host);
                timing_fixtures(host);
                runner_fixtures(host);
                cpu_reference_fixtures(host);
                procedural_fixtures(host);
                texture_fill_fixtures(host);
                fill_sampler_fixtures(host);
                shader_reload_fixtures(host);
                custom_shape_fixtures(host);
                shaped_fill_fixtures(host);
                layer_fixtures(host);
                surface_budget_fixtures(host);
                backdrop_fixtures(host);
                layer_effect_fixtures(host);
                path_fixtures(host);
                external_texture_fixtures(host);
#ifdef KUMIHIMO_REAL_GLYPH_FIXTURES
                real_glyph_fixtures(host);
                real_runner_fixtures(host);
#endif
            }
        }
        check(validation_errors == 0, "Vulkan validation errors occurred");
        if (!latest_ui)
            std::cout
                << "Vulkan GPU primitive, image, placeholder Text/menu, scale, rejection and retirement fixtures passed (RGBA8 sRGB, tolerance 2/255).\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
