#pragma once

#include <kumihimo/layout/layout_box.hpp>
#include <kumihimo/render/draw_list.hpp>
#include <kumihimo/render/external_texture.hpp>
#include <memory>
#include <span>

namespace kumihimo {

namespace detail {
class PaintPresence;
struct PresenceFrame;
} // namespace detail

// Host-presented editing state painted with one Text node: `selection` rectangles under its glyphs
// and an optional `caret` above them, both relative to the node's content-box origin, for example
// from TextCaretLayout::range and TextCaretLayout::caret. The commands follow the node's opacity,
// visibility and recorded clip, and paint whether or not the text itself is visible.
struct TextEditingPaint {
    NodeHandle node;
    std::vector<Rect> selection;
    Color selection_color{.2f, .4f, .85f, .3f};
    std::optional<Rect> caret;
    Color caret_color{0, 0, 0, 1};
    bool operator==(const TextEditingPaint&) const = default;
};

// Borrowed for one paint pass. Recompute layout after geometry/text style changes.
// styles[i] belongs to NodeHandle::index i; layout must come from the same tree/styles.
struct PaintInput {
    const UiTree* tree = nullptr;
    std::span<const ResolvedStyle> styles;
    const LayoutResult* layout = nullptr;
    TextShaper* text = nullptr;
    // Finite host time in seconds for shader phase and parameter animation. The host owns
    // its origin, pausing and scheduling; changing it needs no restyle or layout, only paint.
    double host_time = 0;
    // At most one entry per Text node of this tree.
    std::span<const TextEditingPaint> text_editing;
    // This frame's host images for `external_texture` slots, at most one per name. A slot without a binding paints
    // only its Box's own background, border and children, for example while its producer has no frame yet.
    std::span<const ExternalTexture> external_textures;
};

// Host-owned paint state. Use with committed views and nondecreasing host time. The first view
// presents at rest. Exiting children retain owned draw commands and never join the current tree.
// Hosts keep resources used by retained commands valid until the fade ends or the state is cleared.
class PresenceTransitions {
public:
    bool running(double now) const;
    // Host time when the last fade ends; empty when none was started.
    std::optional<double> settles_at() const;
    void clear() { frame_.reset(); }

private:
    friend class detail::PaintPresence;
    std::shared_ptr<const detail::PresenceFrame> frame_;
};

std::vector<Diagnostic> validate(const PaintInput&);

// Owned background/border/glyph commands in the layout's presentation preorder with siblings ordered by z_index, in
// root logical coordinates, so Portals paint after the ordinary content.
// Presentation-ancestor opacity multiplies command alpha. A node with Composition::layer or visible backdrop blur wraps its
// own and its descendants' commands in PushLayer/PopLayer under its recorded clip. The commands paint relative
// to the layer, which composes once with the opacity accumulated through the node. Layers need a backdrop or
// foreground to emit commands, and zero cumulative opacity omits the subtree. More than max_draw_layer_depth
// nested layers is a `layer_limit` error.
// A Box with a bound `external_texture` adds a DrawImage placed in its content box by `external_texture_fit`,
// above its background and below its inset shadow, border, outline and children, tinted white at its opacity.
// Hidden boxes suppress only their own commands. Recorded layout clips become PushClip/PopClip
// around each box's commands; other overflow is not clipped.
// Invalid input or shaping failure returns diagnostics and no partial draw list.
Result<UiDrawList> build_paint_list(const PaintInput&);

// Samples enter/exit fades for `child_presence` parents. A rejected pass preserves the prior state.
Result<UiDrawList> build_paint_list(const PaintInput&, PresenceTransitions&);

} // namespace kumihimo
