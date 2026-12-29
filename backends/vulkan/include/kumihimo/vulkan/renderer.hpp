#pragma once

#include <kumihimo/inspection/profiling.hpp>
#include <kumihimo/render/renderer.hpp>
#include <kumihimo/style/shader_parameters.hpp>
#include <kumihimo/style/shader_set.hpp>
#include <vulkan/vulkan.h>
#include <memory>
#include <optional>
#include <span>
#include <string_view>

namespace kumihimo {

// The default VulkanContext::max_surface_bytes: 1 GiB, about sixteen 3840x2160 surfaces.
inline constexpr std::uint64_t default_vulkan_surface_bytes = std::uint64_t(1) << 30;

// All Vulkan types are confined to this optional module. Host objects are borrowed.
struct VulkanContext {
    VkPhysicalDevice physical_device = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    VkRenderPass render_pass = VK_NULL_HANDLE; // Subpass 0, one color attachment, 1 sample.
    VkFormat format = VK_FORMAT_R8G8B8A8_SRGB;
    std::span<const std::uint32_t> vertex_spirv;
    std::span<const std::uint32_t> fragment_spirv;
    std::span<const std::uint32_t> image_spirv;
    std::uint32_t max_images = 64;
    // Opt in only for PlaceholderTextShaper runs with default FontId (0).
    // Built-in bitmap marks are test/menu placeholders, not real font rendering.
    bool placeholder_text = false;
    // Optional instanced vertex shader. An empty span keeps the ordered reference path.
    std::span<const std::uint32_t> batch_vertex_spirv;
    // Optional fragment shader exposing backdropMain (primitive.backdrop.spv). An empty span leaves backdrop
    // blur unsupported.
    std::span<const std::uint32_t> backdrop_spirv;
    // The queue family the host submits VulkanTarget's buffers to, one with graphics support. Given one, submissions
    // that a profiler records also measure their GPU interval; see set_profiler.
    std::optional<std::uint32_t> timestamp_queue_family;
    // The device memory that the intermediate surfaces of layers and backdrop blurs may take together, those of
    // unretired frames and those kept for reuse included. A submission that needs more is rejected as `layer_limit`
    // before it changes anything; zero rejects every visible layer and blur.
    std::uint64_t max_surface_bytes = default_vulkan_surface_bytes;
};
struct VulkanSubmissionStats {
    std::uint64_t primitives = 0;
    std::uint64_t draw_calls = 0;
    std::uint64_t upload_bytes = 0;
    std::uint64_t procedural_fills = 0;       // Procedural DrawRects executed by a registered shader.
    std::uint64_t procedural_fallbacks = 0;   // Unregistered ones, drawn with their declared fallback.
    std::uint64_t custom_shapes = 0;          // Custom-shape DrawRects executed by a registered shader.
    std::uint64_t custom_shape_fallbacks = 0; // Unregistered ones, drawn with their built-in shape.
    // DrawRects with both requests executed in one pass by a registered shaped fill; they also count in
    // procedural_fills and custom_shapes.
    std::uint64_t shaped_fills = 0;
    std::uint64_t layers = 0;         // Layer passes recorded into VulkanTarget::layers.
    std::uint64_t backdrop_blurs = 0; // Backdrops filtered for layers with a positive blur radius.
    std::uint64_t path_tiles = 0;     // Tiles drawn for DrawPath fills and strokes; each is one primitive.
    // Render passes the submission begins: one per layer, two more per layer that blurs itself, one more per layer
    // that an effect redraws, and two per backdrop blur, whose filter interrupts the pass it belongs to. The host's own
    // pass is not counted.
    std::uint64_t render_passes = 0;
    // Intermediate surfaces held after the submission for layers and blurs, at most max_vulkan_layers, and the device
    // memory allocated for them, at most VulkanContext::max_surface_bytes. Retired surfaces stay for reuse until a
    // submission needs their place, so both cover more than this submission used.
    std::uint64_t surfaces = 0;
    std::uint64_t surface_bytes = 0;
    // The part of surface_bytes that this submission draws into: one surface per layer, two per backdrop blur
    // and one that every layer with a blur or an effect of its own shares.
    std::uint64_t used_surface_bytes = 0;
    std::uint64_t layer_blurs = 0;            // Layers blurred by their own radius.
    std::uint64_t layer_effects = 0;          // Layers redrawn by a registered layer effect.
    std::uint64_t layer_effect_fallbacks = 0; // Unregistered ones, composed as they were painted.
};
// Renderer-owned layer surfaces in existence at once; each frame's layers use surfaces no unretired frame uses.
// A surface spans the target's pixel grid from its origin to the far edges of the layer's visible content.
// Each backdrop blur also uses two surfaces for that frame: the copied backdrop and its horizontal pass.
// Layers with a blur or an effect of their own share one more.
inline constexpr std::size_t max_vulkan_layers = 16;
// Unretired submissions whose GPU interval is measured at once; a further one draws without a measurement.
inline constexpr std::size_t max_vulkan_timed_submissions = 8;
inline constexpr std::size_t max_vulkan_procedural_fills = 64;
inline constexpr std::size_t max_vulkan_custom_shapes = 64;
inline constexpr std::size_t max_vulkan_shaped_fills = 64;
inline constexpr std::size_t max_vulkan_layer_effects = 64;
// A build-time compiled fill-v1 or fill-texture-v1 artifact and its reflected parameter manifest (see
// kumihimo_add_procedural_fill and load_shader_parameters). Spans are borrowed for the call; the host
// trusts the artifact's code, which is not sandboxed, and pairs it with its own manifest. Texture
// parameters name images bound with bind_image, sampled with the sampler bound to each unless the shader names one.
struct VulkanProceduralFill {
    std::string_view shader;                       // Logical identity matched by ProceduralFill::shader.
    std::span<const std::uint32_t> fragment_spirv; // Must expose fragment entry point proceduralMain.
    ShaderParameters declaration;                  // Profile fill-v1 or fill-texture-v1; parameters in slot order.
};
// A build-time compiled sdf-v1 artifact and its reflected parameter manifest (see
// kumihimo_add_custom_shape). Spans are borrowed for the call; the host trusts the artifact's code,
// which is not sandboxed, and pairs it with its own manifest.
struct VulkanCustomShape {
    std::string_view shader;                       // Logical identity matched by CustomShape::shader.
    std::span<const std::uint32_t> fragment_spirv; // shapeEffectsMain, or legacy shapeMain for fills alone.
    ShaderParameters declaration;                  // Profile sdf-v1; parameters in slot order.
};
// A build-time compiled combination of one sdf-v1 custom shape and one fill-v1 or fill-texture-v1 procedural
// fill and the two parameter manifests written beside it (see kumihimo_add_shaped_fill). It draws DrawRects that
// request both identities. Spans are borrowed for the call; the host trusts the artifact's code, which is not
// sandboxed, and pairs it with its own manifests.
struct VulkanShapedFill {
    std::string_view shape;                        // Matched by CustomShape::shader.
    std::string_view fill;                         // Matched by ProceduralFill::shader.
    std::span<const std::uint32_t> fragment_spirv; // shapedFillEffectsMain, or legacy shapedFillMain for fills alone.
    ShaderParameters shape_declaration;            // Profile sdf-v1; parameters in slot order.
    ShaderParameters fill_declaration;             // Profile fill-v1 or fill-texture-v1.
};
// A build-time compiled effect-v1 artifact and its reflected parameter manifest (see kumihimo_add_layer_effect). Spans
// are borrowed for the call; the host trusts the artifact's code, which is not sandboxed, and pairs it with its own
// manifest.
struct VulkanLayerEffect {
    std::string_view shader;                       // Logical identity matched by LayerEffect::shader.
    std::span<const std::uint32_t> fragment_spirv; // Must expose fragment entry point layerEffectMain.
    ShaderParameters declaration;                  // Profile effect-v1; parameters in slot order.
};
// The declarations a shaped fill was registered with.
struct VulkanShapedFillParameters {
    ShaderParameters shape;
    ShaderParameters fill;
    bool operator==(const VulkanShapedFillParameters&) const = default;
};
// Read access to the target for backdrop blur outside any layer. `commands` must then be a primary command buffer
// whose render pass was begun with VK_SUBPASS_CONTENTS_INLINE on `framebuffer`. For each such blur the renderer
// ends that render pass, copies the pixels the blur reads from `image`, and begins `resume` on `framebuffer` over
// the whole extent, so the host still ends one open render pass after submit. Host pipeline, descriptor and
// dynamic state does not survive a submission.
struct VulkanTargetBackdrop {
    VkImage image = VK_NULL_HANDLE;             // The color attachment, created with TRANSFER_SRC usage.
    VkFramebuffer framebuffer = VK_NULL_HANDLE; // The framebuffer `commands` renders into.
    // Compatible with VulkanContext::render_pass: identical except that the color attachment uses
    // VK_ATTACHMENT_LOAD_OP_LOAD with initial layout VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL.
    VkRenderPass resume = VK_NULL_HANDLE;
    // The attachment's final layout in both passes. Their subpass-to-external dependency must make the color
    // writes and that transition available to VK_PIPELINE_STAGE_TRANSFER_BIT reads.
    VkImageLayout final_layout = VK_IMAGE_LAYOUT_UNDEFINED;
};
struct VulkanTarget {
    VkCommandBuffer commands = VK_NULL_HANDLE; // Recording inside the compatible render pass.
    VkExtent2D extent{};
    // Recording outside any render pass; required when the list contains layers. Each layer becomes its own
    // render pass here, into a renderer-owned surface that `commands` then samples, so the host executes this
    // buffer after every upload those layers read and before `commands`, for example first in the same submission.
    VkCommandBuffer layers = VK_NULL_HANDLE;
    // Required when a backdrop blur is outside every layer. A blur inside a layer reads only renderer surfaces.
    VulkanTargetBackdrop backdrop;
};

// A checked shader with its pipelines, made by VulkanRenderer::prepare_shader and not registered yet. Destroying it
// discards the pipelines, which no frame has used; do so before destroying the device.
class VulkanPreparedShader {
public:
    VulkanPreparedShader(); // Holds nothing.
    VulkanPreparedShader(VulkanPreparedShader&&) noexcept;
    VulkanPreparedShader& operator=(VulkanPreparedShader&&) noexcept;
    ~VulkanPreparedShader();
    explicit operator bool() const noexcept { return state_ != nullptr; }

private:
    friend class VulkanRenderer;
    struct State;
    std::unique_ptr<State> state_;
};

class VulkanRenderer final : public UiRenderer {
public:
    explicit VulkanRenderer(const VulkanContext&);
    // Host must complete/retire every submitted frame before destruction.
    ~VulkanRenderer() override;

    void set_target(VulkanTarget); // Call at an update point, including after resize.
    // Optional and host-owned. Each submit's CPU work is timed as command_record in the profiler's open frame; a
    // successful one also records its frame number, draw calls, primitives, upload bytes and layers, and sets the
    // pending uploads and retiring shaders. A rejected one records only time.
    // With VulkanContext::timestamp_queue_family and VulkanTarget::layers, a successful one also writes timestamps
    // around its commands, and its GPU interval arrives in the frame's `gpu` at the retire that covers it; nothing
    // waits for it. The host then executes `layers` before `commands` in the same queue even for a list without
    // layers, because `layers` resets the queries. The interval is what the UI's layer passes and its commands add
    // after earlier work of the queue completed. Without either, or without timestamps in that queue family, it is
    // unsupported; with max_vulkan_timed_submissions unretired it is dropped.
    // Setting a different profiler drops the results the previous one waits for, so set it while the previous one
    // still exists, and before assigning another profiler over it. The renderer's destructor uses no profiler.
    void set_profiler(FrameProfiler*);
    // Host keeps view/sampler/image alive and shader-readable through retirement. DrawImage commands
    // and procedural texture parameters both reference bound handles; a handle cannot be rebound or
    // unbound while its last referencing frame is in flight.
    std::vector<Diagnostic> bind_image(ImageHandle, VkImageView, VkSampler, ImageAlpha = ImageAlpha::straight);
    std::vector<Diagnostic> unbind_image(ImageHandle);
    // Creates the fill's pipelines. Later submissions use a replacement at once, and those naming an unregistered
    // shader draw the fallback. Pipelines that an unretired frame still uses stay alive until retire covers it, so
    // a host can replace or unregister a shader while frames are in flight without idling the device.
    std::vector<Diagnostic> register_procedural_fill(const VulkanProceduralFill&);
    std::vector<Diagnostic> unregister_procedural_fill(std::string_view shader);
    // Custom shapes follow the same registration, replacement and retirement rules in their own
    // identity space. Submissions naming an unregistered shape draw the built-in fallback shape.
    std::vector<Diagnostic> register_custom_shape(const VulkanCustomShape&);
    std::vector<Diagnostic> unregister_custom_shape(std::string_view shader);
    // Shaped fills follow the same rules in their own identity space, keyed by the shape and fill pair, and
    // do not require either part to be registered on its own. A DrawRect requesting a pair without one draws
    // the registered custom shape with the fill's fallback paint, otherwise the registered procedural fill in
    // the built-in fallback shape, otherwise the built-in fallback of both.
    std::vector<Diagnostic> register_shaped_fill(const VulkanShapedFill&);
    std::vector<Diagnostic> unregister_shaped_fill(std::string_view shape, std::string_view fill);
    // Layer effects follow the same rules in their own identity space. A layer naming an unregistered effect composes
    // as it was painted. Each effect drawn takes one more pass, and all of a frame's blurred or effect layers share one
    // more surface.
    std::vector<Diagnostic> register_layer_effect(const VulkanLayerEffect&);
    std::vector<Diagnostic> unregister_layer_effect(std::string_view shader);
    // Registers one shader of a shader set as the kind its identities make it: a procedural fill, a custom shape, a
    // shaped fill or a layer effect, under the same rules. A shader without an identity is an invalid_identifier.
    std::vector<Diagnostic> register_shader(const CompiledShader&);
    // register_shader in two steps, so that creating pipelines blocks no frame. prepare_shader makes every check of
    // register_shader except the capacity of the identity space and creates the pipelines; like registration it
    // throws when Vulkan fails. It changes nothing in the renderer and may run on any thread while another one uses
    // the renderer, which must outlive the call.
    Result<VulkanPreparedShader> prepare_shader(const CompiledShader&) const;
    // Registers a prepared shader without creating anything, under the replacement and retirement rules above. Call
    // it where register_shader could be called. An empty one, or one that another renderer prepared, is an
    // invalid_handle. A rejected one stays prepared; an accepted one is left empty.
    std::vector<Diagnostic> register_prepared(VulkanPreparedShader&&);
    // The registered declaration, or no value for an unregistered identity.
    std::optional<ShaderParameters> procedural_fill_parameters(std::string_view shader) const;
    std::optional<ShaderParameters> custom_shape_parameters(std::string_view shader) const;
    std::optional<ShaderParameters> layer_effect_parameters(std::string_view shader) const;
    std::optional<VulkanShapedFillParameters> shaped_fill_parameters(std::string_view shape,
                                                                     std::string_view fill) const;
    std::vector<Diagnostic> submit(const FrameInfo&, const UiDrawList&) override;
    void retire(std::uint64_t completed_frame) override;
    // The host will never execute the commands recorded for `frame`, such as after resetting them or a failed queue
    // submission. Drops its GPU measurement, whose queries would otherwise be read without a result. Its other
    // resources still wait for retire.
    void abandon(std::uint64_t frame);
    // Last successful submission; rejection leaves these counters unchanged.
    VulkanSubmissionStats submission_stats() const;
    std::size_t pending_uploads() const;  // Retained until host completion/retire.
    std::size_t retiring_shaders() const; // Replaced or unregistered shaders kept for unretired frames.

private:
    friend class VulkanPreparedShader;
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace kumihimo
