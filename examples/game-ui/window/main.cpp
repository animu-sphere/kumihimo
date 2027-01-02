// The game UI in a Win32 window, drawn by the Vulkan backend: the same game, menus and HUD that ../main.cpp checks without
// a window, with the skills' cooldowns and a failing readout drawn by shaders of the game's own. The host owns the window, its input, the
// device, the swapchain and time; the game draws no world. With --hot-reload it rebuilds an edited shader and replaces
// it while the game runs, and a shader that is refused leaves the HUD as it is.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef UNICODE
#define UNICODE
#endif
#include <windows.h>
#include <windowsx.h>
#include <Xinput.h>
#define VK_USE_PLATFORM_WIN32_KHR
#include <kumihimo/render/glyph_atlas.hpp>
#include <kumihimo/style/shader_set.hpp>
#include <kumihimo/text/glyph_cache.hpp>
#include <kumihimo/ui/document_reload.hpp>
#include <kumihimo/vulkan/renderer.hpp>
#include <kumihimo/vulkan/shader_reload.hpp>
#include "../game/game.hpp"
#include "../../settings-starter/native_win32.hpp"
#include "../../vulkan-menu/host/gamepad.hpp"
#include "../../vulkan-menu/host/shader_reload.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {
using namespace game_ui;
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;
using Outcome = VulkanShaderOutcome;

constexpr std::uint32_t frames_in_flight = 2;
const GlyphAtlasLimits atlas_limits{.page_size = 512, .pages = 8, .glyphs = 8192};
constexpr PointerId mouse{1};
constexpr float wheel_step = 48;    // Logical units for each notch of the wheel.
constexpr double longest_step = .1; // A frame that took longer, as while the window is dragged, moves the game by this.
constexpr std::chrono::milliseconds reload_poll{100}, reload_settle{300};

void vk(VkResult result, const char* operation) {
    if (result != VK_SUCCESS) throw std::runtime_error(std::string(operation) + ": " + std::to_string(result));
}
std::string read_bytes(const fs::path& path) {
    auto bytes = shader_reload::read(path);
    if (!bytes) throw std::runtime_error("Cannot read " + path.string());
    return std::move(*bytes);
}
void write_bytes(const fs::path& path, const std::string& bytes) {
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    file.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    if (!file) throw std::runtime_error("Cannot write " + path.string());
}
std::vector<std::uint32_t> primitive(const char* stage) {
    const auto bytes = read_bytes(fs::path(GAME_UI_SHADER_DIR) / ("primitive." + std::string(stage) + ".spv"));
    require(!bytes.empty() && bytes.size() % 4 == 0, std::string("Malformed shader artifact ") + stage);
    std::vector<std::uint32_t> words(bytes.size() / 4);
    std::memcpy(words.data(), bytes.data(), bytes.size());
    return words;
}
ShaderSet shader_set() { return take(load_shader_set(read_bytes(fs::path(GAME_UI_SHADER_DIR) / GAME_UI_SHADER_SET))); }
ShaderCatalog compiled_shaders(const fs::path& directory) {
    ShaderCatalog declared;
    for (const auto& entry : shader_set().shaders)
        declare_shader(declared, take(load_compiled_shader(entry, [&](std::string_view file) {
                           return shader_reload::read(directory / std::string(file));
                       })));
    return declared;
}
// Diagnostics as compilers print them, those of the HUD's view with their line and column in it.
void print(const std::vector<Diagnostic>& diagnostics) {
    for (const auto& d : diagnostics) {
        if (d.source && d.source->location.file == "hud.kumihimo")
            if (const auto at = text_position(read_file(GAME_UI_HUD), d.source->location.span.begin))
                std::cerr << GAME_UI_HUD << '(' << at->line << ',' << at->column << "): ";
        std::cerr << "error " << d.code << " at '" << d.path << "': " << d.message << '\n';
    }
}

std::atomic<unsigned> validation_errors = 0;
VKAPI_ATTR VkBool32 VKAPI_CALL validation_message(VkDebugUtilsMessageSeverityFlagBitsEXT severity,
                                                  VkDebugUtilsMessageTypeFlagsEXT,
                                                  const VkDebugUtilsMessengerCallbackDataEXT* data, void*) {
    if (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT) ++validation_errors;
    std::cerr << "Vulkan validation: " << data->pMessage << '\n';
    return VK_FALSE;
}

struct Buffer {
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkDeviceSize size = 0;
};
// One page of the glyph atlas, made with its first upload and bound until the end.
struct Page {
    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    bool recorded = false; // The frame being recorded writes it.
    bool written = false;  // A submitted frame wrote it, so it has contents to keep.
};
struct FrameSlot {
    // `layers` holds the glyph uploads and the renderer's layer passes and runs before `commands`.
    VkCommandBuffer commands = VK_NULL_HANDLE, layers = VK_NULL_HANDLE;
    VkSemaphore acquired = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    std::uint64_t frame = 0; // The renderer's frame that the fence covers.
    Buffer staging;          // Its new glyphs, kept until then.
};
struct Target {
    VkImage image = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    VkFramebuffer framebuffer = VK_NULL_HANDLE;
    VkSemaphore rendered = VK_NULL_HANDLE;
};
// The pixels of a presented frame, as sRGB bytes.
struct Capture {
    VkExtent2D extent{};
    std::vector<std::array<std::uint8_t, 3>> pixels;
};

struct App {
    explicit App(const fs::path& shaders)
        : shader_dir(shaders), game(Source::view, nullptr, compiled_shaders(shaders)) {}
    App(const App&) = delete;
    App& operator=(const App&) = delete;
    ~App() { shutdown(); }

    bool smoke = false;
    fs::path shader_dir; // Where the shaders are read from, at the start and when they change.
    Game game;
    settings_native::Glyphs glyphs; // Readable fixed cells for the placeholder text.
    GlyphCache cache{glyphs};
    GlyphAtlas atlas{cache, ImageHandle{1}, atlas_limits};
    std::map<std::uint64_t, Page> pages;                   // By handle.
    unsigned frames_drawn = 0, frames_with_new_glyphs = 0; // Smoke-only.
    HWND window = nullptr;
    float scale = 1;
    bool quit = false, minimized = false;
    std::string failure;
    Clock::time_point last_frame_at = Clock::now();
    gamepad::Navigator navigator;
    bool start_held = true; // Until a sample shows it released.
    bool dragging = false, tracking_leave = false;

    // Development-only: with `sources`, an edited shader is built first.
    std::optional<VulkanShaderReloader> shaders;
    bool hot_reload = false;
    std::optional<shader_reload::SourceBuild> sources;
    Clock::time_point next_source_poll{};
    std::vector<VulkanShaderReport> reports; // Smoke-only: every shader decided since the start.

    VkInstance instance = VK_NULL_HANDLE;
    VkDebugUtilsMessengerEXT messenger = VK_NULL_HANDLE;
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    VkPhysicalDevice physical = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    VkQueue queue = VK_NULL_HANDLE;
    std::uint32_t family = 0;
    VkSurfaceFormatKHR format{};
    VkRenderPass pass = VK_NULL_HANDLE;
    VkCommandPool pool = VK_NULL_HANDLE;
    VkSampler sampler = VK_NULL_HANDLE;
    std::array<FrameSlot, frames_in_flight> slots{};
    std::uint32_t slot_index = 0;
    VkSwapchainKHR swapchain = VK_NULL_HANDLE;
    bool swapchain_stale = true;
    VkExtent2D extent{};
    std::vector<Target> targets;
    std::unique_ptr<VulkanRenderer> renderer;
    std::uint64_t submitted = 0; // The renderer's last accepted frame.
    // Acquired for a frame the renderer refused, whose semaphore the next frame still waits for.
    std::optional<std::uint32_t> held_target;
    std::optional<UiDrawList> presented; // What the window shows.
    bool capture_next = false;
    Capture captured;
    Buffer readback;

    void fail(std::string message) {
        if (failure.empty()) failure = std::move(message);
        quit = true;
    }
    Size logical_size() const {
        // The renderer covers ceil(size * scale) pixels, which must be the swapchain's.
        const auto length = [this](std::uint32_t pixels) {
            auto value = static_cast<float>(double(pixels) / scale);
            while (std::ceil(double(value) * scale) > pixels) value = std::nextafter(value, 0.f);
            while (std::ceil(double(value) * scale) < pixels)
                value = std::nextafter(value, std::numeric_limits<float>::infinity());
            return value;
        };
        return {length(extent.width), length(extent.height)};
    }

    // ---- Device ----------------------------------------------------------------------------
    void open_device() {
        std::uint32_t count = 0;
        vk(vkEnumerateInstanceLayerProperties(&count, nullptr), "enumerate layers");
        std::vector<VkLayerProperties> layers(count);
        vk(vkEnumerateInstanceLayerProperties(&count, layers.data()), "enumerate layers");
        const char* layer = "VK_LAYER_KHRONOS_validation";
        const bool validation =
            std::ranges::any_of(layers, [&](const auto& found) { return std::strcmp(found.layerName, layer) == 0; });
        if (smoke && !validation) throw std::runtime_error("The smoke requires VK_LAYER_KHRONOS_validation");
        std::vector<const char*> extensions{VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_WIN32_SURFACE_EXTENSION_NAME};
        const VkValidationFeatureEnableEXT synchronization =
            VK_VALIDATION_FEATURE_ENABLE_SYNCHRONIZATION_VALIDATION_EXT;
        VkValidationFeaturesEXT features{VK_STRUCTURE_TYPE_VALIDATION_FEATURES_EXT};
        features.enabledValidationFeatureCount = 1;
        features.pEnabledValidationFeatures = &synchronization;
        VkDebugUtilsMessengerCreateInfoEXT debug{VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT};
        debug.messageSeverity =
            VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
        debug.messageType =
            VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT;
        debug.pfnUserCallback = validation_message;
        debug.pNext = &features;
        VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
        app.apiVersion = VK_API_VERSION_1_1;
        app.pApplicationName = "kumihimo_vulkan_game_ui";
        VkInstanceCreateInfo info{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
        info.pApplicationInfo = &app;
        if (validation) {
            extensions.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
            extensions.push_back(VK_EXT_VALIDATION_FEATURES_EXTENSION_NAME);
            info.enabledLayerCount = 1;
            info.ppEnabledLayerNames = &layer;
            info.pNext = &debug;
        }
        info.enabledExtensionCount = static_cast<std::uint32_t>(extensions.size());
        info.ppEnabledExtensionNames = extensions.data();
        vk(vkCreateInstance(&info, nullptr, &instance), "create instance");
        if (validation) {
            debug.pNext = nullptr;
            const auto create = reinterpret_cast<PFN_vkCreateDebugUtilsMessengerEXT>(
                vkGetInstanceProcAddr(instance, "vkCreateDebugUtilsMessengerEXT"));
            vk(create(instance, &debug, nullptr, &messenger), "create debug messenger");
        }
        VkWin32SurfaceCreateInfoKHR shown{VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR};
        shown.hinstance = GetModuleHandleW(nullptr);
        shown.hwnd = window;
        vk(vkCreateWin32SurfaceKHR(instance, &shown, nullptr, &surface), "create window surface");
        select_device();
        create_device();
    }
    // The first device with one queue family that draws and presents, and an sRGB swapchain.
    void select_device() {
        std::uint32_t count = 0;
        vk(vkEnumeratePhysicalDevices(instance, &count, nullptr), "enumerate GPUs");
        std::vector<VkPhysicalDevice> devices(count);
        vk(vkEnumeratePhysicalDevices(instance, &count, devices.data()), "enumerate GPUs");
        for (const auto candidate : devices) {
            VkPhysicalDeviceProperties properties;
            vkGetPhysicalDeviceProperties(candidate, &properties);
            if (properties.apiVersion < VK_API_VERSION_1_1) continue;
            vk(vkEnumerateDeviceExtensionProperties(candidate, nullptr, &count, nullptr), "enumerate extensions");
            std::vector<VkExtensionProperties> extensions(count);
            vk(vkEnumerateDeviceExtensionProperties(candidate, nullptr, &count, extensions.data()),
               "enumerate extensions");
            if (std::ranges::none_of(extensions, [](const auto& extension) {
                    return std::strcmp(extension.extensionName, VK_KHR_SWAPCHAIN_EXTENSION_NAME) == 0;
                }))
                continue;
            vkGetPhysicalDeviceQueueFamilyProperties(candidate, &count, nullptr);
            std::vector<VkQueueFamilyProperties> families(count);
            vkGetPhysicalDeviceQueueFamilyProperties(candidate, &count, families.data());
            std::optional<std::uint32_t> drawing;
            for (std::uint32_t i = 0; i < count && !drawing; ++i) {
                VkBool32 presents = VK_FALSE;
                vk(vkGetPhysicalDeviceSurfaceSupportKHR(candidate, i, surface, &presents), "query presentation");
                if ((families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) && presents) drawing = i;
            }
            if (!drawing) continue;
            vk(vkGetPhysicalDeviceSurfaceFormatsKHR(candidate, surface, &count, nullptr), "query formats");
            std::vector<VkSurfaceFormatKHR> formats(count);
            vk(vkGetPhysicalDeviceSurfaceFormatsKHR(candidate, surface, &count, formats.data()), "query formats");
            const auto wanted = std::ranges::find_if(formats, [](const auto& f) {
                return (f.format == VK_FORMAT_B8G8R8A8_SRGB || f.format == VK_FORMAT_R8G8B8A8_SRGB) &&
                       f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
            });
            if (wanted == formats.end()) continue;
            physical = candidate;
            family = *drawing;
            format = *wanted;
            std::cout << "GPU: " << properties.deviceName << '\n';
            return;
        }
        throw std::runtime_error("No Vulkan 1.1 device presents an sRGB swapchain to this window");
    }
    void create_device() {
        const float priority = 1;
        VkDeviceQueueCreateInfo queues{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
        queues.queueFamilyIndex = family;
        queues.queueCount = 1;
        queues.pQueuePriorities = &priority;
        const char* extension = VK_KHR_SWAPCHAIN_EXTENSION_NAME;
        VkDeviceCreateInfo info{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
        info.queueCreateInfoCount = 1;
        info.pQueueCreateInfos = &queues;
        info.enabledExtensionCount = 1;
        info.ppEnabledExtensionNames = &extension;
        vk(vkCreateDevice(physical, &info, nullptr, &device), "create device");
        vkGetDeviceQueue(device, family, 0, &queue);
        create_pass();
        VkCommandPoolCreateInfo commands{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        commands.queueFamilyIndex = family;
        commands.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        vk(vkCreateCommandPool(device, &commands, nullptr, &pool), "create command pool");
        for (auto& slot : slots) {
            VkCommandBufferAllocateInfo buffers{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
            buffers.commandPool = pool;
            buffers.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
            buffers.commandBufferCount = 1;
            vk(vkAllocateCommandBuffers(device, &buffers, &slot.commands), "allocate commands");
            vk(vkAllocateCommandBuffers(device, &buffers, &slot.layers), "allocate commands");
            slot.acquired = semaphore();
            VkFenceCreateInfo fence{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
            fence.flags = VK_FENCE_CREATE_SIGNALED_BIT;
            vk(vkCreateFence(device, &fence, nullptr, &slot.fence), "create fence");
        }
        VkSamplerCreateInfo smooth{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        smooth.magFilter = smooth.minFilter = VK_FILTER_LINEAR;
        smooth.addressModeU = smooth.addressModeV = smooth.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        vk(vkCreateSampler(device, &smooth, nullptr, &sampler), "create glyph sampler");

        const auto vertex = primitive("vertex"), fragment = primitive("fragment"), image = primitive("image"),
                   batch = primitive("batch");
        renderer = std::make_unique<VulkanRenderer>(VulkanContext{.physical_device = physical,
                                                                  .device = device,
                                                                  .render_pass = pass,
                                                                  .format = format.format,
                                                                  .vertex_spirv = vertex,
                                                                  .fragment_spirv = fragment,
                                                                  .image_spirv = image,
                                                                  .max_images = atlas_limits.pages,
                                                                  .batch_vertex_spirv = batch});
        shaders.emplace(*renderer, shader_set(), shader_dir, VulkanShaderReloadOptions{reload_poll, reload_settle});
        for (const auto& report : shaders->load())
            if (report.outcome != Outcome::registered) {
                print(report.diagnostics);
                throw std::runtime_error("The game's shader " + report.shader.artifact + " was refused");
            }
        // The game read the same files to compose its first HUD.
        if (shaders->declarations() != game.hud().declared())
            if (const auto errors = game.hud().use(shaders->declarations()); !errors.empty()) {
                print(errors);
                throw std::runtime_error("The HUD does not take its own shaders");
            }
    }
    void create_pass() {
        VkAttachmentDescription color{};
        color.format = format.format;
        color.samples = VK_SAMPLE_COUNT_1_BIT;
        color.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        color.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        color.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        color.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        color.finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        const VkAttachmentReference reference{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        VkSubpassDescription subpass{};
        subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        subpass.colorAttachmentCount = 1;
        subpass.pColorAttachments = &reference;
        // The clear waits for the image's acquisition, which signals at color output; a capture's copy waits for the
        // pass.
        const VkSubpassDependency dependencies[]{
            {VK_SUBPASS_EXTERNAL, 0, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
             VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, 0},
            {0, VK_SUBPASS_EXTERNAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
             VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT, 0}};
        VkRenderPassCreateInfo info{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
        info.attachmentCount = 1;
        info.pAttachments = &color;
        info.subpassCount = 1;
        info.pSubpasses = &subpass;
        info.dependencyCount = 2;
        info.pDependencies = dependencies;
        vk(vkCreateRenderPass(device, &info, nullptr, &pass), "create render pass");
    }
    VkSemaphore semaphore() const {
        const VkSemaphoreCreateInfo info{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        VkSemaphore created;
        vk(vkCreateSemaphore(device, &info, nullptr, &created), "create semaphore");
        return created;
    }
    VkDeviceMemory allocate(const VkMemoryRequirements& needs, VkMemoryPropertyFlags flags) const {
        VkPhysicalDeviceMemoryProperties memory;
        vkGetPhysicalDeviceMemoryProperties(physical, &memory);
        for (std::uint32_t i = 0; i < memory.memoryTypeCount; ++i) {
            if (!(needs.memoryTypeBits & (1u << i)) || (memory.memoryTypes[i].propertyFlags & flags) != flags) continue;
            VkMemoryAllocateInfo info{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
            info.allocationSize = needs.size;
            info.memoryTypeIndex = i;
            VkDeviceMemory allocated;
            vk(vkAllocateMemory(device, &info, nullptr, &allocated), "allocate memory");
            return allocated;
        }
        throw std::runtime_error("The device has no memory of the needed kind");
    }
    // Memory the host maps, for uploads and for reading a frame back.
    void create_buffer(Buffer& made, VkDeviceSize size, VkBufferUsageFlags usage) const {
        VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        info.size = made.size = size;
        info.usage = usage;
        vk(vkCreateBuffer(device, &info, nullptr, &made.buffer), "create buffer");
        VkMemoryRequirements needs;
        vkGetBufferMemoryRequirements(device, made.buffer, &needs);
        made.memory = allocate(needs, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        vk(vkBindBufferMemory(device, made.buffer, made.memory, 0), "bind buffer");
    }
    void destroy(Buffer& buffer) const {
        if (buffer.buffer) vkDestroyBuffer(device, buffer.buffer, nullptr);
        if (buffer.memory) vkFreeMemory(device, buffer.memory, nullptr);
        buffer = {};
    }
    void shutdown() {
        shaders.reset(); // Waits for a shader that is being prepared.
        if (device) {
            vkDeviceWaitIdle(device);
            if (renderer) retire(submitted);
            renderer.reset();
            for (auto& slot : slots) {
                destroy(slot.staging);
                if (slot.fence) vkDestroyFence(device, slot.fence, nullptr);
                if (slot.acquired) vkDestroySemaphore(device, slot.acquired, nullptr);
            }
            for (const auto& [handle, page] : pages) {
                if (page.view) vkDestroyImageView(device, page.view, nullptr);
                if (page.image) vkDestroyImage(device, page.image, nullptr);
                if (page.memory) vkFreeMemory(device, page.memory, nullptr);
            }
            pages.clear();
            destroy(readback);
            destroy_targets();
            if (swapchain) vkDestroySwapchainKHR(device, swapchain, nullptr);
            if (sampler) vkDestroySampler(device, sampler, nullptr);
            if (pool) vkDestroyCommandPool(device, pool, nullptr);
            if (pass) vkDestroyRenderPass(device, pass, nullptr);
            vkDestroyDevice(device, nullptr);
            device = VK_NULL_HANDLE;
        }
        if (surface) vkDestroySurfaceKHR(instance, std::exchange(surface, VK_NULL_HANDLE), nullptr);
        if (messenger)
            reinterpret_cast<PFN_vkDestroyDebugUtilsMessengerEXT>(
                vkGetInstanceProcAddr(instance, "vkDestroyDebugUtilsMessengerEXT"))(
                instance, std::exchange(messenger, VK_NULL_HANDLE), nullptr);
        if (instance) vkDestroyInstance(std::exchange(instance, VK_NULL_HANDLE), nullptr);
        if (window) DestroyWindow(std::exchange(window, nullptr));
    }

    // ---- Swapchain -------------------------------------------------------------------------
    void destroy_targets() {
        for (auto& target : targets) {
            if (target.framebuffer) vkDestroyFramebuffer(device, target.framebuffer, nullptr);
            if (target.view) vkDestroyImageView(device, target.view, nullptr);
            if (target.rendered) vkDestroySemaphore(device, target.rendered, nullptr);
        }
        targets.clear();
    }
    // Fits the swapchain and the game's screen to the window; false while the window has no area.
    bool fit_window() {
        vk(vkDeviceWaitIdle(device), "wait before a new swapchain");
        retire(submitted);
        VkSurfaceCapabilitiesKHR surface_now;
        vk(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physical, surface, &surface_now), "query surface");
        const auto size = surface_now.currentExtent; // Win32 always gives the client area.
        if (!size.width || !size.height) return false;
        if (smoke && !(surface_now.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT))
            throw std::runtime_error("The smoke reads frames back, which this surface does not allow");
        destroy_targets();
        VkSwapchainCreateInfoKHR info{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
        info.surface = surface;
        info.minImageCount = surface_now.minImageCount + 1;
        if (surface_now.maxImageCount) info.minImageCount = std::min(info.minImageCount, surface_now.maxImageCount);
        info.imageFormat = format.format;
        info.imageColorSpace = format.colorSpace;
        info.imageExtent = extent = size;
        info.imageArrayLayers = 1;
        info.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | (smoke ? VK_IMAGE_USAGE_TRANSFER_SRC_BIT : 0);
        info.preTransform = surface_now.currentTransform;
        info.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
        info.presentMode = VK_PRESENT_MODE_FIFO_KHR;
        info.clipped = VK_TRUE;
        info.oldSwapchain = swapchain;
        VkSwapchainKHR next;
        vk(vkCreateSwapchainKHR(device, &info, nullptr, &next), "create swapchain");
        if (swapchain) vkDestroySwapchainKHR(device, swapchain, nullptr);
        swapchain = next;
        if (held_target) {
            // Its image is gone with a signaled semaphore that no frame will wait for.
            held_target.reset();
            auto& acquired = slots[slot_index].acquired;
            vkDestroySemaphore(device, std::exchange(acquired, VK_NULL_HANDLE), nullptr);
            acquired = semaphore();
        }
        std::uint32_t count = 0;
        vk(vkGetSwapchainImagesKHR(device, swapchain, &count, nullptr), "get swapchain images");
        std::vector<VkImage> images(count);
        vk(vkGetSwapchainImagesKHR(device, swapchain, &count, images.data()), "get swapchain images");
        for (const auto image : images) {
            auto& target = targets.emplace_back();
            target.image = image;
            target.view = view(image, format.format);
            target.rendered = semaphore();
            VkFramebufferCreateInfo framebuffer{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
            framebuffer.renderPass = pass;
            framebuffer.attachmentCount = 1;
            framebuffer.pAttachments = &target.view;
            framebuffer.width = extent.width;
            framebuffer.height = extent.height;
            framebuffer.layers = 1;
            vk(vkCreateFramebuffer(device, &framebuffer, nullptr, &target.framebuffer), "create framebuffer");
        }
        swapchain_stale = false;
        presented.reset();
        const auto logical = logical_size();
        game.screen(logical, title_safe(logical));
        return true;
    }
    VkImageView view(VkImage image, VkFormat image_format) const {
        VkImageViewCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        info.image = image;
        info.viewType = VK_IMAGE_VIEW_TYPE_2D;
        info.format = image_format;
        info.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        VkImageView created;
        vk(vkCreateImageView(device, &info, nullptr, &created), "create image view");
        return created;
    }

    // ---- Glyphs ----------------------------------------------------------------------------
    // The frames up to this one completed on the GPU.
    void retire(std::uint64_t completed) {
        renderer->retire(completed);
        atlas.retire(completed);
    }
    GlyphAtlasUpdate prepare(const UiDrawList& frame) {
        auto update = atlas.prepare(frame, scale);
        if (!update && update.diagnostics.back().code == "glyph_atlas_busy") {
            vk(vkDeviceWaitIdle(device), "wait for glyph pages");
            retire(submitted);
            update = atlas.prepare(frame, scale);
        }
        return take(std::move(update));
    }
    static void transition(VkCommandBuffer commands, VkImage image, VkImageLayout from, VkImageLayout to,
                           VkPipelineStageFlags after, VkAccessFlags written, VkPipelineStageFlags before,
                           VkAccessFlags used) {
        VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        barrier.srcAccessMask = written;
        barrier.dstAccessMask = used;
        barrier.oldLayout = from;
        barrier.newLayout = to;
        barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.image = image;
        barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCmdPipelineBarrier(commands, after, before, 0, 0, nullptr, 0, nullptr, 1, &barrier);
    }
    // Records the uploads of new glyph coverage, as white with that alpha.
    void upload(FrameSlot& slot, std::span<const GlyphAtlasUpload> uploads) {
        ++frames_drawn;
        for (auto& [handle, page] : pages) page.recorded = false; // A refused frame's commands never ran.
        if (uploads.empty()) return;
        ++frames_with_new_glyphs;
        VkDeviceSize size = 0;
        for (const auto& source : uploads) size += source.coverage.size() * 4;
        create_buffer(slot.staging, size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
        void* mapped = nullptr;
        vk(vkMapMemory(device, slot.staging.memory, 0, VK_WHOLE_SIZE, 0, &mapped), "map glyphs");
        auto* bytes = static_cast<std::uint8_t*>(mapped);
        VkDeviceSize offset = 0;
        for (const auto& source : uploads) {
            for (const auto coverage : source.coverage) {
                bytes[0] = bytes[1] = bytes[2] = 255;
                bytes[3] = coverage;
                bytes += 4;
            }
            auto& page = pages[source.image.value];
            if (!page.view) create_page(page, source.image);
            const bool has_contents = page.recorded || page.written;
            // The frame in flight may still sample the page's other glyphs.
            transition(slot.layers, page.image,
                       has_contents ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED,
                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                       has_contents ? VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT : VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0,
                       VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
            VkBufferImageCopy copy{};
            copy.bufferOffset = offset;
            copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            copy.imageOffset = {std::int32_t(source.x), std::int32_t(source.y), 0};
            copy.imageExtent = {source.width, source.height, 1};
            vkCmdCopyBufferToImage(slot.layers, slot.staging.buffer, page.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                   1, &copy);
            transition(slot.layers, page.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                       VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_TRANSFER_BIT,
                       VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
            page.recorded = true;
            offset += source.coverage.size() * 4;
        }
        vkUnmapMemory(device, slot.staging.memory);
    }
    void create_page(Page& page, ImageHandle handle) {
        VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        info.imageType = VK_IMAGE_TYPE_2D;
        info.format = VK_FORMAT_R8G8B8A8_UNORM;
        info.extent = {atlas_limits.page_size, atlas_limits.page_size, 1};
        info.mipLevels = info.arrayLayers = 1;
        info.samples = VK_SAMPLE_COUNT_1_BIT;
        info.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        vk(vkCreateImage(device, &info, nullptr, &page.image), "create glyph page");
        VkMemoryRequirements needs;
        vkGetImageMemoryRequirements(device, page.image, &needs);
        page.memory = allocate(needs, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        vk(vkBindImageMemory(device, page.image, page.memory, 0), "bind glyph page");
        page.view = view(page.image, info.format);
        if (const auto errors = renderer->bind_image(handle, page.view, sampler); !errors.empty()) {
            print(errors);
            throw std::runtime_error("A glyph page was refused");
        }
    }

    // ---- Frame -----------------------------------------------------------------------------
    // Draws the HUD with the menus above it. Returns whether the window shows a new frame.
    bool render() {
        if (minimized || (swapchain_stale && !fit_window())) return false;
        auto frame = game.frame();
        if (!smoke && presented == frame) return false;
        auto& slot = slots[slot_index];
        vk(vkWaitForFences(device, 1, &slot.fence, VK_TRUE, UINT64_MAX), "wait for a frame");
        retire(slot.frame);
        destroy(slot.staging);
        if (!held_target) {
            std::uint32_t next = 0;
            const auto result =
                vkAcquireNextImageKHR(device, swapchain, UINT64_MAX, slot.acquired, VK_NULL_HANDLE, &next);
            if (result == VK_ERROR_OUT_OF_DATE_KHR) {
                swapchain_stale = true;
                return false;
            }
            if (result != VK_SUBOPTIMAL_KHR) vk(result, "acquire swapchain image");
            held_target = next;
        }
        const auto index = *held_target;
        const auto& target = targets[index];
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        for (const auto commands : {slot.commands, slot.layers}) {
            vk(vkResetCommandBuffer(commands, 0), "reset commands");
            vk(vkBeginCommandBuffer(commands, &begin), "begin commands");
        }
        const auto prepared = prepare(frame);
        upload(slot, prepared.uploads);
        VkClearValue black{};
        black.color.float32[3] = 1;
        VkRenderPassBeginInfo area{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
        area.renderPass = pass;
        area.framebuffer = target.framebuffer;
        area.renderArea = {{0, 0}, extent};
        area.clearValueCount = 1;
        area.pClearValues = &black;
        vkCmdBeginRenderPass(slot.commands, &area, VK_SUBPASS_CONTENTS_INLINE);
        renderer->set_target({.commands = slot.commands, .extent = extent, .layers = slot.layers});
        if (const auto errors = renderer->submit({submitted + 1, logical_size(), scale}, prepared.draw_list);
            !errors.empty()) {
            // Nothing is executed or presented, so the window keeps its frame and the next one uses the same image.
            print(errors);
            if (smoke) fail("The renderer refused a frame");
            presented = std::move(frame); // Tried again once the game shows something else.
            return false;
        }
        ++submitted;
        vkCmdEndRenderPass(slot.commands);
        const bool capture = std::exchange(capture_next, false);
        if (capture) record_capture(slot.commands, target.image);
        vk(vkEndCommandBuffer(slot.commands), "end commands");
        vk(vkEndCommandBuffer(slot.layers), "end commands");
        // The uploads and layers need no swapchain image, so only the drawing waits for it.
        const VkPipelineStageFlags waits = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        VkSubmitInfo batches[2]{{VK_STRUCTURE_TYPE_SUBMIT_INFO}, {VK_STRUCTURE_TYPE_SUBMIT_INFO}};
        batches[0].commandBufferCount = batches[1].commandBufferCount = 1;
        batches[0].pCommandBuffers = &slot.layers;
        batches[1].pCommandBuffers = &slot.commands;
        batches[1].waitSemaphoreCount = batches[1].signalSemaphoreCount = 1;
        batches[1].pWaitSemaphores = &slot.acquired;
        batches[1].pWaitDstStageMask = &waits;
        batches[1].pSignalSemaphores = &target.rendered;
        vk(vkResetFences(device, 1, &slot.fence), "reset fence");
        vk(vkQueueSubmit(queue, 2, batches, slot.fence), "submit frame");
        held_target.reset();
        slot.frame = submitted;
        for (auto& [handle, page] : pages) page.written |= page.recorded;
        atlas.submitted(submitted);
        VkPresentInfoKHR present{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
        present.waitSemaphoreCount = 1;
        present.pWaitSemaphores = &target.rendered;
        present.swapchainCount = 1;
        present.pSwapchains = &swapchain;
        present.pImageIndices = &index;
        const auto result = vkQueuePresentKHR(queue, &present);
        if (result == VK_ERROR_OUT_OF_DATE_KHR || result == VK_SUBOPTIMAL_KHR)
            swapchain_stale = true;
        else
            vk(result, "present");
        slot_index = (slot_index + 1) % frames_in_flight;
        presented = std::move(frame);
        if (capture) {
            vk(vkWaitForFences(device, 1, &slot.fence, VK_TRUE, UINT64_MAX), "wait for a capture");
            read_capture();
        }
        return true;
    }
    // One turn of the game: its shaders, its time and its frame.
    bool turn(double seconds) {
        poll_shaders();
        game.advance(seconds);
        return render();
    }
    double elapsed() {
        const auto now = Clock::now();
        return std::min(std::chrono::duration<double>(now - std::exchange(last_frame_at, now)).count(), longest_step);
    }

    // ---- Shaders ---------------------------------------------------------------------------
    void poll_shaders() {
        if (!hot_reload) return;
        const auto now = Clock::now();
        if (sources && now >= next_source_poll) {
            next_source_poll = now + reload_poll;
            sources->poll(now);
        }
        if (sources && sources->running()) return; // It may be writing the files.
        for (auto& report :
             shaders->poll(now, [this](const ShaderCatalog& declared) { return game.hud().use(declared); })) {
            if (report.outcome == Outcome::registered) {
                std::cout << "Reloaded " << report.shader.artifact << ".\n";
            } else {
                std::cerr << report.shader.artifact << " was refused"
                          << (report.outcome == Outcome::refused_by_host       ? " by the HUD"
                              : report.outcome == Outcome::refused_by_renderer ? " by the renderer"
                                                                               : "")
                          << "; the HUD keeps its shader.\n";
                print(report.diagnostics);
            }
            presented.reset(); // The same HUD may look different now.
            if (smoke) reports.push_back(std::move(report));
        }
    }

    // ---- Input -----------------------------------------------------------------------------
    Point point(int x, int y) const { return {(x + .5f) / scale, (y + .5f) / scale}; }
    Point point(LPARAM at) const { return point(GET_X_LPARAM(at), GET_Y_LPARAM(at)); }
    // The keys stand for the gamepad's buttons, so the game has one set of controls. Only directions repeat.
    bool key(WPARAM code, bool repeated) {
        const bool direction = code == VK_UP || code == VK_DOWN || code == VK_LEFT || code == VK_RIGHT;
        if (repeated && !direction) return false;
        switch (code) {
            case VK_UP:
                return game.press(Button::up), true;
            case VK_DOWN:
                return game.press(Button::down), true;
            case VK_LEFT:
                return game.press(Button::left), true;
            case VK_RIGHT:
                return game.press(Button::right), true;
            case VK_RETURN:
            case VK_SPACE:
                return game.press(Button::a), true;
            case 'X':
            case VK_BACK:
                return game.press(Button::b), true;
            case VK_ESCAPE:
                return game.press(Button::menu), true;
            default:
                return false;
        }
    }
    void poll_gamepad() {
        std::optional<gamepad::Sample> sample;
        bool start = true;
        XINPUT_STATE state{};
        if (GetForegroundWindow() == window && XInputGetState(0, &state) == ERROR_SUCCESS) {
            const auto held = state.Gamepad.wButtons;
            std::uint16_t buttons = 0;
            for (const auto& [from, to] : {std::pair{XINPUT_GAMEPAD_DPAD_UP, gamepad::dpad_up},
                                           {XINPUT_GAMEPAD_DPAD_DOWN, gamepad::dpad_down},
                                           {XINPUT_GAMEPAD_DPAD_LEFT, gamepad::dpad_left},
                                           {XINPUT_GAMEPAD_DPAD_RIGHT, gamepad::dpad_right},
                                           {XINPUT_GAMEPAD_A, gamepad::accept},
                                           {XINPUT_GAMEPAD_B, gamepad::back}})
                if (held & from) buttons |= to;
            sample = gamepad::Sample{buttons, state.Gamepad.sThumbLX, state.Gamepad.sThumbLY};
            start = (held & XINPUT_GAMEPAD_START) != 0;
        }
        const auto time = std::chrono::duration_cast<std::chrono::microseconds>(Clock::now().time_since_epoch());
        for (const auto& event : navigator.update(sample, time)) {
            if (const auto* move = std::get_if<Navigate>(&event.data)) {
                constexpr Button directions[]{Button::up, Button::down, Button::left, Button::right};
                game.press(directions[static_cast<std::size_t>(move->direction)]);
            } else
                game.press(std::holds_alternative<Activate>(event.data) ? Button::a : Button::b);
        }
        if (start && !start_held) game.press(Button::menu);
        start_held = start;
    }
    void release() {
        if (std::exchange(dragging, false)) ReleaseCapture();
    }
    LRESULT message(UINT msg, WPARAM wparam, LPARAM lparam) {
        // The smoke's input is its script's alone.
        const bool input = (msg >= WM_MOUSEFIRST && msg <= WM_MOUSELAST) || (msg >= WM_KEYFIRST && msg <= WM_KEYLAST);
        if (smoke && (input || msg == WM_MOUSELEAVE || msg == WM_CAPTURECHANGED)) return 0;
        switch (msg) {
            case WM_MOUSEMOVE:
                if (!tracking_leave) {
                    TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, window, 0};
                    tracking_leave = TrackMouseEvent(&track) != FALSE;
                }
                game.point(PointerMove{mouse, point(lparam)});
                return 0;
            case WM_LBUTTONDOWN:
                SetCapture(window);
                dragging = true;
                game.point(PointerDown{mouse, point(lparam)});
                return 0;
            case WM_LBUTTONUP:
                if (!dragging) return 0;
                game.point(PointerUp{mouse, point(lparam)});
                release();
                return 0;
            case WM_MOUSELEAVE:
                tracking_leave = false;
                if (!dragging) game.point(PointerCancel{mouse});
                return 0;
            case WM_CAPTURECHANGED:
                if (std::exchange(dragging, false)) game.point(PointerCancel{mouse});
                return 0;
            case WM_MOUSEWHEEL: {
                POINT at{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
                ScreenToClient(window, &at);
                game.point(Scroll{point(at.x, at.y),
                                  {0, -static_cast<float>(GET_WHEEL_DELTA_WPARAM(wparam)) / WHEEL_DELTA * wheel_step}});
                return 0;
            }
            case WM_KEYDOWN:
                if (GetKeyState(VK_CONTROL) >= 0 && key(wparam, (lparam & (1 << 30)) != 0)) return 0;
                break;
            case WM_GETMINMAXINFO: {
                RECT smallest{0, 0, static_cast<LONG>(800 * scale), static_cast<LONG>(600 * scale)};
                AdjustWindowRectExForDpi(&smallest, WS_OVERLAPPEDWINDOW, FALSE, 0, GetDpiForWindow(window));
                reinterpret_cast<MINMAXINFO*>(lparam)->ptMinTrackSize = {smallest.right - smallest.left,
                                                                         smallest.bottom - smallest.top};
                return 0;
            }
            case WM_SIZE:
                minimized = wparam == SIZE_MINIMIZED;
                swapchain_stale = true;
                if (renderer && !smoke) (void)turn(elapsed()); // The main loop rests while the window is dragged.
                return 0;
            case WM_DPICHANGED: {
                scale = LOWORD(wparam) / 96.f;
                swapchain_stale = true;
                const auto* place = reinterpret_cast<const RECT*>(lparam);
                SetWindowPos(window, nullptr, place->left, place->top, place->right - place->left,
                             place->bottom - place->top, SWP_NOZORDER | SWP_NOACTIVATE);
                return 0;
            }
            case WM_PAINT:
                ValidateRect(window, nullptr);
                presented.reset();
                return 0;
            case WM_ERASEBKGND:
                return 1;
            case WM_TIMER:
                fail("The smoke stopped at step " + std::to_string(step));
                return 0;
            case WM_CLOSE:
                quit = true;
                return 0;
        }
        return DefWindowProcW(window, msg, wparam, lparam);
    }
    static LRESULT CALLBACK procedure(HWND window, UINT msg, WPARAM wparam, LPARAM lparam) {
        if (msg == WM_NCCREATE) {
            auto* app = static_cast<App*>(reinterpret_cast<CREATESTRUCTW*>(lparam)->lpCreateParams);
            app->window = window;
            SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(app));
        }
        auto* app = reinterpret_cast<App*>(GetWindowLongPtrW(window, GWLP_USERDATA));
        if (!app || !app->window) return DefWindowProcW(window, msg, wparam, lparam);
        try {
            return app->message(msg, wparam, lparam);
        } catch (const std::exception& error) {
            app->fail(error.what()); // Never unwind through Win32.
            return 0;
        }
    }
    void resize(Size size) {
        const auto dpi = GetDpiForWindow(window);
        RECT area{0, 0, std::lround(size.width * scale), std::lround(size.height * scale)};
        AdjustWindowRectExForDpi(&area, WS_OVERLAPPEDWINDOW, FALSE, 0, dpi);
        SetWindowPos(window, smoke ? HWND_TOPMOST : nullptr, 0, 0, area.right - area.left, area.bottom - area.top,
                     SWP_NOMOVE | SWP_NOACTIVATE | (smoke ? 0 : SWP_NOZORDER));
    }
    void open_window() {
        SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        WNDCLASSEXW type{sizeof(type)};
        type.lpfnWndProc = procedure;
        type.hInstance = GetModuleHandleW(nullptr);
        type.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        type.lpszClassName = L"KumihimoVulkanGameUi";
        if (!RegisterClassExW(&type)) throw std::runtime_error("Cannot register the window class");
        if (!CreateWindowExW(0, type.lpszClassName, L"Lantern Road", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
                             CW_USEDEFAULT, CW_USEDEFAULT, nullptr, nullptr, type.hInstance, this))
            throw std::runtime_error("Cannot create the window");
        scale = GetDpiForWindow(window) / 96.f;
        resize(smoke ? Size{960, 640} : viewport);
        open_device();
        ShowWindow(window, smoke ? SW_SHOWNOACTIVATE : SW_SHOWNORMAL);
    }
    void run() {
        open_window();
        if (smoke) SetTimer(window, 1, 30'000, nullptr);
        last_frame_at = Clock::now();
        while (!quit) {
            MSG msg;
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            if (quit) break;
            if (smoke) {
                (void)turn(0); // The script moves the game's time.
                script();
                continue;
            }
            if (minimized) {
                // The game waits as well.
                WaitMessage();
                last_frame_at = Clock::now();
                continue;
            }
            poll_gamepad();
            // Without a new frame, which waits for the display, look again after about a frame.
            if (!turn(elapsed())) MsgWaitForMultipleObjectsEx(0, nullptr, 8, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        }
    }

    // ---- Hot reload smoke ------------------------------------------------------------------
    // Replaces the cooldown's files as a build would, in a directory of the smoke's own, and compares the presented
    // pixels. The world stands still between the steps, so a frame can differ only by its shader.
    unsigned step = 0;
    std::uint64_t captures = 0, step_from = 0;
    Capture kept;

    void record_capture(VkCommandBuffer commands, VkImage image) {
        const auto size = VkDeviceSize(extent.width) * extent.height * 4;
        if (size != readback.size) {
            destroy(readback); // Every capture was waited for.
            create_buffer(readback, size, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
        }
        transition(commands, image, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                   VK_PIPELINE_STAGE_TRANSFER_BIT, 0, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
        VkBufferImageCopy copy{};
        copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        copy.imageExtent = {extent.width, extent.height, 1};
        vkCmdCopyImageToBuffer(commands, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback.buffer, 1, &copy);
        transition(commands, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                   VK_PIPELINE_STAGE_TRANSFER_BIT, 0, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0);
        VkBufferMemoryBarrier host{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
        host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        host.srcQueueFamilyIndex = host.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        host.buffer = readback.buffer;
        host.size = VK_WHOLE_SIZE;
        vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 0, nullptr, 1,
                             &host, 0, nullptr);
    }
    // Reads the captured frame and writes it beside the other GPU artifacts.
    void read_capture() {
        void* mapped = nullptr;
        vk(vkMapMemory(device, readback.memory, 0, VK_WHOLE_SIZE, 0, &mapped), "map a capture");
        const auto* bytes = static_cast<const std::uint8_t*>(mapped);
        const bool bgra = format.format == VK_FORMAT_B8G8R8A8_SRGB;
        captured.extent = extent;
        captured.pixels.resize(std::size_t(extent.width) * extent.height);
        for (auto& pixel : captured.pixels) {
            pixel = {bytes[bgra ? 2 : 0], bytes[1], bytes[bgra ? 0 : 2]};
            bytes += 4;
        }
        vkUnmapMemory(device, readback.memory);
        ++captures;
        char* output = nullptr;
        std::size_t length = 0;
        _dupenv_s(&output, &length, "KUMIHIMO_GPU_OUTPUT");
        const std::unique_ptr<char, decltype(&std::free)> owned(output, &std::free);
        const fs::path directory = output ? output : GAME_UI_ARTIFACT_DIR;
        fs::create_directories(directory);
        std::ofstream file(directory / ("vulkan-game-ui-" + std::to_string(captures) + ".ppm"), std::ios::binary);
        file << "P6\n" << extent.width << ' ' << extent.height << "\n255\n";
        file.write(reinterpret_cast<const char*>(captured.pixels.data()),
                   static_cast<std::streamsize>(captured.pixels.size() * 3));
        require(bool(file), "Cannot write a capture");
    }
    static std::array<int, 3> bytes(Color color) {
        // Colors are authored in sRGB and kept as such in a request.
        const auto channel = [](float value) { return static_cast<int>(std::lround(value * 255)); };
        return {channel(color.r), channel(color.g), channel(color.b)};
    }
    // Checks a ring near the edge of each skill's circle, outside its text, against what the world says is left:
    // `shade` from the top round to there, `hand` where it ends and the circle's own color after it. A flat shader
    // paints `hand` everywhere. The ring outside it, which no shader draws, is `shade` to there and `hand` after it.
    void check_cooldowns(bool flat) const {
        const auto& world = game_world();
        const std::pair<const char*, double> skills[]{
            {"skill-dash", (world.dash_ready - world.seconds) / dash_cooldown},
            {"skill-flare", (world.flare_ready - world.seconds) / flare_cooldown}};
        constexpr std::array<int, 3> shade{0x3b, 0x44, 0x68}, hand{0xf2, 0xb8, 0x4b};
        for (const auto& [id, left] : skills) {
            require(left > .1 && left < .9, "The smoke must catch each skill in its cooldown");
            const auto& elements = hud().app().inspection().elements;
            const auto element = std::ranges::find_if(elements, [&](const auto& e) { return e.id == id; });
            require(element != elements.end() && element->geometry, "The HUD shows no " + std::string(id));
            const auto& box = element->geometry->border_box;
            const auto circle = bytes(element->style.background);
            const Point center{box.origin.x + box.size.width / 2, box.origin.y + box.size.height / 2};
            constexpr double inside = 34, ring = 38.5, tau = 6.283185307179586;
            int covered = 0, open = 0;
            const auto expect = [&](double turn, const std::array<int, 3>& wanted, double radius) {
                const auto x = static_cast<std::size_t>((center.x + radius * std::sin(turn * tau)) * scale);
                const auto y = static_cast<std::size_t>((center.y - radius * std::cos(turn * tau)) * scale);
                const auto& found = captured.pixels.at(y * captured.extent.width + x);
                for (std::size_t c = 0; c < 3; ++c)
                    require(std::abs(int(found[c]) - wanted[c]) <= 2, std::string(id) + " has the wrong color at " +
                                                                          std::to_string(turn) + " turns in capture " +
                                                                          std::to_string(captures));
            };
            constexpr int points = 72;
            for (int i = 0; i < points; ++i) {
                const double turn = (i + .5) / points;
                // Two units and a pixel from an edge, along the ring.
                const double margin = (2 + 1.5 / scale) / (inside * tau);
                if (std::abs(turn - left) > margin && turn > margin && turn < 1 - margin)
                    expect(turn, turn < left ? shade : hand, ring);
                if (!flat && (std::abs(turn - left) < margin || turn < margin || turn > 1 - margin)) continue;
                ++(turn < left ? covered : open);
                expect(turn, flat ? hand : turn < left ? shade : circle, inside);
            }
            expect(left, hand, inside);
            require(covered > 10 && open > 5, "The smoke must see both parts of each cooldown");
        }
        const auto stats = renderer->submission_stats();
        require(stats.procedural_fills == 2 && stats.procedural_fallbacks == 0,
                "Both cooldowns must be drawn by the shader");
    }
    // Checks where the failing readout's left edge lies in the middle of each band against the shift that the world's
    // time gives it, clear of the panel's round corners.
    void check_interference() const {
        const auto& elements = hud().app().inspection().elements;
        const auto element = std::ranges::find_if(elements, [](const auto& e) { return e.id == "vitals"; });
        require(element != elements.end() && element->geometry, "The HUD shows no readout");
        const auto& box = element->geometry->border_box;
        constexpr double amount = 3, band = 5, corner = 12;
        const auto row_of = [&](std::size_t y) { return captured.pixels.begin() + std::ptrdiff_t(y * extent.width); };
        const auto ground = captured.pixels.front();
        int shifted = 0;
        for (int row = 0; (row + 1) * band <= box.size.height; ++row) {
            const double middle = (row + .5) * band;
            if (middle < corner || middle > box.size.height - corner) continue;
            const auto line = row_of(static_cast<std::size_t>((box.origin.y + middle) * scale));
            const auto edge =
                std::find_if(line, line + extent.width, [&](const auto& pixel) { return pixel != ground; });
            const double shift = amount * std::sin(row * 2.4 + hud().app().time() * 9);
            require(std::abs((edge - line) - (box.origin.x - shift) * scale) <= 1.5,
                    "Band " + std::to_string(row) + " of the readout lies elsewhere");
            shifted += std::abs(shift) > 1;
        }
        require(shifted > 1, "The smoke must catch the readout shaking");
        const auto stats = renderer->submission_stats();
        require(stats.layer_effects == 1 && stats.layer_effect_fallbacks == 0,
                "The failing readout must be drawn by the shader");
    }
    Hud& hud() const { return const_cast<Game&>(game).hud(); }
    const World& game_world() const { return game.world(); }

    static fs::path file(const fs::path& directory, bool manifest) {
        return directory / (manifest ? "procedural.cooldown.parameters.json" : "procedural.cooldown.spv");
    }
    static std::string built(bool manifest, bool variant) {
        return read_bytes(file(variant ? GAME_UI_SMOKE_SHADER_DIR : GAME_UI_SHADER_DIR, manifest));
    }
    // The flat variant's manifest without the `left` that the HUD gives.
    static std::string renamed() {
        auto declared = take(load_shader_parameters(built(true, true)));
        declared.parameters.front().name = "share";
        return take(save_shader_parameters(declared));
    }
    void expect_report(Outcome outcome, std::string_view code) const {
        const auto& report = reports.back();
        for (const auto& diagnostic : report.diagnostics)
            if (diagnostic.code == code) code = {};
        require(report.outcome == outcome && code.empty(),
                "Replaced shader " + std::to_string(reports.size()) + " had another outcome");
    }
    // Runs after each frame. A step that waits for a shader or a capture returns until it has it.
    void script() {
        const auto next = [&] { ++step, step_from = submitted; };
        const auto capture = [&] { capture_next = true, next(); };
        const auto shot = [&](std::uint64_t count) { return captures == count; };
        // The HUD after a refusal is the accepted one to the last bit.
        const auto unchanged = [&] {
            require(captured.extent.width == kept.extent.width && captured.pixels == kept.pixels,
                    "A refused shader changed the HUD");
        };
        const auto refused = [&](std::size_t count, Outcome outcome, std::string_view code) {
            if (reports.size() < count) return false;
            require(reports.size() == count, "One replacement must have one outcome");
            expect_report(outcome, code);
            return true;
        };
        if (submitted < step_from + 2) return; // Frames go on while a shader is prepared.
        switch (step) {
            case 0: // Under the title the HUD shows no skill yet, and still refuses a shader that would fail in the game.
                write_bytes(file(shader_dir, false), built(false, true));
                write_bytes(file(shader_dir, true), renamed());
                return next();
            case 1: // The game starts, both skills cool down and the title is gone.
                if (!refused(1, Outcome::refused_by_host, "view_property")) return;
                for (const auto button : {Button::a, Button::b, Button::up}) game.press(button);
                for (int i = 0; i < 25; ++i) game.advance(.1);
                return capture();
            case 2:
                if (!shot(1)) return;
                check_cooldowns(false);
                write_bytes(file(shader_dir, false), built(false, true));
                write_bytes(file(shader_dir, true), built(true, true));
                return next();
            case 3:
                if (reports.size() < 2) return;
                expect_report(Outcome::registered, "");
                return capture();
            case 4: { // A parameter the HUD gives is gone.
                if (!shot(2)) return;
                check_cooldowns(true);
                kept = captured;
                write_bytes(file(shader_dir, true), renamed());
                return next();
            }
            case 5:
                if (!refused(3, Outcome::refused_by_host, "view_property")) return;
                require(reports.back().diagnostics.front().source.has_value(), "The HUD must say where it is wrong");
                return capture();
            case 6: // A manifest of another build.
                if (!shot(3)) return;
                unchanged();
                write_bytes(file(shader_dir, true), built(true, false));
                return next();
            case 7:
                if (!refused(4, Outcome::refused_by_renderer, "shader_artifact_mismatch")) return;
                return capture();
            case 8: // A build that stopped halfway.
                if (!shot(4)) return;
                unchanged();
                write_bytes(file(shader_dir, true), built(true, true).substr(0, 40));
                return next();
            case 9:
                if (reports.size() < 5) return;
                require(reports.size() == 5 && reports.back().outcome == Outcome::invalid,
                        "Half a manifest must be invalid");
                return capture();
            case 10: // The game pauses, and the shader is mended meanwhile.
                if (!shot(5)) return;
                unchanged();
                game.press(Button::menu);
                game.advance(1);
                require(!game.running(), "The game must pause");
                write_bytes(file(shader_dir, false), built(false, false));
                write_bytes(file(shader_dir, true), built(true, false));
                return next();
            case 11:
                if (reports.size() < 6) return;
                expect_report(Outcome::registered, "");
                require(!game.running() && std::abs(game.world().seconds - 2.5) < 1e-6,
                        "Reloading a shader must not move the world");
                return capture();
            case 12: // Above the HUD, the pause menu's scrim lies over the mended cooldown.
                if (!shot(6)) return;
                require(captured.pixels != kept.pixels, "The pause menu must show");
                game.press(Button::menu);
                game.advance(.4);
                require(game.running(), "The game must go on");
                return capture();
            case 13: // The swapchain follows the window, and the shader its device pixels.
                if (!shot(7)) return;
                check_cooldowns(false);
                resize({1100, 620});
                return next();
            case 14:
                return capture();
            case 15:
                if (!shot(8)) return;
                require(captured.extent.width != kept.extent.width, "The window must have another size");
                check_cooldowns(false);
                require(renderer->submission_stats().layer_effects == 0, "A steady readout must cost no pass");
                for (int i = 0; i < 130; ++i) game.advance(.1); // The cold leaves little health.
                return capture();
            case 16:
                if (!shot(9)) return;
                check_interference();
                next();
                quit = true;
                return;
        }
    }
};

int usage() {
    std::cerr
        << "Usage: kumihimo_vulkan_game_ui [--hot-reload | --hot-reload-smoke <directory>]\n"
           "Shows the game's menus and HUD in a window. The arrow keys, Enter, Backspace and Escape stand for an\n"
           "XInput gamepad's directions, A, B and Menu, and the pointer works too. In the game B dashes and Up\n"
           "throws a flare, whose cooldowns a shader draws.\n"
           "--hot-reload builds a shader of the game when its source is saved and replaces it.\n"
           "--hot-reload-smoke replaces it by script in a copy of the shaders in the directory, and checks what\n"
           "the window shows.\n";
    return 2;
}
} // namespace

int wmain(int argc, wchar_t** argv) {
    std::cout << std::unitbuf;
    const std::wstring_view mode = argc > 1 ? argv[1] : L"";
    const bool smoke = mode == L"--hot-reload-smoke", edit = mode == L"--hot-reload";
    if (argc != (smoke ? 3 : edit ? 2 : 1)) return usage();
    try {
        fs::path directory = GAME_UI_SHADER_DIR;
        if (smoke) {
            directory = argv[2];
            fs::create_directories(directory);
            for (const auto& entry : shader_set().shaders)
                for (const auto& name : {entry.artifact, entry.fill_parameters, entry.effect_parameters})
                    if (!name.empty()) write_bytes(directory / name, read_bytes(fs::path(GAME_UI_SHADER_DIR) / name));
        }
        App app(directory);
        app.smoke = smoke;
        app.hot_reload = smoke || edit;
        if (edit) {
            const fs::path shaders = GAME_UI_SHADER_SOURCE_DIR;
            app.sources.emplace(
                std::vector<fs::path>{shaders, KUMIHIMO_SHADER_SOURCE_DIR},
                shader_reload::SourceBuild::Tree{KUMIHIMO_CMAKE_COMMAND, KUMIHIMO_BUILD_DIR, KUMIHIMO_BUILD_CONFIG},
                "kumihimo_vulkan_game_ui_shaders", reload_settle);
            std::cout << "Save a shader in " << shaders.string() << " to see it in the game.\n";
        }
        try {
            app.run();
        } catch (const std::exception& error) {
            app.fail(error.what());
        }
        app.shutdown();
        if (validation_errors) app.fail(std::to_string(validation_errors) + " Vulkan validation errors");
        if (smoke && app.failure.empty() && app.step != 17) app.fail("The smoke ended early");
        if (smoke && app.frames_with_new_glyphs * 2 >= app.frames_drawn)
            app.fail("Frames uploaded glyphs that the atlas already held");
        if (!app.failure.empty()) throw std::runtime_error(app.failure);
        if (smoke)
            std::cout << "Hot reload smoke passed: " << app.reports.size() << " replacements and " << app.captures
                      << " captures over " << app.submitted << " frames, " << app.frames_with_new_glyphs
                      << " with new glyphs.\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
