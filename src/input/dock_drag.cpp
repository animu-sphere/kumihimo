#include <kumihimo/input/dock_drag.hpp>
#include "../detail/drag_input.hpp"
#include "../detail/targeting.hpp"
#include <algorithm>
#include <cmath>

namespace kumihimo {
namespace {

bool finite(Point point) { return std::isfinite(point.x) && std::isfinite(point.y); }

std::vector<Diagnostic> input_errors(const HitTestInput& input, std::string_view id, const DockLayout& layout,
                                     float handle_size) {
    auto errors = validate(input);
    if (id.empty())
        errors.push_back({"invalid_identifier", Severity::error, "/id", "Supply a nonempty stable author ID."});
    if (!std::isfinite(handle_size) || handle_size <= 0)
        errors.push_back(
            {"dock_drag_options", Severity::error, "/handle_size", "Supply a finite positive split handle size."});
    auto layout_errors = validate(layout);
    errors.insert(errors.end(), layout_errors.begin(), layout_errors.end());
    return errors;
}

// Whether move_panel accepts the placement for this panel and stack.
bool accepted(const DockLayout& layout, std::string_view panel, const DockNode& stack, DockPlacement placement) {
    const auto source = dock_panel_stack(layout, panel);
    if (!source || !dock_panel_open(layout, panel) || !stack.displayed()) return false;
    if (*source != stack.key) return true;
    return placement != DockPlacement::center && stack.open_panels().size() > 1;
}

struct Geometry {
    const LayoutBox& dock;
    const detail::Targeting& targeting;
    const HitTestInput& input;
};

std::optional<DockDropTarget> preview(const Geometry& geometry, const std::string& id, const DockLayout& layout,
                                      std::string_view panel, const DockNode& stack, DockPlacement placement,
                                      float handle) {
    if (!accepted(layout, panel, stack, placement)) return {};
    const auto node = geometry.input.tree->find(id + "-stack-" + stack.key);
    if (!node || !geometry.targeting.eligible(*node)) return {};
    auto box = geometry.input.layout->boxes[geometry.targeting.box(*node)].visual_bounds();
    const auto origin = geometry.dock.visual_padding_box().origin;
    const Point scale{geometry.dock.transform.a, geometry.dock.transform.d};
    box.origin = {(box.origin.x - origin.x) / scale.x, (box.origin.y - origin.y) / scale.y};
    box.size = {box.size.width / scale.x, box.size.height / scale.y};
    DockDropTarget target{stack.key, placement, box, 0};
    const bool horizontal = placement == DockPlacement::left || placement == DockPlacement::right;
    const float extent = horizontal ? box.size.width : box.size.height;
    const float half = std::max(0.f, (extent - handle) / 2);
    if (placement == DockPlacement::center) return target;
    target.size = half;
    auto& area = target.indicator;
    if (horizontal) {
        if (placement == DockPlacement::right) area.origin.x += extent - half;
        area.size.width = half;
    } else {
        if (placement == DockPlacement::bottom) area.origin.y += extent - half;
        area.size.height = half;
    }
    return target;
}

const LayoutBox* dock_box(const HitTestInput& input, const detail::Targeting& targeting, const std::string& id) {
    const auto root = input.tree->find(id);
    if (!root || !targeting.eligible(*root)) return {};
    return &input.layout->boxes[targeting.box(*root)];
}

std::optional<DockDropTarget> target_at(const HitTestInput& input, const detail::Targeting& targeting,
                                        const std::string& id, const DockLayout& layout, std::string_view panel,
                                        Point position, float handle) {
    const auto* dock = dock_box(input, targeting, id);
    if (!dock) return {};
    const Geometry geometry{*dock, targeting, input};
    for (const auto* stack : dock_stacks(layout)) {
        const auto node = input.tree->find(id + "-stack-" + stack->key);
        if (!node || !targeting.eligible(*node)) continue;
        const auto& box = input.layout->boxes[targeting.box(*node)];
        const auto visible = box.visible_bounds();
        if (!detail::inside(visible, position)) continue;
        auto placement = DockPlacement::center;
        // The bar that holds the tabs and the close button, or the tabs alone.
        auto list = input.tree->find(id + "-stack-" + stack->key + "-bar");
        if (!list) list = input.tree->find(id + "-stack-" + stack->key + "-list");
        const bool over_tabs = list && targeting.eligible(*list) &&
                               detail::inside(input.layout->boxes[targeting.box(*list)].visible_bounds(), position);
        if (!over_tabs) {
            const auto area = box.visual_bounds();
            const double width = std::max(1.f, area.size.width), height = std::max(1.f, area.size.height);
            const std::pair<double, DockPlacement> edges[] = {
                {(position.x - area.origin.x) / width, DockPlacement::left},
                {(area.origin.x + area.size.width - position.x) / width, DockPlacement::right},
                {(position.y - area.origin.y) / height, DockPlacement::top},
                {(area.origin.y + area.size.height - position.y) / height, DockPlacement::bottom}};
            const auto nearest = std::min_element(std::begin(edges), std::end(edges),
                                                  [](const auto& a, const auto& b) { return a.first < b.first; });
            if (nearest->first < 0.25) placement = nearest->second;
        }
        if (auto found = preview(geometry, id, layout, panel, *stack, placement, handle)) return found;
        if (placement != DockPlacement::center)
            return preview(geometry, id, layout, panel, *stack, DockPlacement::center, handle);
        return {};
    }
    return {};
}

// The panel whose tab holds the press, if it landed on an eligible tab of this DockSpace.
std::optional<std::string> pressed_tab(const HitTestInput& input, const detail::Targeting& targeting,
                                       const std::string& id, const DockLayout& layout, Point position) {
    const auto hit = targeting.hit(position);
    if (!hit) return {};
    const auto& boxes = input.layout->boxes;
    for (const auto* stack : dock_stacks(layout))
        for (const auto& panel : stack->panels) {
            const auto tab = input.tree->find(id + "-stack-" + stack->key + "-tab-" + panel);
            if (!tab || !targeting.eligible(*tab)) continue;
            for (auto at = targeting.box(*hit); at != no_layout_parent; at = boxes[at].parent)
                if (boxes[at].node == *tab) return panel;
        }
    return {};
}

std::optional<NodeHandle> dragged_tab(const HitTestInput& input, const std::string& id, const DockLayout& layout,
                                      const std::string& panel) {
    const auto stack = dock_panel_stack(layout, panel);
    if (!stack) return {};
    return input.tree->find(id + "-stack-" + *stack + "-tab-" + panel);
}

std::vector<Diagnostic> option_errors(const DockDragOptions& options) {
    if (std::isfinite(options.threshold) && options.threshold >= 0) return {};
    return {{"dock_drag_options", Severity::error, "/threshold", "Supply a finite nonnegative drag threshold."}};
}

} // namespace

Result<std::optional<DockDropTarget>> dock_drop_preview(const HitTestInput& input, std::string_view id,
                                                        const DockLayout& layout, std::string_view panel,
                                                        std::string_view stack, DockPlacement placement,
                                                        float handle_size) {
    auto errors = input_errors(input, id, layout, handle_size);
    if (!errors.empty()) return {std::nullopt, std::move(errors)};
    const std::string name(id);
    const detail::Targeting targeting(input);
    const auto* dock = dock_box(input, targeting, name);
    const auto* node = find_dock_node(layout, stack);
    if (!dock || !node || node->split()) return {std::optional<DockDropTarget>{}, {}};
    return {preview({*dock, targeting, input}, name, layout, panel, *node, placement, handle_size), {}};
}

Result<std::optional<DockDropTarget>> dock_drop_target(const HitTestInput& input, std::string_view id,
                                                       const DockLayout& layout, std::string_view panel, Point position,
                                                       float handle_size) {
    auto errors = input_errors(input, id, layout, handle_size);
    if (!finite(position))
        errors.push_back({"invalid_position", Severity::error, "/position", "Supply a finite root-logical position."});
    if (!errors.empty()) return {std::nullopt, std::move(errors)};
    const detail::Targeting targeting(input);
    return {target_at(input, targeting, std::string(id), layout, panel, position, handle_size), {}};
}

Result<DockDragDispatchResult> DockDragDispatcher::refresh(const HitTestInput& input, const DockLayout& layout) {
    auto errors = input_errors(input, id_, layout, options_.handle_size);
    auto options = option_errors(options_);
    errors.insert(errors.end(), options.begin(), options.end());
    if (!errors.empty()) return {std::nullopt, std::move(errors)};
    DockDragDispatchResult result;
    if (!drag_) return {result, {}};
    const detail::Targeting targeting(input);
    const auto tab = dragged_tab(input, id_, layout, drag_->panel);
    if (!tab || !targeting.eligible(*tab) || !dock_box(input, targeting, id_)) {
        result.ended = result.canceled = drag_->dragging;
        reset();
        return {result, {}};
    }
    if (drag_->dragging) {
        result.panel = drag_->panel;
        result.position = drag_->position;
        result.target = target_at(input, targeting, id_, layout, drag_->panel, drag_->position, options_.handle_size);
    }
    return {result, {}};
}

Result<DockDragDispatchResult> DockDragDispatcher::dispatch(const HitTestInput& input, const DockLayout& layout,
                                                            const InputEvent& event) {
    auto errors = validate(event);
    if (!errors.empty()) return {std::nullopt, std::move(errors)};
    // A replacement may already have removed the DockSpace or the dragged tab.
    auto refreshed = refresh(input, layout);
    if (!refreshed) return refreshed;
    DockDragDispatchResult result;
    result.ended = refreshed.value->ended;
    result.canceled = refreshed.value->canceled;
    const detail::Targeting targeting(input);
    const auto dragging_result = [&](Point position) {
        drag_->position = position;
        result.consumed = true;
        result.panel = drag_->panel;
        result.position = position;
        result.target = target_at(input, targeting, id_, layout, drag_->panel, position, options_.handle_size);
    };
    if (const auto* press = std::get_if<PointerDown>(&event.data)) {
        if (drag_ || press->button != PointerButton::primary) return {result, {}};
        if (auto panel = pressed_tab(input, targeting, id_, layout, press->position))
            drag_ = Drag{press->pointer, std::move(*panel), press->position, press->position};
        return {result, {}};
    }
    if (!drag_) return {result, {}};
    if (const auto* move = std::get_if<PointerMove>(&event.data)) {
        if (move->pointer != drag_->pointer) return {result, {}};
        if (!drag_->dragging) {
            const double dx = static_cast<double>(move->position.x) - drag_->origin.x;
            const double dy = static_cast<double>(move->position.y) - drag_->origin.y;
            if (std::hypot(dx, dy) < options_.threshold) {
                drag_->position = move->position;
                return {result, {}};
            }
            drag_->dragging = result.started = true;
        }
        dragging_result(move->position);
        return {result, {}};
    }
    if (const auto* release = std::get_if<PointerUp>(&event.data)) {
        if (release->pointer != drag_->pointer || release->button != PointerButton::primary) return {result, {}};
        if (drag_->dragging) {
            dragging_result(release->position);
            result.position.reset();
            result.drop = result.target;
            result.ended = true;
            result.canceled = !result.drop;
        }
        reset();
        return {result, {}};
    }
    if (const auto* lost = std::get_if<PointerCancel>(&event.data)) {
        if (lost->pointer != drag_->pointer) return {result, {}};
        result.consumed = result.ended = result.canceled = drag_->dragging;
        if (drag_->dragging) result.panel = drag_->panel;
        reset();
        return {result, {}};
    }
    if (detail::drag_escape(event) || detail::drag_interrupt(event)) {
        // Escape and Cancel belong to a drag; other input continues to ordinary routing.
        result.consumed = drag_->dragging && detail::drag_escape(event);
        result.ended = result.canceled = drag_->dragging;
        if (drag_->dragging) result.panel = drag_->panel;
        reset();
    }
    return {result, {}};
}

} // namespace kumihimo
