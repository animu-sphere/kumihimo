#include <kumihimo/vulkan/renderer.hpp>
#include "placeholder_glyph.hpp"
#include "timestamp_interval.hpp"
#include "../../src/detail/checks.hpp"
#include "../../src/detail/path_geometry.hpp"
#include "../../src/detail/pixel_snap.hpp"
#include "../../src/detail/shadow.hpp"
#include "../../src/detail/stroke.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>

namespace kumihimo {
namespace {
void require(VkResult result, const char* operation) {
    if (result != VK_SUCCESS)
        throw std::runtime_error(std::string(operation) + " failed: VkResult " + std::to_string(result));
}
Diagnostic error(std::string code, std::string path, std::string message) {
    return {std::move(code), Severity::error, std::move(path), std::move(message), {}};
}
float linear(float v) { return v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f); }
struct Primitive {
    std::array<float, 4> transform0, transform1, rect, color, widths, source, params;
};
static_assert(sizeof(Primitive) == 112);
struct GradientStopData {
    std::array<float, 4> color, position;
};
static_assert(sizeof(GradientStopData) == 32);
struct State {
    Affine2D transform;
    // Physical, continuously valued clip edges; rounding happens after intersection.
    double left = 0, top = 0, right = 0, bottom = 0;
};
struct Packet {
    Primitive primitive{};
    VkRect2D scissor{};
    std::uint64_t image = 0;
    std::array<std::uint64_t, max_shader_textures> textures{}; // fill-texture-v1 images in parameter order.
    bool premultiplied = false;                                // Fixed by the image binding, so equal handles agree.
    const void* program = nullptr;     // Registered fill or shape whose pipelines draw this packet.
    std::int32_t layer = -1;           // Closed layer pass whose surface this packet composes.
    std::int32_t backdrop = -1;        // Backdrop blur whose filter and composition this packet records.
    std::array<std::int32_t, 4> box{}; // Conservative pixel bounds (x0, y0, x1, y1) inside the scissor.
};
bool compatible(const Packet& a, const Packet& b) {
    return a.image == b.image && a.textures == b.textures && a.program == b.program && a.layer == b.layer &&
           a.backdrop < 0 && b.backdrop < 0 && a.scissor.offset.x == b.scissor.offset.x &&
           a.scissor.offset.y == b.scissor.offset.y && a.scissor.extent.width == b.scissor.extent.width &&
           a.scissor.extent.height == b.scissor.extent.height;
}
// A pixel is inside the clip when its center is: edges [low, high) cover pixels ceil(low - 0.5) up
// to ceil(high - 0.5), the same sample rule as primitive rasterization and pixel-center pointer mapping.
std::optional<VkRect2D> scissor(const State& state, VkExtent2D extent) {
    const auto edge = [](double value, std::uint32_t limit) {
        return std::clamp(std::ceil(value - 0.5), 0.0, double(limit));
    };
    const auto left = edge(state.left, extent.width), right = edge(state.right, extent.width);
    const auto top = edge(state.top, extent.height), bottom = edge(state.bottom, extent.height);
    if (right <= left || bottom <= top) return std::nullopt;
    return VkRect2D{{std::int32_t(left), std::int32_t(top)},
                    {std::uint32_t(right - left), std::uint32_t(bottom - top)}};
}
// Physical primitive bounds widened by a pixel for fractional rasterization, inside the scissor.
std::array<std::int32_t, 4> pixel_box(const std::array<double, 4>& bounds, const VkRect2D& scissor) {
    const double x0 = scissor.offset.x, y0 = scissor.offset.y;
    const double x1 = x0 + scissor.extent.width, y1 = y0 + scissor.extent.height;
    return {std::int32_t(std::clamp(std::floor(bounds[0]) - 1, x0, x1)),
            std::int32_t(std::clamp(std::floor(bounds[1]) - 1, y0, y1)),
            std::int32_t(std::clamp(std::ceil(bounds[2]) + 1, x0, x1)),
            std::int32_t(std::clamp(std::ceil(bounds[3]) + 1, y0, y1))};
}
bool representable(double value) {
    return std::isfinite(value) && std::abs(value) <= std::numeric_limits<float>::max();
}
bool compose(Affine2D& a, const Affine2D& b) {
    const std::array<double, 6> values{
        double(a.a) * b.a + double(a.c) * b.b,          double(a.b) * b.a + double(a.d) * b.b,
        double(a.a) * b.c + double(a.c) * b.d,          double(a.b) * b.c + double(a.d) * b.d,
        double(a.a) * b.tx + double(a.c) * b.ty + a.tx, double(a.b) * b.tx + double(a.d) * b.ty + a.ty};
    for (double value : values)
        if (!representable(value)) return false;
    a = {float(values[0]), float(values[1]), float(values[2]), float(values[3]), float(values[4]), float(values[5])};
    const double det = double(a.a) * a.d - double(a.b) * a.c;
    return std::isfinite(det) && det != 0;
}
bool bounds(const Rect& rect, const Affine2D& t, float scale, std::array<double, 4>& out) {
    out = {std::numeric_limits<double>::infinity(), std::numeric_limits<double>::infinity(),
           -std::numeric_limits<double>::infinity(), -std::numeric_limits<double>::infinity()};
    for (int i = 0; i < 4; ++i) {
        const double x = double(rect.origin.x) + (i & 1 ? rect.size.width : 0);
        const double y = double(rect.origin.y) + (i & 2 ? rect.size.height : 0);
        const double px = (t.a * x + t.c * y + t.tx) * scale;
        const double py = (t.b * x + t.d * y + t.ty) * scale;
        // The shader uses float arithmetic, including intermediate local coordinates.
        if (!representable(x) || !representable(y) || !representable(px) || !representable(py)) return false;
        // Also bound intermediates: opposite large terms can cancel in double yet
        // overflow in the shader before cancellation. Reserve room for NDC * 2.
        const double sx = std::abs(t.a * x) + std::abs(t.c * y) + std::abs(t.tx);
        const double sy = std::abs(t.b * x) + std::abs(t.d * y) + std::abs(t.ty);
        if (!representable(sx) || !representable(sy) || sx * scale > std::numeric_limits<float>::max() / 4.0 ||
            sy * scale > std::numeric_limits<float>::max() / 4.0)
            return false;
        out[0] = std::min(out[0], px);
        out[1] = std::min(out[1], py);
        out[2] = std::max(out[2], px);
        out[3] = std::max(out[3], py);
    }
    return true;
}
// Host shader profiles: which fragment entry point an artifact exposes and how diagnostics name it.
struct Profile {
    ShaderProfile profile; // The parameter manifest profile registered with the artifact.
    bool textures;         // Also accepts fill-texture-v1 manifests, whose artifacts may sample images.
    const char* entry;     // Required fragment entry point.
    const char* name;      // Profile names in messages.
    const char* macro;     // ABI macro that defines the entry point.
    const char *abi_code, *limit_code, *limit_message, *unknown_message;
    const char* effects_entry = nullptr; // The entry point used by effect-capable shape artifacts.
    bool layer = false;                  // Artifacts read a layer's pixels at set 0 binding 0.
};
constexpr Profile fill_profile{ShaderProfile::fill_v1,
                               true,
                               "proceduralMain",
                               "fill-v1 or fill-texture-v1",
                               "KUMIHIMO_PROCEDURAL_FILL",
                               "procedural_abi",
                               "procedural_fill_limit",
                               "Unregister a retired procedural fill first.",
                               "Procedural fill is not registered with this renderer."};
constexpr Profile shape_profile{ShaderProfile::sdf_v1,
                                false,
                                "shapeMain",
                                "sdf-v1",
                                "KUMIHIMO_CUSTOM_SHAPE",
                                "shape_abi",
                                "custom_shape_limit",
                                "Unregister a retired custom shape first.",
                                "Custom shape is not registered with this renderer.",
                                "shapeEffectsMain"};
// A shaped fill's artifact may sample textures when its fill declaration is fill-texture-v1.
constexpr Profile shaped_profile{ShaderProfile::sdf_v1,
                                 true,
                                 "shapedFillMain",
                                 "shaped fill",
                                 "KUMIHIMO_SHAPED_FILL",
                                 "shaped_fill_abi",
                                 "shaped_fill_limit",
                                 "Unregister a retired shaped fill first.",
                                 "Shaped fill is not registered with this renderer.",
                                 "shapedFillEffectsMain"};
constexpr Profile effect_profile{ShaderProfile::effect_v1,
                                 false,
                                 "layerEffectMain",
                                 "effect-v1",
                                 "KUMIHIMO_LAYER_EFFECT",
                                 "effect_abi",
                                 "layer_effect_limit",
                                 "Unregister a retired layer effect first.",
                                 "Layer effect is not registered with this renderer.",
                                 nullptr,
                                 true};
// The samplers a fill can name, in the order of ProceduralSampler (procedural.slang), at set 1 from binding 1.
constexpr std::pair<VkFilter, VkSamplerAddressMode> fill_sampler_modes[]{
    {VK_FILTER_NEAREST, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE},
    {VK_FILTER_NEAREST, VK_SAMPLER_ADDRESS_MODE_REPEAT},
    {VK_FILTER_LINEAR, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE},
    {VK_FILTER_LINEAR, VK_SAMPLER_ADDRESS_MODE_REPEAT}};
constexpr std::uint32_t fill_sampler_count = std::uint32_t(std::size(fill_sampler_modes));
VkSampler create_sampler(VkDevice device, VkFilter filter, VkSamplerAddressMode address) {
    VkSamplerCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    info.magFilter = info.minFilter = filter;
    info.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    info.addressModeU = info.addressModeV = info.addressModeW = address;
    VkSampler sampler = VK_NULL_HANDLE;
    require(vkCreateSampler(device, &info, nullptr, &sampler), "vkCreateSampler");
    return sampler;
}
// Shaped fills are keyed by both identities; neither contains a space.
std::string shaped_key(std::string_view shape, std::string_view fill) {
    return std::string(shape) + ' ' + std::string(fill);
}
// Host artifacts expose the profile's fragment entry point and bind only the profile's resources: the fill
// data at set 1 binding 0 and, for fill-texture-v1 (`textured`), sampled 2D images and samplers at bindings
// 0 and 1 of sets 0, 2 and 3 and the renderer's samplers after the fill data. A layer effect reads the 2D image at
// set 0 binding 0 without a sampler. Other profiles declare no image or sampler types.
std::optional<std::string> abi_problem(std::span<const std::uint32_t> code, const Profile& profile, bool textured,
                                       bool& shape_effects) {
    bool legacy_entry = false;
    std::map<std::uint32_t, std::uint32_t> sets, bindings; // Decorations by target id.
    for (std::size_t i = 5; i < code.size();) {
        const std::uint32_t count = code[i] >> 16, opcode = code[i] & 0xffff;
        if (count == 0 || count > code.size() - i) return "Malformed SPIR-V instruction stream.";
        if (opcode == 15 && count >= 4 && code[i + 1] == 4) { // OpEntryPoint Fragment
            std::string name;
            bool end = false;
            for (std::size_t w = i + 3; w < i + count && !end; ++w)
                for (int b = 0; b < 4 && !end; ++b) {
                    const char c = char((code[w] >> (8 * b)) & 0xff);
                    if (c == 0)
                        end = true;
                    else
                        name.push_back(c);
                }
            legacy_entry |= name == profile.entry;
            shape_effects |= profile.effects_entry && name == profile.effects_entry;
        }
        // OpTypeImage, OpTypeSampler, OpTypeSampledImage.
        if ((opcode == 25 || opcode == 26 || opcode == 27) && !textured && !(profile.layer && opcode == 25))
            return std::string("Profile ") + (profile.textures ? "fill-v1" : profile.name) +
                   (profile.layer ? " reads its layer's pixels only and does not permit samplers."
                                  : " does not permit image or sampler access.");
        // OpTypeImage operands: result, sampled type, Dim (1 is 2D), depth, arrayed, MS, Sampled (1 with a sampler).
        if (opcode == 25 && (count < 9 || code[i + 3] != 1 || code[i + 5] != 0 || code[i + 6] != 0 || code[i + 7] != 1))
            return std::string("Profile ") + (profile.layer ? "effect-v1 reads" : "fill-texture-v1 samples") +
                   " nonarrayed single-sample 2D images only; storage images are not permitted.";
        if (opcode == 71 && count >= 4 && (code[i + 2] == 34 || code[i + 2] == 33)) // OpDecorate DescriptorSet/Binding
            (code[i + 2] == 34 ? sets : bindings)[code[i + 1]] = code[i + 3];
        i += count;
    }
    if (!legacy_entry && !shape_effects)
        return std::string("Expose the fragment entry point ") +
               (profile.effects_entry ? profile.effects_entry : profile.entry) + " (" + profile.macro + ").";
    for (const auto& [id, set] : sets) {
        const auto binding = bindings.contains(id) ? bindings.at(id) : 0;
        const bool data = set == 1 && binding == 0;
        const bool pixels = profile.layer && set == 0 && binding == 0;
        const bool sampling = textured && set <= 3 && binding <= (set == 1 ? fill_sampler_count : 1);
        if (!data && !pixels && !sampling)
            return "Descriptor set " + std::to_string(set) + " binding " + std::to_string(binding) +
                   " is not part of the profile's ABI.";
    }
    return std::nullopt;
}
}

struct VulkanRenderer::Impl {
    // Tells this renderer's prepared shaders from those of another, which may later have the same address.
    const std::shared_ptr<const char> owner = std::make_shared<const char>();
    FrameProfiler* profiler = nullptr;
    VkDevice device = VK_NULL_HANDLE;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    VkDescriptorSetLayout image_layout = VK_NULL_HANDLE;
    VkDescriptorSetLayout gradient_layout = VK_NULL_HANDLE;
    std::array<VkSampler, fill_sampler_count> fill_samplers{}; // Immutable in gradient_layout.
    VkDescriptorPool pool = VK_NULL_HANDLE;
    VkPipeline solid = VK_NULL_HANDLE, textured = VK_NULL_HANDLE;
    VkPipeline batch_solid = VK_NULL_HANDLE, batch_textured = VK_NULL_HANDLE;
    VkPipeline premultiplied = VK_NULL_HANDLE, batch_premultiplied = VK_NULL_HANDLE;
    // The same pipelines for layer passes.
    VkPipeline layer_solid = VK_NULL_HANDLE, layer_textured = VK_NULL_HANDLE, layer_premultiplied = VK_NULL_HANDLE;
    VkPipeline layer_batch_solid = VK_NULL_HANDLE, layer_batch_textured = VK_NULL_HANDLE,
               layer_batch_premultiplied = VK_NULL_HANDLE;
    // Retained so procedural fills registered later share the primitive vertex stages.
    VkRenderPass render_pass = VK_NULL_HANDLE;
    VkShaderModule vertex_module = VK_NULL_HANDLE, batch_module = VK_NULL_HANDLE;
    struct Fill {
        VkPipeline pipeline = VK_NULL_HANDLE, batch = VK_NULL_HANDLE;
        VkPipeline layer_pipeline = VK_NULL_HANDLE, layer_batch = VK_NULL_HANDLE; // For layer passes.
        ShaderParameters declaration;      // A shaped fill's holds its shape's parameters,
        ShaderParameters fill_declaration; // and this one its fill's.
        std::uint64_t last_use = 0;
        bool shape_effects = false;
    };
    using Programs = std::map<std::string, Fill, std::less<>>;
    // Separate identity spaces for procedural fills, custom shapes, shaped fills (keyed by shaped_key) and layer
    // effects, which have a `layer_pipeline` alone.
    Programs fills, shapes, shaped, effects;
    // Pipelines that a replacement or unregistration took out of use while an unretired frame still used them;
    // retire destroys each once it covers that frame.
    std::vector<Fill> retiring;
    VkPhysicalDeviceMemoryProperties memory{};
    VkPhysicalDeviceLimits limits{};
    VulkanTarget target;
    std::uint64_t last_frame = 0, completed = 0;
    std::uint32_t max_images = 0;
    bool placeholder_text = false;
    struct Image {
        VkDescriptorSet set;
        std::uint64_t last_use = 0;
        ImageAlpha alpha = ImageAlpha::straight;
    };
    std::map<std::uint64_t, Image> images;
    struct Upload {
        VkDevice device;
        VkBuffer buffer = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        VkDescriptorPool pool = VK_NULL_HANDLE;
        VkDescriptorSet gradients = VK_NULL_HANDLE;
        VkDeviceSize bytes = 0;
        explicit Upload(VkDevice value) : device(value) {}
        ~Upload() {
            if (pool) vkDestroyDescriptorPool(device, pool, nullptr);
            if (buffer) vkDestroyBuffer(device, buffer, nullptr);
            if (memory) vkFreeMemory(device, memory, nullptr);
        }
    };
    std::map<std::uint64_t, std::unique_ptr<Upload>> uploads;
    std::unique_ptr<Upload> empty_gradients;
    VulkanSubmissionStats stats;
    // GPU timing. Each slot owns four queries: begin and end of the main commands, then of the layer passes. A slot
    // with a frame belongs to that unretired frame; retire reads and frees it, so its queries are reset only after
    // their last use completed.
    static constexpr std::uint32_t slot_queries = 4;
    struct Timing {
        std::uint64_t frame = 0;  // 0 for a free slot.
        std::uint64_t ticket = 0; // The profiler's, or 0 once its result is no longer wanted.
        bool layers = false;
    };
    std::array<Timing, max_vulkan_timed_submissions> timings{};
    VkQueryPool queries = VK_NULL_HANDLE; // Created by the first measured submission.
    bool queries_failed = false;
    std::uint32_t timestamp_bits = 0; // 0 without a queue family that has timestamps.

    // A free slot for the next recorded submission; without one, `missing` says why.
    std::optional<std::uint32_t> free_timing(SampleStatus& missing) {
        missing = SampleStatus::unsupported;
        if (!timestamp_bits || !target.layers) return std::nullopt;
        if (!queries && !queries_failed) {
            VkQueryPoolCreateInfo info{};
            info.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
            info.queryType = VK_QUERY_TYPE_TIMESTAMP;
            info.queryCount = std::uint32_t(timings.size()) * slot_queries;
            if (vkCreateQueryPool(device, &info, nullptr, &queries) != VK_SUCCESS) {
                queries = VK_NULL_HANDLE;
                queries_failed = true; // Measuring must not retry or stop drawing.
            }
        }
        missing = SampleStatus::failed;
        if (queries_failed) return std::nullopt;
        for (std::size_t i = 0; i < timings.size(); ++i)
            if (!timings[i].frame) return std::uint32_t(i);
        missing = SampleStatus::dropped;
        return std::nullopt;
    }
    DurationSample read_timing(std::uint32_t slot) const {
        struct Value {
            std::uint64_t ticks, available;
        };
        std::array<Value, slot_queries> values{};
        const std::uint32_t count = timings[slot].layers ? 4 : 2;
        // Never waits: the host confirmed completion, so a result that is still missing is a failure.
        const auto status =
            vkGetQueryPoolResults(device, queries, slot * slot_queries, count, count * sizeof(Value), values.data(),
                                  sizeof(Value), VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT);
        if (status != VK_SUCCESS) return DurationSample::missing(SampleStatus::failed);
        std::uint64_t nanoseconds = 0;
        for (std::uint32_t i = 0; i < count; i += 2) {
            if (!values[i].available || !values[i + 1].available) return DurationSample::missing(SampleStatus::failed);
            const auto interval = detail::timestamp_interval(values[i].ticks, values[i + 1].ticks, timestamp_bits,
                                                             limits.timestampPeriod);
            if (!interval) return DurationSample::missing(SampleStatus::failed);
            nanoseconds += *interval;
        }
        return DurationSample::measured(nanoseconds);
    }
    void collect_timings() {
        for (std::size_t i = 0; i < timings.size(); ++i) {
            auto& timing = timings[i];
            if (!timing.frame || timing.frame > completed) continue;
            if (profiler && timing.ticket) profiler->gpu_result(timing.ticket, read_timing(std::uint32_t(i)));
            timing = {};
        }
    }
    // Layer surfaces: linear half-float premultiplied color, quantized only when the main pass composes them.
    static constexpr VkFormat layer_format = VK_FORMAT_R16G16B16A16_SFLOAT;
    bool layer_support = false; // The format can be sampled and blended as an optimal-tiling attachment.
    VkRenderPass layer_pass = VK_NULL_HANDLE;
    // Compatible with layer_pass; loads a layer surface again after a backdrop blur interrupts its pass.
    VkRenderPass layer_resume = VK_NULL_HANDLE;
    // Unblended backdropMain for the host's pass and for layer passes; both null without backdrop support.
    VkPipeline backdrop_main = VK_NULL_HANDLE, backdrop_layer = VK_NULL_HANDLE;
    bool backdrop_support = false; // Layer support, the backdrop shader and blits from the target and surfaces.
    VkSampler layer_sampler = VK_NULL_HANDLE;
    VkDescriptorPool layer_pool = VK_NULL_HANDLE;
    struct Surface {
        VkImage image = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        VkImageView view = VK_NULL_HANDLE;
        VkFramebuffer framebuffer = VK_NULL_HANDLE;
        VkDescriptorSet set = VK_NULL_HANDLE;
        VkExtent2D extent{};
        VkDeviceSize bytes = 0; // Allocated for the image, alignment included.
        std::uint64_t last_use = 0;
    };
    std::vector<Surface> surfaces;
    std::uint64_t max_surface_bytes = 0;

    void destroy(Surface& surface) {
        if (surface.set) vkFreeDescriptorSets(device, layer_pool, 1, &surface.set);
        if (surface.framebuffer) vkDestroyFramebuffer(device, surface.framebuffer, nullptr);
        if (surface.view) vkDestroyImageView(device, surface.view, nullptr);
        if (surface.image) vkDestroyImage(device, surface.image, nullptr);
        if (surface.memory) vkFreeMemory(device, surface.memory, nullptr);
        surface = {};
    }
    // Device-local memory when available, otherwise any compatible type.
    std::uint32_t memory_type(std::uint32_t bits, VkMemoryPropertyFlags preferred) const {
        for (std::uint32_t i = 0; i < memory.memoryTypeCount; ++i)
            if ((bits & (1u << i)) && (memory.memoryTypes[i].propertyFlags & preferred) == preferred) return i;
        for (std::uint32_t i = 0; i < memory.memoryTypeCount; ++i)
            if (bits & (1u << i)) return i;
        throw std::runtime_error("No memory type for a layer surface.");
    }
    // Creates the image alone, which tells how much memory it needs. Leaves `surface` empty when any step fails.
    void create_image(Surface& surface, VkExtent2D size) {
        try {
            VkImageCreateInfo info{};
            info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
            info.imageType = VK_IMAGE_TYPE_2D;
            info.format = layer_format;
            info.extent = {size.width, size.height, 1};
            info.mipLevels = info.arrayLayers = 1;
            info.samples = VK_SAMPLE_COUNT_1_BIT;
            info.tiling = VK_IMAGE_TILING_OPTIMAL;
            info.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                         VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
            require(vkCreateImage(device, &info, nullptr, &surface.image), "vkCreateImage");
            VkMemoryRequirements requirements;
            vkGetImageMemoryRequirements(device, surface.image, &requirements);
            surface.extent = size;
            surface.bytes = requirements.size;
        } catch (...) {
            destroy(surface);
            throw;
        }
    }
    // Allocates the memory of an image from create_image and what draws into and samples it. Leaves `surface` empty
    // when any step fails.
    void complete(Surface& surface) {
        try {
            VkMemoryRequirements requirements;
            vkGetImageMemoryRequirements(device, surface.image, &requirements);
            VkMemoryAllocateInfo allocation{};
            allocation.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
            allocation.allocationSize = requirements.size;
            allocation.memoryTypeIndex = memory_type(requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
            require(vkAllocateMemory(device, &allocation, nullptr, &surface.memory), "vkAllocateMemory");
            require(vkBindImageMemory(device, surface.image, surface.memory, 0), "vkBindImageMemory");
            VkImageViewCreateInfo view{};
            view.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
            view.image = surface.image;
            view.viewType = VK_IMAGE_VIEW_TYPE_2D;
            view.format = layer_format;
            view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            require(vkCreateImageView(device, &view, nullptr, &surface.view), "vkCreateImageView");
            VkFramebufferCreateInfo framebuffer{};
            framebuffer.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
            framebuffer.renderPass = layer_pass;
            framebuffer.attachmentCount = 1;
            framebuffer.pAttachments = &surface.view;
            framebuffer.width = surface.extent.width;
            framebuffer.height = surface.extent.height;
            framebuffer.layers = 1;
            require(vkCreateFramebuffer(device, &framebuffer, nullptr, &surface.framebuffer), "vkCreateFramebuffer");
            VkDescriptorSetAllocateInfo sets{};
            sets.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
            sets.descriptorPool = layer_pool;
            sets.descriptorSetCount = 1;
            sets.pSetLayouts = &image_layout;
            require(vkAllocateDescriptorSets(device, &sets, &surface.set), "vkAllocateDescriptorSets");
            const VkDescriptorImageInfo image{VK_NULL_HANDLE, surface.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
            const VkDescriptorImageInfo sampling{layer_sampler, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED};
            VkWriteDescriptorSet writes[2]{};
            for (auto& write : writes) {
                write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
                write.dstSet = surface.set;
                write.descriptorCount = 1;
            }
            writes[0].dstBinding = 0;
            writes[0].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
            writes[0].pImageInfo = &image;
            writes[1].dstBinding = 1;
            writes[1].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
            writes[1].pImageInfo = &sampling;
            vkUpdateDescriptorSets(device, 2, writes, 0, nullptr);
        } catch (...) {
            destroy(surface);
            throw;
        }
    }
    // Gives each requested size a surface that no unretired frame uses, as indices into `surfaces`, and sets `used`
    // to the memory of those surfaces. Returns no value, and leaves every surface as it was, when they and the
    // surfaces of unretired frames exceed max_surface_bytes. The caller has checked that they are few enough.
    std::optional<std::vector<std::size_t>> assign_surfaces(std::span<const VkExtent2D> sizes, std::uint64_t& used) {
        used = 0;
        if (sizes.empty()) return std::vector<std::size_t>{};
        std::uint64_t busy = 0;
        std::size_t busy_count = 0;
        for (const auto& surface : surfaces)
            if (surface.last_use > completed) {
                busy += surface.bytes;
                ++busy_count;
            }
        struct Images { // Images without memory until the plan is accepted.
            Impl& owner;
            std::vector<Surface> list;
            ~Images() {
                for (auto& surface : list) owner.destroy(surface);
            }
        } created{*this, {}};
        created.list.reserve(sizes.size());
        const auto old_count = surfaces.size();
        // Indices from old_count on name created images.
        std::vector<std::size_t> assigned;
        std::vector<bool> taken;
        const auto plan = [&](bool reuse) {
            for (auto& surface : created.list) destroy(surface);
            created.list.clear();
            assigned.clear();
            taken.assign(old_count, false);
            used = 0;
            for (const auto size : sizes) {
                std::optional<std::size_t> chosen;
                const auto area = [&](std::size_t at) {
                    return std::uint64_t(surfaces[at].extent.width) * surfaces[at].extent.height;
                };
                for (std::size_t s = 0; reuse && s < old_count; ++s)
                    if (!taken[s] && surfaces[s].last_use <= completed && surfaces[s].extent.width >= size.width &&
                        surfaces[s].extent.height >= size.height && (!chosen || area(s) < area(*chosen)))
                        chosen = s;
                if (chosen) {
                    taken[*chosen] = true;
                    assigned.push_back(*chosen);
                    used += surfaces[*chosen].bytes;
                    continue;
                }
                // Round up so small movements reuse the surface; the area already fits the device limits.
                const auto rounded = [](std::uint32_t value, std::uint32_t limit) {
                    return std::max(value, std::min((value + 63) / 64 * 64, limit));
                };
                created.list.emplace_back();
                create_image(created.list.back(),
                             {rounded(size.width, std::min(limits.maxFramebufferWidth, limits.maxImageDimension2D)),
                              rounded(size.height, std::min(limits.maxFramebufferHeight, limits.maxImageDimension2D))});
                assigned.push_back(old_count + created.list.size() - 1);
                used += created.list.back().bytes;
            }
            return used <= max_surface_bytes && busy <= max_surface_bytes - used;
        };
        // A larger surface kept from earlier may be what does not fit, so surfaces of the needed sizes come next.
        if (!plan(true) && !plan(false)) return std::nullopt;
        // Retired surfaces this submission leaves unused make room, the longest unused first.
        std::vector<std::size_t> idle;
        std::uint64_t held = busy + used;
        std::size_t count = busy_count + sizes.size();
        for (std::size_t s = 0; s < old_count; ++s)
            if (!taken[s] && surfaces[s].last_use <= completed) {
                idle.push_back(s);
                held += surfaces[s].bytes;
                ++count;
            }
        std::stable_sort(idle.begin(), idle.end(),
                         [&](std::size_t a, std::size_t b) { return surfaces[a].last_use < surfaces[b].last_use; });
        std::vector<bool> evicted(old_count, false);
        std::vector<std::size_t> moved(old_count);
        surfaces.reserve(max_vulkan_layers);
        for (const auto s : idle) {
            if (count <= max_vulkan_layers && held <= max_surface_bytes) break;
            held -= surfaces[s].bytes;
            --count;
            destroy(surfaces[s]);
            evicted[s] = true;
        }
        std::size_t kept = 0;
        for (std::size_t s = 0; s < old_count; ++s)
            if (!evicted[s]) {
                moved[s] = kept;
                if (kept != s) surfaces[kept] = surfaces[s];
                ++kept;
            }
        surfaces.resize(kept);
        for (auto& surface : created.list) {
            complete(surface);
            surfaces.push_back(std::exchange(surface, {}));
        }
        for (auto& at : assigned) at = at < old_count ? moved[at] : kept + (at - old_count);
        return assigned;
    }

    void destroy(Fill& fill) const { destroy(device, fill); }
    static void destroy(VkDevice device, Fill& fill) {
        for (auto* pipeline : {&fill.batch, &fill.pipeline, &fill.layer_batch, &fill.layer_pipeline}) {
            if (*pipeline) vkDestroyPipeline(device, *pipeline, nullptr);
            *pipeline = VK_NULL_HANDLE;
        }
    }
    ~Impl() {
        if (queries) vkDestroyQueryPool(device, queries, nullptr);
        for (auto& surface : surfaces) destroy(surface);
        if (layer_pool) vkDestroyDescriptorPool(device, layer_pool, nullptr);
        if (layer_sampler) vkDestroySampler(device, layer_sampler, nullptr);
        if (layer_resume) vkDestroyRenderPass(device, layer_resume, nullptr);
        if (layer_pass) vkDestroyRenderPass(device, layer_pass, nullptr);
        for (auto* programs : {&fills, &shapes, &shaped, &effects})
            for (auto& entry : *programs) destroy(entry.second);
        for (auto& fill : retiring) destroy(fill);
        if (batch_module) vkDestroyShaderModule(device, batch_module, nullptr);
        if (vertex_module) vkDestroyShaderModule(device, vertex_module, nullptr);
        for (auto pipeline : {layer_solid, layer_textured, layer_premultiplied, layer_batch_solid, layer_batch_textured,
                              layer_batch_premultiplied, backdrop_main, backdrop_layer})
            if (pipeline) vkDestroyPipeline(device, pipeline, nullptr);
        if (batch_premultiplied) vkDestroyPipeline(device, batch_premultiplied, nullptr);
        if (premultiplied) vkDestroyPipeline(device, premultiplied, nullptr);
        if (batch_textured) vkDestroyPipeline(device, batch_textured, nullptr);
        if (batch_solid) vkDestroyPipeline(device, batch_solid, nullptr);
        if (textured) vkDestroyPipeline(device, textured, nullptr);
        if (solid) vkDestroyPipeline(device, solid, nullptr);
        if (layout) vkDestroyPipelineLayout(device, layout, nullptr);
        if (pool) vkDestroyDescriptorPool(device, pool, nullptr);
        if (image_layout) vkDestroyDescriptorSetLayout(device, image_layout, nullptr);
        if (gradient_layout) vkDestroyDescriptorSetLayout(device, gradient_layout, nullptr);
        for (auto sampler : fill_samplers)
            if (sampler) vkDestroySampler(device, sampler, nullptr);
    }
    VkShaderModule shader(std::span<const std::uint32_t> code) const {
        if (code.size() < 5 || code[0] != 0x07230203)
            throw std::invalid_argument("Provide compiled SPIR-V shader words.");
        VkShaderModuleCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
        info.codeSize = code.size_bytes();
        info.pCode = code.data();
        VkShaderModule module;
        require(vkCreateShaderModule(device, &info, nullptr, &module), "vkCreateShaderModule");
        return module;
    }
    std::unique_ptr<Upload> upload(const std::vector<Packet>& packets, const std::vector<GradientStopData>& stops,
                                   bool batch) {
        auto result = std::make_unique<Upload>(device);
        const VkDeviceSize vertices = batch ? VkDeviceSize(packets.size()) * sizeof(Primitive) : 0;
        const auto alignment = limits.minStorageBufferOffsetAlignment;
        const VkDeviceSize stop_offset = stops.empty() ? vertices : (vertices + alignment - 1) / alignment * alignment;
        result->bytes = stop_offset + VkDeviceSize(stops.size()) * sizeof(GradientStopData);
        VkBufferCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        info.size = result->bytes;
        info.usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
        require(vkCreateBuffer(device, &info, nullptr, &result->buffer), "vkCreateBuffer");
        VkMemoryRequirements requirements;
        vkGetBufferMemoryRequirements(device, result->buffer, &requirements);
        std::uint32_t type = UINT32_MAX;
        for (std::uint32_t i = 0; i < memory.memoryTypeCount; ++i) {
            if (!(requirements.memoryTypeBits & (1u << i)) ||
                !(memory.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT))
                continue;
            type = i;
            if (memory.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) break;
        }
        if (type == UINT32_MAX) throw std::runtime_error("Frame uploads require host-visible buffer memory.");
        VkMemoryAllocateInfo allocation{};
        allocation.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        allocation.allocationSize = requirements.size;
        allocation.memoryTypeIndex = type;
        require(vkAllocateMemory(device, &allocation, nullptr, &result->memory), "vkAllocateMemory");
        require(vkBindBufferMemory(device, result->buffer, result->memory, 0), "vkBindBufferMemory");
        void* mapped;
        require(vkMapMemory(device, result->memory, 0, VK_WHOLE_SIZE, 0, &mapped), "vkMapMemory");
        auto* destination = static_cast<unsigned char*>(mapped);
        if (batch) {
            for (const auto& packet : packets) {
                std::memcpy(destination, &packet.primitive, sizeof(Primitive));
                destination += sizeof(Primitive);
            }
        }
        if (!stops.empty())
            std::memcpy(static_cast<unsigned char*>(mapped) + stop_offset, stops.data(),
                        stops.size() * sizeof(GradientStopData));
        VkResult flushed = VK_SUCCESS;
        if (!(memory.memoryTypes[type].propertyFlags & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)) {
            VkMappedMemoryRange range{};
            range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
            range.memory = result->memory;
            range.size = VK_WHOLE_SIZE;
            flushed = vkFlushMappedMemoryRanges(device, 1, &range);
        }
        vkUnmapMemory(device, result->memory);
        require(flushed, "vkFlushMappedMemoryRanges");
        if (!stops.empty()) {
            const VkDescriptorPoolSize sizes[]{{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1},
                                               {VK_DESCRIPTOR_TYPE_SAMPLER, fill_sampler_count}};
            VkDescriptorPoolCreateInfo pool_info{};
            pool_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
            pool_info.maxSets = 1;
            pool_info.poolSizeCount = std::uint32_t(std::size(sizes));
            pool_info.pPoolSizes = sizes;
            require(vkCreateDescriptorPool(device, &pool_info, nullptr, &result->pool), "vkCreateDescriptorPool");
            VkDescriptorSetAllocateInfo sets{};
            sets.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
            sets.descriptorPool = result->pool;
            sets.descriptorSetCount = 1;
            sets.pSetLayouts = &gradient_layout;
            require(vkAllocateDescriptorSets(device, &sets, &result->gradients), "vkAllocateDescriptorSets");
            const VkDescriptorBufferInfo buffer{result->buffer, stop_offset,
                                                VkDeviceSize(stops.size()) * sizeof(GradientStopData)};
            VkWriteDescriptorSet write{};
            write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            write.dstSet = result->gradients;
            write.descriptorCount = 1;
            write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            write.pBufferInfo = &buffer;
            vkUpdateDescriptorSets(device, 1, &write, 0, nullptr);
        }
        return result;
    }
    VkPipeline pipeline(VkRenderPass pass, VkShaderModule vertex, VkShaderModule fragment, const char* entry,
                        bool batch = false, bool premultiplied_source = false, bool blended = true) const {
        VkPipelineShaderStageCreateInfo stages[2]{};
        for (auto& stage : stages) stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
        stages[0].module = vertex;
        stages[0].pName = batch ? "batchMain" : "vertexMain";
        stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
        stages[1].module = fragment;
        stages[1].pName = entry;
        VkPipelineVertexInputStateCreateInfo vertices{};
        vertices.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
        const VkVertexInputBindingDescription binding{0, sizeof(Primitive), VK_VERTEX_INPUT_RATE_INSTANCE};
        std::array<VkVertexInputAttributeDescription, 7> attributes{};
        for (std::uint32_t i = 0; i < attributes.size(); ++i)
            attributes[i] = {i, 0, VK_FORMAT_R32G32B32A32_SFLOAT, i * 16};
        if (batch) {
            vertices.vertexBindingDescriptionCount = 1;
            vertices.pVertexBindingDescriptions = &binding;
            vertices.vertexAttributeDescriptionCount = std::uint32_t(attributes.size());
            vertices.pVertexAttributeDescriptions = attributes.data();
        }
        VkPipelineInputAssemblyStateCreateInfo assembly{};
        assembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
        assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        VkPipelineViewportStateCreateInfo viewport{};
        viewport.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
        viewport.viewportCount = viewport.scissorCount = 1;
        VkPipelineRasterizationStateCreateInfo raster{};
        raster.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
        raster.polygonMode = VK_POLYGON_MODE_FILL;
        raster.cullMode = VK_CULL_MODE_NONE;
        raster.lineWidth = 1;
        VkPipelineMultisampleStateCreateInfo samples{};
        samples.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
        samples.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
        VkPipelineColorBlendAttachmentState attachment{};
        attachment.blendEnable = blended ? VK_TRUE : VK_FALSE;
        attachment.srcColorBlendFactor = premultiplied_source ? VK_BLEND_FACTOR_ONE : VK_BLEND_FACTOR_SRC_ALPHA;
        attachment.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        attachment.colorBlendOp = attachment.alphaBlendOp = VK_BLEND_OP_ADD;
        attachment.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        attachment.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        attachment.colorWriteMask = 15;
        VkPipelineColorBlendStateCreateInfo blend{};
        blend.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
        blend.attachmentCount = 1;
        blend.pAttachments = &attachment;
        const VkDynamicState dynamic_states[]{VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
        VkPipelineDynamicStateCreateInfo dynamic{};
        dynamic.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
        dynamic.dynamicStateCount = 2;
        dynamic.pDynamicStates = dynamic_states;
        VkGraphicsPipelineCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
        info.stageCount = 2;
        info.pStages = stages;
        info.pVertexInputState = &vertices;
        info.pInputAssemblyState = &assembly;
        info.pViewportState = &viewport;
        info.pRasterizationState = &raster;
        info.pMultisampleState = &samples;
        info.pColorBlendState = &blend;
        info.pDynamicState = &dynamic;
        info.layout = layout;
        info.renderPass = pass;
        VkPipeline result = VK_NULL_HANDLE;
        const auto status = vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &info, nullptr, &result);
        if (status != VK_SUCCESS && result) vkDestroyPipeline(device, result, nullptr);
        require(status, "vkCreateGraphicsPipelines");
        return result;
    }
    // A manifest that records an artifact digest must record this artifact's (shader_artifact_mismatch).
    static void belongs(const ShaderParameters& declaration, std::span<const std::uint32_t> code, const std::string& at,
                        std::vector<Diagnostic>& errors) {
        for (auto& diagnostic : verify_shader_artifact(declaration, code)) {
            diagnostic.path = at + diagnostic.path;
            errors.push_back(std::move(diagnostic));
        }
    }
    // A checked shader on its way into one of the identity spaces. `fill` has pipelines once it is built.
    struct Candidate {
        Programs Impl::* programs = nullptr;
        std::size_t limit = 0;
        const Profile* profile = nullptr;
        const char* at = "/shader"; // Where diagnostics name the identity.
        std::string key;
        Fill fill;
        std::vector<Diagnostic> errors;
    };
    // Checks and pipeline creation use only what the constructor set, so prepare_shader can run them on another
    // thread while the renderer draws.
    static Candidate check_program(Programs Impl::* programs, std::string_view identity,
                                   std::span<const std::uint32_t> code, const ShaderParameters& declaration,
                                   const Profile& profile, std::size_t limit) {
        Candidate result{programs, limit, &profile, "/shader", std::string(identity), {}, {}};
        auto& errors = result.errors;
        detail::Checker check(errors);
        if (&profile == &fill_profile)
            check.procedural(ProceduralFill{std::string(identity)}, "");
        else if (&profile == &effect_profile)
            check.layer_effect(LayerEffect{std::string(identity)}, "");
        else
            check.custom_shape(CustomShape{std::string(identity)}, "");
        auto declared = validate(declaration);
        for (auto& diagnostic : declared) diagnostic.path = "/declaration" + diagnostic.path;
        errors.insert(errors.end(), declared.begin(), declared.end());
        const bool samples = profile.textures && declaration.profile == ShaderProfile::fill_texture_v1;
        if (declared.empty() && declaration.profile != profile.profile && !samples)
            check.error(profile.abi_code, "/declaration/profile",
                        std::string("Register a ") + profile.name + " parameter manifest with this artifact.");
        if (declared.empty()) belongs(declaration, code, "/declaration", errors);
        auto& created = result.fill;
        if (code.size() < 5 || code[0] != 0x07230203)
            check.error("invalid_shader", "/fragment_spirv", "Provide compiled SPIR-V shader words.");
        else if (const auto problem = abi_problem(code, profile, samples, created.shape_effects))
            check.error(profile.abi_code, "/fragment_spirv", *problem);
        created.declaration = declaration;
        return result;
    }
    // Shaped fills check both identities and declarations; the artifact may sample the fill's textures.
    static Candidate check_shaped(const VulkanShapedFill& request) {
        Candidate result{&Impl::shaped,
                         max_vulkan_shaped_fills,
                         &shaped_profile,
                         "/shape",
                         shaped_key(request.shape, request.fill),
                         {},
                         {}};
        auto& errors = result.errors;
        detail::Checker check(errors);
        // Identity diagnostics name /shape and /fill instead of the request fields' own paths.
        const auto identity = [&](const auto& request_field, const char* at) {
            std::vector<Diagnostic> found;
            detail::Checker field(found);
            if constexpr (std::is_same_v<std::decay_t<decltype(request_field)>, CustomShape>)
                field.custom_shape(request_field, "");
            else
                field.procedural(request_field, "");
            for (auto& diagnostic : found) diagnostic.path = at;
            errors.insert(errors.end(), found.begin(), found.end());
        };
        identity(CustomShape{std::string(request.shape)}, "/shape");
        identity(ProceduralFill{std::string(request.fill)}, "/fill");
        const auto declare = [&](const ShaderParameters& declaration, const std::string& at, bool fill) {
            auto declared = validate(declaration);
            for (auto& diagnostic : declared) diagnostic.path = at + diagnostic.path;
            errors.insert(errors.end(), declared.begin(), declared.end());
            const bool matching = fill ? declaration.profile == ShaderProfile::fill_v1 ||
                                             declaration.profile == ShaderProfile::fill_texture_v1
                                       : declaration.profile == ShaderProfile::sdf_v1;
            if (declared.empty() && !matching)
                check.error(shaped_profile.abi_code, at + "/profile",
                            fill ? "Register the fill's fill-v1 or fill-texture-v1 parameter manifest here."
                                 : "Register the shape's sdf-v1 parameter manifest here.");
            if (declared.empty()) belongs(declaration, request.fragment_spirv, at, errors);
        };
        declare(request.shape_declaration, "/shape_declaration", false);
        declare(request.fill_declaration, "/fill_declaration", true);
        const bool samples = request.fill_declaration.profile == ShaderProfile::fill_texture_v1;
        auto& created = result.fill;
        if (request.fragment_spirv.size() < 5 || request.fragment_spirv[0] != 0x07230203)
            check.error("invalid_shader", "/fragment_spirv", "Provide compiled SPIR-V shader words.");
        else if (const auto problem =
                     abi_problem(request.fragment_spirv, shaped_profile, samples, created.shape_effects))
            check.error(shaped_profile.abi_code, "/fragment_spirv", *problem);
        created.declaration = request.shape_declaration;
        created.fill_declaration = request.fill_declaration;
        return result;
    }
    static Candidate check_fill(const VulkanProceduralFill& fill) {
        return check_program(&Impl::fills, fill.shader, fill.fragment_spirv, fill.declaration, fill_profile,
                             max_vulkan_procedural_fills);
    }
    static Candidate check_shape(const VulkanCustomShape& shape) {
        return check_program(&Impl::shapes, shape.shader, shape.fragment_spirv, shape.declaration, shape_profile,
                             max_vulkan_custom_shapes);
    }
    static Candidate check_effect(const VulkanLayerEffect& effect) {
        return check_program(&Impl::effects, effect.shader, effect.fragment_spirv, effect.declaration, effect_profile,
                             max_vulkan_layer_effects);
    }
    // A shader of a set, checked as the kind its identities make it.
    static Candidate check_compiled(const CompiledShader& shader) {
        if (!shader.effect.empty()) {
            auto candidate = check_effect({shader.effect, shader.spirv, shader.effect_declaration});
            if (!shader.shape.empty() || !shader.fill.empty())
                candidate.errors.push_back(
                    error("unsupported_combination", "/shader",
                          "A layer effect has an artifact of its own, without a shape or fill."));
            return candidate;
        }
        if (shader.shape.empty()) return check_fill({shader.fill, shader.spirv, shader.fill_declaration});
        if (shader.fill.empty()) return check_shape({shader.shape, shader.spirv, shader.shape_declaration});
        return check_shaped(
            {shader.shape, shader.fill, shader.spirv, shader.shape_declaration, shader.fill_declaration});
    }
    // Creates the pipelines of a candidate without errors, or throws and creates none.
    void build(Candidate& candidate, std::span<const std::uint32_t> code) const {
        auto& created = candidate.fill;
        const auto* entry = created.shape_effects ? candidate.profile->effects_entry : candidate.profile->entry;
        const auto module = shader(code);
        try {
            if (candidate.profile->layer) { // One unblended quad, from a surface into the layer's own.
                created.layer_pipeline = pipeline(layer_pass, vertex_module, module, entry, false, false, false);
            } else {
                created.pipeline = pipeline(render_pass, vertex_module, module, entry);
                if (batch_module) created.batch = pipeline(render_pass, batch_module, module, entry, true);
                created.layer_pipeline = pipeline(layer_pass, vertex_module, module, entry);
                if (batch_module) created.layer_batch = pipeline(layer_pass, batch_module, module, entry, true);
            }
        } catch (...) {
            destroy(created);
            vkDestroyShaderModule(device, module, nullptr);
            throw;
        }
        vkDestroyShaderModule(device, module, nullptr);
    }
    // Reports a candidate that would add an identity to a full identity space.
    void check_capacity(Candidate& candidate) const {
        const auto& programs = this->*candidate.programs;
        if (programs.size() >= candidate.limit && !programs.contains(candidate.key))
            candidate.errors.push_back(
                error(candidate.profile->limit_code, candidate.at, candidate.profile->limit_message));
    }
    // Replaces or adds the identity of a built candidate that has room.
    void install(Candidate& candidate) {
        auto& programs = this->*candidate.programs;
        if (const auto found = programs.find(candidate.key); found != programs.end()) {
            take_out_of_use(found->second);
            found->second = std::move(candidate.fill);
        } else {
            programs.emplace(std::move(candidate.key), std::move(candidate.fill));
        }
        candidate.fill = {};
    }
    // Checks, builds and installs in one call; failures register nothing.
    std::vector<Diagnostic> register_candidate(Candidate candidate, std::span<const std::uint32_t> code) {
        check_capacity(candidate);
        if (!candidate.errors.empty()) return std::move(candidate.errors);
        build(candidate, code);
        install(candidate);
        return {};
    }
    std::vector<Diagnostic> unregister_program(Programs& programs, std::string_view identity, const Profile& profile,
                                               const char* at = "/shader") {
        const auto found = programs.find(identity);
        if (found == programs.end()) return {error("unknown_shader", at, profile.unknown_message)};
        take_out_of_use(found->second);
        programs.erase(found);
        return {};
    }
    // Destroys a shader's pipelines now, or once retire covers the last frame that used them.
    void take_out_of_use(Fill& fill) {
        if (fill.last_use > completed)
            retiring.push_back(std::move(fill));
        else
            destroy(fill);
        fill = {};
    }
    void release_retired() {
        std::erase_if(retiring, [&](Fill& fill) {
            if (fill.last_use > completed) return false;
            destroy(fill);
            return true;
        });
    }
};

// Owns the candidate's pipelines until registration takes them.
struct VulkanPreparedShader::State {
    State(VkDevice value, std::shared_ptr<const char> owner) : device(value), renderer(std::move(owner)) {}
    State(const State&) = delete;
    State& operator=(const State&) = delete;
    ~State() { VulkanRenderer::Impl::destroy(device, candidate.fill); }
    VkDevice device;
    std::shared_ptr<const char> renderer;
    VulkanRenderer::Impl::Candidate candidate;
};
VulkanPreparedShader::VulkanPreparedShader() = default;
VulkanPreparedShader::VulkanPreparedShader(VulkanPreparedShader&&) noexcept = default;
VulkanPreparedShader& VulkanPreparedShader::operator=(VulkanPreparedShader&&) noexcept = default;
VulkanPreparedShader::~VulkanPreparedShader() = default;

VulkanRenderer::VulkanRenderer(const VulkanContext& context) : impl_(std::make_unique<Impl>()) {
    if (!context.physical_device || !context.device || !context.render_pass || !context.max_images ||
        context.max_images > std::numeric_limits<std::uint32_t>::max() / 2)
        throw std::invalid_argument(
            "Provide host Vulkan physical device/device/render pass and bounded image capacity.");
    if (context.format != VK_FORMAT_R8G8B8A8_SRGB && context.format != VK_FORMAT_B8G8R8A8_SRGB)
        throw std::invalid_argument("The prototype requires an RGBA8/BGRA8 sRGB color attachment.");
    auto& p = *impl_;
    p.device = context.device;
    p.max_images = context.max_images;
    p.max_surface_bytes = context.max_surface_bytes;
    p.placeholder_text = context.placeholder_text;
    VkPhysicalDeviceProperties properties;
    vkGetPhysicalDeviceProperties(context.physical_device, &properties);
    vkGetPhysicalDeviceMemoryProperties(context.physical_device, &p.memory);
    p.limits = properties.limits;
    if (context.timestamp_queue_family) {
        std::uint32_t count = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(context.physical_device, &count, nullptr);
        std::vector<VkQueueFamilyProperties> families(count);
        vkGetPhysicalDeviceQueueFamilyProperties(context.physical_device, &count, families.data());
        if (*context.timestamp_queue_family >= count)
            throw std::invalid_argument("Provide a timestamp queue family of the host's physical device.");
        if (p.limits.timestampPeriod > 0)
            p.timestamp_bits = families[*context.timestamp_queue_family].timestampValidBits;
    }
    VkDescriptorSetLayoutBinding bindings[2]{};
    bindings[0] = {0, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    bindings[1] = {1, VK_DESCRIPTOR_TYPE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo descriptors{};
    descriptors.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    descriptors.bindingCount = 2;
    descriptors.pBindings = bindings;
    require(vkCreateDescriptorSetLayout(p.device, &descriptors, nullptr, &p.image_layout),
            "vkCreateDescriptorSetLayout");
    // Set 1 is bound for every draw, so the samplers a fill names need no set of their own.
    std::array<VkDescriptorSetLayoutBinding, 1 + fill_sampler_count> fill_bindings{};
    fill_bindings[0] = {0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    for (std::uint32_t i = 0; i < fill_sampler_count; ++i) {
        p.fill_samplers[i] = create_sampler(p.device, fill_sampler_modes[i].first, fill_sampler_modes[i].second);
        fill_bindings[i + 1] = {i + 1, VK_DESCRIPTOR_TYPE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT,
                                &p.fill_samplers[i]};
    }
    descriptors.bindingCount = std::uint32_t(fill_bindings.size());
    descriptors.pBindings = fill_bindings.data();
    require(vkCreateDescriptorSetLayout(p.device, &descriptors, nullptr, &p.gradient_layout),
            "vkCreateDescriptorSetLayout");
    const VkDescriptorPoolSize sizes[]{{VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, context.max_images},
                                       {VK_DESCRIPTOR_TYPE_SAMPLER, context.max_images}};
    VkDescriptorPoolCreateInfo pool{};
    pool.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    pool.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
    pool.maxSets = context.max_images;
    pool.poolSizeCount = 2;
    pool.pPoolSizes = sizes;
    require(vkCreateDescriptorPool(p.device, &pool, nullptr, &p.pool), "vkCreateDescriptorPool");
    VkPushConstantRange constants{VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(Primitive)};
    VkPipelineLayoutCreateInfo layout{};
    layout.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    // Set 0 holds a DrawImage's or layer's image, or a fill-texture-v1 fill's first texture; sets 2 and 3 hold
    // that fill's other textures. Pipelines that sample nothing leave them unused.
    const VkDescriptorSetLayout layouts[]{p.image_layout, p.gradient_layout, p.image_layout, p.image_layout};
    layout.setLayoutCount = 4;
    layout.pSetLayouts = layouts;
    layout.pushConstantRangeCount = 1;
    layout.pPushConstantRanges = &constants;
    require(vkCreatePipelineLayout(p.device, &layout, nullptr, &p.layout), "vkCreatePipelineLayout");
    // The solid fragment shader statically declares the stop buffer even for nongradient draws.
    p.empty_gradients = p.upload({}, {GradientStopData{}}, false);
    // Layer surfaces have their own render pass, which clears the surface and leaves it shader-readable for the
    // pass that composes it, so layer passes draw with their own copies of the primitive pipelines.
    VkFormatProperties format_properties;
    vkGetPhysicalDeviceFormatProperties(context.physical_device, Impl::layer_format, &format_properties);
    constexpr VkFormatFeatureFlags layer_features = VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT |
                                                    VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT |
                                                    VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
    p.layer_support = (format_properties.optimalTilingFeatures & layer_features) == layer_features;
    VkAttachmentDescription attachment{};
    attachment.format = Impl::layer_format;
    attachment.samples = VK_SAMPLE_COUNT_1_BIT;
    attachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    attachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    attachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    attachment.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    attachment.finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    const VkAttachmentReference reference{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = 1;
    subpass.pColorAttachments = &reference;
    const VkSubpassDependency dependencies[2]{
        // Earlier sampling of a reused surface, and earlier layer passes, finish before this pass writes.
        {VK_SUBPASS_EXTERNAL, 0, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
         VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0,
         VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, 0},
        // Later passes, including the host's main pass, sample the finished surface.
        {0, VK_SUBPASS_EXTERNAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
         VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, 0}};
    VkRenderPassCreateInfo pass_info{};
    pass_info.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
    pass_info.attachmentCount = 1;
    pass_info.pAttachments = &attachment;
    pass_info.subpassCount = 1;
    pass_info.pSubpasses = &subpass;
    pass_info.dependencyCount = 2;
    pass_info.pDependencies = dependencies;
    require(vkCreateRenderPass(p.device, &pass_info, nullptr, &p.layer_pass), "vkCreateRenderPass");
    // The same pass, continuing from the surface's earlier content after a backdrop copy.
    attachment.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    attachment.initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    require(vkCreateRenderPass(p.device, &pass_info, nullptr, &p.layer_resume), "vkCreateRenderPass");
    // Clean up shader modules even when a later pipeline creation fails.
    VkShaderModule vertex = VK_NULL_HANDLE, fragment = VK_NULL_HANDLE, image = VK_NULL_HANDLE, batch = VK_NULL_HANDLE,
                   backdrop = VK_NULL_HANDLE;
    try {
        vertex = p.shader(context.vertex_spirv);
        fragment = p.shader(context.fragment_spirv);
        image = p.shader(context.image_spirv);
        p.solid = p.pipeline(context.render_pass, vertex, fragment, "fragmentMain");
        p.textured = p.pipeline(context.render_pass, vertex, image, "imageMain");
        p.premultiplied = p.pipeline(context.render_pass, vertex, image, "imageMain", false, true);
        if (!context.batch_vertex_spirv.empty()) {
            batch = p.shader(context.batch_vertex_spirv);
            p.batch_solid = p.pipeline(context.render_pass, batch, fragment, "fragmentMain", true);
            p.batch_textured = p.pipeline(context.render_pass, batch, image, "imageMain", true);
            p.batch_premultiplied = p.pipeline(context.render_pass, batch, image, "imageMain", true, true);
        }
        p.layer_solid = p.pipeline(p.layer_pass, vertex, fragment, "fragmentMain");
        p.layer_textured = p.pipeline(p.layer_pass, vertex, image, "imageMain");
        p.layer_premultiplied = p.pipeline(p.layer_pass, vertex, image, "imageMain", false, true);
        if (batch) {
            p.layer_batch_solid = p.pipeline(p.layer_pass, batch, fragment, "fragmentMain", true);
            p.layer_batch_textured = p.pipeline(p.layer_pass, batch, image, "imageMain", true);
            p.layer_batch_premultiplied = p.pipeline(p.layer_pass, batch, image, "imageMain", true, true);
        }
        if (!context.backdrop_spirv.empty()) {
            backdrop = p.shader(context.backdrop_spirv);
            p.backdrop_main = p.pipeline(context.render_pass, vertex, backdrop, "backdropMain", false, false, false);
            p.backdrop_layer = p.pipeline(p.layer_pass, vertex, backdrop, "backdropMain", false, false, false);
            vkDestroyShaderModule(p.device, backdrop, nullptr);
            backdrop = VK_NULL_HANDLE;
            // Backdrops are copied with blits from the target and from layer surfaces into layer surfaces.
            VkFormatProperties target_properties;
            vkGetPhysicalDeviceFormatProperties(context.physical_device, context.format, &target_properties);
            constexpr VkFormatFeatureFlags blits = VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_BLIT_DST_BIT;
            p.backdrop_support = p.layer_support && (format_properties.optimalTilingFeatures & blits) == blits &&
                                 (target_properties.optimalTilingFeatures & VK_FORMAT_FEATURE_BLIT_SRC_BIT);
        }
    } catch (...) {
        if (backdrop) vkDestroyShaderModule(p.device, backdrop, nullptr);
        if (vertex) vkDestroyShaderModule(p.device, vertex, nullptr);
        if (fragment) vkDestroyShaderModule(p.device, fragment, nullptr);
        if (image) vkDestroyShaderModule(p.device, image, nullptr);
        if (batch) vkDestroyShaderModule(p.device, batch, nullptr);
        throw;
    }
    vkDestroyShaderModule(p.device, fragment, nullptr);
    vkDestroyShaderModule(p.device, image, nullptr);
    p.render_pass = context.render_pass;
    p.vertex_module = vertex;
    p.batch_module = batch;
    p.layer_sampler = create_sampler(p.device, VK_FILTER_NEAREST, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);
    const VkDescriptorPoolSize layer_sizes[]{{VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, std::uint32_t(max_vulkan_layers)},
                                             {VK_DESCRIPTOR_TYPE_SAMPLER, std::uint32_t(max_vulkan_layers)}};
    pool.maxSets = std::uint32_t(max_vulkan_layers);
    pool.pPoolSizes = layer_sizes;
    require(vkCreateDescriptorPool(p.device, &pool, nullptr, &p.layer_pool), "vkCreateDescriptorPool");
}
VulkanRenderer::~VulkanRenderer() = default;
void VulkanRenderer::set_target(VulkanTarget target) { impl_->target = target; }

std::vector<Diagnostic> VulkanRenderer::bind_image(ImageHandle handle, VkImageView view, VkSampler sampler,
                                                   ImageAlpha alpha) {
    auto& p = *impl_;
    if (!handle.value || !view || !sampler)
        return {error("invalid_handle", "/image", "Provide a nonzero image handle and host view/sampler.")};
    if (alpha != ImageAlpha::straight && alpha != ImageAlpha::premultiplied)
        return {error("unknown_value", "/image/alpha", "Use one of the declared enumeration values.")};
    auto found = p.images.find(handle.value);
    if (found != p.images.end() && found->second.last_use > p.completed)
        return {error("resource_in_use", "/image", "Retire the last referencing frame before replacing this image.")};
    if (found == p.images.end() && p.images.size() == p.max_images)
        return {error("image_limit", "/image", "Unbind a retired image or create a renderer with greater capacity.")};
    VkDescriptorSet set;
    if (found != p.images.end())
        set = found->second.set;
    else {
        // Reserve map storage before allocating the Vulkan object.
        found = p.images.emplace(handle.value, Impl::Image{VK_NULL_HANDLE}).first;
        VkDescriptorSetAllocateInfo allocation{};
        allocation.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        allocation.descriptorPool = p.pool;
        allocation.descriptorSetCount = 1;
        allocation.pSetLayouts = &p.image_layout;
        const auto result = vkAllocateDescriptorSets(p.device, &allocation, &set);
        if (result != VK_SUCCESS) {
            p.images.erase(found);
            require(result, "vkAllocateDescriptorSets");
        }
        found->second.set = set;
    }
    found->second.alpha = alpha;
    const VkDescriptorImageInfo image{VK_NULL_HANDLE, view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    const VkDescriptorImageInfo sampling{sampler, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED};
    VkWriteDescriptorSet writes[2]{};
    for (auto& write : writes) {
        write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        write.dstSet = set;
        write.descriptorCount = 1;
    }
    writes[0].dstBinding = 0;
    writes[0].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
    writes[0].pImageInfo = &image;
    writes[1].dstBinding = 1;
    writes[1].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
    writes[1].pImageInfo = &sampling;
    vkUpdateDescriptorSets(p.device, 2, writes, 0, nullptr);
    return {};
}
std::vector<Diagnostic> VulkanRenderer::unbind_image(ImageHandle handle) {
    auto& p = *impl_;
    const auto found = p.images.find(handle.value);
    if (found == p.images.end()) return {error("invalid_handle", "/image", "Image is not bound to this renderer.")};
    if (found->second.last_use > p.completed)
        return {error("resource_in_use", "/image", "Retire the last referencing frame before unbinding this image.")};
    require(vkFreeDescriptorSets(p.device, p.pool, 1, &found->second.set), "vkFreeDescriptorSets");
    p.images.erase(found);
    return {};
}
std::vector<Diagnostic> VulkanRenderer::register_procedural_fill(const VulkanProceduralFill& fill) {
    return impl_->register_candidate(Impl::check_fill(fill), fill.fragment_spirv);
}
std::vector<Diagnostic> VulkanRenderer::unregister_procedural_fill(std::string_view shader) {
    return impl_->unregister_program(impl_->fills, shader, fill_profile);
}
std::vector<Diagnostic> VulkanRenderer::register_custom_shape(const VulkanCustomShape& shape) {
    return impl_->register_candidate(Impl::check_shape(shape), shape.fragment_spirv);
}
std::vector<Diagnostic> VulkanRenderer::unregister_custom_shape(std::string_view shader) {
    return impl_->unregister_program(impl_->shapes, shader, shape_profile);
}
std::vector<Diagnostic> VulkanRenderer::register_shaped_fill(const VulkanShapedFill& shaped) {
    return impl_->register_candidate(Impl::check_shaped(shaped), shaped.fragment_spirv);
}
std::vector<Diagnostic> VulkanRenderer::unregister_shaped_fill(std::string_view shape, std::string_view fill) {
    return impl_->unregister_program(impl_->shaped, shaped_key(shape, fill), shaped_profile, "/shape");
}
std::vector<Diagnostic> VulkanRenderer::register_layer_effect(const VulkanLayerEffect& effect) {
    return impl_->register_candidate(Impl::check_effect(effect), effect.fragment_spirv);
}
std::vector<Diagnostic> VulkanRenderer::unregister_layer_effect(std::string_view shader) {
    return impl_->unregister_program(impl_->effects, shader, effect_profile);
}
std::vector<Diagnostic> VulkanRenderer::register_shader(const CompiledShader& shader) {
    return impl_->register_candidate(Impl::check_compiled(shader), shader.spirv);
}
Result<VulkanPreparedShader> VulkanRenderer::prepare_shader(const CompiledShader& shader) const {
    auto candidate = Impl::check_compiled(shader);
    if (!candidate.errors.empty()) return {std::nullopt, std::move(candidate.errors)};
    VulkanPreparedShader result;
    result.state_ = std::make_unique<VulkanPreparedShader::State>(impl_->device, impl_->owner);
    result.state_->candidate = std::move(candidate);
    impl_->build(result.state_->candidate, shader.spirv);
    return {std::move(result), {}};
}
std::vector<Diagnostic> VulkanRenderer::register_prepared(VulkanPreparedShader&& shader) {
    if (!shader.state_ || shader.state_->renderer != impl_->owner)
        return {error("invalid_handle", "/shader", "Prepare the shader with this renderer, once per registration.")};
    auto& candidate = shader.state_->candidate;
    impl_->check_capacity(candidate);
    if (!candidate.errors.empty()) return std::exchange(candidate.errors, {});
    impl_->install(candidate);
    shader.state_.reset();
    return {};
}
std::optional<VulkanShapedFillParameters> VulkanRenderer::shaped_fill_parameters(std::string_view shape,
                                                                                 std::string_view fill) const {
    const auto found = impl_->shaped.find(shaped_key(shape, fill));
    if (found == impl_->shaped.end()) return std::nullopt;
    return VulkanShapedFillParameters{found->second.declaration, found->second.fill_declaration};
}
std::optional<ShaderParameters> VulkanRenderer::procedural_fill_parameters(std::string_view shader) const {
    const auto found = impl_->fills.find(shader);
    if (found == impl_->fills.end()) return std::nullopt;
    return found->second.declaration;
}
std::optional<ShaderParameters> VulkanRenderer::custom_shape_parameters(std::string_view shader) const {
    const auto found = impl_->shapes.find(shader);
    if (found == impl_->shapes.end()) return std::nullopt;
    return found->second.declaration;
}
std::optional<ShaderParameters> VulkanRenderer::layer_effect_parameters(std::string_view shader) const {
    const auto found = impl_->effects.find(shader);
    if (found == impl_->effects.end()) return std::nullopt;
    return found->second.declaration;
}
void VulkanRenderer::retire(std::uint64_t frame) {
    impl_->completed = std::max(impl_->completed, std::min(frame, impl_->last_frame));
    impl_->uploads.erase(impl_->uploads.begin(), impl_->uploads.upper_bound(impl_->completed));
    impl_->release_retired();
    impl_->collect_timings();
}
void VulkanRenderer::abandon(std::uint64_t frame) {
    for (auto& timing : impl_->timings) {
        if (!timing.frame || timing.frame != frame) continue;
        if (impl_->profiler && timing.ticket)
            impl_->profiler->gpu_result(timing.ticket, DurationSample::missing(SampleStatus::dropped));
        timing = {};
    }
}
std::size_t VulkanRenderer::retiring_shaders() const { return impl_->retiring.size(); }
VulkanSubmissionStats VulkanRenderer::submission_stats() const { return impl_->stats; }
std::size_t VulkanRenderer::pending_uploads() const { return impl_->uploads.size(); }
void VulkanRenderer::set_profiler(FrameProfiler* profiler) {
    auto& p = *impl_;
    if (profiler == p.profiler) return;
    // A slot stays taken until its frame retires, but its ticket means nothing to another profiler.
    for (auto& timing : p.timings)
        if (timing.ticket && p.profiler) {
            p.profiler->gpu_result(timing.ticket, DurationSample::missing(SampleStatus::dropped));
            timing.ticket = 0;
        }
    p.profiler = profiler;
}

std::vector<Diagnostic> VulkanRenderer::submit(const FrameInfo& frame, const UiDrawList& list) {
    auto& p = *impl_;
    auto scope = profile_stage(p.profiler, CpuStage::command_record);
    auto errors = validate(frame);
    auto list_errors = validate(list);
    errors.insert(errors.end(), list_errors.begin(), list_errors.end());
    if (frame.frame <= p.last_frame)
        errors.push_back(
            error("stale_frame", "/frame", "Use a frame number greater than the last successful submission."));
    const auto extent = p.target.extent;
    if (!p.target.commands || !extent.width || !extent.height || extent.width > p.limits.maxViewportDimensions[0] ||
        extent.height > p.limits.maxViewportDimensions[1] || extent.width > p.limits.maxFramebufferWidth ||
        extent.height > p.limits.maxFramebufferHeight ||
        extent.width > std::uint32_t(std::numeric_limits<std::int32_t>::max()) ||
        extent.height > std::uint32_t(std::numeric_limits<std::int32_t>::max()))
        errors.push_back(error("invalid_target", "/target",
                               "Set a recording command buffer and device-supported framebuffer extent."));
    if (std::ceil(double(frame.logical_size.width) * frame.device_scale) != extent.width ||
        std::ceil(double(frame.logical_size.height) * frame.device_scale) != extent.height)
        errors.push_back(error("extent_mismatch", "/target/extent",
                               "Framebuffer extent must equal ceil(logical_size * device_scale)."));
    std::size_t layer_count = 0, depth = 0;
    bool root_backdrop = false;
    for (std::size_t i = 0; i < list.commands.size(); ++i) {
        if (const auto* layer = std::get_if<PushLayer>(&list.commands[i])) {
            ++layer_count;
            if (layer->backdrop_blur && layer->backdrop_blur->radius > 0 && layer->opacity > 0) {
                if (!p.backdrop_support)
                    errors.push_back(
                        error("unsupported_command", "/commands/" + std::to_string(i) + "/backdrop_blur",
                              "Backdrop blur needs VulkanContext::backdrop_spirv and blits between the target and "
                              "half-float layer surfaces."));
                root_backdrop |= depth == 0;
            }
            if (layer->blur > 0 && layer->opacity > 0 && !p.backdrop_layer)
                errors.push_back(error("unsupported_command", "/commands/" + std::to_string(i) + "/blur",
                                       "A layer's blur needs VulkanContext::backdrop_spirv."));
            ++depth;
        } else if (std::holds_alternative<PopLayer>(list.commands[i]) && depth) {
            --depth;
        }
    }
    const auto& readable = p.target.backdrop;
    if (root_backdrop && p.backdrop_support && (!readable.image || !readable.framebuffer || !readable.resume))
        errors.push_back(error("invalid_target", "/target/backdrop",
                               "Backdrop blur outside layers needs the target image, framebuffer and resume pass."));
    if (layer_count && !p.target.layers)
        errors.push_back(error("invalid_target", "/target/layers",
                               "Lists with layers need a command buffer recording outside any render pass."));
    if (layer_count && !p.layer_support)
        errors.push_back(error("unsupported_command", "/commands",
                               "The device cannot render, blend and sample half-float layer surfaces."));
    if (layer_count > max_vulkan_layers)
        errors.push_back(error("layer_limit", "/commands", "Use at most 16 layers per submission."));
    if (!errors.empty()) return errors;
    State state{{}, 0, 0, double(extent.width), double(extent.height)};
    std::vector<State> stack;
    using Box = std::array<std::int32_t, 4>; // Pixel rectangle (x0, y0, x1, y1).
    const auto rect_of = [](const Box& box) {
        return VkRect2D{{box[0], box[1]}, {std::uint32_t(box[2] - box[0]), std::uint32_t(box[3] - box[1])}};
    };
    const auto box_of = [](const VkRect2D& rect) {
        return Box{rect.offset.x, rect.offset.y, rect.offset.x + std::int32_t(rect.extent.width),
                   rect.offset.y + std::int32_t(rect.extent.height)};
    };
    const auto overlap = [](const Box& a, const Box& b) {
        return Box{std::max(a[0], b[0]), std::max(a[1], b[1]), std::min(a[2], b[2]), std::min(a[3], b[3])};
    };
    const auto floats = [](const Box& box) {
        return std::array<float, 4>{float(box[0]), float(box[1]), float(box[2]), float(box[3])};
    };
    const auto empty = [](const Box& box) { return box[2] <= box[0] || box[3] <= box[1]; };
    constexpr double max_device_radius = 128;
    // A layer's blurred backdrop: the parent's earlier pixels copied into one surface, filtered horizontally into a
    // second, then filtered vertically and composed with the layer's foreground inside the parent's pass.
    struct Backdrop {
        Box output{};   // Parent pixels the filter reaches: the mask's bounds inside the layer's clip.
        Box composed{}; // Parent pixels the composition writes: the output and the foreground's pixels.
        Box region{};   // The parent surface's pixels; samples clamp at its edges.
        Box source{};   // Parent pixels copied: the output widened by the radius inside the region, and `composed`.
        Box filtered{}; // Horizontal-pass pixels: the output's columns over the source's rows.
        Box copy{};     // Source pixels holding parent content; the parent is transparent elsewhere.
        std::array<float, 4> mask{}, mask_offset{}; // Device pixels to mask-local coordinates; offset and size.
        float corner_radius = 0, opacity = 1;
        int radius = 0;                            // Device pixels.
        std::int32_t foreground = -1, parent = -1; // Closed layer passes; -1 for no foreground or the host's pass.
        std::size_t record = 0;                    // First of three fill-data records.
        std::size_t color_matrix = 0;              // As Pass::color_matrix.
        std::size_t source_surface = 0, filtered_surface = 0;
    };
    std::vector<Backdrop> backdrops;
    // A clipped layer composes through its clip's coverage, only over the pixels it can reach.
    struct LayerShape {
        std::array<float, 4> map{}, offset{}; // Device pixels to mask-local coordinates; offset and size.
        float corner_radius = 0, ellipse = 0;
        Box output{};
    };
    // A registered shader that redraws the layer, from the shared surface into the layer's own.
    struct LayerProgram {
        const Impl::Fill* program = nullptr;
        Box region{};                  // Pixels it can read and draw; what the layer painted elsewhere is cut.
        std::size_t record = 0;        // First of its three fill-data records; its parameters follow them.
        std::array<float, 4> widths{}; // The parameters' first slot and count, the time and the reach.
    };
    // A render pass's packets: the host's main pass, or a layer recorded into VulkanTarget::layers.
    struct Pass {
        std::vector<Packet> packets;
        std::optional<VkRect2D> clip; // Scissor at PushLayer; the surface and its composition stay inside it.
        float opacity = 1;
        VkRect2D area{};             // Pixels the layer composes: those its packets, blur or effect can touch.
        Box painted{};               // Pixels its packets draw; `area` unless the layer blurs or has an effect.
        Box held{};                  // Pixels painted or blurred for its effect; `area` without one.
        double blur = 0;             // Its own blur's radius in device pixels.
        std::size_t blur_record = 0; // First of its blur's two fill-data records.
        std::optional<LayerProgram> effect;
        std::size_t surface = 0;          // Assigned Impl::surfaces entry, which the composition reads.
        std::size_t painting = 0;         // The entry its packets draw into: the shared one before an effect.
        std::size_t first = 0, end = 0;   // Range in the uploaded packet order.
        std::optional<Backdrop> backdrop; // This layer's blurred backdrop.
        std::optional<LayerShape> shape;  // This layer's clip.
        std::size_t mask = 0;             // One past the fill-data record of this layer's mask; 0 for none.
        bool masked_out = false;          // Its mask is empty, so nothing composes.
        std::size_t color_matrix = 0;     // One past the first of its color matrix's two records; 0 for none.
        std::vector<std::size_t> hosted;  // Backdrops of child layers that this pass composes.
    };
    std::vector<Pass> open(1), passes; // open.back() receives packets; closed layers in completion order.
    std::vector<GradientStopData> gradient_stops;
    const auto fill_capacity =
        std::min<VkDeviceSize>(p.limits.maxStorageBufferRange / sizeof(GradientStopData), 1u << 24);
    std::vector<std::uint64_t> referenced_images;
    std::vector<Impl::Fill*> referenced_fills; // Registered fills, shapes and shaped fills.
    std::uint64_t procedural_fills = 0, procedural_fallbacks = 0, custom_shapes = 0, custom_shape_fallbacks = 0,
                  shaped_fills = 0, path_tiles = 0, layer_effect_fallbacks = 0;
    struct ShaderValues {
        std::span<const ProceduralValue> ordered;
        std::optional<std::array<ProceduralValue, max_procedural_parameters>> storage;
    };
    // Validate against the selected artifact and give the uploader values in declaration order.
    const auto bind_parameters = [&](const auto& request, const ShaderParameters& declaration, const std::string& at,
                                     ShaderValues& bound) {
        if (auto mismatches = check_shader_values(request, declaration, at); !mismatches.empty()) {
            errors.insert(errors.end(), std::make_move_iterator(mismatches.begin()),
                          std::make_move_iterator(mismatches.end()));
            return false;
        }
        if (!request.named_parameters) {
            bound.ordered = request.parameters;
            return true;
        }
        const auto& declared = declaration.parameters;
        auto& ordered = bound.storage.emplace();
        for (std::size_t i = 0; i < declared.size(); ++i) ordered[i] = request.named_parameters->at(declared[i].name);
        bound.ordered = std::span(ordered).first(declared.size());
        return true;
    };
    const auto premultiply = [](Color c) {
        return std::array<float, 4>{linear(c.r) * c.a, linear(c.g) * c.a, linear(c.b) * c.a, c.a};
    };
    // A gradient's geometry over a box of `size`, read up to `fringe` past it; nothing after reporting an error.
    const auto gradient_geometry = [&](const auto& g, Size size, std::array<float, 2> fringe,
                                       const std::string& at) -> std::optional<std::array<float, 4>> {
        using G = std::decay_t<decltype(g)>;
        if constexpr (std::is_same_v<G, ConicGradient>) {
            // Center fractions and the start angle in turns, wrapped into [0, 1).
            const double turns = std::fmod(double(g.start_angle), 360.0) / 360;
            return {{g.center.x, g.center.y, float(turns - std::floor(turns)), 0}};
        } else if constexpr (std::is_same_v<G, RadialGradient>) {
            const double x = 1.0 / g.radius.width, y = 1.0 / g.radius.height;
            if (!representable(x) || !representable(y) || x < std::numeric_limits<float>::min() ||
                y < std::numeric_limits<float>::min()) {
                errors.push_back(
                    error("geometry_overflow", at, "Radial gradient radii exceed shader coordinate precision."));
                return std::nullopt;
            }
            return {{g.center.x, g.center.y, float(x), float(y)}};
        } else {
            const double w = size.width, h = size.height;
            const double dx = (double(g.end.x) - g.start.x) * w, dy = (double(g.end.y) - g.start.y) * h;
            const double length2 = dx * dx + dy * dy;
            const double x = w * dx / length2, y = h * dy / length2;
            const double offset = -(double(g.start.x) * x + double(g.start.y) * y);
            const double fringe_x = fringe[0] / w;
            const double fringe_y = fringe[1] / h;
            if (!representable(x) || !representable(y) || !representable(offset) ||
                !representable(std::abs(x) * (1 + fringe_x) + std::abs(y) * (1 + fringe_y) + std::abs(offset))) {
                errors.push_back(
                    error("geometry_overflow", at, "Gradient projection exceeds representable coordinates."));
                return std::nullopt;
            }
            return {{float(x), float(y), float(offset), 0}};
        }
    };
    // Stop records (the two-color shorthand as stops at 0 and 1): the first and their count.
    const auto gradient_records = [&](const auto& g, const std::string& at) -> std::optional<std::array<float, 2>> {
        const auto count = g.stop_count();
        if (count > fill_capacity - gradient_stops.size()) {
            errors.push_back(error("gradient_stop_limit", at + "/stops",
                                   "Frame stop data exceeds the device storage-buffer or exact-index limit."));
            return std::nullopt;
        }
        const std::array<float, 2> records{float(gradient_stops.size()), float(count)};
        for (std::size_t stop_index = 0; stop_index < count; ++stop_index) {
            const auto stop = g.stop(stop_index);
            const double gap = stop_index ? double(stop.offset) - g.stop(stop_index - 1).offset : 0;
            if ((stop.offset > 0 && stop.offset < std::numeric_limits<float>::min()) ||
                (gap > 0 && gap < std::numeric_limits<float>::min())) {
                errors.push_back(error("gradient_stop_precision",
                                       at + "/stops/" + std::to_string(stop_index) + "/offset",
                                       "Stop offsets and nonzero gaps must not require subnormal shader arithmetic."));
                return std::nullopt;
            }
            gradient_stops.push_back({premultiply(stop.color), {stop.offset, 0, 0, 0}});
        }
        return records;
    };
    // Typed values as float4 slots; colors become linear light, straight alpha.
    const auto slots_of = [](std::span<const ProceduralValue> values) {
        std::vector<std::array<float, 4>> slots;
        for (const auto& value : values)
            std::visit(
                [&](const auto& v) {
                    using V = std::decay_t<decltype(v)>;
                    if constexpr (std::is_same_v<V, float>)
                        slots.push_back({v, 0, 0, 0});
                    else if constexpr (std::is_same_v<V, Point>)
                        slots.push_back({v.x, v.y, 0, 0});
                    else if constexpr (std::is_same_v<V, Color>)
                        slots.push_back({linear(v.r), linear(v.g), linear(v.b), v.a});
                    else // Texture number and premultiplied flag, set below.
                        slots.push_back({0, 0, 0, 0});
                },
                value);
        return slots;
    };
    // Appends slots, two per 32-byte record, after checking the frame bounds.
    const auto append_slots = [&](std::vector<std::array<float, 4>> slots, const std::string& at) {
        const std::size_t records = (slots.size() + 1) / 2;
        if (records > fill_capacity - gradient_stops.size() ||
            2 * gradient_stops.size() + slots.size() > (std::size_t(1) << 24)) {
            errors.push_back(error("fill_data_limit", at,
                                   "Frame fill data exceeds the device storage-buffer or "
                                   "exact-index limit."));
            return false;
        }
        if (slots.size() % 2) slots.push_back({});
        for (std::size_t r = 0; r < slots.size(); r += 2) gradient_stops.push_back({slots[r], slots[r + 1]});
        return true;
    };
    // How a layer's clip, blur or mask of local rectangle `r` lies on device pixels under `outer` and then `inner`, in
    // double precision like the CPU reference.
    struct Placed {
        std::array<float, 4> map{}, offset{}; // Device pixels to local coordinates; offset and size.
        std::array<double, 4> forward{};      // Local directions to device pixels (a, b, c, d).
        std::array<double, 4> edges{};        // Its bounds in device pixels.
        bool safe = false;                    // Whether shaders can represent all of it.
    };
    const auto affine = [](const BoxTransform& t) {
        return Affine2D{t.scale.x, 0, 0, t.scale.y, t.translation.x, t.translation.y};
    };
    const auto place = [&](const Affine2D& outer, const Affine2D& inner, const Rect& r) {
        const double scale = frame.device_scale;
        const double a = double(outer.a) * inner.a + double(outer.c) * inner.b,
                     b = double(outer.b) * inner.a + double(outer.d) * inner.b,
                     c = double(outer.a) * inner.c + double(outer.c) * inner.d,
                     d = double(outer.b) * inner.c + double(outer.d) * inner.d,
                     tx = double(outer.a) * inner.tx + double(outer.c) * inner.ty + outer.tx,
                     ty = double(outer.b) * inner.tx + double(outer.d) * inner.ty + outer.ty;
        const double det = a * d - b * c;
        Placed placed;
        placed.forward = {a * scale, b * scale, c * scale, d * scale};
        placed.safe = representable(double(r.origin.x) + r.size.width) &&
                      representable(double(r.origin.y) + r.size.height) && std::isfinite(det) && det != 0;
        for (double v : {a, b, c, d, tx, ty, d / det, c / det, b / det, a / det}) placed.safe &= representable(v);
        constexpr double infinity = std::numeric_limits<double>::infinity();
        auto& edges = placed.edges = {infinity, infinity, -infinity, -infinity};
        for (double x : {double(r.origin.x), double(r.origin.x) + r.size.width})
            for (double y : {double(r.origin.y), double(r.origin.y) + r.size.height}) {
                const double px = (a * x + c * y + tx) * scale, py = (b * x + d * y + ty) * scale;
                placed.safe &= representable(px) && representable(py);
                edges = {std::min(edges[0], px), std::min(edges[1], py), std::max(edges[2], px),
                         std::max(edges[3], py)};
            }
        const double ia = d / det, ib = -b / det, ic = -c / det, id = a / det;
        placed.map = {float(ia / scale), float(ib / scale), float(ic / scale), float(id / scale)};
        placed.offset = {float(-ia * tx - ic * ty - r.origin.x), float(-ib * tx - id * ty - r.origin.y), r.size.width,
                         r.size.height};
        return placed;
    };
    // The pixels inside the current clip that a shape with these edges can cover in part: its four-by-four samples lie up
    // to 3/8 pixel from their centers.
    const auto reached = [&](const std::array<double, 4>& edges) {
        State masked = state;
        masked.left = std::max(masked.left, edges[0] - .5);
        masked.top = std::max(masked.top, edges[1] - .5);
        masked.right = std::min(masked.right, edges[2] + .5);
        masked.bottom = std::min(masked.bottom, edges[3] + .5);
        return scissor(masked, extent);
    };
    // The pixels inside the current clip that these edges touch.
    const auto touched = [&](const std::array<double, 4>& edges) {
        State region = state;
        region.left = std::max(region.left, std::floor(edges[0]));
        region.top = std::max(region.top, std::floor(edges[1]));
        region.right = std::min(region.right, std::ceil(edges[2]));
        region.bottom = std::min(region.bottom, std::ceil(edges[3]));
        return scissor(region, extent);
    };
    detail::BorderBoxes borders;
    for (std::size_t i = 0; i < list.commands.size(); ++i) {
        const auto path = "/commands/" + std::to_string(i);
        std::visit(
            [&](const auto& requested) {
                using T = std::decay_t<decltype(requested)>;
                // A registered distance shape has no known straight edge; its declared fallback snaps like any fill.
                bool distance_shape = false;
                if constexpr (std::is_same_v<T, DrawRect>)
                    if (const auto& custom = requested.custom_shape)
                        distance_shape = p.shapes.contains(custom->shader) ||
                                         (requested.procedural &&
                                          p.shaped.contains(shaped_key(custom->shader, requested.procedural->shader)));
                std::optional<T> aligned;
                if (!distance_shape) aligned = detail::snapped(requested, state.transform, frame.device_scale, borders);
                const T& command = aligned ? *aligned : requested;
                borders.apply(requested, state.transform, frame.device_scale);
                if constexpr (std::is_same_v<T, PushLayer>) {
                    stack.push_back(state);
                    Pass pass;
                    pass.clip = scissor(state, extent);
                    pass.opacity = command.opacity;
                    if (command.opacity > 0)
                        pass.blur = std::min(double(command.blur) * frame.device_scale, max_device_radius);
                    const auto& blur = command.backdrop_blur;
                    if (blur && blur->radius > 0 && command.opacity > 0) {
                        const auto& r = blur->rect;
                        auto placed = place(state.transform, affine(blur->transform), r);
                        if (!placed.safe) {
                            errors.push_back(error("geometry_overflow", path + "/backdrop_blur/rect",
                                                   "Transformed backdrop mask exceeds representable coordinates."));
                            placed.edges = {0, 0, 0, 0};
                        }
                        const auto output = reached(placed.edges);
                        if (placed.safe && pass.clip && output && r.size.width > 0 && r.size.height > 0) {
                            Backdrop backdrop;
                            backdrop.output = backdrop.composed = box_of(*output);
                            backdrop.region = open.size() > 1
                                                  ? box_of(*open.back().clip)
                                                  : Box{0, 0, std::int32_t(extent.width), std::int32_t(extent.height)};
                            const int radius =
                                int(std::min(std::ceil(double(blur->radius) * frame.device_scale), max_device_radius));
                            const auto& out = backdrop.output;
                            const auto& region = backdrop.region;
                            backdrop.source = {
                                std::max(out[0] - radius, region[0]), std::max(out[1] - radius, region[1]),
                                std::min(out[2] + radius, region[2]), std::min(out[3] + radius, region[3])};
                            backdrop.filtered = {out[0], backdrop.source[1], out[2], backdrop.source[3]};
                            backdrop.mask = placed.map;
                            backdrop.mask_offset = placed.offset;
                            backdrop.corner_radius = blur->corner_radius;
                            backdrop.opacity = command.opacity;
                            backdrop.radius = radius;
                            pass.backdrop = backdrop;
                        }
                    }
                    if (const auto& clip = command.clip) {
                        const auto& r = clip->rect;
                        const auto placed = place(state.transform, affine(clip->transform), r);
                        LayerShape shape;
                        if (!placed.safe) {
                            errors.push_back(error("geometry_overflow", path + "/clip/rect",
                                                   "Transformed layer clip exceeds representable coordinates."));
                        } else if (r.size.width > 0 && r.size.height > 0) {
                            if (const auto output = reached(placed.edges)) shape.output = box_of(*output);
                            shape.map = placed.map;
                            shape.offset = placed.offset;
                            shape.corner_radius = clip->corner_radius;
                            shape.ellipse = clip->shape == FillShape::ellipse ? 1.f : 0.f;
                        }
                        pass.shape = shape;
                    }
                    if (const auto& mask = command.mask) {
                        const auto& r = mask->rect;
                        const auto placed = place(state.transform, mask->transform, r);
                        if (!placed.safe) {
                            errors.push_back(error("geometry_overflow", path + "/mask/rect",
                                                   "Transformed layer mask exceeds representable coordinates."));
                        } else if (r.size.width == 0 || r.size.height == 0) {
                            pass.masked_out = true;
                            pass.backdrop.reset();
                        } else if (2 > fill_capacity - gradient_stops.size()) {
                            errors.push_back(error("fill_data_limit", path + "/mask",
                                                   "Frame fill data exceeds the device storage-buffer or "
                                                   "exact-index limit."));
                        } else {
                            // The mapping, then the gradient's geometry and stops: layerMaskAlpha reads them.
                            const auto at = path + "/mask/gradient";
                            const auto record = gradient_stops.size();
                            gradient_stops.push_back({placed.map, placed.offset});
                            std::visit(
                                [&](const auto& g) {
                                    const auto source = gradient_geometry(g, r.size, {}, at);
                                    if (!source) return;
                                    gradient_stops.push_back({*source, {}});
                                    if (const auto stops = gradient_records(g, at))
                                        gradient_stops[record + 1].position = {float(mask->gradient.index() + 1),
                                                                               (*stops)[0], (*stops)[1], 0};
                                },
                                mask->gradient);
                            pass.mask = record + 1;
                        }
                    }
                    if (const auto& matrix = command.color_matrix) {
                        if (2 > fill_capacity - gradient_stops.size()) {
                            errors.push_back(error("fill_data_limit", path + "/color_matrix",
                                                   "Frame fill data exceeds the device storage-buffer or "
                                                   "exact-index limit."));
                        } else {
                            const auto& m = matrix->values;
                            gradient_stops.push_back({{m[0], m[1], m[2], m[3]}, {m[4], m[5], m[6], m[7]}});
                            gradient_stops.push_back({{m[8], m[9], m[10], m[11]}, {}});
                            pass.color_matrix = gradient_stops.size() - 1;
                        }
                    }
                    if (command.effect && command.opacity > 0) {
                        const auto& request = command.effect->request;
                        const auto at = path + "/effect";
                        const auto found = p.effects.find(request.shader);
                        ShaderValues values;
                        if (found == p.effects.end()) {
                            ++layer_effect_fallbacks; // The layer composes as it was painted.
                        } else if (bind_parameters(request, found->second.declaration, at + "/parameters", values)) {
                            referenced_fills.push_back(&found->second);
                            const auto& r = command.effect->rect;
                            const auto placed = place(state.transform, command.effect->transform, r);
                            const auto widened =
                                place(state.transform, command.effect->transform,
                                      {{r.origin.x - request.reach, r.origin.y - request.reach},
                                       {r.size.width + 2 * request.reach, r.size.height + 2 * request.reach}});
                            const auto& f = placed.forward;
                            if (!placed.safe || !widened.safe || !std::ranges::all_of(f, representable)) {
                                errors.push_back(error("geometry_overflow", at + "/rect",
                                                       "Transformed layer effect exceeds representable coordinates."));
                            } else {
                                LayerProgram effect;
                                effect.program = &found->second;
                                if (widened.offset[2] > 0 && widened.offset[3] > 0)
                                    if (const auto region = touched(widened.edges)) effect.region = box_of(*region);
                                effect.record = gradient_stops.size();
                                const auto clip = pass.clip.value_or(VkRect2D{});
                                // Its held pixels, the fifth slot, are known once the layer closes.
                                std::vector<std::array<float, 4>> slots{
                                    placed.map,
                                    placed.offset,
                                    {float(f[0]), float(f[1]), float(f[2]), float(f[3])},
                                    floats(box_of(clip)),
                                    {},
                                    {}};
                                const auto given = slots_of(values.ordered);
                                effect.widths = {float(2 * effect.record + slots.size()), float(given.size()),
                                                 request.time, request.reach};
                                slots.insert(slots.end(), given.begin(), given.end());
                                if (append_slots(std::move(slots), at + "/parameters")) pass.effect = effect;
                            }
                        }
                    }
                    open.push_back(std::move(pass));
                } else if constexpr (std::is_same_v<T, PopLayer>) {
                    state = stack.back();
                    stack.pop_back();
                    auto pass = std::move(open.back());
                    open.pop_back();
                    if (!pass.clip) return;
                    Box box{std::numeric_limits<std::int32_t>::max(), std::numeric_limits<std::int32_t>::max(),
                            std::numeric_limits<std::int32_t>::min(), std::numeric_limits<std::int32_t>::min()};
                    for (const auto& packet : pass.packets) {
                        if (empty(packet.box)) continue;
                        box = {std::min(box[0], packet.box[0]), std::min(box[1], packet.box[1]),
                               std::max(box[2], packet.box[2]), std::max(box[3], packet.box[3])};
                    }
                    auto painted = box;
                    const auto reach = std::int32_t(std::ceil(pass.blur));
                    const auto around = [&](const Box& at) {
                        return empty(at) ? at
                                         : overlap({at[0] - reach, at[1] - reach, at[2] + reach, at[3] + reach},
                                                   box_of(*pass.clip));
                    };
                    if (reach) box = around(box);
                    // An effect draws anywhere in its region from what reached it there, and nothing from nothing.
                    if (pass.effect) {
                        pass.held = overlap(box, pass.effect->region);
                        box = empty(pass.held) ? Box{} : pass.effect->region;
                    }
                    if (pass.shape) box = overlap(box, pass.shape->output); // Nothing composes outside the clip.
                    if (pass.masked_out) box = {};
                    if (!pass.effect) pass.held = box;
                    // What lies outside the clip still blurs into it.
                    pass.painted = reach ? overlap(painted, around(pass.held)) : pass.held;
                    const bool foreground = !empty(box) && !empty(pass.painted);
                    const auto index = std::int32_t(passes.size());
                    const double scale = frame.device_scale;
                    // Quads cover whole device pixels: the composition samples surface texels at pixel centers.
                    const auto pixel_quad = [&](Primitive& data, const Box& at) {
                        data.transform0 = {1, 0, 0, frame.device_scale};
                        data.transform1 = {0, 1, 0, 0};
                        data.rect = {float(at[0] / scale), float(at[1] / scale), float((at[2] - at[0]) / scale),
                                     float((at[3] - at[1]) / scale)};
                        data.params = {0, 0, float(extent.width), float(extent.height)};
                    };
                    if (pass.backdrop) {
                        auto backdrop = *pass.backdrop;
                        if (3 > fill_capacity - gradient_stops.size() ||
                            2 * gradient_stops.size() + 6 > (std::size_t(1) << 24)) {
                            errors.push_back(error("fill_data_limit", path,
                                                   "Frame fill data exceeds the device storage-buffer or "
                                                   "exact-index limit."));
                            return;
                        }
                        // One composition covers the blurred pixels and the whole foreground. Outside the mask it
                        // composes the foreground as usual, so the copy covers the foreground too.
                        if (foreground) {
                            const auto& out = backdrop.output;
                            backdrop.composed = {std::min(out[0], box[0]), std::min(out[1], box[1]),
                                                 std::max(out[2], box[2]), std::max(out[3], box[3])};
                            auto& source = backdrop.source;
                            source = {
                                std::min(source[0], backdrop.composed[0]), std::min(source[1], backdrop.composed[1]),
                                std::max(source[2], backdrop.composed[2]), std::max(source[3], backdrop.composed[3])};
                        }
                        // The copied and foreground rectangles are known once the enclosing passes close.
                        backdrop.record = gradient_stops.size();
                        backdrop.color_matrix = pass.color_matrix;
                        backdrop.foreground = foreground ? index : -1;
                        gradient_stops.push_back({backdrop.mask, backdrop.mask_offset});
                        const auto& region = backdrop.region;
                        gradient_stops.push_back(
                            {{backdrop.corner_radius, backdrop.opacity, float(backdrop.radius), float(pass.mask)},
                             {float(region[0]), float(region[1]), float(region[2]), float(region[3])}});
                        gradient_stops.push_back({});
                        Packet packet;
                        packet.scissor = rect_of(backdrop.composed);
                        packet.box = backdrop.composed;
                        packet.backdrop = std::int32_t(backdrops.size());
                        pixel_quad(packet.primitive, backdrop.composed);
                        packet.primitive.params[0] = float(2 * backdrop.record);
                        packet.primitive.params[1] = 1;
                        open.back().hosted.push_back(backdrops.size());
                        open.back().packets.push_back(packet);
                        backdrops.push_back(backdrop);
                    }
                    if (!foreground) return; // Nothing else visible to compose.
                    pass.area = rect_of(box);
                    if (reach) {
                        if (2 > fill_capacity - gradient_stops.size() ||
                            2 * gradient_stops.size() + 4 > (std::size_t(1) << 24)) {
                            errors.push_back(error("fill_data_limit", path,
                                                   "Frame fill data exceeds the device storage-buffer or "
                                                   "exact-index limit."));
                            return;
                        }
                        const double whole = std::floor(pass.blur);
                        const auto region = box_of(*pass.clip);
                        const auto &from = pass.painted, &held = pass.held;
                        pass.blur_record = gradient_stops.size();
                        gradient_stops.push_back(
                            {{float(whole), float(pass.blur - whole), float(1 / (2 * pass.blur + 1)), 0},
                             floats(region)});
                        // The horizontal pass reads what was painted, the vertical one the held columns of those rows.
                        gradient_stops.push_back({floats(from), floats({held[0], from[1], held[2], from[3]})});
                    }
                    if (pass.effect) gradient_stops[pass.effect->record + 2].color = floats(pass.held);
                    for (auto hosted : pass.hosted) backdrops[hosted].parent = index;
                    if (!pass.backdrop) {
                        Packet composite;
                        composite.scissor = *pass.clip;
                        composite.box = box;
                        composite.layer = index;
                        composite.premultiplied = true;
                        pixel_quad(composite.primitive, box);
                        composite.primitive.color = {1, 1, 1, pass.opacity};
                        composite.primitive.params[1] = 4;
                        if (pass.shape || pass.mask || pass.color_matrix) {
                            const auto shape = pass.shape.value_or(LayerShape{});
                            if (2 > fill_capacity - gradient_stops.size() ||
                                2 * gradient_stops.size() + 4 > (std::size_t(1) << 24)) {
                                errors.push_back(error("fill_data_limit", path,
                                                       "Frame fill data exceeds the device storage-buffer or "
                                                       "exact-index limit."));
                                return;
                            }
                            composite.primitive.params[0] = float(2 * gradient_stops.size());
                            composite.primitive.params[1] = 5;
                            composite.primitive.widths[0] = float(pass.color_matrix);
                            gradient_stops.push_back({shape.map, shape.offset});
                            gradient_stops.push_back(
                                {{shape.corner_radius, shape.ellipse, pass.shape ? 1.f : 0.f, float(pass.mask)}, {}});
                        }
                        open.back().packets.push_back(composite);
                    }
                    passes.push_back(std::move(pass));
                } else if constexpr (std::is_same_v<T, PushTransform>) {
                    stack.push_back(state);
                    if (!compose(state.transform, command.transform))
                        errors.push_back(error("geometry_overflow", path,
                                               "Composed transform must remain finite, representable and invertible."));
                } else if constexpr (std::is_same_v<T, PushClip>) {
                    stack.push_back(state);
                    std::array<double, 4> clip;
                    if (!bounds(command.rect, state.transform, frame.device_scale, clip))
                        errors.push_back(
                            error("geometry_overflow", path, "Transformed clip exceeds representable coordinates."));
                    else {
                        state.left = std::max(state.left, clip[0]);
                        state.top = std::max(state.top, clip[1]);
                        state.right = std::min(state.right, clip[2]);
                        state.bottom = std::min(state.bottom, clip[3]);
                    }
                } else if constexpr (std::is_same_v<T, PopClip> || std::is_same_v<T, PopTransform>) {
                    state = stack.back();
                    stack.pop_back();
                } else if constexpr (std::is_same_v<T, PushBorderBox>) {
                    std::array<double, 4> box;
                    if (!bounds(command.rect, state.transform, frame.device_scale, box))
                        errors.push_back(error("geometry_overflow", path + "/rect",
                                               "Transformed rectangle exceeds representable coordinates."));
                } else if constexpr (std::is_same_v<T, PopBorderBox>) {
                } else if constexpr (std::is_same_v<T, DrawPath>) {
                    // The shared device edges, cut into tiles whose quads evaluate 4x4 sample windings from their
                    // own edges in fill data: one slot (x0, y0, x1, y1) per edge, relative to the tile. Grid
                    // coordinates translated by whole pixels stay exact in float, so the shader decides every sample
                    // as the CPU reference does.
                    const auto& t = state.transform;
                    const double scale = frame.device_scale;
                    detail::DevicePath prepared;
                    const auto problem = detail::prepare_device_path(
                        command.path, command.fill.has_value(), command.stroke ? &*command.stroke : nullptr,
                        {t.a * scale, t.b * scale, t.c * scale, t.d * scale, t.tx * scale, t.ty * scale},
                        {0, 0, extent.width, extent.height}, prepared);
                    if (problem == detail::PathProblem::path_limit) {
                        errors.push_back(error("path_limit", path + "/path",
                                               "The path needs more than 1,048,576 flattened segments or 4,194,304 "
                                               "device edges at this scale."));
                        return;
                    }
                    if (problem == detail::PathProblem::geometry_overflow) {
                        errors.push_back(error("geometry_overflow", path + "/path",
                                               "Transformed path exceeds safe numeric bounds."));
                        return;
                    }
                    if (state.right <= state.left || state.bottom <= state.top) return;
                    const auto clip = scissor(state, extent);
                    if (!clip) return;
                    const detail::PixelSpan visible{std::uint32_t(clip->offset.x), std::uint32_t(clip->offset.y),
                                                    std::uint32_t(clip->offset.x) + clip->extent.width,
                                                    std::uint32_t(clip->offset.y) + clip->extent.height};
                    const auto draw = [&](const std::vector<detail::PathEdge>& device, FillRule rule, const auto& paint,
                                          const std::string& at_paint) {
                        if (device.empty() || !detail::paints(paint)) return true;
                        std::vector<detail::PathTile> tiles;
                        std::vector<detail::PathEdge> edges;
                        detail::tile_edges(device, visible, detail::max_path_tile_edges, tiles, edges);
                        if (tiles.empty()) return true;
                        const std::size_t stops = paint.gradient ? paint.gradient->stops.size() : 0;
                        const std::size_t records = (edges.size() + 1) / 2 + stops;
                        if (records > fill_capacity - gradient_stops.size() ||
                            2 * (gradient_stops.size() + records) > (std::size_t(1) << 24)) {
                            errors.push_back(error("fill_data_limit", path,
                                                   "Frame fill data exceeds the device storage-buffer or exact-index "
                                                   "limit."));
                            return false;
                        }
                        const auto base = 2 * gradient_stops.size();
                        const auto slot = [](const detail::PathEdge& e) {
                            return std::array<float, 4>{float(e.x0), float(e.y0), float(e.x1), float(e.y1)};
                        };
                        for (std::size_t e = 0; e < edges.size(); e += 2)
                            gradient_stops.push_back(
                                {slot(edges[e]), e + 1 < edges.size() ? slot(edges[e + 1]) : std::array<float, 4>{}});
                        // One record per stop: its straight sRGB color, then its offset.
                        const auto first_stop = gradient_stops.size();
                        std::optional<detail::GradientProjection> along;
                        if (paint.gradient) {
                            along = detail::project_gradient(
                                {paint.gradient->start.x, paint.gradient->start.y},
                                {paint.gradient->end.x, paint.gradient->end.y},
                                {t.a * scale, t.b * scale, t.c * scale, t.d * scale, t.tx * scale, t.ty * scale});
                            // The progress anywhere on the target bounds the one at each tile's corner.
                            if (!along || !representable(along->a) || !representable(along->b) ||
                                !representable(std::abs(along->a) * extent.width + std::abs(along->b) * extent.height +
                                               std::abs(along->c))) {
                                errors.push_back(error("geometry_overflow", at_paint,
                                                       "Gradient projection exceeds representable coordinates."));
                                return false;
                            }
                            float previous = 0;
                            for (std::size_t s = 0; s < stops; ++s) {
                                const auto& stop = paint.gradient->stops[s];
                                const double gap = double(stop.offset) - previous;
                                if (gap > 0 && gap < std::numeric_limits<float>::min()) {
                                    errors.push_back(error(
                                        "gradient_stop_precision", at_paint + "/stops/" + std::to_string(s) + "/offset",
                                        "Stop offsets and nonzero gaps must not require subnormal shader arithmetic."));
                                    return false;
                                }
                                previous = stop.offset;
                                gradient_stops.push_back(
                                    {{stop.color.r, stop.color.g, stop.color.b, stop.color.a}, {stop.offset, 0, 0, 0}});
                            }
                        }
                        for (const auto& tile : tiles) {
                            const auto& at = tile.pixels;
                            Packet packet;
                            packet.scissor = *clip;
                            packet.box = {std::int32_t(at.x0), std::int32_t(at.y0), std::int32_t(at.x1),
                                          std::int32_t(at.y1)};
                            auto& data = packet.primitive;
                            data.transform0 = {1, 0, 0, frame.device_scale};
                            data.transform1 = {0, 1, 0, 0};
                            data.rect = {float(at.x0 / scale), float(at.y0 / scale), float((at.x1 - at.x0) / scale),
                                         float((at.y1 - at.y0) / scale)};
                            const auto& color = paint.color;
                            data.color = along ? std::array<float, 4>{float(along->a), float(along->b),
                                                                      float(along->at(at.x0, at.y0)), 0}
                                               : std::array<float, 4>{linear(color.r), linear(color.g), linear(color.b),
                                                                      color.a};
                            data.widths = {float(base + tile.first), float(tile.count),
                                           rule == FillRule::even_odd ? 1.f : 0.f, float(stops)};
                            data.source = {float(at.x0), float(at.y0), float(first_stop), 0};
                            data.params = {0, 15, float(extent.width), float(extent.height)};
                            open.back().packets.push_back(packet);
                        }
                        path_tiles += tiles.size();
                        return true;
                    };
                    if (command.fill &&
                        !draw(prepared.fill, command.fill->rule, *command.fill, path + "/fill/gradient"))
                        return;
                    if (command.stroke)
                        draw(prepared.stroke, FillRule::nonzero, *command.stroke, path + "/stroke/gradient");
                } else if constexpr (std::is_same_v<T, DrawGlyphRun>) {
                    if (!p.placeholder_text) {
                        errors.push_back(
                            error("unsupported_command", path,
                                  "Enable placeholder_text only for default-font PlaceholderTextShaper runs."));
                        return;
                    }
                    if (command.run.font.value != 0) {
                        errors.push_back(
                            error("unsupported_font", path + "/run/font",
                                  "Placeholder rendering requires FontId 0; real font glyph IDs are unsupported."));
                        return;
                    }
                    for (std::size_t g = 0; g < command.run.glyphs.size(); ++g) {
                        const auto& glyph = command.run.glyphs[g];
                        const auto glyph_path = path + "/run/glyphs/" + std::to_string(g);
                        if (glyph.id > 0x10ffff || (glyph.id >= 0xd800 && glyph.id <= 0xdfff)) {
                            errors.push_back(error("invalid_glyph", glyph_path + "/id",
                                                   "Placeholder glyph IDs must be Unicode scalar values."));
                            continue;
                        }
                        // Position from the baseline supplied by the shaper, not run metrics.
                        const double size = command.run.size;
                        const double x = double(command.origin.x) + glyph.position.x + size * 0.05;
                        const double y =
                            double(command.origin.y) + glyph.position.y - size * PlaceholderTextShaper::ascent_em;
                        const double width = size * 0.4, height = size * 0.7;
                        if (!representable(x) || !representable(y)) {
                            errors.push_back(
                                error("geometry_overflow", glyph_path + "/position",
                                      "Placeholder origin plus baseline exceeds representable coordinates."));
                            continue;
                        }
                        const Rect rect{{float(x), float(y)}, {float(width), float(height)}};
                        std::array<double, 4> transformed;
                        if (!bounds(rect, state.transform, frame.device_scale, transformed)) {
                            errors.push_back(error("geometry_overflow", glyph_path + "/position",
                                                   "Transformed placeholder exceeds representable coordinates."));
                            continue;
                        }
                        // Validate even whitespace and fully clipped glyphs before skipping them.
                        if (glyph.id == ' ' || state.right <= state.left || state.bottom <= state.top) continue;
                        const auto clip = scissor(state, extent);
                        if (!clip || rect.size.width == 0 || rect.size.height == 0) continue;
                        Packet packet;
                        packet.scissor = *clip;
                        auto& data = packet.primitive;
                        const auto& t = state.transform;
                        data.transform0 = {t.a, t.c, t.tx, frame.device_scale};
                        data.transform1 = {t.b, t.d, t.ty, 0};
                        data.rect = {rect.origin.x, rect.origin.y, rect.size.width, rect.size.height};
                        data.color = {linear(command.color.r), linear(command.color.g), linear(command.color.b),
                                      command.color.a};
                        data.params = {0, 3, float(extent.width), float(extent.height)};
                        const auto rows = detail::placeholder_glyph(glyph.id);
                        for (std::size_t row = 0; row < 4; ++row) data.widths[row] = rows[row];
                        for (std::size_t row = 4; row < 7; ++row) data.source[row - 4] = rows[row];
                        packet.box = pixel_box(transformed, packet.scissor);
                        open.back().packets.push_back(packet);
                    }
                } else {
                    auto rect = command.rect;
                    std::array<float, 2> stroke_fringe{};
                    [[maybe_unused]] float stroke_half_width = 0, glow_radius = 0;
                    float shape_outset = 0;
                    bool smooth = std::is_same_v<T, DrawStroke>;
                    if constexpr (std::is_same_v<T, DrawBorder>) smooth = command.antialias;
                    if constexpr (std::is_same_v<T, DrawShadow>) // A soft outer shadow has no edge to sample.
                        smooth = command.antialias && (command.inset || (command.softness == 0 && command.blur == 0));
                    bool reconstruct = smooth;
                    // `shape` supplies custom coverage: a registered shape, or a shaped fill (`shaped`) that also
                    // supplies the procedural paint.
                    [[maybe_unused]] Impl::Fill *shape = nullptr, *shaped = nullptr;
                    [[maybe_unused]] ShaderValues shape_values, fill_values;
                    if constexpr (std::is_same_v<T, DrawRect>) {
                        if (command.custom_shape && command.procedural) {
                            const auto found =
                                p.shaped.find(shaped_key(command.custom_shape->shader, command.procedural->shader));
                            if (found != p.shaped.end()) {
                                if (!bind_parameters(*command.custom_shape, found->second.declaration,
                                                     path + "/custom_shape/parameters", shape_values) ||
                                    !bind_parameters(*command.procedural, found->second.fill_declaration,
                                                     path + "/procedural/parameters", fill_values))
                                    return;
                                shape = shaped = &found->second;
                                referenced_fills.push_back(shaped);
                                ++custom_shapes;
                                ++shaped_fills;
                            }
                        }
                        if (command.custom_shape && !shaped) {
                            const auto found = p.shapes.find(command.custom_shape->shader);
                            if (found == p.shapes.end()) {
                                ++custom_shape_fallbacks;
                            } else {
                                if (!bind_parameters(*command.custom_shape, found->second.declaration,
                                                     path + "/custom_shape/parameters", shape_values))
                                    return;
                                shape = &found->second;
                                referenced_fills.push_back(shape);
                                ++custom_shapes;
                            }
                        }
                        if (shape) {
                            const auto& request = *command.custom_shape;
                            const double stroke =
                                request.stroke && request.stroke->color.a > 0 ? double(request.stroke->width) * .5 : 0;
                            const float glow = request.glow && request.glow->color.a > 0 ? request.glow->radius : 0;
                            if (stroke > 0 || glow > 0) {
                                if (!shape->shape_effects) {
                                    errors.push_back(error("shape_effects_abi", path + "/custom_shape",
                                                           "Rebuild this shape or shaped fill to render SDF effects."));
                                    return;
                                }
                                if ((stroke > 0 && stroke < std::numeric_limits<float>::min()) ||
                                    (glow > 0 && !std::isnormal(glow))) {
                                    errors.push_back(error("geometry_overflow", path + "/custom_shape",
                                                           "SDF effect extents must fit normal shader floats."));
                                    return;
                                }
                                stroke_half_width = float(stroke);
                                glow_radius = glow;
                                shape_outset = std::max(stroke_half_width, glow_radius);
                            }
                        }
                        smooth = command.antialias;
                        // Custom shapes, like hard ellipses, sample reconstructed pixel centers.
                        reconstruct = smooth || command.shape == FillShape::ellipse || shape;
                        if (!shape && command.shape == FillShape::ellipse &&
                            ((command.rect.size.width > 0 &&
                              command.rect.size.width < std::numeric_limits<float>::min()) ||
                             (command.rect.size.height > 0 &&
                              command.rect.size.height < std::numeric_limits<float>::min()))) {
                            errors.push_back(error("geometry_overflow", path + "/shape",
                                                   "Ellipse dimensions must not require subnormal shader arithmetic."));
                            return;
                        }
                    }
                    if constexpr (std::is_same_v<T, DrawShadow>)
                        rect =
                            *detail::shadow_bounds(rect, command.softness, command.inset, command.blur, command.spread);
                    if constexpr (!std::is_same_v<T, DrawImage>) {
                        if (reconstruct) {
                            const auto& t = state.transform;
                            const double det = (double(t.a) * t.d - double(t.b) * t.c) * frame.device_scale;
                            const double fx = (std::abs(double(t.d)) + std::abs(double(t.c))) / std::abs(det) * .5;
                            const double fy = (std::abs(double(t.b)) + std::abs(double(t.a))) / std::abs(det) * .5;
                            const auto expanded =
                                detail::expanded_stroke_bounds(rect, fx + shape_outset, fy + shape_outset);
                            const float shader_det = t.a * t.d - t.b * t.c;
                            const float shader_scaled_det = shader_det * frame.device_scale;
                            bool precise = std::isnormal(shader_det) && std::isnormal(shader_scaled_det) &&
                                           std::isnormal(1 / frame.device_scale);
                            for (float value : {command.corner_radius, t.a, t.b, t.c, t.d})
                                precise &= value == 0 || std::abs(value) >= std::numeric_limits<float>::min();
                            for (float value : {rect.size.width, rect.size.height})
                                precise &= value == 0 || value >= std::numeric_limits<float>::min();
                            if constexpr (std::is_same_v<T, DrawRect>) {
                                if (smooth && rect.size.width > 0 && rect.size.height > 0)
                                    precise &= representable(1 + fx / rect.size.width) &&
                                               representable(1 + fy / rect.size.height);
                            }
                            if constexpr (std::is_same_v<T, DrawStroke>) {
                                const double period = double(command.dash_length) + command.gap_length;
                                const double perimeter = 2 * double(rect.size.width) + 2 * double(rect.size.height);
                                precise &= representable(perimeter + period) &&
                                           (command.gap_length == 0 || perimeter / period <= 1048576);
                                for (float value : {command.width, command.dash_length, command.gap_length})
                                    precise &= value == 0 || value >= std::numeric_limits<float>::min();
                            }
                            if (!expanded || !representable(fx) || !representable(fy) || !precise) {
                                errors.push_back(
                                    error("geometry_overflow", path,
                                          "Smooth bounds, coverage or dash period exceed shader precision."));
                                return;
                            }
                            if (smooth || shape_outset > 0) {
                                rect = *expanded;
                                stroke_fringe = {float(fx), float(fy)};
                            }
                        }
                    }
                    if constexpr (std::is_same_v<T, DrawShadow>) {
                        // The shader divides by the Gaussian's deviation; keep it and its reciprocal normal binary32.
                        const double sigma = double(command.blur) * .5;
                        if (sigma > 0 && (sigma < std::numeric_limits<float>::min() || !representable(1 / sigma) ||
                                          1 / sigma < std::numeric_limits<float>::min())) {
                            errors.push_back(
                                error("geometry_overflow", path + "/blur", "Shadow blur exceeds shader precision."));
                            return;
                        }
                        const double softness = command.softness;
                        const double reach = softness + std::abs(double(command.spread)) + 3 * sigma;
                        const double radius =
                            std::min(double(command.corner_radius),
                                     std::min(command.rect.size.width, command.rect.size.height) * .5);
                        const double inverse = softness > 0 ? 1 / softness : 0;
                        if ((softness > 0 &&
                             (!representable(inverse) || inverse < std::numeric_limits<float>::min())) ||
                            !representable(std::hypot(radius + reach + std::abs(double(command.offset.x)),
                                                      radius + reach + std::abs(double(command.offset.y)))) ||
                            (command.inset &&
                             (!representable(double(command.rect.size.width) + std::abs(double(command.offset.x))) ||
                              !representable(double(command.rect.size.height) + std::abs(double(command.offset.y)))))) {
                            errors.push_back(error("geometry_overflow", path + "/softness",
                                                   "Shadow distance or softness exceeds shader precision."));
                            return;
                        }
                    }
                    std::array<double, 4> transformed;
                    if (!bounds(rect, state.transform, frame.device_scale, transformed)) {
                        errors.push_back(error("geometry_overflow", path,
                                               "Transformed primitive exceeds representable coordinates."));
                        return;
                    }
                    Packet packet;
                    [[maybe_unused]] Impl::Fill* fill = nullptr;
                    if constexpr (std::is_same_v<T, DrawRect>) {
                        if (command.procedural) {
                            // A shaped fill paints the request; otherwise a registered custom shape paints the
                            // declared fallback, and a built-in shape the registered fill.
                            if (shaped) {
                                fill = shaped;
                            } else if (const auto found = p.fills.find(command.procedural->shader);
                                       !shape && found != p.fills.end()) {
                                fill = &found->second;
                                if (!bind_parameters(*command.procedural, fill->declaration,
                                                     path + "/procedural/parameters", fill_values))
                                    return;
                                referenced_fills.push_back(fill);
                            }
                            if (!fill) {
                                ++procedural_fallbacks;
                            } else {
                                // Textures borrow bound images like DrawImage, in parameter order.
                                const auto& values = fill_values.ordered;
                                std::size_t texture = 0;
                                for (std::size_t v = 0; v < values.size(); ++v) {
                                    const auto* handle = std::get_if<ImageHandle>(&values[v]);
                                    if (!handle) continue;
                                    if (!p.images.contains(handle->value)) {
                                        const auto& declaration = shaped ? fill->fill_declaration : fill->declaration;
                                        const auto key = command.procedural->named_parameters
                                                             ? declaration.parameters[v].name
                                                             : std::to_string(v);
                                        errors.push_back(error("invalid_handle", path + "/procedural/parameters/" + key,
                                                               "Bind this texture to the renderer before submission."));
                                        return;
                                    }
                                    packet.textures[texture++] = handle->value;
                                    referenced_images.push_back(handle->value);
                                }
                                ++procedural_fills;
                                packet.program = fill;
                            }
                        }
                        if (shape) packet.program = shape;
                    }
                    if constexpr (std::is_same_v<T, DrawImage>) {
                        if (!p.images.contains(command.image.value)) {
                            errors.push_back(error("invalid_handle", path + "/image",
                                                   "Bind this image to the renderer before submission."));
                            return;
                        }
                        if (command.source.origin.x < 0 || command.source.origin.y < 0 ||
                            double(command.source.origin.x) + command.source.size.width > 1 ||
                            double(command.source.origin.y) + command.source.size.height > 1) {
                            errors.push_back(
                                error("out_of_range", path + "/source",
                                      "Source rectangle must lie inside normalized [0,1] image coordinates."));
                            return;
                        }
                        packet.image = command.image.value;
                        packet.premultiplied = p.images.at(packet.image).alpha == ImageAlpha::premultiplied;
                        referenced_images.push_back(packet.image);
                    }
                    if constexpr (std::is_same_v<T, DrawBorder>) {
                        if (!representable(double(command.widths.left) + command.widths.right) ||
                            !representable(double(command.widths.top) + command.widths.bottom)) {
                            errors.push_back(error("geometry_overflow", path + "/widths",
                                                   "Combined border widths exceed representable coordinates."));
                            return;
                        }
                    }
                    if (command.rect.size.width == 0 || command.rect.size.height == 0 || state.right <= state.left ||
                        state.bottom <= state.top)
                        return;
                    const auto clip = scissor(state, extent);
                    if (!clip) return;
                    packet.scissor = *clip;
                    auto& data = packet.primitive;
                    const auto& t = state.transform;
                    data.transform0 = {t.a, t.c, t.tx, frame.device_scale};
                    data.transform1 = {t.b, t.d, t.ty, 0};
                    data.rect = {command.rect.origin.x, command.rect.origin.y, command.rect.size.width,
                                 command.rect.size.height};
                    Color color;
                    if constexpr (std::is_same_v<T, DrawImage>) {
                        color = command.tint;
                        data.source = {command.source.origin.x, command.source.origin.y, command.source.size.width,
                                       command.source.size.height};
                        data.params = {0, packet.premultiplied ? 4.0f : 2.0f, float(extent.width),
                                       float(extent.height)};
                    } else {
                        color = command.color;
                        data.params = {command.corner_radius, std::is_same_v<T, DrawBorder> ? 1.0f : 0.0f,
                                       float(extent.width), float(extent.height)};
                        if constexpr (std::is_same_v<T, DrawBorder>)
                            data.widths = {command.widths.top, command.widths.right, command.widths.bottom,
                                           command.widths.left};
                        if constexpr (std::is_same_v<T, DrawShadow>) {
                            data.params[1] = command.inset ? 10.f : 9.f;
                            data.source = {command.softness, command.softness > 0 ? 1 / command.softness : 0,
                                           command.offset.x, command.offset.y};
                            data.widths = {command.blur * .5f, command.spread, 0, 0};
                        }
                        if constexpr (std::is_same_v<T, DrawStroke>) {
                            data.params[1] = 11;
                            const double period = double(command.dash_length) + command.gap_length;
                            double phase = period > 0 ? std::fmod(double(command.dash_offset), period) : 0;
                            if (phase < 0) phase += period;
                            data.widths = {command.width, command.dash_length, command.gap_length, float(phase)};
                            data.source = {stroke_fringe[0], stroke_fringe[1], 0, 0};
                        }
                    }
                    data.color = {linear(color.r), linear(color.g), linear(color.b), color.a};
                    // A gradient's geometry over the command's box; nothing after reporting an error.
                    [[maybe_unused]] const auto gradient_source = [&](const auto& g, const std::string& at) {
                        return gradient_geometry(g, command.rect.size, smooth ? stroke_fringe : std::array<float, 2>{},
                                                 at);
                    };
                    // Flags for the fragment shader: 1 ellipse, 2 smooth, then the border's fill-data record plus one.
                    std::size_t flags = 0;
                    if constexpr (!std::is_same_v<T, DrawImage> && !std::is_same_v<T, DrawStroke>)
                        flags = smooth ? 2 : 0;
                    if constexpr (std::is_same_v<T, DrawRect>) flags += command.shape == FillShape::ellipse ? 1 : 0;
                    if constexpr (std::is_same_v<T, DrawRect> || std::is_same_v<T, DrawShadow>) {
                        bool over = smooth && command.border.has_value();
                        if constexpr (std::is_same_v<T, DrawRect>) over = over && !shape;
                        if (over) {
                            const auto record = gradient_stops.size();
                            const std::size_t needed = command.border->gradient ? 2 : 1;
                            if (needed > fill_capacity || record > fill_capacity - needed ||
                                4 * (record + 1) + 3 > (std::size_t(1) << 24)) {
                                errors.push_back(error("fill_data_limit", path + "/border",
                                                       "Frame fill data exceeds the device storage-buffer or "
                                                       "exact-index limit."));
                                return;
                            }
                            const auto& widths = command.border->widths;
                            gradient_stops.push_back({{widths.top, widths.right, widths.bottom, widths.left},
                                                      {command.border->alpha, 0, 0, 0}});
                            if (const auto& gradient = command.border->gradient) {
                                // Its geometry takes the next record, then its stops.
                                const auto at = path + "/border/gradient";
                                const bool encoded = std::visit(
                                    [&](const auto& g) {
                                        const auto source = gradient_source(g, at);
                                        if (!source) return false;
                                        gradient_stops.push_back({*source, {}});
                                        const auto stops = gradient_records(g, at);
                                        if (!stops) return false;
                                        gradient_stops[record].position = {command.border->alpha,
                                                                           float(gradient->index() + 1), (*stops)[0],
                                                                           (*stops)[1]};
                                        return true;
                                    },
                                    *gradient);
                                if (!encoded) return;
                            }
                            flags += 4 * (record + 1);
                        }
                    }
                    data.transform1[3] = float(flags);
                    if constexpr (std::is_same_v<T, DrawRect>) {
                        // Shape header, typed parameters, then two straight-alpha effect colors if visible.
                        const auto shape_slots = [&] {
                            const auto& request = *command.custom_shape;
                            auto slots = slots_of(shape_values.ordered);
                            slots.insert(slots.begin(), {request.time, float(shape_values.ordered.size()),
                                                         stroke_half_width, glow_radius});
                            if (shape_outset > 0) {
                                const auto linear_color = [](Color c) {
                                    return std::array<float, 4>{linear(c.r), linear(c.g), linear(c.b), c.a};
                                };
                                slots.push_back(linear_color(stroke_half_width > 0 ? request.stroke->color : Color{}));
                                slots.push_back(linear_color(glow_radius > 0 ? request.glow->color : Color{}));
                            }
                            return slots;
                        };
                        // The fill's parameters; widths holds their base and count, the time and the opacity.
                        const auto append_fill = [&] {
                            const auto& values = fill_values.ordered;
                            data.widths = {float(2 * gradient_stops.size()), float(values.size()),
                                           command.procedural->time, command.procedural->opacity};
                            auto slots = slots_of(values);
                            for (std::size_t v = 0, texture = 0; v < values.size(); ++v)
                                if (const auto* handle = std::get_if<ImageHandle>(&values[v]))
                                    slots[v] = {float(texture++),
                                                p.images.at(handle->value).alpha == ImageAlpha::premultiplied ? 1.f
                                                                                                              : 0.f,
                                                0, 0};
                            return append_slots(std::move(slots), path + "/procedural/parameters");
                        };
                        if (shaped) {
                            // params.x holds the shape's slot; the fill's parameters follow its parameters.
                            data.params[0] = float(2 * gradient_stops.size());
                            data.params[1] = 14;
                            data.source[0] = shape_outset;
                            if (!append_slots(shape_slots(), path + "/custom_shape/parameters") || !append_fill())
                                return;
                        } else if (fill) {
                            data.params[1] = 12;
                            if (!append_fill()) return;
                        } else if (shape) {
                            // params.x selects the paint: 0 solid, 1 linear, 2 radial or 3 conic stops at widths.xy.
                            data.params[0] = 0;
                            data.params[1] = 13;
                            if (command.gradient && !std::visit(
                                                        [&](const auto& g) {
                                                            data.params[0] = float(command.gradient->index() + 1);
                                                            const auto source = gradient_source(g, path + "/gradient");
                                                            const auto stops =
                                                                source ? gradient_records(g, path + "/gradient")
                                                                       : std::nullopt;
                                                            if (!stops) return false;
                                                            data.source = *source;
                                                            data.widths = {(*stops)[0], (*stops)[1], 0, 0};
                                                            return true;
                                                        },
                                                        *command.gradient))
                                return;
                            // widths.z addresses the shape header, widths.w extends the vertex quad.
                            data.widths[2] = float(2 * gradient_stops.size());
                            data.widths[3] = shape_outset;
                            if (!append_slots(shape_slots(), path + "/custom_shape/parameters")) return;
                        } else if (command.gradient) {
                            // Shorthand modes 5 linear, 7 radial and 16 conic; one more selects stop records.
                            const bool encoded = std::visit(
                                [&](const auto& g) {
                                    constexpr float shorthand_modes[]{5, 7, 16};
                                    const float mode = shorthand_modes[command.gradient->index()];
                                    const auto source = gradient_source(g, path + "/gradient");
                                    if (!source) return false;
                                    data.source = *source;
                                    data.color = premultiply(g.start_color);
                                    data.widths = premultiply(g.end_color);
                                    data.params[1] = mode;
                                    if (g.stops.empty()) return true;
                                    data.params[1] = mode + 1;
                                    const auto stops = gradient_records(g, path + "/gradient");
                                    if (!stops) return false;
                                    data.widths = {(*stops)[0], (*stops)[1], 0, 0};
                                    return true;
                                },
                                *command.gradient);
                            if (!encoded) return;
                        }
                    }
                    if constexpr (std::is_same_v<T, DrawStroke>) {
                        // Beside the fringe is the gradient's kind; its geometry takes a record, then its stops.
                        if (command.gradient) {
                            const auto at = path + "/gradient";
                            const auto record = gradient_stops.size();
                            const bool encoded = std::visit(
                                [&](const auto& g) {
                                    const auto source = gradient_source(g, at);
                                    if (!source) return false;
                                    if (record >= fill_capacity) {
                                        errors.push_back(error("fill_data_limit", at,
                                                               "Frame fill data exceeds the device storage-buffer or "
                                                               "exact-index limit."));
                                        return false;
                                    }
                                    gradient_stops.push_back({*source, {}});
                                    const auto stops = gradient_records(g, at);
                                    if (!stops) return false;
                                    data.source[2] = float(command.gradient->index() + 1);
                                    data.color = {float(record), (*stops)[1], 0, 0};
                                    return true;
                                },
                                *command.gradient);
                            if (!encoded) return;
                        }
                    }
                    if constexpr (std::is_same_v<T, DrawBorder>) {
                        // Modes 18 linear, 19 radial and 20 conic read stop records; widths hold the border's.
                        if (command.gradient) {
                            const auto at = path + "/gradient";
                            const bool encoded = std::visit(
                                [&](const auto& g) {
                                    const auto source = gradient_source(g, at);
                                    const auto stops = source ? gradient_records(g, at) : std::nullopt;
                                    if (!stops) return false;
                                    data.source = *source;
                                    data.color = {(*stops)[0], (*stops)[1], 0, 0};
                                    data.params[1] = 18 + float(command.gradient->index());
                                    return true;
                                },
                                *command.gradient);
                            if (!encoded) return;
                        }
                    }
                    packet.box = pixel_box(transformed, packet.scissor);
                    open.back().packets.push_back(packet);
                }
            },
            list.commands[i]);
    }
    if (!errors.empty()) return errors;
    // A backdrop reads the parent's content only where the parent's pass draws: everywhere in the host's pass, or
    // a layer's area. The shader treats the copied and foreground rectangles' outsides as transparent.
    for (auto& backdrop : backdrops) {
        const auto parent = backdrop.parent >= 0 ? passes[std::size_t(backdrop.parent)].painted
                                                 : Box{0, 0, std::int32_t(extent.width), std::int32_t(extent.height)};
        backdrop.copy = overlap(backdrop.source, parent);
        if (empty(backdrop.copy)) backdrop.copy = {};
        Box foreground{};
        if (backdrop.foreground >= 0) foreground = box_of(passes[std::size_t(backdrop.foreground)].area);
        gradient_stops[backdrop.record + 2] = {floats(backdrop.copy), floats(foreground)};
    }
    // Layers upload first in completion order, so a nested layer's pass precedes the pass that composes it.
    std::vector<Packet> packets;
    for (auto& pass : passes) {
        pass.first = packets.size();
        packets.insert(packets.end(), pass.packets.begin(), pass.packets.end());
        pass.end = packets.size();
    }
    const auto main_first = packets.size();
    packets.insert(packets.end(), open[0].packets.begin(), open[0].packets.end());
    if (packets.size() > std::numeric_limits<std::uint32_t>::max())
        return {error("primitive_limit", "/commands", "Use at most UINT32_MAX emitted primitives per submission.")};
    // Surfaces of unretired frames stay untouched; retired ones are reused when large enough or replaced.
    // Layers blur and run their effects one after the other, so one more surface serves all of them.
    const auto shares = [](const Pass& pass) { return pass.blur > 0 || pass.effect; };
    const bool sharing = std::ranges::any_of(passes, shares);
    const auto needed = passes.size() + 2 * backdrops.size() + (sharing ? 1 : 0);
    if (needed > max_vulkan_layers)
        return {error("layer_limit", "/commands",
                      "Layers and backdrop blurs need at most 16 surfaces; each backdrop blur uses two besides its "
                      "layer, and layers that blur themselves or have an effect share one.")};
    std::size_t available = max_vulkan_layers - p.surfaces.size();
    for (const auto& surface : p.surfaces) available += surface.last_use <= p.completed;
    if (needed > available)
        return {error("layer_limit", "/commands",
                      "Every layer surface belongs to an unretired frame; retire completed frames first.")};
    // Surfaces share the target's pixel grid from its origin, because shaders reconstruct sample positions from
    // framebuffer coordinates; only the pixels a pass covers are cleared, drawn and composed.
    std::vector<VkExtent2D> sizes;
    sizes.reserve(needed);
    const auto request = [&](const Box& covered) {
        sizes.push_back({std::uint32_t(covered[2]), std::uint32_t(covered[3])});
    };
    Box shared{};
    for (const auto& pass : passes) {
        const auto& area = pass.area;
        const auto& held = pass.held; // Reaches past both only where a clip cuts what a blurred layer's effect reads.
        const Box ends{0, 0, std::max({pass.painted[2], held[2], area.offset.x + std::int32_t(area.extent.width)}),
                       std::max({pass.painted[3], held[3], area.offset.y + std::int32_t(area.extent.height)})};
        request(ends);
        if (shares(pass)) shared = {0, 0, std::max(shared[2], ends[2]), std::max(shared[3], ends[3])};
    }
    for (const auto& backdrop : backdrops) {
        request(backdrop.source);
        request(backdrop.filtered);
    }
    if (sharing) request(shared);
    std::uint64_t used_surface_bytes = 0;
    const auto assigned = p.assign_surfaces(sizes, used_surface_bytes);
    if (!assigned)
        return {error("layer_limit", "/commands",
                      used_surface_bytes > p.max_surface_bytes
                          ? "Layers and backdrop blurs need " + std::to_string(used_surface_bytes) +
                                " bytes of surfaces, more than VulkanContext::max_surface_bytes (" +
                                std::to_string(p.max_surface_bytes) + ")."
                          : "Layers and backdrop blurs need " + std::to_string(used_surface_bytes) +
                                " bytes of surfaces beside those of unretired frames, together more than "
                                "VulkanContext::max_surface_bytes (" +
                                std::to_string(p.max_surface_bytes) + "); retire completed frames first.")};
    std::size_t next_surface = 0;
    for (auto& pass : passes) pass.surface = (*assigned)[next_surface++];
    for (auto& backdrop : backdrops) {
        backdrop.source_surface = (*assigned)[next_surface++];
        backdrop.filtered_surface = (*assigned)[next_surface++];
    }
    const auto shared_surface = sharing ? (*assigned)[next_surface] : 0;
    // A layer is painted into the surface that leaves its last pass drawing into its own: a blur takes two passes and
    // an effect one.
    for (auto& pass : passes) pass.painting = pass.effect ? shared_surface : pass.surface;
    for (auto& packet : packets)
        if (packet.layer >= 0) {
            const auto& pass = passes[std::size_t(packet.layer)];
            const auto& surface = p.surfaces[pass.surface];
            packet.primitive.source = {float(double(pass.area.offset.x) / surface.extent.width),
                                       float(double(pass.area.offset.y) / surface.extent.height),
                                       float(double(pass.area.extent.width) / surface.extent.width),
                                       float(double(pass.area.extent.height) / surface.extent.height)};
        }
    const bool batch = p.batch_solid != VK_NULL_HANDLE;
    Impl::Upload* upload = nullptr;
    if (!packets.empty() && (batch || !gradient_stops.empty())) {
        auto owned = p.upload(packets, gradient_stops, batch);
        upload = owned.get();
        p.uploads.emplace(frame.frame, std::move(owned));
    }
    VulkanSubmissionStats stats{packets.size(),
                                0,
                                upload ? upload->bytes : 0,
                                procedural_fills,
                                procedural_fallbacks,
                                custom_shapes,
                                custom_shape_fallbacks,
                                shaped_fills,
                                passes.size(),
                                backdrops.size(),
                                path_tiles};
    // All diagnostics and allocations precede command recording and resource-use changes.
    const VkViewport viewport{0, 0, float(extent.width), float(extent.height), 0, 1};
    const auto transition = [](VkImage image, VkImageLayout from, VkImageLayout to, VkAccessFlags source,
                               VkAccessFlags destination) {
        VkImageMemoryBarrier barrier{};
        barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        barrier.srcAccessMask = source;
        barrier.dstAccessMask = destination;
        barrier.oldLayout = from;
        barrier.newLayout = to;
        barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.image = image;
        barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        return barrier;
    };
    // Draws one quad of the bound pipeline over the device pixels `at`, reading the fill data from slot `base`.
    const auto pixel_draw = [&](VkCommandBuffer commands, const Box& at, std::size_t base, float mode,
                                std::array<float, 4> widths) {
        Primitive data{};
        data.transform0 = {1, 0, 0, frame.device_scale};
        data.transform1 = {0, 1, 0, 0};
        const double scale = frame.device_scale;
        data.rect = {float(at[0] / scale), float(at[1] / scale), float((at[2] - at[0]) / scale),
                     float((at[3] - at[1]) / scale)};
        data.params = {float(base), mode, float(extent.width), float(extent.height)};
        data.widths = widths;
        const auto scissor = rect_of(at);
        vkCmdSetViewport(commands, 0, 1, &viewport);
        vkCmdSetScissor(commands, 0, 1, &scissor);
        vkCmdPushConstants(commands, p.layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                           sizeof(Primitive), &data);
        vkCmdDraw(commands, 6, 1, 0, 0);
        ++stats.draw_calls;
    };
    // Interrupts the pass of `owner` (a closed layer, or the host's pass) to filter its pixels into the backdrop's
    // surfaces, then resumes that pass and composes the backdrop and foreground inside the output rectangle.
    const auto filter = [&](VkCommandBuffer commands, const Backdrop& backdrop, std::optional<std::size_t> owner,
                            VkRect2D area) {
        vkCmdEndRenderPass(commands);
        auto& source = p.surfaces[backdrop.source_surface];
        auto& filtered = p.surfaces[backdrop.filtered_surface];
        const auto* parent = owner ? &p.surfaces[passes[*owner].painting] : nullptr;
        const auto parent_image = parent ? parent->image : p.target.backdrop.image;
        // Layer passes leave surfaces shader-readable; the host's passes leave the target in its final layout.
        const auto parent_layout = parent ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : p.target.backdrop.final_layout;
        VkImageMemoryBarrier barriers[2]{transition(parent_image, parent_layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                                    VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT),
                                         transition(source.image, VK_IMAGE_LAYOUT_UNDEFINED,
                                                    VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0,
                                                    VK_ACCESS_TRANSFER_WRITE_BIT)};
        vkCmdPipelineBarrier(commands,
                             VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
                                 VK_PIPELINE_STAGE_TRANSFER_BIT,
                             VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 2, barriers);
        if (!empty(backdrop.copy)) {
            // Equal source and destination rectangles: a nearest blit only converts the target's encoding.
            const auto& c = backdrop.copy;
            VkImageBlit blit{};
            blit.srcSubresource = blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            blit.srcOffsets[0] = blit.dstOffsets[0] = {c[0], c[1], 0};
            blit.srcOffsets[1] = blit.dstOffsets[1] = {c[2], c[3], 1};
            vkCmdBlitImage(commands, parent_image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, source.image,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_NEAREST);
        }
        barriers[0] = transition(parent_image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                 VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_ACCESS_TRANSFER_READ_BIT,
                                 VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);
        barriers[1] =
            transition(source.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                       VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT);
        vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_TRANSFER_BIT,
                             VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0,
                             0, nullptr, 0, nullptr, 2, barriers);
        const auto draw = [&](const Box& at, float mode) {
            pixel_draw(commands, at, 2 * backdrop.record, mode, {float(backdrop.color_matrix), 0, 0, 0});
        };
        const VkClearValue clear{};
        VkRenderPassBeginInfo begin{};
        begin.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
        begin.renderPass = p.layer_pass;
        begin.framebuffer = filtered.framebuffer;
        begin.renderArea = rect_of(backdrop.filtered);
        begin.clearValueCount = 1;
        begin.pClearValues = &clear;
        vkCmdBeginRenderPass(commands, &begin, VK_SUBPASS_CONTENTS_INLINE);
        ++stats.render_passes;
        vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, p.backdrop_layer);
        // backdropMain statically reads sets 0, 2 and 3; the horizontal pass samples only the copy.
        const VkDescriptorSet copies[]{source.set, source.set, source.set};
        vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, p.layout, 0, 1, &copies[0], 0, nullptr);
        vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, p.layout, 2, 2, &copies[1], 0, nullptr);
        draw(backdrop.filtered, 0);
        vkCmdEndRenderPass(commands);
        begin.renderPass = parent ? p.layer_resume : p.target.backdrop.resume;
        begin.framebuffer = parent ? parent->framebuffer : p.target.backdrop.framebuffer;
        begin.renderArea = area;
        begin.clearValueCount = 0;
        begin.pClearValues = nullptr;
        vkCmdBeginRenderPass(commands, &begin, VK_SUBPASS_CONTENTS_INLINE);
        ++stats.render_passes;
        vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, parent ? p.backdrop_layer : p.backdrop_main);
        const auto foreground =
            backdrop.foreground >= 0 ? p.surfaces[passes[std::size_t(backdrop.foreground)].surface].set : source.set;
        const VkDescriptorSet sets[]{filtered.set, source.set};
        vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, p.layout, 0, 1, &foreground, 0, nullptr);
        vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, p.layout, 2, 2, sets, 0, nullptr);
        draw(backdrop.composed, 1);
        source.last_use = filtered.last_use = frame.frame;
    };
    // Records packets [first, end) into a pass on the target's pixel grid, with scissors clamped to `area`. `owner`
    // is the closed layer whose pass this is, or none for the host's pass.
    const auto record = [&](VkCommandBuffer commands, std::size_t begin, std::size_t finish, VkRect2D area,
                            std::optional<std::size_t> owner) {
        const bool layer_pass = owner.has_value();
        vkCmdSetViewport(commands, 0, 1, &viewport);
        if (begin == finish) return;
        if (upload && batch) {
            const VkDeviceSize offset = 0;
            vkCmdBindVertexBuffers(commands, 0, 1, &upload->buffer, &offset);
        }
        const auto gradients = upload && upload->gradients ? upload->gradients : p.empty_gradients->gradients;
        vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, p.layout, 1, 1, &gradients, 0, nullptr);
        VkPipeline bound = VK_NULL_HANDLE;
        for (std::size_t first = begin; first < finish;) {
            const auto& packet = packets[first];
            if (packet.backdrop >= 0) {
                filter(commands, backdrops[std::size_t(packet.backdrop)], owner, area);
                bound = VK_NULL_HANDLE;
                ++first;
                continue;
            }
            std::size_t end = first + 1;
            if (batch)
                while (end < finish && compatible(packet, packets[end])) ++end;
            const std::int64_t x0 = std::max(packet.scissor.offset.x, area.offset.x);
            const std::int64_t y0 = std::max(packet.scissor.offset.y, area.offset.y);
            const std::int64_t x1 = std::min(std::int64_t(packet.scissor.offset.x) + packet.scissor.extent.width,
                                             std::int64_t(area.offset.x) + area.extent.width);
            const std::int64_t y1 = std::min(std::int64_t(packet.scissor.offset.y) + packet.scissor.extent.height,
                                             std::int64_t(area.offset.y) + area.extent.height);
            if (x1 <= x0 || y1 <= y0) {
                first = end;
                continue;
            }
            const auto* fill = static_cast<const Impl::Fill*>(packet.program);
            const auto pick = [&](VkPipeline main_single, VkPipeline main_batch, VkPipeline layer_single,
                                  VkPipeline layer_batch) {
                return layer_pass ? (batch ? layer_batch : layer_single) : (batch ? main_batch : main_single);
            };
            const auto pipeline =
                fill ? pick(fill->pipeline, fill->batch, fill->layer_pipeline, fill->layer_batch)
                : packet.layer < 0 && !packet.image ? pick(p.solid, p.batch_solid, p.layer_solid, p.layer_batch_solid)
                : packet.premultiplied
                    ? pick(p.premultiplied, p.batch_premultiplied, p.layer_premultiplied, p.layer_batch_premultiplied)
                    : pick(p.textured, p.batch_textured, p.layer_textured, p.layer_batch_textured);
            if (pipeline != bound) {
                vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
                bound = pipeline;
            }
            if (packet.layer >= 0) {
                const auto set = p.surfaces[passes[std::size_t(packet.layer)].surface].set;
                vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, p.layout, 0, 1, &set, 0, nullptr);
            } else if (packet.image) {
                auto& image = p.images.at(packet.image);
                vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, p.layout, 0, 1, &image.set, 0,
                                        nullptr);
            } else if (packet.textures[0]) {
                // sample() reaches every texture binding, so absent textures repeat the first.
                VkDescriptorSet sets[max_shader_textures];
                for (std::size_t t = 0; t < max_shader_textures; ++t)
                    sets[t] = p.images.at(packet.textures[t] ? packet.textures[t] : packet.textures[0]).set;
                vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, p.layout, 0, 1, &sets[0], 0,
                                        nullptr);
                vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, p.layout, 2, 2, &sets[1], 0,
                                        nullptr);
            }
            const VkRect2D scissor{{std::int32_t(x0), std::int32_t(y0)},
                                   {std::uint32_t(x1 - x0), std::uint32_t(y1 - y0)}};
            vkCmdSetScissor(commands, 0, 1, &scissor);
            if (!batch)
                vkCmdPushConstants(commands, p.layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                                   sizeof(Primitive), &packet.primitive);
            vkCmdDraw(commands, 6, std::uint32_t(end - first), 0, batch ? std::uint32_t(first) : 0);
            ++stats.draw_calls;
            first = end;
        }
    };
    // Every timestamp waits for all earlier work of the queue, so the two intervals neither overlap nor include the
    // host's work between them, and their sum is one duration.
    const bool profiled = p.profiler && p.profiler->recording();
    auto untimed = SampleStatus::not_applicable;
    const auto timing = profiled ? p.free_timing(untimed) : std::nullopt;
    const auto timestamp = [&](VkCommandBuffer commands, std::uint32_t query) {
        if (timing)
            vkCmdWriteTimestamp(commands, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, p.queries,
                                *timing * Impl::slot_queries + query);
    };
    // One pass of a closed layer's own from one surface into another, drawing the pixels `at` with `pipeline`.
    const auto redraw = [&](VkCommandBuffer commands, const Impl::Surface& from, const Impl::Surface& to, const Box& at,
                            VkPipeline pipeline, std::size_t base, float mode, std::array<float, 4> widths) {
        const VkClearValue clear{};
        VkRenderPassBeginInfo begin{};
        begin.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
        begin.renderPass = p.layer_pass;
        begin.framebuffer = to.framebuffer;
        begin.renderArea = rect_of(at);
        begin.clearValueCount = 1;
        begin.pClearValues = &clear;
        vkCmdBeginRenderPass(commands, &begin, VK_SUBPASS_CONTENTS_INLINE);
        ++stats.render_passes;
        vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
        const VkDescriptorSet sets[]{from.set, upload->gradients, from.set, from.set};
        vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, p.layout, 0, 4, sets, 0, nullptr);
        pixel_draw(commands, at, base, mode, widths);
        vkCmdEndRenderPass(commands);
    };
    // Finishes a closed layer that shares a surface: blurs its rows into the other surface and that one's columns back,
    // then runs its effect from the shared surface into its own.
    const auto finish_layer = [&](VkCommandBuffer commands, const Pass& pass) {
        auto &own = p.surfaces[pass.surface], &other = p.surfaces[shared_surface];
        other.last_use = frame.frame;
        if (pass.blur > 0) {
            const auto &from = pass.effect ? other : own, &between = pass.effect ? own : other;
            const auto &held = pass.held, &painted = pass.painted;
            const auto base = 2 * pass.blur_record;
            redraw(commands, from, between, {held[0], painted[1], held[2], painted[3]}, p.backdrop_layer, base, 2, {});
            redraw(commands, between, from, held, p.backdrop_layer, base, 3, {});
            ++stats.layer_blurs;
        }
        if (pass.effect) {
            const auto& effect = *pass.effect;
            redraw(commands, other, own, box_of(pass.area), effect.program->layer_pipeline, 2 * effect.record, 0,
                   effect.widths);
            ++stats.layer_effects;
        }
    };
    if (timing) vkCmdResetQueryPool(p.target.layers, p.queries, *timing * Impl::slot_queries, Impl::slot_queries);
    if (!passes.empty()) timestamp(p.target.layers, 2);
    for (std::size_t index = 0; index < passes.size(); ++index) {
        const auto& pass = passes[index];
        auto& surface = p.surfaces[pass.surface];
        const VkClearValue clear{}; // Transparent black: an isolated layer starts empty.
        VkRenderPassBeginInfo begin{};
        begin.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
        begin.renderPass = p.layer_pass;
        begin.framebuffer = p.surfaces[pass.painting].framebuffer;
        begin.renderArea = rect_of(pass.painted);
        begin.clearValueCount = 1;
        begin.pClearValues = &clear;
        vkCmdBeginRenderPass(p.target.layers, &begin, VK_SUBPASS_CONTENTS_INLINE);
        ++stats.render_passes;
        record(p.target.layers, pass.first, pass.end, rect_of(pass.painted), index);
        vkCmdEndRenderPass(p.target.layers);
        if (shares(pass)) finish_layer(p.target.layers, pass);
        surface.last_use = frame.frame;
    }
    if (!passes.empty()) timestamp(p.target.layers, 3);
    timestamp(p.target.commands, 0);
    record(p.target.commands, main_first, packets.size(), {{0, 0}, extent}, std::nullopt);
    timestamp(p.target.commands, 1);
    for (auto image : referenced_images) p.images.at(image).last_use = frame.frame;
    for (auto* fill : referenced_fills) fill->last_use = frame.frame;
    stats.surfaces = p.surfaces.size();
    for (const auto& surface : p.surfaces) stats.surface_bytes += surface.bytes;
    stats.used_surface_bytes = used_surface_bytes;
    stats.layer_effect_fallbacks = layer_effect_fallbacks;
    p.last_frame = frame.frame;
    p.stats = stats;
    if (auto* profiler = p.profiler) {
        profiler->submitted(frame.frame);
        if (timing)
            p.timings[*timing] = {frame.frame, profiler->gpu_pending(), !passes.empty()};
        else
            profiler->gpu_missing(untimed);
        profiler->count(WorkCounter::draw_calls, stats.draw_calls);
        profiler->count(WorkCounter::primitives, stats.primitives);
        profiler->count(WorkCounter::upload_bytes, stats.upload_bytes);
        profiler->count(WorkCounter::layers, stats.layers);
        profiler->count(WorkCounter::render_passes, stats.render_passes);
        profiler->set(WorkCounter::pending_uploads, p.uploads.size());
        profiler->set(WorkCounter::retiring_shaders, p.retiring.size());
        profiler->set(WorkCounter::surfaces, stats.surfaces);
        profiler->set(WorkCounter::surface_bytes, stats.surface_bytes);
    }
    return {};
}
} // namespace kumihimo
