#include <kumihimo/layout/scroll_transitions.hpp>

#include <algorithm>
#include <cmath>

namespace kumihimo {

std::vector<Diagnostic> ScrollTransitions::update(const UiTree& tree, std::span<const ResolvedStyle> targets,
                                                  const LayoutResult& layout, double now,
                                                  std::span<const NodeHandle> direct) {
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
    for (std::size_t i = 0; i < layout.boxes.size(); ++i)
        if (!tree.get(layout.boxes[i].node) || layout.boxes[i].node.index >= targets.size())
            errors.push_back({"transition_layout",
                              Severity::error,
                              "/layout/boxes/" + std::to_string(i),
                              "Supply the layout computed for the accepted tree.",
                              {}});
    if (!errors.empty()) return errors;

    std::unordered_map<std::string, Box> boxes;
    for (const auto& box : layout.boxes) {
        const auto& id = tree.get(box.node)->id;
        const auto& transition = targets[box.node.index].transition;
        if (!id || !box.scroll || !transition || !transition->properties.scroll) continue;
        Box next{box.scroll->offset, box.node.index, std::nullopt};
        const auto previous = boxes_.find(*id);
        if (previous != boxes_.end() && std::ranges::find(direct, box.node) == direct.end()) {
            const auto& old = previous->second;
            const auto from = presented(old, now);
            if (old.offset == next.offset) {
                // An unchanged target: the running scroll continues toward it.
                if (from != next.offset) next.track = old.track;
            } else if (from != next.offset) {
                const auto timing = transition->timing(&TransitionTimings::scroll);
                if (timing.delay + timing.duration > 0) next.track = Track{from, now + timing.delay, timing};
            }
        }
        boxes.emplace(*id, std::move(next));
    }
    boxes_ = std::move(boxes);
    count_ = tree.size();
    last_ = now;
    return {};
}

Point ScrollTransitions::presented(const Box& box, double now) {
    if (!box.track || !std::isfinite(now)) return box.offset;
    const auto& [from, start, timing] = *box.track;
    if (now >= start + timing.duration) return box.offset;
    if (now <= start) return from;
    const double linear = (now - start) / timing.duration;
    const double progress = timing.curve ? ease(*timing.curve, linear) : ease(timing.easing, linear);
    return {float(from.x + (double(box.offset.x) - from.x) * progress),
            float(from.y + (double(box.offset.y) - from.y) * progress)};
}

std::vector<Point> ScrollTransitions::present(std::span<const Point> offsets, double now) const {
    std::vector<Point> result(offsets.begin(), offsets.end());
    if (offsets.size() != count_) return result;
    for (const auto& [id, box] : boxes_)
        if (const auto shown = presented(box, now); shown != box.offset) result[box.index] = shown;
    return result;
}

std::optional<double> ScrollTransitions::settles_at() const {
    std::optional<double> end;
    for (const auto& [id, box] : boxes_)
        if (box.track) {
            const double settles = box.track->start + box.track->timing.duration;
            end = std::max(end.value_or(settles), settles);
        }
    return end;
}

bool ScrollTransitions::running(double now) const {
    return std::ranges::any_of(boxes_,
                               [&](const auto& entry) { return presented(entry.second, now) != entry.second.offset; });
}

void ScrollTransitions::settle() {
    for (auto& [id, box] : boxes_) box.track.reset();
}

void ScrollTransitions::clear() {
    boxes_.clear();
    count_ = 0;
    last_.reset();
}

} // namespace kumihimo
