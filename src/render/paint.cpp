#include <kumihimo/render/paint.hpp>
#include <kumihimo/style/vector_image.hpp>
#include <kumihimo/ui/property_metadata.hpp>
#include "../detail/checks.hpp"
#include "../detail/gradient.hpp"
#include "../detail/layout_inputs.hpp"
#include "../detail/layout_snapshot.hpp"
#include "../detail/path_geometry.hpp"
#include "../detail/vector_image_cache.hpp"
#include "../detail/paint_order.hpp"
#include "../detail/paint_pass.hpp"
#include "../detail/stroke.hpp"
#include "../detail/tree_match.hpp"
#include "paint_presence.hpp"
#include <algorithm>
#include <cmath>
#include <iterator>
#include <limits>
#include <string>
#include <utility>

namespace kumihimo {
namespace {
// A layer mask's mapping. Masked boxes are upright: layout and the backdrop check below reject others.
BoxTransform mask_transform(const Affine2D& t) { return {{t.tx, t.ty}, {t.a, t.d}}; }

bool has_error(const std::vector<Diagnostic>& diagnostics) {
    return std::any_of(diagnostics.begin(), diagnostics.end(),
                       [](const Diagnostic& diagnostic) { return diagnostic.severity == Severity::error; });
}

using detail::faded;

// Commands of a vector image fitted into `viewport` and clipped to it, painting currentColor with `current` and
// fading every paint by `opacity`. Returns the deepest group nesting it emits; nothing when no paint is visible.
std::size_t append_vector_image(const VectorImage& image, Rect viewport, Color current, float opacity,
                                std::vector<DrawCommand>& out) {
    const auto mapping = vector_image_transform(image, viewport);
    if (!mapping) return 0;
    std::vector<DrawCommand> commands{PushClip{viewport}, PushTransform{*mapping}};
    std::size_t depth = 0, deepest = 0;
    bool painted = false;
    const auto resolve = [&](const VectorPaint& paint, auto resolved) {
        const auto shade = [&](const std::optional<Color>& given, float alpha) {
            auto color = given.value_or(current);
            color.a *= alpha * opacity;
            return color;
        };
        if (paint.gradient) {
            auto& gradient = resolved.gradient.emplace(PathGradient{paint.gradient->start, paint.gradient->end, {}});
            for (const auto& stop : paint.gradient->stops)
                gradient.stops.push_back({stop.offset, shade(stop.color, stop.opacity * paint.opacity)});
        } else {
            resolved.color = shade(paint.color, paint.opacity);
        }
        return detail::paints(resolved) ? std::optional(std::move(resolved)) : std::nullopt;
    };
    for (const auto& element : image.elements) {
        if (const auto* group = std::get_if<VectorGroup>(&element)) {
            commands.push_back(PushLayer{group->opacity});
            deepest = std::max(deepest, ++depth);
        } else if (std::holds_alternative<VectorGroupEnd>(element)) {
            --depth;
            // A group whose shapes are all transparent emits nothing.
            if (std::holds_alternative<PushLayer>(commands.back()))
                commands.pop_back();
            else
                commands.push_back(PopLayer{});
        } else {
            const auto& shape = std::get<VectorShape>(element);
            DrawPath path{shape.path};
            if (shape.fill) path.fill = resolve(*shape.fill, PathFill{{}, shape.fill_rule});
            if (shape.stroke && shape.stroke_width > 0)
                path.stroke =
                    resolve(*shape.stroke,
                            PathStroke{{}, shape.stroke_width, shape.stroke_cap, shape.stroke_join, shape.miter_limit});
            const auto& t = shape.transform;
            // A singular transform renders the element invisible, as in SVG.
            if ((!path.fill && !path.stroke) || double(t.a) * t.d - double(t.b) * t.c == 0) continue;
            const bool transformed = t != Affine2D{};
            if (transformed) commands.push_back(PushTransform{t});
            commands.push_back(std::move(path));
            if (transformed) commands.push_back(PopTransform{});
            painted = true;
        }
    }
    if (!painted) return 0;
    commands.push_back(PopTransform{});
    commands.push_back(PopClip{});
    out.insert(out.end(), std::make_move_iterator(commands.begin()), std::make_move_iterator(commands.end()));
    return deepest;
}

bool has_border(const Edges& edges) { return edges.top > 0 || edges.right > 0 || edges.bottom > 0 || edges.left > 0; }

bool has_texture_slot(const UiNode& node) { return node.properties.contains(property_names::external_texture); }

// Whether the box's own paint has straight edges of its own. A texture slot counts whether or not the host bound it, so
// that a list differs from one without the binding by the image alone.
bool paints_edges(const LayoutBox& box, const ResolvedStyle& style, const UiNode& node) {
    return has_texture_slot(node) || style.background.a > 0 || style.background_gradient ||
           style.background_procedural || style.box_shadow || !style.extra_shadows.empty() || style.outline ||
           style.backdrop_blur > 0 || has_border(box.border);
}
// Whether a side of `inner` lies on the same side of `outer`, up to the rounding of sums.
bool shares_edge(const Rect& inner, const Rect& outer) {
    const auto same = [](double a, double b) { return std::abs(a - b) <= 1. / 64; };
    return same(inner.origin.x, outer.origin.x) || same(inner.origin.y, outer.origin.y) ||
           same(double(inner.origin.x) + inner.size.width, double(outer.origin.x) + outer.size.width) ||
           same(double(inner.origin.y) + inner.size.height, double(outer.origin.y) + outer.size.height);
}

ProceduralValue sample_parameter(const ShaderParameterTrack& track, double time) {
    const auto& keys = track.keyframes;
    if (time <= 0) return keys.front().value;
    if (track.repeat) time = std::fmod(time, double(keys.back().time));
    if (time >= keys.back().time) return keys.back().value;
    const auto next = std::upper_bound(keys.begin(), keys.end(), time,
                                       [](double at, const ShaderParameterKeyframe& key) { return at < key.time; });
    const auto& from = *(next - 1);
    if (time == from.time) return from.value;
    const double progress = ease(track.easing, (time - from.time) / (double(next->time) - from.time));
    const auto mix = [&](float a, float b) { return float(std::lerp(double(a), double(b), progress)); };
    return std::visit(
        [&](const auto& a) -> ProceduralValue {
            using T = std::decay_t<decltype(a)>;
            const auto& b = std::get<T>(next->value);
            if constexpr (std::is_same_v<T, float>)
                return mix(a, b);
            else if constexpr (std::is_same_v<T, Point>)
                return Point{mix(a.x, b.x), mix(a.y, b.y)};
            else if constexpr (std::is_same_v<T, Color>)
                return Color{mix(a.r, b.r), mix(a.g, b.g), mix(a.b, b.b), mix(a.a, b.a)};
            else
                return a; // Validation excludes textures from tracks.
        },
        from.value);
}

template<class Request> bool sample_parameters(Request& draw, double time) {
    bool active = false;
    for (const auto& [name, track] : draw.parameter_animation) {
        draw.named_parameters->at(name) = sample_parameter(track, time);
        active |= track.repeat || time < track.keyframes.back().time;
    }
    draw.parameter_animation.clear();
    return active;
}

// What a paint pass may take from the accepted one before it.
class Repeats {
public:
    Repeats(const PaintInput& input, const detail::PriorPaint* prior) : input_(input), prior_(prior) {
        if (!prior) return;
        const auto revision = input.text->shaping_revision();
        same_text_ = revision && prior->pass->text == input.text && prior->pass->text_revision == revision;
        same_textures_ = std::ranges::equal(prior->pass->external_textures, input.external_textures);
    }

    // The commands this box painted before, when it would paint them again, or again elsewhere; nothing otherwise.
    struct Commands {
        std::span<const DrawCommand> commands;
        bool moved = false; // place() gives them the box's new place.
    };
    std::optional<Commands> commands(const LayoutBox& box, const ResolvedStyle& style, float opacity,
                                     std::size_t depth) const {
        const auto earlier = find(box);
        if (!earlier || earlier->record->opacity != opacity || earlier->record->depth != depth) return std::nullopt;
        const auto& before = *earlier->box;
        const auto& node = *input_.tree->get(box.node);
        const bool moved = before.border_box.origin != box.border_box.origin;
        if (before.visible != box.visible || before.border_box.size != box.border_box.size ||
            before.border != box.border || before.padding != box.padding || before.transform != box.transform ||
            (node.kind == NodeKind::text && !same_text_) ||
            (!same_textures_ && node.properties.contains(property_names::external_texture)) ||
            (prior_->tree != input_.tree && earlier->node->properties != node.properties) ||
            !detail::same_style(*earlier->style, style) ||
            (prior_->pass->host_time != input_.host_time && detail::paint_follows_time(style)))
            return std::nullopt;
        const auto commands = painted(*earlier);
        if (moved && !placeable(commands, box)) return std::nullopt;
        return Commands{commands, moved};
    }

    // Moves a command of a placeable box to where the box is now.
    static void place(DrawCommand& command, const LayoutBox& box) {
        std::visit(
            [&](auto& draw) {
                using T = std::decay_t<decltype(draw)>;
                if constexpr (std::is_same_v<T, DrawGlyphRun>)
                    draw.origin = box.content_box().origin;
                else if constexpr (std::is_same_v<T, DrawRect> || std::is_same_v<T, DrawBorder>)
                    draw.rect.origin = box.border_box.origin;
            },
            command);
    }

    // The glyphs this Text painted before, when it would be shaped the same; they do not depend on where it is.
    const GlyphRun* glyphs(const LayoutBox& box, const ResolvedStyle& style) const {
        if (!same_text_) return nullptr;
        const auto earlier = find(box);
        if (!earlier || earlier->box->content_box().size.width != box.content_box().size.width ||
            (earlier->style != &style &&
             (earlier->style->text != style.text || earlier->style->text_overflow != style.text_overflow)))
            return nullptr;
        if (prior_->tree != input_.tree) {
            const auto text = [](const UiNode& node) {
                const auto at = node.properties.find(property_names::text);
                return at == node.properties.end() ? nullptr : &at->second;
            };
            const auto *before = text(*earlier->node), *now = text(*input_.tree->get(box.node));
            if (!before || !now || *before != *now) return nullptr;
        }
        for (const auto& command : painted(*earlier))
            if (const auto* run = std::get_if<DrawGlyphRun>(&command)) return &run->run;
        return nullptr;
    }

private:
    struct Earlier {
        const detail::PaintPass::Box* record;
        const LayoutBox* box;
        const ResolvedStyle* style;
        const UiNode* node;
    };
    // Whether these commands of a box start at its border box or its content box. Shadows and outlines are rounded and
    // checked where they lie, and images are fitted there.
    static bool placeable(std::span<const DrawCommand> commands, const LayoutBox& box) {
        const auto content = box.content_box().origin;
        return std::isfinite(content.x) && std::isfinite(content.y) &&
               std::ranges::all_of(commands, [](const DrawCommand& command) {
                   return std::holds_alternative<DrawRect>(command) || std::holds_alternative<DrawBorder>(command) ||
                          std::holds_alternative<DrawGlyphRun>(command);
               });
    }
    std::optional<Earlier> find(const LayoutBox& box) const {
        if (!prior_) return std::nullopt;
        const auto index = prior_->from.empty() ? box.node.index : prior_->from[box.node.index];
        if (index == detail::no_counterpart) return std::nullopt;
        const auto& record = prior_->pass->boxes[index];
        if (record.box == detail::PaintPass::no_box) return std::nullopt;
        const auto& earlier = prior_->layout->boxes[record.box];
        return Earlier{&record, &earlier, &prior_->styles[index], prior_->tree->get(earlier.node)};
    }
    std::span<const DrawCommand> painted(const Earlier& earlier) const {
        return std::span(prior_->list->commands).subspan(earlier.record->begin, earlier.record->count);
    }

    const PaintInput& input_;
    const detail::PriorPaint* prior_;
    bool same_text_ = false, same_textures_ = false;
};

// A command list written from its start over the commands of an older one, which keeps the storage they own.
class CommandList {
public:
    CommandList() = default;
    explicit CommandList(std::vector<DrawCommand> storage) : commands_(std::move(storage)) {}

    std::size_t size() const { return size_; }
    bool empty() const { return size_ == 0; }
    void reserve(std::size_t size) { commands_.reserve(size); }
    template<class Command> void push_back(Command&& command) {
        if (size_ < commands_.size())
            commands_[size_] = std::forward<Command>(command);
        else
            commands_.push_back(std::forward<Command>(command));
        ++size_;
    }
    template<class Iterator> void append(Iterator first, Iterator last) {
        for (; first != last; ++first) push_back(*first);
    }
    std::span<DrawCommand> written(std::size_t begin, std::size_t count) {
        return std::span(commands_).subspan(begin, count);
    }
    std::vector<DrawCommand> take() && {
        commands_.erase(commands_.begin() + std::ptrdiff_t(size_), commands_.end());
        return std::move(commands_);
    }

private:
    std::vector<DrawCommand> commands_;
    std::size_t size_ = 0; // Commands past it are the older list's.
};

} // namespace

std::vector<Diagnostic> validate(const PaintInput& input) {
    auto errors = detail::validate_layout_snapshot(input.tree, input.styles, input.layout);
    detail::Checker check(errors);
    if (!input.text) check.error("missing_input", "/text", "Provide the TextShaper used for layout.");
    if (!std::isfinite(input.host_time))
        check.error("invalid_number", "/host_time", "Use a finite host time in seconds.");
    if (!input.tree) return errors;
    for (std::size_t i = 0; i < input.external_textures.size(); ++i) {
        const auto& texture = input.external_textures[i];
        const auto path = "/external_textures/" + std::to_string(i);
        for (auto diagnostic : validate(texture)) {
            diagnostic.path = path + diagnostic.path;
            errors.push_back(std::move(diagnostic));
        }
        for (std::size_t j = 0; j < i; ++j)
            if (input.external_textures[j].name == texture.name) {
                check.error("duplicate_texture", path + "/name", "Bind each external texture slot at most once.");
                break;
            }
    }
    std::vector<bool> edited(input.tree->size());
    for (std::size_t i = 0; i < input.text_editing.size(); ++i) {
        const auto& editing = input.text_editing[i];
        const auto path = "/text_editing/" + std::to_string(i);
        const auto* node = input.tree->get(editing.node);
        if (!node || node->kind != NodeKind::text)
            check.error("text_editing_node", path + "/node", "Present editing on a Text node of this tree.");
        else if (edited[editing.node.index])
            check.error("text_editing_node", path + "/node", "Present at most one editing state per Text node.");
        else
            edited[editing.node.index] = true;
        for (std::size_t r = 0; r < editing.selection.size(); ++r)
            check.rect(editing.selection[r], path + "/selection/" + std::to_string(r));
        check.color(editing.selection_color, path + "/selection_color");
        if (editing.caret) check.rect(*editing.caret, path + "/caret");
        check.color(editing.caret_color, path + "/caret_color");
    }
    return errors;
}

bool PresenceTransitions::running(double now) const {
    return frame_ && std::any_of(frame_->items.begin(), frame_->items.end(),
                                 [&](const auto& item) { return item.commands && item.fade.running(now); });
}

std::optional<double> PresenceTransitions::settles_at() const {
    std::optional<double> end;
    if (frame_)
        for (const auto& item : frame_->items)
            if (item.commands && item.fade.from != item.fade.to)
                end = std::max(end.value_or(item.fade.end()), item.fade.end());
    return end;
}

// The overlay group: the content box's coordinates outside, the drawn image's clip inside. erase_external_textures()
// knows it by this shape.
std::size_t detail::append_texture_overlay(const ExternalTexture& texture, Point origin, Rect image, float opacity,
                                           std::vector<DrawCommand>& commands) {
    if (texture.overlay.commands.empty()) return 0;
    const bool grouped = opacity < 1;
    std::size_t open = grouped, layers = open;
    for (const auto& command : texture.overlay.commands) {
        if (std::holds_alternative<PushLayer>(command)) layers = std::max(layers, ++open);
        if (std::holds_alternative<PopLayer>(command)) --open;
    }
    if (grouped) commands.push_back(PushLayer{opacity});
    commands.push_back(PushTransform{Affine2D{.tx = origin.x, .ty = origin.y}});
    commands.push_back(PushClip{{{image.origin.x - origin.x, image.origin.y - origin.y}, image.size}});
    commands.insert(commands.end(), texture.overlay.commands.begin(), texture.overlay.commands.end());
    commands.push_back(PopClip{});
    commands.push_back(PopTransform{});
    if (grouped) commands.push_back(PopLayer{});
    return layers;
}

void detail::erase_external_textures(UiDrawList& list, std::span<const ExternalTexture> textures) {
    const auto& commands = list.commands;
    const auto push = [](const DrawCommand& command) {
        return std::holds_alternative<PushClip>(command) || std::holds_alternative<PushTransform>(command) ||
               std::holds_alternative<PushLayer>(command);
    };
    const auto pop = [](const DrawCommand& command) {
        return std::holds_alternative<PopClip>(command) || std::holds_alternative<PopTransform>(command) ||
               std::holds_alternative<PopLayer>(command);
    };
    // The end of the overlay group that starts at `at` over this image, or `at` when none does.
    const auto group = [&](std::size_t at, const Rect& image) {
        auto next = at;
        if (next < commands.size() && std::holds_alternative<PushLayer>(commands[next])) ++next;
        if (next + 1 >= commands.size()) return at;
        const auto* moved = std::get_if<PushTransform>(&commands[next]);
        const auto* clip = std::get_if<PushClip>(&commands[next + 1]);
        if (!moved || !clip || moved->transform != Affine2D{.tx = moved->transform.tx, .ty = moved->transform.ty} ||
            clip->rect !=
                Rect{{image.origin.x - moved->transform.tx, image.origin.y - moved->transform.ty}, image.size})
            return at;
        std::size_t depth = 0;
        for (auto end = at; end < commands.size(); ++end) {
            depth += push(commands[end]);
            if (pop(commands[end]) && --depth == 0) return end + 1;
        }
        return at;
    };
    std::vector<DrawCommand> kept;
    kept.reserve(commands.size());
    for (std::size_t i = 0; i < commands.size();) {
        const auto* image = std::get_if<DrawImage>(&commands[i]);
        if (image && std::ranges::any_of(textures,
                                         [&](const ExternalTexture& texture) { return texture.image == image->image; }))
            i = group(i + 1, image->rect);
        else
            kept.push_back(commands[i++]);
    }
    list.commands = std::move(kept);
}

static Result<UiDrawList> build(const PaintInput& input, PresenceTransitions* transitions,
                                const detail::PriorPaint* prior, detail::PaintPass* pass) {
    auto diagnostics = validate(input);
    if (!detail::PaintPresence::time_valid(transitions, input.host_time))
        diagnostics.push_back({"presence_time",
                               Severity::error,
                               "/host_time",
                               "Use a host time no earlier than the previous paint pass.",
                               {}});
    if (!diagnostics.empty()) return {std::nullopt, std::move(diagnostics)};
    const Repeats repeats(input, prior);
    std::vector<detail::PaintPass::Box> records(pass ? input.tree->size() : 0);
    const auto& boxes = input.layout->boxes;
    const auto order = detail::paint_order(*input.tree, input.styles, *input.layout);
    std::optional<detail::PaintPresence> presence;
    if (transitions) presence.emplace(*transitions, input, order);
    const auto managed = [&](std::uint32_t index) { return presence && presence->manages(index); };
    const auto blurs_backdrop = [](const LayoutBox& box, const ResolvedStyle& style) {
        return box.visible && style.backdrop_blur > 0 && box.border_box.size.width > 0 &&
               box.border_box.size.height > 0;
    };
    std::vector<bool> isolated(boxes.size());
    // Opacity composes down tree preorder; emission follows the z_index paint order. A layer node's commands and
    // descendants paint inside its layer relative to it, and the layer composes with the opacity accumulated so far.
    std::vector<float> opacities, composed;
    opacities.reserve(boxes.size());
    composed.reserve(boxes.size());
    std::vector<std::size_t> subtree(boxes.size(), 1);
    // The nearest box around each one that shows a border, and whether something inside that border meets it.
    std::vector<std::uint32_t> bordered(boxes.size(), no_layout_parent);
    std::vector<bool> met(boxes.size());
    const auto shows_border = [&](const LayoutBox& box) {
        return box.visible && has_border(box.border) && detail::shows_border_paint(input.styles[box.node.index]) &&
               box.transform.upright();
    };
    for (std::uint32_t index = 0; index < boxes.size(); ++index) {
        const auto& box = boxes[index];
        const auto& style = input.styles[box.node.index];
        if (box.parent != no_layout_parent) {
            const auto& parent = boxes[box.parent];
            const bool direct = shows_border(parent);
            const auto around = bordered[index] = direct ? box.parent : bordered[box.parent];
            if (direct && input.styles[parent.node.index].overflow != Overflow::visible) met[around] = true;
            if (around != no_layout_parent && !met[around] && box.visible && box.transform == boxes[around].transform &&
                paints_edges(box, style, *input.tree->get(box.node)) &&
                shares_edge(box.border_box, boxes[around].padding_box()))
                met[around] = true;
        }
        isolated[index] = style.composition == Composition::layer || blurs_backdrop(box, style) || style.mask ||
                          style.color_matrix || style.blur > 0 || style.effect;
        const float inherited = box.parent == no_layout_parent ? 1 : opacities[box.parent];
        composed.push_back(inherited * style.opacity);
        opacities.push_back(isolated[index] ? 1 : composed.back());
    }
    for (std::size_t i = boxes.size(); i-- > 0;)
        if (boxes[i].parent != no_layout_parent) subtree[boxes[i].parent] += subtree[i];
    // One open surface: the root list or a layer collecting its node's subtree. `base` is the clip its parent
    // pushed around it; `clip` is the clip in effect for the commands appended last.
    struct Frame {
        CommandList commands;
        std::optional<Rect> base, clip;
        std::size_t begin = 0, end = 0; // Paint-order positions of the boxes it collects.
        std::uint32_t box = 0;
        std::optional<LayerClip> clip_shape; // Set for the frame of a box's descendants clipped to its background.
    };
    std::vector<Frame> frames(1);
    frames[0].end = boxes.size();
    if (prior && prior->spare) frames[0].commands = CommandList(std::move(prior->spare->commands));
    if (prior) frames[0].commands.reserve(prior->list->commands.size() + 16);
    // The recorded commands of a closed layer's boxes moved to `at` in its parent, or nowhere.
    const auto move_records = [&](const Frame& layer, std::optional<std::size_t> at) {
        if (!pass) return;
        for (auto position = layer.begin; position < layer.end; ++position) {
            auto& record = records[boxes[order[position]].node.index];
            if (at)
                record.begin += std::uint32_t(*at);
            else
                record = {};
        }
    };
    // Moves the frame's clip to `wanted`; consecutive boxes under the same recorded clip share one push/pop pair.
    const auto switch_clip = [](Frame& frame, const std::optional<Rect>& wanted) {
        if (frame.clip == wanted) return;
        if (frame.clip != frame.base) frame.commands.push_back(PopClip{});
        if (wanted && wanted != frame.base) frame.commands.push_back(PushClip{*wanted});
        frame.clip = wanted;
    };
    const auto emit_group = [&](Frame& frame, const std::vector<DrawCommand>& commands, std::optional<Rect> clip,
                                PushLayer layer, bool isolate) -> std::optional<std::size_t> {
        if (layer.opacity == 0 || (commands.empty() && !layer.backdrop_blur)) return std::nullopt;
        switch_clip(frame, clip);
        const bool grouped = isolate || layer.opacity < 1;
        if (grouped) frame.commands.push_back(std::move(layer));
        const auto at = frame.commands.size();
        frame.commands.append(commands.begin(), commands.end());
        if (grouped) frame.commands.push_back(PopLayer{});
        return at;
    };
    // Shader phase plus rate times host time, rounded once; reports overflow at the style field.
    const auto evaluate = [&](const LayoutBox& box, float& time, float rate, const char* field) {
        if (rate == 0) return true;
        const double evaluated = double(time) + double(rate) * input.host_time;
        if (std::abs(evaluated) > std::numeric_limits<float>::max()) {
            diagnostics.push_back({"time_overflow",
                                   Severity::error,
                                   "/nodes/" + std::to_string(box.node.index) + "/" + field + "/time",
                                   "Evaluated shader time must fit a finite float.",
                                   {}});
            return false;
        }
        time = float(evaluated);
        return true;
    };
    // Closes the innermost layer: a layer that painted nothing emits nothing.
    const auto close_layer = [&] {
        auto layer = std::move(frames.back());
        frames.pop_back();
        switch_clip(layer, layer.base);
        if (layer.clip_shape) { // Descendants compose once, through their clipping ancestor's background shape.
            if (layer.commands.empty()) return;
            auto& parent = frames.back();
            switch_clip(parent, layer.base);
            parent.commands.push_back(PushLayer{1, std::nullopt, layer.clip_shape});
            move_records(layer, parent.commands.size());
            auto painted = std::move(layer.commands).take();
            parent.commands.append(std::make_move_iterator(painted.begin()), std::make_move_iterator(painted.end()));
            parent.commands.push_back(PopLayer{});
            return;
        }
        const auto& box = boxes[layer.box];
        const auto& style = input.styles[box.node.index];
        std::optional<LayerBackdropBlur> blur;
        if (blurs_backdrop(box, style))
            blur = LayerBackdropBlur{box.border_box, style.backdrop_blur, style.corner_radius,
                                     mask_transform(box.transform)};
        if (layer.commands.empty() && !blur) return;
        std::optional<LayerMask> mask;
        if (style.mask) mask = LayerMask{box.border_box, *style.mask, box.transform};
        std::optional<LayerEffectPass> effect;
        if (style.effect) {
            effect = LayerEffectPass{*style.effect, box.border_box, box.transform};
            evaluate(box, effect->request.time, effect->request.time_rate, "effect");
            effect->parameter_animation_active = sample_parameters(effect->request, input.host_time);
        }
        auto& parent = frames.back();
        if (managed(layer.box)) {
            const bool group = isolated[layer.box];
            const auto& item =
                presence->capture(layer.box, box.clip, group ? composed[layer.box] : 1, blur, std::move(mask),
                                  style.color_matrix, style.blur, std::move(effect), std::move(layer.commands).take());
            move_records(layer, emit_group(parent, *item.commands, item.clip, presence->layer(item), group));
            return;
        }
        switch_clip(parent, box.clip);
        parent.commands.push_back(PushLayer{composed[layer.box], blur, std::nullopt, std::move(mask),
                                            style.color_matrix, style.blur, std::move(effect)});
        move_records(layer, parent.commands.size());
        auto painted = std::move(layer.commands).take();
        parent.commands.append(std::make_move_iterator(painted.begin()), std::make_move_iterator(painted.end()));
        parent.commands.push_back(PopLayer{});
    };
    // Border boxes pushed around the descendants painted now: where each ends and how many surfaces were open.
    struct OpenBorder {
        std::size_t end, depth;
    };
    std::vector<OpenBorder> open_borders;
    // Closes what ends at or before a paint-order position, innermost first.
    const auto close_until = [&](std::size_t position) {
        for (;;) {
            if (!open_borders.empty() && open_borders.back().end <= position &&
                open_borders.back().depth == frames.size()) {
                frames.back().commands.push_back(PopBorderBox{});
                open_borders.pop_back();
            } else if (frames.size() > 1 && position >= frames.back().end) {
                close_layer();
            } else {
                return;
            }
        }
    };
    bool failed = false;
    std::vector<const TextEditingPaint*> editing(input.tree->size());
    for (const auto& entry : input.text_editing) editing[entry.node.index] = &entry;
    // Translates content-relative editing geometry; reports rectangles that leave float range.
    const auto shifted = [&](Rect rect, Point origin, const detail::Path& path) -> std::optional<Rect> {
        const double x = double(origin.x) + rect.origin.x, y = double(origin.y) + rect.origin.y;
        if (std::abs(x) + rect.size.width > std::numeric_limits<float>::max() ||
            std::abs(y) + rect.size.height > std::numeric_limits<float>::max()) {
            diagnostics.push_back({"geometry_overflow",
                                   Severity::error,
                                   path.str(),
                                   "Editing geometry must fit finite float coordinates.",
                                   {}});
            return std::nullopt;
        }
        return Rect{{float(x), float(y)}, rect.size};
    };
    std::vector<DrawCommand> commands; // What paint_box painted last; kept to reuse its storage.
    const auto paint_box = [&](const LayoutBox& box, const ResolvedStyle& style, float opacity) {
        commands.clear();
        if (!box.visible) return;
        // box_shadow, then extra_shadows: the shadow list, each painting beneath the ones before it, so paint
        // walks it from the end. Outer shadows precede the background and inset shadows follow it.
        const auto shadow_count = std::size_t(style.box_shadow ? 1 : 0) + style.extra_shadows.size();
        const auto shadow_at = [&](std::size_t i) -> const BoxShadow& {
            return style.box_shadow ? (i == 0 ? *style.box_shadow : style.extra_shadows[i - 1])
                                    : style.extra_shadows[i];
        };
        const auto shadow_path = [&](std::size_t i) {
            return "/nodes/" + std::to_string(box.node.index) +
                   (style.box_shadow && i == 0 ? std::string("/box_shadow")
                                               : "/extra_shadows/" + std::to_string(i - (style.box_shadow ? 1 : 0)));
        };
        // An upright square box has no edge to smooth: its straight edges lie on whole pixels and stay crisp.
        const bool curved = style.corner_radius > 0 || style.background_shape != FillShape::rectangle ||
                            style.background_custom_shape || !box.transform.upright();
        const bool antialias = style.background_antialias && curved;
        std::optional<Gradient> border_gradient;
        if (style.border_gradient) border_gradient = faded(*style.border_gradient, opacity);
        const auto border = border_gradient ? Color{} : faded(style.border_color, opacity);
        const bool bordered =
            has_border(box.border) && (border_gradient ? detail::visible(*border_gradient) : border.a > 0);
        // The border and what lies beneath it share the box's edge, unless the background has another shape.
        std::optional<BorderOver> border_over;
        if (bordered && antialias && style.background_shape == FillShape::rectangle && !style.background_custom_shape) {
            border_over = BorderOver{box.border, border.a};
            if (border_gradient) {
                const auto alpha = detail::uniform_alpha(*border_gradient);
                border_over->alpha = alpha.value_or(1.f);
                if (!alpha) border_over->gradient = border_gradient;
            }
        }
        for (std::size_t i = shadow_count; i-- > 0;) {
            const auto& shadow = shadow_at(i);
            if (shadow.inset || shadow.color.a <= 0) continue;
            const double x = double(box.border_box.origin.x) + shadow.offset.x,
                         y = double(box.border_box.origin.y) + shadow.offset.y;
            if (std::abs(x) > std::numeric_limits<float>::max() || std::abs(y) > std::numeric_limits<float>::max()) {
                diagnostics.push_back({"geometry_overflow",
                                       Severity::error,
                                       shadow_path(i) + "/offset",
                                       "Offset shadow origin must fit finite float coordinates.",
                                       {}});
            } else {
                commands.push_back(DrawShadow{{{float(x), float(y)}, box.border_box.size},
                                              faded(shadow.color, opacity),
                                              style.corner_radius,
                                              shadow.softness,
                                              false,
                                              {},
                                              shadow.blur,
                                              shadow.spread,
                                              style.background_antialias});
            }
        }
        const auto background = faded(style.background, opacity);
        // Background/gradient are the declared fallback of a procedural fill, faded the same way.
        DrawRect fill{box.border_box, background, style.corner_radius, {}, style.background_shape, antialias};
        fill.border = border_over;
        bool fill_visible = background.a > 0;
        if (style.background_gradient) {
            fill.color = {};
            fill.gradient = faded(*style.background_gradient, opacity);
            fill_visible = detail::visible(*fill.gradient);
        }
        bool valid_time = true;
        if (style.background_procedural) {
            fill.procedural = *style.background_procedural;
            auto& procedural = *fill.procedural;
            procedural.opacity *= opacity;
            fill_visible |= procedural.opacity > 0;
            valid_time = evaluate(box, procedural.time, procedural.time_rate, "background_procedural");
            const bool active = sample_parameters(procedural, input.host_time);
            fill.parameter_animation_active = active && procedural.opacity > 0;
        }
        // Effects can paint a visible contour even when the fill is transparent.
        if (style.background_custom_shape) {
            fill.custom_shape = *style.background_custom_shape;
            auto& shape = *fill.custom_shape;
            if (shape.stroke) {
                shape.stroke->color = faded(shape.stroke->color, opacity);
                fill_visible |= shape.stroke->width > 0 && shape.stroke->color.a > 0;
            }
            if (shape.glow) {
                shape.glow->color = faded(shape.glow->color, opacity);
                fill_visible |= shape.glow->radius > 0 && shape.glow->color.a > 0;
            }
            valid_time = evaluate(box, shape.time, shape.time_rate, "background_custom_shape") && valid_time;
            fill.parameter_animation_active |= sample_parameters(shape, input.host_time);
        }
        if (fill_visible && valid_time) commands.push_back(std::move(fill));
        const auto& node = *input.tree->get(box.node);
        if (const auto slot = node.properties.find(property_names::external_texture);
            slot != node.properties.end() && opacity > 0) {
            // The box's own border surrounds the image too.
            const bool framed =
                bordered && box.transform.upright() && shares_edge(box.content_box(), box.padding_box());
            if (framed) commands.push_back(PushBorderBox{box.border_box, box.border});
            const auto& name = std::get<std::string>(slot->second);
            const auto binding = std::find_if(input.external_textures.begin(), input.external_textures.end(),
                                              [&](const ExternalTexture& texture) { return texture.name == name; });
            if (binding != input.external_textures.end())
                if (const auto placed =
                        place_external_texture(box.content_box(), external_texture_fit(node), *binding)) {
                    commands.push_back(DrawImage{placed->destination,
                                                 binding->image,
                                                 placed->source,
                                                 Color{1, 1, 1, opacity},
                                                 true,
                                                 {float(binding->size.width), float(binding->size.height)}});
                    const auto groups = detail::append_texture_overlay(*binding, box.content_box().origin,
                                                                       placed->destination, opacity, commands);
                    if (frames.size() - 1 + groups > max_draw_layer_depth)
                        diagnostics.push_back({"layer_limit",
                                               Severity::error,
                                               "/nodes/" + std::to_string(box.node.index) + "/external_texture",
                                               "Layer nesting exceeds the limit (8).",
                                               {}});
                }
            if (framed) commands.push_back(PopBorderBox{});
        }
        if (const auto svg = node.properties.find(property_names::vector_image);
            svg != node.properties.end() && opacity > 0) {
            const auto at = "/nodes/" + std::to_string(box.node.index) + "/vector_image";
            const auto cached = detail::cached_svg_image(std::get<std::string>(svg->second));
            const auto& image = *cached;
            for (auto diagnostic : image.diagnostics) {
                diagnostic.path = at;
                diagnostics.push_back(std::move(diagnostic));
            }
            if (image) {
                std::vector<DrawCommand> vector;
                const auto groups = append_vector_image(*image.value, box.content_box(), style.color, opacity, vector);
                if (frames.size() - 1 + groups > max_draw_layer_depth)
                    diagnostics.push_back(
                        {"layer_limit", Severity::error, at, "Layer nesting exceeds the limit (8).", {}});
                else
                    commands.insert(commands.end(), std::make_move_iterator(vector.begin()),
                                    std::make_move_iterator(vector.end()));
            }
        }
        for (std::size_t i = shadow_count; i-- > 0;) {
            const auto& shadow = shadow_at(i);
            if (!shadow.inset || shadow.color.a <= 0) continue;
            commands.push_back(DrawShadow{box.border_box, faded(shadow.color, opacity), style.corner_radius,
                                          shadow.softness, true, shadow.offset, shadow.blur, shadow.spread,
                                          style.background_antialias, border_over});
        }
        if (bordered)
            commands.push_back(DrawBorder{box.border_box, box.border, border, style.corner_radius, antialias,
                                          std::move(border_gradient)});
        if (style.outline && style.outline->width > 0 && detail::shows_paint(*style.outline) &&
            box.border_box.size.width > 0 && box.border_box.size.height > 0) {
            const auto& outline = *style.outline;
            const double expansion = double(outline.offset) + outline.width;
            const auto rect = detail::expanded_stroke_bounds(box.border_box, expansion, expansion);
            const double radius = style.corner_radius == 0
                                      ? 0
                                      : std::min(double(style.corner_radius),
                                                 std::min(box.border_box.size.width, box.border_box.size.height) * .5) +
                                            expansion;
            if (!rect || radius > std::numeric_limits<float>::max())
                diagnostics.push_back({"geometry_overflow",
                                       Severity::error,
                                       "/nodes/" + std::to_string(box.node.index) + "/outline",
                                       "Expanded outline geometry must fit finite float coordinates.",
                                       {}});
            else {
                DrawStroke stroke{*rect,
                                  outline.gradient ? Color{} : faded(outline.color, opacity),
                                  outline.width,
                                  float(radius),
                                  outline.dash_length,
                                  outline.gap_length,
                                  outline.dash_offset};
                if (outline.gradient) stroke.gradient = faded(*outline.gradient, opacity);
                // Renderers place the straight edges of a rectangular box on whole pixels, and its outline with them.
                if (style.background_shape == FillShape::rectangle && !style.background_custom_shape)
                    stroke.around = StrokeAround{box.border_box, style.corner_radius, outline.offset};
                commands.push_back(std::move(stroke));
            }
        }
        const auto color = faded(style.color, opacity);
        const detail::Path nodes = "/nodes/";
        const auto path = nodes.at("", box.node.index);
        const auto* edit = editing[box.node.index];
        const auto origin = box.content_box().origin;
        if (edit && edit->selection_color.a * opacity > 0)
            for (const auto& rect : edit->selection)
                if (rect.size.width > 0 && rect.size.height > 0)
                    if (const auto placed = shifted(rect, origin, path + "/text_editing/selection"))
                        commands.push_back(DrawRect{*placed, faded(edit->selection_color, opacity)});
        if (node.kind == NodeKind::text && color.a > 0) {
            const auto property = node.properties.find(property_names::text);
            const auto* text =
                property == node.properties.end() ? nullptr : std::get_if<std::string>(&property->second);
            const auto* kept = repeats.glyphs(box, style);
            auto shaped = kept ? Result<GlyphRun>{*kept, {}}
                               : shape_text(*input.text, text ? std::string_view(*text) : std::string_view(),
                                            style.text, {box.content_box().size.width}, style.text_overflow);
            if (!shaped) {
                failed = true;
                if (!has_error(shaped.diagnostics))
                    shaped.diagnostics.push_back({"text_shape_failed",
                                                  Severity::error,
                                                  "/text",
                                                  "TextShaper returned no glyph run; provide a failure diagnostic.",
                                                  {}});
            }
            for (auto& diagnostic : shaped.diagnostics) {
                diagnostic.path = path.str() + diagnostic.path;
                diagnostics.push_back(std::move(diagnostic));
            }
            if (shaped && !shaped.value->glyphs.empty())
                commands.push_back(DrawGlyphRun{origin, std::move(*shaped.value), color});
        }
        if (edit && edit->caret && edit->caret_color.a * opacity > 0 && edit->caret->size.width > 0 &&
            edit->caret->size.height > 0)
            if (const auto placed = shifted(*edit->caret, origin, path + "/text_editing/caret"))
                commands.push_back(DrawRect{*placed, faded(edit->caret_color, opacity)});
        // Reject malformed runs from an injected shaper before exposing any commands.
        for (auto& diagnostic : detail::validate_commands(commands)) {
            diagnostic.path = path.str() + diagnostic.path;
            diagnostics.push_back(std::move(diagnostic));
        }
    };

    for (std::size_t position = 0; position < order.size(); ++position) {
        close_until(position);
        const auto index = order[position];
        const auto& box = boxes[index];
        const auto& style = input.styles[box.node.index];
        if (composed[index] == 0) {
            position += subtree[index] - 1; // Zero opacity hides the whole subtree, including nested layers.
            continue;
        }
        if (!box.transform.upright() && blurs_backdrop(box, style)) {
            diagnostics.push_back({"transform_backdrop",
                                   Severity::error,
                                   "/nodes/" + std::to_string(box.node.index) + "/backdrop_blur",
                                   "A box that blurs its backdrop cannot be rotated or skewed, by itself or an "
                                   "ancestor.",
                                   {}});
            position += subtree[index] - 1;
            continue;
        }
        if (isolated[index] || managed(index)) {
            if (frames.size() == max_draw_layer_depth + 1) {
                const auto field = style.composition == Composition::layer ? "/composition"
                                   : blurs_backdrop(box, style)            ? "/backdrop_blur"
                                   : style.mask                            ? "/mask"
                                   : style.color_matrix                    ? "/color_matrix"
                                   : style.blur > 0                        ? "/blur"
                                   : style.effect                          ? "/effect"
                                                                           : "/composition";
                diagnostics.push_back({"layer_limit",
                                       Severity::error,
                                       "/nodes/" + std::to_string(box.node.index) + field,
                                       "Layer nesting exceeds the limit (8).",
                                       {}});
                position += subtree[index] - 1;
                continue;
            }
            frames.push_back({{}, box.clip, box.clip, position, position + subtree[index], index});
        }
        auto& frame = frames.back();
        const auto append = [&](auto first, auto last) {
            const auto count = std::uint32_t(last - first);
            if (count == 0 && !met[index])
                return detail::PaintPass::Box{index, 0, 0, std::uint32_t(frames.size()), opacities[index]};
            switch_clip(frame, box.clip);
            const bool transformed = box.transform != Affine2D{};
            if (transformed) frame.commands.push_back(PushTransform{box.transform});
            const auto at = std::uint32_t(frame.commands.size());
            frame.commands.append(first, last);
            if (met[index]) {
                frame.commands.push_back(PushBorderBox{box.border_box, box.border});
                open_borders.push_back({position + subtree[index], frames.size()});
            }
            if (transformed) frame.commands.push_back(PopTransform{});
            return detail::PaintPass::Box{index, at, count, std::uint32_t(frames.size()), opacities[index]};
        };
        const bool edited = editing[box.node.index] != nullptr;
        const auto kept = edited ? std::nullopt : repeats.commands(box, style, opacities[index], frames.size());
        const auto reported = diagnostics.size();
        detail::PaintPass::Box record;
        if (kept) {
            record = append(kept->commands.begin(), kept->commands.end());
            if (kept->moved)
                for (auto& command : frame.commands.written(record.begin, record.count)) Repeats::place(command, box);
        } else {
            paint_box(box, style, opacities[index]);
            record = append(std::make_move_iterator(commands.begin()), std::make_move_iterator(commands.end()));
        }
        // A box that reports something reports it again, and editing state is not part of what a later pass compares.
        if (pass && !edited && diagnostics.size() == reported) records[box.node.index] = record;
        // A box that clips to its background shape collects its descendants, exits included, in a masked frame.
        if (style.overflow != Overflow::visible && style.clip_shape == ClipShape::background) {
            if (frames.size() == max_draw_layer_depth + 1) {
                diagnostics.push_back({"layer_limit",
                                       Severity::error,
                                       "/nodes/" + std::to_string(box.node.index) + "/clip_shape",
                                       "Layer nesting exceeds the limit (8).",
                                       {}});
                position += subtree[index] - 1;
                continue;
            }
            const auto& b = box.border;
            const float widest = std::max({b.top, b.right, b.bottom, b.left});
            LayerClip shape{box.padding_box(), std::max(0.f, style.corner_radius - widest), style.background_shape,
                            mask_transform(box.transform)};
            const auto base = detail::descendant_clip(box, style.overflow);
            frames.push_back({{}, base, base, position + 1, position + subtree[index], index, std::move(shape)});
        }
        auto& current = frames.back();
        // Exits follow the parent's own paint and sit under all current children and later siblings.
        if (presence)
            for (auto exit : presence->exits(index)) {
                const auto& item = presence->item(exit);
                auto clip = detail::descendant_clip(box, style.overflow);
                if (item.clip) clip = clip ? intersect(*clip, *item.clip) : item.clip;
                emit_group(current, *item.commands, clip, presence->layer(item), true);
            }
    }
    close_until(order.size());
    switch_clip(frames[0], std::nullopt);
    UiDrawList list{std::move(frames[0].commands).take()};
    if (failed || has_error(diagnostics)) return {std::nullopt, std::move(diagnostics)};
    if (presence && presence->has_items()) {
        for (auto& diagnostic : validate(list)) diagnostics.push_back(std::move(diagnostic));
        if (has_error(diagnostics)) return {std::nullopt, std::move(diagnostics)};
    }
    if (presence) presence->commit();
    if (pass)
        *pass = {std::move(records),
                 input.text,
                 input.text->shaping_revision(),
                 input.host_time,
                 {input.external_textures.begin(), input.external_textures.end()}};
    return {std::move(list), std::move(diagnostics)};
}

Result<UiDrawList> build_paint_list(const PaintInput& input) { return build(input, nullptr, nullptr, nullptr); }

Result<UiDrawList> build_paint_list(const PaintInput& input, PresenceTransitions& transitions) {
    return build(input, &transitions, nullptr, nullptr);
}

Result<UiDrawList> detail::build_paint_list(const PaintInput& input, PresenceTransitions* transitions,
                                            const PriorPaint* prior, PaintPass& pass) {
    return build(input, transitions, prior, &pass);
}

} // namespace kumihimo
