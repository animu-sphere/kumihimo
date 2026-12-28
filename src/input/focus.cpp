#include <kumihimo/input/focus.hpp>
#include "../detail/checks.hpp"
#include "../detail/layout_snapshot.hpp"
#include "../detail/targeting.hpp"
#include "../detail/collection.hpp"
#include <algorithm>
#include <iterator>
#include <tuple>
#include <type_traits>
#include <utility>

namespace kumihimo {
namespace {

bool is_command(const InputEvent& event) {
    if (const auto* key = std::get_if<KeyDown>(&event.data))
        return (key->key == Key::home || key->key == Key::end) && !key->modifiers.shift && !key->modifiers.control &&
               !key->modifiers.alt && !key->modifiers.super;
    return std::holds_alternative<FocusNext>(event.data) || std::holds_alternative<FocusPrevious>(event.data) ||
           std::holds_alternative<Navigate>(event.data) || std::holds_alternative<Activate>(event.data) ||
           std::holds_alternative<Cancel>(event.data);
}

std::uint32_t collection_owner(const HitTestInput& input, std::uint32_t box) {
    while (box != no_layout_parent) {
        const auto role = detail::collection_role(*input.tree->get(input.layout->boxes[box].node));
        if (detail::collection_owner_role(role)) return box;
        box = input.layout->boxes[box].parent;
    }
    return no_layout_parent;
}

bool navigate_collection(const HitTestInput& input, const detail::Targeting& targeting,
                         const std::vector<std::uint32_t>& candidates, const InputEvent& event,
                         std::optional<NodeHandle>& focused, std::vector<ActionRequest>& actions) {
    if (!focused) return false;
    const auto& boxes = input.layout->boxes;
    const auto from = targeting.box(*focused);
    const auto& node = *input.tree->get(*focused);
    const auto role = detail::collection_role(node);
    if (!detail::collection_item(role)) return false;
    const auto owner = collection_owner(input, from);
    if (owner == no_layout_parent) return false;
    std::vector<std::uint32_t> items;
    for (const auto candidate : candidates)
        if (detail::collection_item(detail::collection_role(*input.tree->get(boxes[candidate].node))) &&
            collection_owner(input, candidate) == owner)
            items.push_back(candidate);
    const auto at = std::find(items.begin(), items.end(), from);
    if (at == items.end()) return false;
    if (detail::roving_item(role)) {
        // Arrows move through the group, wrapping, and selection follows focus. Tabs use only
        // Left/Right; Up/Down leave a tab to ordinary geometric movement, for example into its panel.
        auto target = at;
        if (const auto* key = std::get_if<KeyDown>(&event.data))
            target = key->key == Key::home ? items.begin() : std::prev(items.end());
        else if (const auto direction = std::get<Navigate>(event.data).direction;
                 role == "tab" && (direction == Direction::up || direction == Direction::down))
            return false;
        else if (direction == Direction::up || direction == Direction::left)
            target = at == items.begin() ? std::prev(items.end()) : std::prev(at);
        else
            target = std::next(at) == items.end() ? items.begin() : std::next(at);
        if (target == at) return true;
        focused = boxes[*target].node;
        const auto& option = *input.tree->get(*focused);
        if (const auto action = option.events.find("activate"); action != option.events.end())
            actions.push_back({"activate", action->second, *focused});
        return true;
    }
    if (const auto* key = std::get_if<KeyDown>(&event.data)) {
        focused = boxes[key->key == Key::home ? items.front() : items.back()].node;
        return true;
    }
    const auto direction = std::get<Navigate>(event.data).direction;
    if (direction == Direction::up || direction == Direction::down) {
        if (direction == Direction::up && at != items.begin()) focused = boxes[*std::prev(at)].node;
        if (direction == Direction::down && std::next(at) != items.end()) focused = boxes[*std::next(at)].node;
        if (detail::menu_item(role)) {
            if (direction == Direction::up && at == items.begin()) focused = boxes[items.back()].node;
            if (direction == Direction::down && std::next(at) == items.end()) focused = boxes[items.front()].node;
        }
    } else if (role == "tree_item") {
        const auto* expanded = effective_property(node, property_names::expanded);
        const bool open = expanded && std::get<bool>(*expanded);
        const auto binding = direction == Direction::left ? "collapse" : "expand";
        if (expanded && ((direction == Direction::left && open) || (direction == Direction::right && !open))) {
            if (const auto action = node.events.find(binding); action != node.events.end())
                actions.push_back({binding, action->second, *focused});
        } else if (direction == Direction::left) {
            if (const auto* parent = effective_property(node, property_names::tree_parent)) {
                const auto handle = *input.tree->find(std::get<NodeReference>(*parent).id);
                const auto box = targeting.box(handle);
                if (box != no_layout_parent && targeting.focusable(box)) focused = handle;
            }
        } else if (open) {
            for (const auto child : items) {
                const auto* parent =
                    effective_property(*input.tree->get(boxes[child].node), property_names::tree_parent);
                if (parent && std::get<NodeReference>(*parent).id == node.id) {
                    focused = boxes[child].node;
                    break;
                }
            }
        }
    }
    return true;
}

// The nearest toolbar or menu bar ancestor of a focusable control, or no_layout_parent. A menu bar's
// triggers move like toolbar controls.
std::uint32_t toolbar_owner(const HitTestInput& input, std::uint32_t box) {
    for (box = input.layout->boxes[box].parent; box != no_layout_parent; box = input.layout->boxes[box].parent)
        if (const auto role = detail::collection_role(*input.tree->get(input.layout->boxes[box].node));
            role == "toolbar" || role == "menu_bar")
            return box;
    return no_layout_parent;
}

// Left/Right and Home/End move focus among one toolbar's eligible controls in preorder, wrapping,
// without requesting any action. Up/Down keep ordinary geometric movement.
bool navigate_toolbar(const HitTestInput& input, const detail::Targeting& targeting,
                      const std::vector<std::uint32_t>& candidates, const InputEvent& event,
                      std::optional<NodeHandle>& focused) {
    if (!focused) return false;
    const auto from = targeting.box(*focused);
    if (from == no_layout_parent) return false;
    const auto owner = toolbar_owner(input, from);
    if (owner == no_layout_parent) return false;
    std::vector<std::uint32_t> controls;
    for (const auto candidate : candidates)
        if (toolbar_owner(input, candidate) == owner) controls.push_back(candidate);
    const auto at = std::find(controls.begin(), controls.end(), from);
    if (at == controls.end()) return false;
    auto target = at;
    if (const auto* key = std::get_if<KeyDown>(&event.data))
        target = key->key == Key::home ? controls.begin() : std::prev(controls.end());
    else if (const auto direction = std::get<Navigate>(event.data).direction; direction == Direction::left)
        target = at == controls.begin() ? std::prev(controls.end()) : std::prev(at);
    else if (direction == Direction::right)
        target = std::next(at) == controls.end() ? controls.begin() : std::next(at);
    else
        return false;
    focused = input.layout->boxes[*target].node;
    return true;
}

// Geometry-based movement between border boxes. A candidate must lie wholly beyond the focused box's
// edge in the direction (touching allowed). Lower (unaligned, edge distance, orthogonal gap, preorder)
// wins, so boxes whose orthogonal projections overlap are preferred. There is no wrapping. With `within`, only aligned
// boxes inside that box are candidates.
std::optional<std::uint32_t> neighbor(const LayoutResult& layout, const std::vector<std::uint32_t>& candidates,
                                      std::uint32_t from, Direction direction,
                                      std::uint32_t within = no_layout_parent) {
    const auto inside = [&](std::uint32_t box) {
        while (box != no_layout_parent && box != within) box = layout.boxes[box].parent;
        return box == within;
    };
    struct Span {
        double start, end;
    };
    const auto horizontal = [](const Rect& r) {
        return Span{r.origin.x, static_cast<double>(r.origin.x) + r.size.width};
    };
    const auto vertical = [](const Rect& r) {
        return Span{r.origin.y, static_cast<double>(r.origin.y) + r.size.height};
    };
    const auto current = layout.boxes[from].visual_bounds();
    const bool along_x = direction == Direction::left || direction == Direction::right;
    const auto main = along_x ? horizontal(current) : vertical(current);
    const auto cross = along_x ? vertical(current) : horizontal(current);
    std::optional<std::tuple<bool, double, double, std::uint32_t>> best;
    for (const auto index : candidates) {
        if (index == from) continue;
        const auto rect = layout.boxes[index].visual_bounds();
        const auto main_other = along_x ? horizontal(rect) : vertical(rect);
        const auto cross_other = along_x ? vertical(rect) : horizontal(rect);
        const double distance = direction == Direction::right || direction == Direction::down
                                    ? main_other.start - main.end
                                    : main.start - main_other.end;
        if (distance < 0) continue;
        const bool aligned = cross_other.start < cross.end && cross.start < cross_other.end;
        if (within != no_layout_parent && (!aligned || !inside(index))) continue;
        const double gap = std::max({0.0, cross_other.start - cross.end, cross.start - cross_other.end});
        const std::tuple score{!aligned, distance, gap, index};
        if (!best || score < *best) best = score;
    }
    if (!best) return {};
    return std::get<3>(*best);
}

// Movement goes on inside each scroll box around the focused control, innermost first, while a control lies straight
// ahead in it, in view or not, before it goes to a nearer one beside the scroll box.
std::optional<std::uint32_t> neighbor_through_scrolls(const LayoutResult& layout,
                                                      const std::vector<std::uint32_t>& candidates, std::uint32_t from,
                                                      Direction direction) {
    for (auto box = layout.boxes[from].parent; box != no_layout_parent; box = layout.boxes[box].parent)
        if (layout.boxes[box].scroll)
            if (const auto next = neighbor(layout, candidates, from, direction, box)) return next;
    return neighbor(layout, candidates, from, direction);
}

// Navigate::leave_groups: a direction moves inside the focused control's group only to what lies there. Returns
// false when nothing does, with the group's members taken out of the candidates so that geometric movement
// continues outside it. Reaching a radio chooses nothing, so passing through a group keeps its value; Activate
// chooses. A tab only shows its panel, so reaching one selects it as an arrow does. Menus and open option lists
// keep their own rules: Cancel leaves them.
bool navigate_or_leave(const HitTestInput& input, const detail::Targeting& targeting,
                       std::vector<std::uint32_t>& candidates, const InputEvent& event,
                       std::optional<NodeHandle>& focused, std::vector<ActionRequest>& actions) {
    const auto from = focused ? targeting.box(*focused) : no_layout_parent;
    if (from == no_layout_parent) return false;
    const auto& boxes = input.layout->boxes;
    const auto role = detail::collection_role(*input.tree->get(*focused));
    const bool row = role == "list_item" || role == "tree_item";
    const bool roving = detail::roving_item(role);
    if (detail::collection_item(role) && !row && !roving)
        return navigate_collection(input, targeting, candidates, event, focused, actions);
    const auto owner = row || roving ? collection_owner(input, from) : toolbar_owner(input, from);
    if (owner == no_layout_parent) return false;
    if (detail::collection_role(*input.tree->get(boxes[owner].node)) == "menu_bar")
        return navigate_toolbar(input, targeting, candidates, event, focused);
    const auto member = [&](std::uint32_t box) {
        if (!row && !roving) return toolbar_owner(input, box) == owner;
        return detail::collection_item(detail::collection_role(*input.tree->get(boxes[box].node))) &&
               collection_owner(input, box) == owner;
    };
    const auto direction = std::get<Navigate>(event.data).direction;
    if (row) {
        const auto start = focused;
        (void)navigate_collection(input, targeting, candidates, event, focused, actions);
        if (focused != start || !actions.empty()) return true;
    } else {
        std::vector<std::uint32_t> members;
        std::copy_if(candidates.begin(), candidates.end(), std::back_inserter(members), member);
        if (const auto next = neighbor(*input.layout, members, from, direction)) {
            focused = boxes[*next].node;
            const auto& node = *input.tree->get(*focused);
            if (const auto action = node.events.find("activate"); role == "tab" && action != node.events.end())
                actions.push_back({"activate", action->second, *focused});
            return true;
        }
    }
    std::erase_if(candidates, member);
    return false;
}

// Sequential focus enters each roving group once. Radio groups and tab lists enter at their selected
// focusable item, else their first one; toolbars and the resize handles of a table's header at their first
// focusable control. The focused node's
// own group contributes no stop, so Tab and Shift+Tab leave the group.
std::vector<std::uint32_t> tab_stops(const HitTestInput& input, const std::vector<std::uint32_t>& candidates,
                                     std::optional<NodeHandle> focused, const detail::Targeting& targeting) {
    const auto& boxes = input.layout->boxes;
    const auto group = [&](std::uint32_t box) {
        if (detail::roving_item(detail::collection_role(*input.tree->get(boxes[box].node))))
            return collection_owner(input, box);
        const auto toolbar = toolbar_owner(input, box);
        // The header row, which is the parent of the handle's column header.
        if (toolbar == no_layout_parent && targeting.column_handle(box)) return boxes[boxes[box].parent].parent;
        return toolbar;
    };
    const auto from = focused ? targeting.box(*focused) : no_layout_parent;
    const auto current = from != no_layout_parent ? group(from) : no_layout_parent;
    std::vector<std::uint32_t> owners(candidates.size());
    std::vector<std::pair<std::uint32_t, std::uint32_t>> entries; // Group owner, entry candidate.
    for (std::size_t i = 0; i < candidates.size(); ++i) {
        const auto candidate = candidates[i];
        const auto owner = owners[i] = group(candidate);
        if (owner == no_layout_parent) continue;
        const auto& node = *input.tree->get(boxes[candidate].node);
        const auto* selected = effective_property(node, property_names::selected);
        // Toggles inside a toolbar also carry `selected`; only roving items enter at their selection.
        const bool checked =
            detail::roving_item(detail::collection_role(node)) && selected && std::get<bool>(*selected);
        const auto found =
            std::find_if(entries.begin(), entries.end(), [&](const auto& e) { return e.first == owner; });
        if (found == entries.end())
            entries.emplace_back(owner, candidate);
        else if (checked)
            found->second = candidate;
    }
    std::vector<std::uint32_t> result;
    for (std::size_t i = 0; i < candidates.size(); ++i) {
        const auto candidate = candidates[i];
        if (const auto owner = owners[i]; owner != no_layout_parent) {
            const auto entry =
                std::find_if(entries.begin(), entries.end(), [&](const auto& e) { return e.first == owner; });
            if (owner == current || entry->second != candidate) continue;
        }
        result.push_back(candidate);
    }
    return result;
}

// Layout box indices of focusable nodes, in tree preorder: a layer's controls follow its declaration, wherever
// it is presented.
std::vector<std::uint32_t> candidates(const detail::Targeting& targeting) {
    std::vector<std::uint32_t> result;
    for (const auto i : targeting.logical_order()) {
        if (targeting.focusable(i)) result.push_back(i);
    }
    return result;
}

struct Reconciled {
    std::optional<NodeHandle> focused;
    bool moved = false; // Stored focus was lost or moved to another node.
};

// The anchor is the stored focus in the same tree, or the node with the stored author ID in a
// replacement tree. An ineligible anchor moves focus to the nearest following focusable node in
// preorder, else the nearest preceding one. A replacement tree without the anchor recovers in its place:
// after the nearest stored preceding neighbor present in the new tree, else before the nearest stored
// following one, by the same rule; without either, focus clears.
Reconciled reconcile(const HitTestInput& input, const detail::Targeting& targeting,
                     const std::vector<std::uint32_t>& candidates, std::optional<NodeHandle> focused,
                     const std::optional<std::string>& id, const std::vector<std::string>& preceding,
                     const std::vector<std::string>& following, std::uint64_t tree) {
    if (!focused) return {};
    const auto& boxes = input.layout->boxes;
    // The first candidate at or after a preorder position, else the last candidate.
    const auto from = [&](std::uint32_t position) -> Reconciled {
        const auto at = std::find_if(candidates.begin(), candidates.end(),
                                     [&](std::uint32_t index) { return boxes[index].node.index >= position; });
        if (at != candidates.end()) return {boxes[*at].node, true};
        if (!candidates.empty()) return {boxes[candidates.back()].node, true};
        return {std::nullopt, true};
    };
    std::optional<NodeHandle> anchor;
    if (tree == input.tree->root().tree)
        anchor = focused;
    else if (id)
        anchor = input.tree->find(*id);
    if (!anchor) {
        for (const auto& neighbor : preceding)
            if (const auto node = input.tree->find(neighbor)) return from(node->index + 1);
        for (const auto& neighbor : following)
            if (const auto node = input.tree->find(neighbor)) return from(node->index);
        return {std::nullopt, true};
    }
    const auto box = targeting.box(*anchor);
    if (box != no_layout_parent && targeting.focusable(box)) return {anchor, false};
    if (detail::collection_role(*input.tree->get(*anchor)) == "tree_item") {
        auto parent = effective_property(*input.tree->get(*anchor), property_names::tree_parent);
        while (parent) {
            const auto handle = *input.tree->find(std::get<NodeReference>(*parent).id);
            const auto candidate = targeting.box(handle);
            if (candidate != no_layout_parent && targeting.focusable(candidate)) return {handle, true};
            parent = effective_property(*input.tree->get(handle), property_names::tree_parent);
        }
    }
    return from(anchor->index + 1);
}

} // namespace

Result<FocusDispatchResult> FocusDispatcher::refresh(const HitTestInput& input) {
    auto errors = validate(input);
    if (!errors.empty()) return {std::nullopt, std::move(errors)};
    const detail::Targeting targeting(input);
    const auto focusable = candidates(targeting);
    const auto focused = reconcile(input, targeting, focusable, focused_, id_, preceding_, following_, tree_).focused;
    store(input, focusable, focused);
    return {FocusDispatchResult{focused, {}}, {}};
}

Result<FocusDispatchResult> FocusDispatcher::focus(const HitTestInput& input, NodeHandle target) {
    auto errors = validate(input);
    if (!errors.empty()) return {std::nullopt, std::move(errors)};
    detail::Checker check(errors);
    const detail::Targeting targeting(input);
    if (!input.tree->get(target)) {
        check.error("stale_target", "/target",
                    "Resolve the target again in the current snapshot; this handle belongs to another tree.");
        return {std::nullopt, std::move(errors)};
    }
    const auto box = targeting.box(target);
    if (box == no_layout_parent || !input.layout->boxes[box].visible)
        check.error("hidden_target", "/target", "The target is display-none or hidden and cannot take focus.");
    else if (!targeting.in_scope(box))
        check.error("modal_target", "/target", "Focus a control inside the active Modal, or close it first.");
    else if (!targeting.eligible(target))
        check.error("disabled_target", "/target", "The target or an ancestor is disabled.");
    else if (!targeting.focusable(box))
        check.error("not_focusable", "/target", "Set the target's focusable property to true.");
    if (!errors.empty()) return {std::nullopt, std::move(errors)};
    store(input, candidates(targeting), target);
    return {FocusDispatchResult{target, {}}, {}};
}

Result<FocusDispatchResult> FocusDispatcher::dispatch(const HitTestInput& input, const InputEvent& event) {
    auto errors = validate(input);
    auto event_errors = validate(event);
    errors.insert(errors.end(), event_errors.begin(), event_errors.end());
    detail::Checker check(errors);
    if (!is_command(event))
        check.error("unsupported_event", "/event",
                    "Use focus next/previous, navigate, activate, cancel, or unmodified Home/End.");
    if (timestamp_ && event.timestamp < *timestamp_)
        check.error("event_order", "/timestamp", "Send non-decreasing timestamps within this dispatcher's stream.");
    if (!errors.empty()) return {std::nullopt, std::move(errors)};

    const detail::Targeting targeting(input);
    const auto focusable = candidates(targeting);
    const auto& boxes = input.layout->boxes;
    const auto reconciled = reconcile(input, targeting, focusable, focused_, id_, preceding_, following_, tree_);
    auto focused = reconciled.focused;
    std::vector<ActionRequest> actions;
    const auto request = [&](std::optional<NodeHandle> origin, const char* binding) {
        if (const auto owner = targeting.binding_owner(origin, binding))
            actions.push_back({binding, input.tree->get(*owner)->events.find(binding)->second, *owner});
    };
    if (!reconciled.moved)
        std::visit(
            [&](const auto& data) {
                using T = std::decay_t<decltype(data)>;
                if constexpr (std::is_same_v<T, FocusNext>) {
                    const auto stops = tab_stops(input, focusable, focused, targeting);
                    if (stops.empty()) return;
                    const auto next =
                        !focused ? stops.end() : std::find_if(stops.begin(), stops.end(), [&](std::uint32_t index) {
                            return boxes[index].node.index > focused->index;
                        });
                    focused = boxes[next == stops.end() ? stops.front() : *next].node;
                } else if constexpr (std::is_same_v<T, FocusPrevious>) {
                    const auto stops = tab_stops(input, focusable, focused, targeting);
                    if (stops.empty()) return;
                    const auto previous =
                        !focused ? stops.rend() : std::find_if(stops.rbegin(), stops.rend(), [&](std::uint32_t index) {
                            return boxes[index].node.index < focused->index;
                        });
                    focused = boxes[previous == stops.rend() ? stops.back() : *previous].node;
                } else if constexpr (std::is_same_v<T, Navigate>) {
                    auto reachable = focusable;
                    if (data.leave_groups) {
                        if (navigate_or_leave(input, targeting, reachable, event, focused, actions)) return;
                    } else if (navigate_collection(input, targeting, focusable, event, focused, actions) ||
                               navigate_toolbar(input, targeting, focusable, event, focused)) {
                        return;
                    }
                    if (!focused) {
                        // A direction without focus starts at a control rather than at what resizes a column.
                        const auto first = std::ranges::find_if_not(
                            focusable, [&](std::uint32_t box) { return targeting.column_handle(box); });
                        if (first != focusable.end())
                            focused = boxes[*first].node;
                        else if (!focusable.empty())
                            focused = boxes[focusable.front()].node;
                    } else if (const auto next = neighbor_through_scrolls(*input.layout, reachable,
                                                                          targeting.box(*focused), data.direction)) {
                        focused = boxes[*next].node;
                    }
                } else if constexpr (std::is_same_v<T, KeyDown>) {
                    if (!navigate_collection(input, targeting, focusable, event, focused, actions))
                        (void)navigate_toolbar(input, targeting, focusable, event, focused);
                } else if constexpr (std::is_same_v<T, Activate>) {
                    request(focused, "activate");
                } else if constexpr (std::is_same_v<T, Cancel>) {
                    request(focused ? focused : input.tree->root(), "cancel");
                }
            },
            event.data);
    store(input, focusable, focused);
    timestamp_ = event.timestamp;
    return {FocusDispatchResult{focused, std::move(actions)}, {}};
}

void FocusDispatcher::store(const HitTestInput& input, const std::vector<std::uint32_t>& candidates,
                            std::optional<NodeHandle> focused) {
    std::vector<std::string> preceding, following;
    if (focused) {
        for (const auto index : candidates) {
            const auto node = input.layout->boxes[index].node;
            if (node == *focused) continue;
            if (const auto& id = input.tree->get(node)->id)
                (node.index < focused->index ? preceding : following).push_back(*id);
        }
        std::reverse(preceding.begin(), preceding.end());
    }
    id_ = focused ? input.tree->get(*focused)->id : std::nullopt;
    focused_ = focused;
    preceding_ = std::move(preceding);
    following_ = std::move(following);
    tree_ = input.tree->root().tree;
}

void FocusDispatcher::reset() noexcept {
    focused_.reset();
    id_.reset();
    preceding_.clear();
    following_.clear();
    tree_ = 0;
    timestamp_.reset();
}

} // namespace kumihimo
