#pragma once

#include <kumihimo/render/paint.hpp>
#include <algorithm>
#include <cmath>
#include <map>

namespace kumihimo::detail {

struct PresenceFade {
    float from = 1;
    float to = 1;
    double start = 0;
    FadeTiming timing;

    double end() const { return start + timing.delay + timing.duration; }
    bool running(double now) const { return from != to && std::isfinite(now) && now < end() && end() > start; }
    float sample(double now) const {
        if (!running(now)) return to;
        const double linear = (now - start - timing.delay) / timing.duration;
        const double progress = timing.curve ? ease(*timing.curve, linear) : ease(timing.easing, linear);
        return float(std::clamp(std::lerp(double(from), double(to), progress), 0.0, 1.0));
    }
};

inline bool takes(const FadeTiming& timing) { return timing.delay + timing.duration > 0; }

struct PresenceItem {
    std::string parent, id;
    FadeTiming exit;
    bool leaving = false;
    PresenceFade fade;
    std::optional<Rect> clip;
    float opacity = 1;
    std::optional<LayerBackdropBlur> backdrop_blur;
    std::optional<LayerMask> mask;
    std::optional<ColorMatrix> color_matrix;
    float blur = 0;
    std::optional<LayerEffectPass> effect;
    std::shared_ptr<const std::vector<DrawCommand>> commands;
};

struct PresenceFrame {
    double now = 0;
    std::vector<PresenceItem> items;
};

// One tentative paint pass. The preceding frame is immutable, including any draw commands
// carried over from it, so rejecting paint or rolling back a Replay step leaves it intact.
class PaintPresence {
public:
    static bool time_valid(const PresenceTransitions* state, double now) {
        return !state || !state->frame_ || now >= state->frame_->now;
    }

    PaintPresence(PresenceTransitions& state, const PaintInput& input, std::span<const std::uint32_t> order)
        : state_(state), next_{input.host_time} {
        if (std::none_of(input.styles.begin(), input.styles.end(),
                         [](const auto& style) { return style.child_presence; }))
            return;
        active_.resize(order.size());
        exits_.resize(order.size());
        const auto& boxes = input.layout->boxes;
        const auto* old = state.frame_.get();
        using Key = std::pair<std::string_view, std::string_view>;
        std::map<Key, const PresenceItem*> previous;
        if (old)
            for (const auto& item : old->items) previous.emplace(Key{item.parent, item.id}, &item);

        // Scopes inside a managed child move with that child's group.
        std::vector<bool> inside(order.size());
        std::map<std::string_view, std::uint32_t> parents;
        for (auto index : order) {
            const auto& box = boxes[index];
            const auto* node = input.tree->get(box.node);
            const auto parent = box.parent;
            if (parent != no_layout_parent) {
                const auto& parent_box = boxes[parent];
                const auto* parent_node = input.tree->get(parent_box.node);
                const auto& timing = input.styles[parent_box.node.index].child_presence;
                inside[index] = inside[parent];
                if (!inside[index] && node->id && parent_node->id && parents.contains(*parent_node->id)) {
                    const auto key = Key{*parent_node->id, *node->id};
                    PresenceItem item{*parent_node->id, *node->id, timing->exit};
                    if (const auto match = previous.find(key); match != previous.end()) {
                        const auto& prior = *match->second;
                        item.fade = prior.leaving
                                        ? PresenceFade{prior.fade.sample(next_.now), 1, next_.now, timing->enter}
                                        : prior.fade;
                        previous.erase(match);
                    } else if (old) {
                        item.fade = {0, 1, next_.now, timing->enter};
                    }
                    active_[index] = next_.items.size();
                    next_.items.push_back(std::move(item));
                    inside[index] = true;
                }
            }
            const auto& timing = input.styles[box.node.index].child_presence;
            if (!inside[index] && node->id && timing && (takes(timing->enter) || takes(timing->exit)))
                parents.emplace(*node->id, index);
        }

        if (!old) return;
        // Iterate the previous paint order to keep concurrent exits deterministic.
        for (const auto& prior : old->items) {
            const auto parent = parents.find(prior.parent);
            if (parent == parents.end() || !prior.commands || !previous.contains(Key{prior.parent, prior.id})) continue;
            auto item = prior;
            if (!item.leaving) {
                item.fade = {item.fade.sample(next_.now), 0, next_.now, item.exit};
                item.leaving = true;
            }
            if (!item.fade.running(next_.now)) continue;
            exits_[parent->second].push_back(next_.items.size());
            next_.items.push_back(std::move(item));
        }
    }

    bool has_items() const { return !next_.items.empty(); }
    bool manages(std::uint32_t box) const { return !active_.empty() && active_[box].has_value(); }
    std::span<const std::size_t> exits(std::uint32_t box) const {
        if (exits_.empty()) return {};
        return exits_[box];
    }
    const PresenceItem& item(std::size_t index) const { return next_.items[index]; }
    float opacity(const PresenceItem& item) const { return item.opacity * item.fade.sample(next_.now); }
    // The layer that paints an item now.
    PushLayer layer(const PresenceItem& item) const {
        return {opacity(item), item.backdrop_blur, std::nullopt, item.mask, item.color_matrix, item.blur, item.effect};
    }

    const PresenceItem& capture(std::uint32_t box, std::optional<Rect> clip, float opacity,
                                std::optional<LayerBackdropBlur> backdrop_blur, std::optional<LayerMask> mask,
                                const std::optional<ColorMatrix>& color_matrix, float blur,
                                std::optional<LayerEffectPass> effect, std::vector<DrawCommand> commands) {
        auto& item = next_.items[*active_[box]];
        item.clip = clip;
        item.opacity = opacity;
        item.backdrop_blur = backdrop_blur;
        item.mask = std::move(mask);
        item.color_matrix = color_matrix;
        item.blur = blur;
        item.effect = std::move(effect);
        item.commands = std::make_shared<const std::vector<DrawCommand>>(std::move(commands));
        return item;
    }

    void commit() { state_.frame_ = std::make_shared<const PresenceFrame>(std::move(next_)); }

private:
    PresenceTransitions& state_;
    PresenceFrame next_;
    std::vector<std::optional<std::size_t>> active_;
    std::vector<std::vector<std::size_t>> exits_;
};

} // namespace kumihimo::detail
