#include <kumihimo/layout/layout_transitions.hpp>

#include "../detail/box_transform.hpp"
#include "../detail/modal.hpp"
#include <algorithm>
#include <cmath>

namespace kumihimo {
namespace {

bool moves(const ResolvedStyle& style) {
    return style.transition && style.transition->properties.layout &&
           style.transition->timing(&TransitionTimings::layout).delay +
                   style.transition->timing(&TransitionTimings::layout).duration >
               0;
}

float mix(float from, float to, double progress) { return float(from + (double(to) - from) * progress); }

// An extent keeps a tenth of its smaller end where a curve draws back past it, so the box never turns over.
float extent(float from, float to, double progress) {
    return std::max(std::min(from, to) * .1f, mix(from, to, progress));
}

Rect mix(const Rect& from, const Rect& to, double progress) {
    return {{mix(from.origin.x, to.origin.x, progress), mix(from.origin.y, to.origin.y, progress)},
            {extent(from.size.width, to.size.width, progress), extent(from.size.height, to.size.height, progress)}};
}

// Scale from the allocation to the presented extent; an empty extent on either side only translates.
float stretch(float presented, float allocated) {
    if (!(allocated > 0) || !(presented > 0)) return 1;
    const auto scale = float(double(presented) / allocated);
    return std::isfinite(scale) && scale > 0 ? scale : 1.f;
}

} // namespace

std::vector<Diagnostic> LayoutTransitions::update(const UiTree& tree, StyleView targets, const LayoutResult& layout,
                                                  double now) {
    std::vector<Diagnostic> errors;
    if (targets.size() != tree.size())
        errors.push_back({"transition_style_count",
                          Severity::error,
                          "/styles",
                          "Supply one resolved style per node of the accepted tree.",
                          {}});
    if (!std::isfinite(now) || (last_ && now < *last_))
        errors.push_back({"transition_time",
                          Severity::error,
                          "/now",
                          "Use a finite host time no earlier than the previous update.",
                          {}});
    for (std::size_t i = 0; i < layout.boxes.size(); ++i) {
        const auto& box = layout.boxes[i];
        if (!tree.get(box.node) || box.node.index >= targets.size() ||
            (box.parent != no_layout_parent && box.parent >= i))
            errors.push_back({"transition_layout",
                              Severity::error,
                              "/layout/boxes/" + std::to_string(i),
                              "Supply the layout computed for the accepted tree, parents before children.",
                              {}});
    }
    if (!errors.empty()) return errors;

    std::vector<std::optional<Box>> boxes(targets.size());
    std::unordered_map<std::string, std::size_t> ids;
    for (const auto& box : layout.boxes) {
        const auto& node = *tree.get(box.node);
        const auto& style = targets[box.node.index];
        if (!node.id || !moves(style) || style.position == Position::sticky) continue;
        // Measure against the frame, removing the scroll offsets in between so scrolling moves nothing.
        Point origin = box.border_box.origin;
        std::string frame;
        bool measured = true;
        for (auto at = detail::root_layer(node) ? no_layout_parent : box.parent; at != no_layout_parent;) {
            const auto& above = layout.boxes[at];
            const auto& above_node = *tree.get(above.node);
            const auto& above_style = targets[above.node.index];
            if (above.scroll) {
                origin.x += above.scroll->offset.x;
                origin.y += above.scroll->offset.y;
            }
            if (above_node.id && (moves(above_style) || detail::root_layer(above_node))) {
                frame = *above_node.id;
                origin.x -= above.border_box.origin.x;
                origin.y -= above.border_box.origin.y;
                break;
            }
            // A sticky box follows scrolling, and an unnamed layer cannot be matched.
            if (above_style.position == Position::sticky || detail::root_layer(above_node)) {
                measured = false;
                break;
            }
            at = above.parent;
        }
        if (!measured) continue;
        Box next{{origin, box.border_box.size}, std::move(frame), std::nullopt};
        ids.emplace(*node.id, box.node.index);
        const auto previous = ids_.find(*node.id);
        if (previous != ids_.end() && boxes_[previous->second] && boxes_[previous->second]->frame == next.frame) {
            const auto& old = *boxes_[previous->second];
            const auto timing = style.transition->timing(&TransitionTimings::layout);
            if (old.rect != next.rect) {
                const auto from = presented(old, now);
                const double start = now + timing.delay;
                if (from != next.rect && start + timing.duration > now)
                    next.track = Track{from, start, timing.duration, timing.easing, timing.curve};
            } else if (old.track && now < old.track->start + old.track->duration) {
                // Unchanged allocation: the running move continues toward it.
                next.track = old.track;
            }
        }
        boxes[box.node.index] = std::move(next);
    }
    boxes_ = std::move(boxes);
    ids_ = std::move(ids);
    last_ = now;
    return {};
}

Rect LayoutTransitions::presented(const Box& box, double now) const {
    if (!box.track || !std::isfinite(now)) return box.rect;
    const auto& track = *box.track;
    if (now >= track.start + track.duration) return box.rect;
    if (now <= track.start) return track.from;
    const double progress = (now - track.start) / track.duration;
    return mix(track.from, box.rect, track.curve ? ease(*track.curve, progress) : ease(track.easing, progress));
}

std::vector<ResolvedStyle> LayoutTransitions::present(StyleView styles, double now) const {
    const auto shared = present_shared(styles, now);
    const StyleView shown(shared);
    return {shown.begin(), shown.end()};
}

SharedStyles LayoutTransitions::present_shared(StyleView styles, double now) const {
    SharedStyles result;
    result.reserve(styles.size());
    for (std::size_t i = 0; i < styles.size(); ++i) result.push_back(styles.share(i));
    if (styles.size() != boxes_.size()) return result;
    for (std::size_t i = 0; i < boxes_.size(); ++i) {
        if (!boxes_[i] || !boxes_[i]->track) continue;
        const auto& box = *boxes_[i];
        const auto shown = presented(box, now);
        if (shown == box.rect) continue;
        // The presented rectangle about the border-box origin, applied after the style's own transform.
        const Point scale{stretch(shown.size.width, box.rect.size.width),
                          stretch(shown.size.height, box.rect.size.height)};
        auto moved = std::make_shared<ResolvedStyle>(*result[i]);
        moved->transform = detail::follow_box_transform(
            moved->transform, box.rect.size, scale,
            {float(double(shown.origin.x) - box.rect.origin.x), float(double(shown.origin.y) - box.rect.origin.y)});
        result[i] = std::move(moved);
    }
    return result;
}

std::optional<double> LayoutTransitions::settles_at() const {
    std::optional<double> end;
    for (const auto& box : boxes_)
        if (box && box->track)
            end = std::max(end.value_or(box->track->start), box->track->start + box->track->duration);
    return end;
}

bool LayoutTransitions::running(double now) const {
    if (!std::isfinite(now)) return false;
    return std::ranges::any_of(boxes_, [&](const auto& box) { return box && presented(*box, now) != box->rect; });
}

void LayoutTransitions::settle() {
    for (auto& box : boxes_)
        if (box) box->track.reset();
}

void LayoutTransitions::clear() {
    boxes_.clear();
    ids_.clear();
    last_.reset();
}

} // namespace kumihimo
