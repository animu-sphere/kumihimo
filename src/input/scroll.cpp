#include <kumihimo/input/scroll.hpp>
#include "../detail/checks.hpp"
#include "../detail/sticky.hpp"
#include "../detail/targeting.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace kumihimo {
namespace {

// Moves one axis's offset by `delta` within [0, limit] and returns the part of `delta` left over.
double consume(float& offset, double delta, float limit) {
    if (delta > 0) {
        const float room = limit - offset;
        if (delta < room) {
            offset = std::min(float(offset + delta), limit);
            return 0;
        }
        offset = limit;
        return delta - room;
    }
    if (delta < 0) {
        if (-delta < offset) {
            offset = std::max(float(offset + delta), 0.0f);
            return 0;
        }
        const double left = delta + offset;
        offset = 0;
        return left;
    }
    return 0;
}

// Float steps of slack, relative to the coordinates involved, within which a span counts as revealed.
constexpr float reveal_rounding_steps = 4;

// What sticky boxes hold at the two edges of a viewport on one axis, in presented units.
struct Cover {
    double lead = 0, trail = 0;
};

// One axis of a target against a scroll box's viewport.
struct Span {
    float start = 0, size = 0;
    float view_start = 0, view_size = 0;

    // How far the content has to move for the target to lie between the covered edges, or to align its leading edge
    // when it is larger than the room there. A misalignment within rounding of the offset arithmetic counts as none,
    // so revealing an already revealed span requests no change.
    double misalignment(Cover cover, float offset, float scale) const {
        const auto [room_start, room_end] = room(cover);
        double delta = 0;
        if (size > room_end - room_start || start < room_start)
            delta = start - room_start;
        else if (double(start) + size > room_end)
            delta = double(start) + size - room_end;
        return std::fabs(delta) <= slack(offset, scale) ? 0 : delta;
    }
    // Whether the target covers all of the room, so that moving the content would only take away what is being looked
    // at, such as the columns of a row wider than the viewport.
    bool fills(Cover cover, float offset, float scale) const {
        const auto [room_start, room_end] = room(cover);
        const double within = slack(offset, scale);
        return start <= room_start + within && double(start) + size >= room_end - within;
    }
    // Moves the offset by `delta` presented units as far as its limit allows, and `start` with the content.
    void move(float& offset, double delta, float limit, float scale) {
        const float next = float(std::clamp(offset + delta / scale, 0.0, double(limit)));
        start = float(start - (double(next) - offset) * scale);
        offset = next;
    }

private:
    std::pair<double, double> room(Cover cover) const {
        if (cover.lead >= view_size) cover.lead = 0;
        if (cover.lead + cover.trail >= view_size) cover.trail = 0;
        return {double(view_start) + cover.lead, double(view_start) + view_size - cover.trail};
    }
    double slack(float offset, float scale) const {
        const double magnitude = std::max({std::fabs(double(start)), std::fabs(double(start) + size),
                                           std::fabs(double(view_start)), std::fabs(double(view_start) + view_size)}) +
                                 double(offset) * scale;
        return reveal_rounding_steps * std::numeric_limits<float>::epsilon() * magnitude;
    }
};

float along(const Point& point, bool horizontal) { return horizontal ? point.x : point.y; }
float along(const Size& size, bool horizontal) { return horizontal ? size.width : size.height; }

// The sticky boxes that may cover a target in one scroll box, and where they stand at other offsets than the one laid
// out: as layout would place them, without laying out again.
class StickyBoxes {
public:
    StickyBoxes(const HitTestInput& input, const detail::Targeting& targeting, std::uint32_t scroller,
                std::uint32_t target)
        : input_(input), scroller_(scroller) {
        const auto& boxes = input.layout->boxes;
        for (auto at = target; at != scroller; at = boxes[at].parent) {
            if (targeting.facts(at).layer) return; // It is presented above what the scroll box holds.
            // What an inner scroll box holds does not hold here.
            if (at != target && boxes[at].scroll) moves_[0] = moves_[1] = false;
            if (!sticky(at)) continue;
            for (const bool horizontal : {true, false})
                moves_[horizontal] = moves_[horizontal] || holds(at, horizontal);
        }
        for (std::uint32_t i = 0; i < boxes.size(); ++i) {
            if (!sticky(i) || !boxes[i].visible) continue;
            auto at = i;
            // Up to its own scroll ancestor, unless it moves with the target or in a layer.
            while (at != no_layout_parent && at != target && !targeting.facts(at).layer &&
                   (at == i || !boxes[at].scroll))
                at = boxes[at].parent;
            if (at == scroller) boxes_.push_back(i);
        }
    }

    bool empty() const { return boxes_.empty(); }

    // What the boxes that meet `other`, the target's span on the other axis, hold at each edge once the offset on
    // this axis changes by `moved`. Nothing covers a target that itself moves with a sticky box on this axis.
    Cover cover(bool horizontal, double moved, float other, float other_size) const {
        Cover result;
        if (moves_[horizontal]) return result;
        const auto& boxes = input_.layout->boxes;
        const auto& holder = boxes[scroller_];
        const auto port = holder.visual_padding_box();
        const double scale = horizontal ? holder.transform.a : holder.transform.d;
        const double port_start = along(port.origin, horizontal), port_end = port_start + along(port.size, horizontal);
        for (const auto index : boxes_) {
            if (!holds(index, horizontal)) continue;
            const auto bounds = boxes[index].visual_bounds();
            const double across = along(bounds.origin, !horizontal);
            if (across >= double(other) + other_size || across + along(bounds.size, !horizontal) <= other) continue;
            const auto [move, shift] = place(index, horizontal, float(moved));
            const double start = along(bounds.origin, horizontal) + move * scale;
            if (shift > 0) result.lead = std::max(result.lead, start + along(bounds.size, horizontal) - port_start);
            if (shift < 0) result.trail = std::max(result.trail, port_end - start);
        }
        return result;
    }

private:
    struct Placed {
        float move = 0;  // From where the box was laid out.
        float shift = 0; // From its flow position.
    };

    const ResolvedStyle& style(std::uint32_t box) const { return input_.styles[input_.layout->boxes[box].node.index]; }
    bool sticky(std::uint32_t box) const { return style(box).position == Position::sticky; }
    bool holds(std::uint32_t box, bool horizontal) const {
        const auto& own = style(box);
        return horizontal ? own.left || own.right : own.top || own.bottom;
    }

    Placed place(std::uint32_t index, bool horizontal, float moved) const {
        const auto& boxes = input_.layout->boxes;
        const auto& box = boxes[index];
        const auto& parent = boxes[box.parent];
        const float carried = box.parent == scroller_ ? -moved : place(box.parent, horizontal, moved).move;
        if (!sticky(index)) return {carried, 0};
        const auto& own = style(index);
        Rect room = parent.content_box();
        if (parent.scroll) {
            const auto padding = parent.padding_box();
            room = inset({{padding.origin.x - parent.scroll->offset.x, padding.origin.y - parent.scroll->offset.y},
                          parent.scroll->extent},
                         parent.padding);
        }
        const auto port = boxes[scroller_].padding_box();
        const float before = along(box.sticky_shift, horizontal);
        const float start = along(box.border_box.origin, horizontal) - before + carried;
        const float port_start = along(port.origin, horizontal);
        const float room_start = along(room.origin, horizontal) + carried;
        const float shift =
            detail::sticky_shift({.lead = horizontal ? own.left : own.top,
                                  .trail = horizontal ? own.right : own.bottom,
                                  .start = start,
                                  .end = start + along(box.border_box.size, horizontal),
                                  .port_start = port_start,
                                  .port_end = port_start + along(port.size, horizontal),
                                  .room_start = room_start + (horizontal ? own.margin.left : own.margin.top),
                                  .room_end = room_start + along(room.size, horizontal) -
                                              (horizontal ? own.margin.right : own.margin.bottom)});
        return {carried + shift - before, shift};
    }

    const HitTestInput& input_;
    std::uint32_t scroller_;
    std::vector<std::uint32_t> boxes_;
    bool moves_[2] = {}; // By axis, horizontal at 1: whether the target moves with a sticky box.
};

// Moves with one reveal at most: each follows the boxes that hold an edge where the one before it left them.
constexpr int reveal_steps = 4;

// Adjusts one axis's offset so the target's span lies in view where possible, clear of sticky boxes.
void reveal(float& offset, Span& span, float limit, float scale, const StickyBoxes& sticky, bool horizontal,
            float other, float other_size) {
    const float before = offset;
    const auto cover = [&] { return sticky.cover(horizontal, double(offset) - before, other, other_size); };
    const auto held = sticky.empty() ? Cover{} : cover();
    if (span.fills(held, offset, scale) || (!sticky.empty() && span.misalignment(held, offset, scale) == 0)) return;
    // First to the edge of the viewport, where what covers it there can be told from what covers it here.
    span.move(offset, span.misalignment({}, offset, scale), limit, scale);
    for (int step = 0; !sticky.empty() && step < reveal_steps; ++step) {
        const double delta = span.misalignment(cover(), offset, scale);
        if (delta == 0) break;
        span.move(offset, delta, limit, scale);
    }
}

Result<std::vector<ScrollUpdate>> reveal_target(const HitTestInput& input, NodeHandle target, const Rect* area) {
    auto errors = validate(input);
    if (!errors.empty()) return {std::nullopt, std::move(errors)};
    detail::Checker check(errors);
    const detail::Targeting targeting(input);
    if (!input.tree->get(target))
        check.error("stale_target", "/target", "Use a handle from the supplied tree snapshot.");
    else if (targeting.box(target) == no_layout_parent)
        check.error("hidden_target", "/target", "A display-none node has no geometry to reveal.");
    if (area) check.rect(*area, "/area");
    if (!errors.empty()) return {std::nullopt, std::move(errors)};

    const auto& boxes = input.layout->boxes;
    const auto& own = boxes[targeting.box(target)];
    auto rect = own.visual_bounds(); // Moves with each offset change so outer boxes reveal the adjusted position.
    if (area) {
        const auto content = own.content_box().origin;
        rect = own.transform.bounds({{content.x + area->origin.x, content.y + area->origin.y}, area->size});
    }
    std::vector<ScrollUpdate> updates;
    for (auto index = own.parent; index != no_layout_parent; index = boxes[index].parent) {
        const auto& box = boxes[index];
        if (!box.scroll) continue;
        const auto viewport = box.visual_padding_box();
        const auto limit = box.scroll_limit();
        auto offset = box.scroll->offset;
        const StickyBoxes sticky(input, targeting, index, targeting.box(target));
        // Vertically first: a header row that covers the target there is no longer beside it.
        for (const bool horizontal : {false, true}) {
            Span span{along(rect.origin, horizontal), along(rect.size, horizontal), along(viewport.origin, horizontal),
                      along(viewport.size, horizontal)};
            reveal(horizontal ? offset.x : offset.y, span, along(limit, horizontal),
                   horizontal ? box.transform.a : box.transform.d, sticky, horizontal, along(rect.origin, !horizontal),
                   along(rect.size, !horizontal));
            (horizontal ? rect.origin.x : rect.origin.y) = span.start;
        }
        if (offset != box.scroll->offset) updates.push_back({box.node, offset});
    }
    return {std::move(updates), {}};
}

} // namespace

Result<ScrollRouteResult> route_scroll(const HitTestInput& input, const Scroll& scroll) {
    auto errors = validate(input);
    detail::Checker check(errors);
    check.point(scroll.position, "/position");
    check.point(scroll.delta, "/delta");
    if (!errors.empty()) return {std::nullopt, std::move(errors)};

    const detail::Targeting targeting(input);
    ScrollRouteResult result;
    result.target = targeting.hit(scroll.position);
    result.remaining = scroll.delta;
    if (!result.target) return {std::move(result), {}};
    const auto& boxes = input.layout->boxes;
    for (auto index = targeting.box(*result.target); index != no_layout_parent; index = boxes[index].parent) {
        const auto& box = boxes[index];
        if (!box.scroll || !targeting.eligible(index)) continue;
        if (result.remaining.x == 0 && result.remaining.y == 0) break;
        const auto limit = box.scroll_limit();
        auto offset = box.scroll->offset;
        const Point scale{box.transform.a, box.transform.d};
        result.remaining.x = float(consume(offset.x, double(result.remaining.x) / scale.x, limit.x) * scale.x);
        result.remaining.y = float(consume(offset.y, double(result.remaining.y) / scale.y, limit.y) * scale.y);
        if (offset != box.scroll->offset) result.updates.push_back({box.node, offset});
    }
    return {std::move(result), {}};
}

Result<std::vector<ScrollUpdate>> scroll_into_view(const HitTestInput& input, NodeHandle target) {
    return reveal_target(input, target, nullptr);
}

Result<std::vector<ScrollUpdate>> scroll_into_view(const HitTestInput& input, NodeHandle target, const Rect& area) {
    return reveal_target(input, target, &area);
}

} // namespace kumihimo
