#pragma once

#include <kumihimo/render/paint.hpp>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <vector>

namespace kumihimo::detail {

// validate(UiDrawList) of a list of these commands.
std::vector<Diagnostic> validate_commands(std::span<const DrawCommand>);

// Whether this style paints differently at another host time without a transition: a fill, shape or effect whose shader
// time advances or whose parameters are animated.
inline bool paint_follows_time(const ResolvedStyle& style) {
    const auto timed = [](const auto& request) {
        return request && (request->time_rate != 0 || !request->parameter_animation.empty());
    };
    return timed(style.background_procedural) || timed(style.background_custom_shape) || timed(style.effect);
}

// Adds a bound slot's overlay for the Box whose content box starts at `origin`, clipped to where the image is drawn.
// Returns the most layers it opens at once.
std::size_t append_texture_overlay(const ExternalTexture&, Point origin, Rect image, float opacity,
                                   std::vector<DrawCommand>&);
// Removes the images of these bindings and the overlays painted over them, which leaves a paint with the slots unbound.
void erase_external_textures(UiDrawList&, std::span<const ExternalTexture>);

// What one successful paint read beside its tree, styles and layout, and where each box's own commands are in its
// list: enough to take a box's commands from the list when it would paint them again.
struct PaintPass {
    static constexpr std::uint32_t no_box = std::numeric_limits<std::uint32_t>::max();
    // The commands between a box's clip and transform. A box that painted nothing keeps an empty range.
    struct Box {
        std::uint32_t box = no_box; // Index into LayoutResult::boxes, or no_box when the commands cannot be repeated.
        std::uint32_t begin = 0, count = 0;
        std::uint32_t depth = 0; // Surfaces open around it, which limit the layers of a vector image.
        float opacity = 1;
    };
    std::vector<Box> boxes; // By NodeHandle::index.
    const TextShaper* text = nullptr;
    std::optional<std::uint64_t> text_revision;
    double host_time = 0;
    std::vector<ExternalTexture> external_textures;
};

// An accepted paint a later one follows, with the tree, styles and layout it was built from.
struct PriorPaint {
    const UiTree* tree;
    StyleView styles;
    const LayoutResult* layout;
    const UiDrawList* list;
    const PaintPass* pass;
    // TreeMatch::from when the later paint has another tree; empty for the same tree.
    std::span<const std::uint32_t> from;
    // A list nothing reads any more, whose storage the later paint may take over; what it holds does not matter.
    UiDrawList* spare = nullptr;
};

// The list build_paint_list would give, taking from the prior paint, when there is one, the commands of every box whose
// node, style, size, opacity and resources are the same, at its new place when it moved, and the glyph runs of texts
// that would be shaped the same. Glyph runs are taken only from a shaper with a shaping revision that did not change. Records the pass when it
// succeeds. Without transitions, children neither enter nor leave.
Result<UiDrawList> build_paint_list(const PaintInput&, PresenceTransitions*, const PriorPaint*, PaintPass&);

} // namespace kumihimo::detail
