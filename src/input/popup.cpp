#include <kumihimo/input/popup.hpp>
#include "../detail/modal.hpp"
#include "../detail/targeting.hpp"
#include <kumihimo/semantics/semantics.hpp>
#include <algorithm>
#include <cmath>

namespace kumihimo {
namespace {

bool cancel(const InputEvent& event) {
    if (std::holds_alternative<Cancel>(event.data)) return true;
    const auto* key = std::get_if<KeyDown>(&event.data);
    return key && key->key == Key::escape && key->modifiers == Modifiers{};
}

// Logical containment: a layer declared inside the popup counts as inside it wherever it is presented.
bool descendant(const HitTestInput& input, NodeHandle node, NodeHandle ancestor) {
    return detail::tree_descendant(*input.tree, node, ancestor);
}

// The first node of a subtree, in tree preorder, that passes `accept` for its box.
template<class Accept>
std::optional<NodeHandle> first_in_subtree(const HitTestInput& input, const detail::Targeting& targeting,
                                           NodeHandle ancestor, Accept accept) {
    const auto end = ancestor.index + detail::subtree_size(*input.tree->get(ancestor));
    for (auto index = ancestor.index; index < end; ++index) {
        const NodeHandle candidate{ancestor.tree, index};
        const auto box = targeting.box(candidate);
        if (box != no_layout_parent && accept(candidate, box)) return candidate;
    }
    return {};
}

std::vector<Diagnostic> event_errors(const HitTestInput& input, const InputEvent& event,
                                     std::optional<std::chrono::microseconds> previous) {
    auto errors = validate(input);
    auto next = validate(event);
    errors.insert(errors.end(), next.begin(), next.end());
    if (previous && event.timestamp < *previous)
        errors.push_back({"event_order", Severity::error, "/timestamp",
                          "Send non-decreasing timestamps within this dispatcher's stream."});
    return errors;
}

std::optional<NodeHandle> anchor_focus(const HitTestInput& input, const std::optional<std::string>& id) {
    const auto node = id ? input.tree->find(*id) : std::nullopt;
    if (!node) return {};
    const detail::Targeting targeting(input);
    const auto at = targeting.box(*node);
    return at != no_layout_parent && targeting.focusable(at) ? node : std::nullopt;
}

void check_focus(std::vector<Diagnostic>& errors, const HitTestInput& input, std::optional<NodeHandle> focused) {
    if (input.tree && focused && !input.tree->get(*focused))
        errors.push_back({"stale_target", Severity::error, "/focused",
                          "Pass the focus handle for the current snapshot, not an expired tree."});
}

void check_id(std::vector<Diagnostic>& errors, const std::string& id) {
    if (id.empty())
        errors.push_back({"invalid_identifier", Severity::error, "/id", "Supply a nonempty stable author ID."});
}

void check_popup(std::vector<Diagnostic>& errors, const HitTestInput& input, const std::string& id) {
    check_id(errors, id);
    if (!input.tree) return;
    const auto node = input.tree->find(id);
    if (node && !detail::popup_anchor(*input.tree->get(*node)))
        errors.push_back({"popup_target", Severity::error, "/id", "Identify a Popup, not an ordinary content node."});
}

void check_menu(std::vector<Diagnostic>& errors, const HitTestInput& input, const std::string& id) {
    check_popup(errors, input, id);
    if (!input.tree) return;
    const auto node = input.tree->find(id);
    if (node && detail::collection_role(*input.tree->get(*node)) != "menu")
        errors.push_back({"menu_target", Severity::error, "/id", "Identify a Menu or ContextMenu."});
}

void check_combobox(std::vector<Diagnostic>& errors, const HitTestInput& input, const std::string& id) {
    check_id(errors, id);
    if (!input.tree) return;
    if (const auto node = input.tree->find(id); node && detail::collection_role(*input.tree->get(*node)) != "combobox")
        errors.push_back({"combobox_target", Severity::error, "/id", "Identify a ComboBox trigger."});
    check_popup(errors, input, id + "-list");
    if (const auto node = input.tree->find(id + "-list");
        node && detail::collection_role(*input.tree->get(*node)) != "listbox")
        errors.push_back({"combobox_target", Severity::error, "/id", "The ComboBox list must be a listbox."});
}

bool sequential(const InputEvent& event) {
    const auto* key = std::get_if<KeyDown>(&event.data);
    return (key && key->key == Key::tab && !key->modifiers.control && !key->modifiers.alt && !key->modifiers.super) ||
           std::holds_alternative<FocusNext>(event.data) || std::holds_alternative<FocusPrevious>(event.data);
}

// Pointer hover over an eligible item of the given role requests its focus.
std::optional<NodeHandle> hovered_item(const HitTestInput& input, const InputEvent& event, NodeHandle popup,
                                       std::string_view role) {
    const auto* move = std::get_if<PointerMove>(&event.data);
    if (!move) return {};
    const detail::Targeting targeting(input);
    const auto owner = targeting.binding_owner(targeting.hit(move->position));
    const auto found = owner ? detail::collection_role(*input.tree->get(*owner)) : std::string_view{};
    if (owner && descendant(input, *owner, popup) &&
        (found == role || (role == "menu_item" && detail::menu_item(found))) &&
        targeting.focusable(targeting.box(*owner)))
        return owner;
    return {};
}

MenuDispatchResult menu_result(const PopupDispatchResult& result) {
    return {result.dismiss, result.consumed, result.focus, {}};
}

} // namespace

PopupDispatchResult PopupDispatcher::update(const HitTestInput& input) {
    PopupDispatchResult result;
    const bool was_open = open_;
    const auto node = input.tree->find(id_);
    const auto* anchor = node ? detail::popup_anchor(*input.tree->get(*node)) : nullptr;
    const detail::Targeting targeting(input);
    const auto at = node ? targeting.box(*node) : no_layout_parent;
    const auto anchor_node = anchor ? input.tree->find(*anchor) : std::nullopt;
    const bool shown = anchor && at != no_layout_parent && targeting.eligible(*node) && anchor_node &&
                       targeting.eligible(*anchor_node);
    if (open_ && (!shown || !anchor_ || *anchor_ != *anchor)) {
        result.focus = anchor_focus(input, anchor_);
        open_ = false;
    }
    if (!shown) {
        result.dismiss = (was_open && !node) || (anchor && input.styles[node->index].display != Display::none);
        return result;
    }
    anchor_ = *anchor;
    if (!open_) {
        // The first eligible descendant in tree preorder, unless a selected listbox option is eligible.
        const auto chosen = first_in_subtree(input, targeting, *node, [&](NodeHandle candidate, std::uint32_t box) {
            if (!targeting.focusable(box)) return false;
            const auto& item = *input.tree->get(candidate);
            const auto* selected = effective_property(item, property_names::selected);
            return detail::collection_role(item) == "option" && selected && std::get<bool>(*selected);
        });
        if (chosen)
            result.focus = chosen;
        else if (!result.focus)
            result.focus = first_in_subtree(input, targeting, *node,
                                            [&](NodeHandle, std::uint32_t box) { return targeting.focusable(box); });
    }
    open_ = true;
    return result;
}

Result<PopupDispatchResult> PopupDispatcher::refresh(const HitTestInput& input) {
    auto errors = validate(input);
    check_popup(errors, input, id_);
    if (!errors.empty()) return {std::nullopt, std::move(errors)};
    return {update(input), {}};
}

Result<PopupDispatchResult> PopupDispatcher::dispatch(const HitTestInput& input, const InputEvent& event) {
    auto errors = event_errors(input, event, timestamp_);
    check_popup(errors, input, id_);
    if (!errors.empty()) return {std::nullopt, std::move(errors)};
    auto result = update(input);
    timestamp_ = event.timestamp;
    if (!open_) return {result, {}};
    bool dismiss = cancel(event);
    if (const auto* press = std::get_if<PointerDown>(&event.data)) {
        const auto target = detail::Targeting(input).hit(press->position);
        const auto popup = *input.tree->find(id_);
        dismiss = !target || !descendant(input, *target, popup);
    }
    if (dismiss) {
        result.dismiss = result.consumed = true;
        result.focus = anchor_focus(input, anchor_);
        // Keep the open transition until the host publishes the closed view.
    }
    return {result, {}};
}

Result<MenuDispatchResult> MenuDispatcher::refresh(const HitTestInput& input) {
    auto errors = validate(input);
    check_menu(errors, input, id_);
    if (!errors.empty()) return {std::nullopt, std::move(errors)};
    auto result = popup_.refresh(input);
    if (!result) return {std::nullopt, std::move(result.diagnostics)};
    return {menu_result(*result.value), {}};
}

Result<MenuDispatchResult> MenuDispatcher::dispatch(const HitTestInput& input, const InputEvent& event,
                                                    std::optional<NodeHandle> focused) {
    auto errors = validate(input);
    check_menu(errors, input, id_);
    check_focus(errors, input, focused);
    if (!errors.empty()) return {std::nullopt, std::move(errors)};
    auto popup = popup_.dispatch(input, event);
    if (!popup) return {std::nullopt, std::move(popup.diagnostics)};
    auto result = menu_result(*popup.value);
    const auto menu = input.tree->find(id_);
    if (!menu) return {result, {}};
    const auto& node = *input.tree->get(*menu);
    const auto* anchor_id = detail::popup_anchor(node);
    const auto anchor = anchor_id ? input.tree->find(*anchor_id) : std::nullopt;
    const detail::Targeting targeting(input);
    const bool shown = targeting.eligible(*menu);
    if (node.properties.contains(property_names::popup_x) && anchor && targeting.eligible(*anchor)) {
        const auto* box = detail::popup_anchor_box(*input.tree, *input.layout, node);
        if (box) {
            if (const auto* press = std::get_if<PointerDown>(&event.data);
                press && press->button == PointerButton::secondary) {
                const auto hit = targeting.hit(press->position);
                if (hit && descendant(input, *hit, *anchor)) result.open_at = press->position;
            }
            if (const auto* key = std::get_if<KeyDown>(&event.data);
                key && key->key == Key::f10 && key->modifiers == Modifiers{true} && !key->repeat && focused &&
                targeting.eligible(*focused) && descendant(input, *focused, *anchor)) {
                const auto visible = box->visible_bounds();
                result.open_at = Point{visible.origin.x, visible.origin.y + visible.size.height};
            }
        }
    }
    if (result.open_at) {
        result.dismiss = false;
        result.consumed = true;
        result.focus = first_in_subtree(input, targeting, *menu,
                                        [&](NodeHandle, std::uint32_t box) { return targeting.focusable(box); });
        return {result, {}};
    }
    if (!shown || result.dismiss) return {result, {}};
    if (sequential(event)) {
        result.dismiss = true;
        result.focus = anchor_focus(input, anchor_id ? std::optional(*anchor_id) : std::nullopt);
        // Publish the closed view before forwarding the sequential focus command.
        result.consumed = false;
    } else if (const auto item = hovered_item(input, event, *menu, "menu_item")) {
        result.focus = item;
    }
    return {result, {}};
}

namespace {

void check_menu_bar(std::vector<Diagnostic>& errors, const HitTestInput& input, const std::string& id) {
    check_id(errors, id);
    if (!input.tree) return;
    if (const auto node = input.tree->find(id); node && detail::collection_role(*input.tree->get(*node)) != "menu_bar")
        errors.push_back({"menu_bar_target", Severity::error, "/id", "Identify a MenuBar."});
}

// One menu of a bar in the snapshot.
struct BarMenu {
    std::string key;
    NodeHandle trigger;
    std::optional<NodeHandle> menu;
    bool usable = false;   // The trigger can take focus.
    bool expanded = false; // The trigger presents its menu as open.
    bool shown = false;    // The popup is displayed and eligible beside its visible trigger.
};

// The bar's triggers in order: its <id>-<key> children with expansion state.
std::vector<BarMenu> bar_menus(const HitTestInput& input, const detail::Targeting& targeting, const std::string& id,
                               NodeHandle bar) {
    std::vector<BarMenu> menus;
    const auto prefix = id + "-";
    for (const auto child : input.tree->children(bar)) {
        const auto& node = *input.tree->get(child);
        const auto found = node.properties.find(property_names::expanded);
        if (!node.id || !node.id->starts_with(prefix) || found == node.properties.end()) continue;
        BarMenu menu{node.id->substr(prefix.size()), child, input.tree->find(*node.id + "-menu")};
        const auto at = targeting.box(child);
        menu.usable = at != no_layout_parent && targeting.focusable(at);
        menu.expanded = std::get<bool>(found->second);
        menu.shown = menu.menu && targeting.box(*menu.menu) != no_layout_parent && targeting.eligible(*menu.menu) &&
                     detail::popup_anchor_box(*input.tree, *input.layout, *input.tree->get(*menu.menu));
        menus.push_back(std::move(menu));
    }
    return menus;
}

std::optional<NodeHandle> first_focusable(const HitTestInput& input, const detail::Targeting& targeting,
                                          NodeHandle ancestor) {
    return first_in_subtree(input, targeting, ancestor,
                            [&](NodeHandle, std::uint32_t box) { return targeting.focusable(box); });
}

std::optional<NodeHandle> focusable_id(const HitTestInput& input, const detail::Targeting& targeting,
                                       const std::optional<std::string>& id) {
    const auto node = id ? input.tree->find(*id) : std::nullopt;
    if (!node) return {};
    const auto at = targeting.box(*node);
    return at != no_layout_parent && targeting.focusable(at) ? node : std::nullopt;
}

// An unmodified arrow key or a logical Navigate command.
std::optional<Direction> arrow(const InputEvent& event) {
    if (const auto* navigate = std::get_if<Navigate>(&event.data)) return navigate->direction;
    const auto* key = std::get_if<KeyDown>(&event.data);
    if (!key || key->modifiers != Modifiers{}) return {};
    switch (key->key) {
        case Key::left:
            return Direction::left;
        case Key::right:
            return Direction::right;
        case Key::up:
            return Direction::up;
        case Key::down:
            return Direction::down;
        default:
            return {};
    }
}

// The submenu items of a shown menu popup: its <popup>-item-<key> menu items with expansion state, each
// opening the popup <popup>-item-<key>-menu.
std::vector<BarMenu> submenu_items(const HitTestInput& input, const detail::Targeting& targeting, NodeHandle popup) {
    std::vector<BarMenu> items;
    const auto& owner = input.tree->get(popup)->id;
    if (!owner) return items;
    const auto prefix = *owner + "-item-";
    for (const auto child : input.tree->children(popup)) {
        const auto& node = *input.tree->get(child);
        const auto found = node.properties.find(property_names::expanded);
        if (detail::collection_role(node) != "menu_item" || !node.id || !node.id->starts_with(prefix) ||
            found == node.properties.end())
            continue;
        BarMenu item{node.id->substr(prefix.size()), child, input.tree->find(*node.id + "-menu")};
        const auto at = targeting.box(child);
        item.usable = at != no_layout_parent && targeting.focusable(at) && node.events.contains("activate");
        item.expanded = std::get<bool>(found->second);
        item.shown = item.menu && targeting.box(*item.menu) != no_layout_parent && targeting.eligible(*item.menu) &&
                     detail::popup_anchor_box(*input.tree, *input.layout, *input.tree->get(*item.menu));
        items.push_back(std::move(item));
    }
    return items;
}

// The open submenus below a shown bar menu, outermost first. `broken` reports a submenu item that presents
// its submenu as open although the item or the submenu can no longer be used.
struct Submenus {
    std::vector<BarMenu> path;
    bool broken = false;
};
Submenus open_submenus(const HitTestInput& input, const detail::Targeting& targeting, NodeHandle menu) {
    Submenus open;
    for (auto popup = menu; open.path.size() < max_document_depth;) {
        std::optional<BarMenu> next;
        for (auto& item : submenu_items(input, targeting, popup)) {
            if (!item.expanded) continue;
            if (!next && item.shown && item.usable)
                next = std::move(item);
            else
                open.broken = true;
        }
        if (!next) break;
        popup = *next->menu;
        open.path.push_back(std::move(*next));
    }
    return open;
}

} // namespace

MenuBarDispatchResult MenuBarDispatcher::update(const HitTestInput& input) {
    MenuBarDispatchResult result;
    const detail::Targeting targeting(input);
    const auto bar = input.tree->find(id_);
    const auto menus = bar ? bar_menus(input, targeting, id_, *bar) : std::vector<BarMenu>{};
    std::optional<std::string> shown;
    for (const auto& menu : menus) {
        if (menu.expanded && menu.shown && menu.usable && !shown)
            shown = menu.key;
        else if (menu.expanded)
            result.dismiss = true; // Its trigger or popup can no longer be used.
    }
    if (!bar && present_ && open_) result.dismiss = true;
    present_ = bar.has_value();
    const auto menu =
        std::find_if(menus.begin(), menus.end(), [&](const BarMenu& entry) { return entry.key == shown; });
    Submenus submenus;
    if (shown) submenus = open_submenus(input, targeting, *menu->menu);
    if (submenus.broken) result.dismiss = true; // An open submenu's item or popup can no longer be used.
    std::vector<std::string> path;
    for (const auto& item : submenus.path) path.push_back(item.key);
    if (shown != open_) {
        if (shown) {
            result.focus = first_focusable(input, targeting, *menu->menu);
        } else {
            const auto trigger = focusable_id(input, targeting, id_ + "-" + *open_);
            const auto origin = focusable_id(input, targeting, origin_);
            result.focus = to_trigger_ ? (trigger ? trigger : origin) : (origin ? origin : trigger);
        }
        to_trigger_ = false;
        quiet_ = false;
    } else if (shown && path != path_) {
        // Opening a submenu from the keyboard focuses its first item; closing one focuses its item. A change
        // the pointer requested keeps the focus that hovering gave.
        std::size_t common = 0;
        while (common < path.size() && common < path_.size() && path[common] == path_[common]) ++common;
        if (!quiet_ && path.size() > common) {
            result.focus = first_focusable(input, targeting, *submenus.path.back().menu);
        } else if (!quiet_) {
            const auto popup = common == 0 ? *menu->menu : *submenus.path[common - 1].menu;
            result.focus = focusable_id(input, targeting, *input.tree->get(popup)->id + "-item-" + path_[common]);
        }
        quiet_ = false;
    }
    open_ = shown;
    path_ = std::move(path);
    return result;
}

Result<MenuBarDispatchResult> MenuBarDispatcher::refresh(const HitTestInput& input) {
    auto errors = validate(input);
    check_menu_bar(errors, input, id_);
    if (!errors.empty()) return {std::nullopt, std::move(errors)};
    return {update(input), {}};
}

Result<MenuBarDispatchResult> MenuBarDispatcher::dispatch(const HitTestInput& input, const InputEvent& event,
                                                          std::optional<NodeHandle> focused) {
    auto errors = event_errors(input, event, timestamp_);
    check_menu_bar(errors, input, id_);
    check_focus(errors, input, focused);
    if (!errors.empty()) return {std::nullopt, std::move(errors)};
    auto result = update(input);
    timestamp_ = event.timestamp;
    const auto bar = input.tree->find(id_);
    if (!bar || result.dismiss) return {result, {}};
    const detail::Targeting targeting(input);
    const auto menus = bar_menus(input, targeting, id_, *bar);
    const auto open =
        std::find_if(menus.begin(), menus.end(), [&](const BarMenu& entry) { return entry.key == open_; });
    // The open menu's popups by level: the bar menu, then each open submenu.
    const auto submenus = open == menus.end() ? Submenus{} : open_submenus(input, targeting, *open->menu);
    std::vector<NodeHandle> levels;
    if (open != menus.end()) levels.push_back(*open->menu);
    for (const auto& item : submenus.path) levels.push_back(*item.menu);
    // The deepest open level holding a node.
    const auto level_of = [&](std::optional<NodeHandle> node) -> std::optional<std::size_t> {
        for (std::size_t at = levels.size(); node && at-- > 0;)
            if (descendant(input, *node, levels[at])) return at;
        return std::nullopt;
    };
    const auto inside = [&](std::optional<NodeHandle> node) {
        return node && (descendant(input, *node, *bar) || level_of(node) ||
                        std::any_of(menus.begin(), menus.end(),
                                    [&](const BarMenu& m) { return m.menu && descendant(input, *node, *m.menu); }));
    };
    // The origin is the last focused control outside the bar and its menus. Another bar's trigger is none, or leaving
    // each bar would lead to the other.
    const auto in_bar = [&](NodeHandle node) {
        for (auto at = targeting.box(node); at != no_layout_parent; at = input.layout->boxes[at].parent)
            if (detail::collection_role(*input.tree->get(input.layout->boxes[at].node)) == "menu_bar") return true;
        return false;
    };
    if (focused && targeting.eligible(*focused) && !inside(focused) && !in_bar(*focused))
        origin_ = input.tree->get(*focused)->id;
    const auto origin = focusable_id(input, targeting, origin_);
    const auto trigger_at = [&](std::optional<NodeHandle> node) {
        return std::find_if(menus.begin(), menus.end(), [&](const BarMenu& entry) {
            return entry.usable && node && descendant(input, *node, entry.trigger);
        });
    };
    const auto request = [&](const BarMenu& menu) {
        result.open = menu.key;
        result.action = ActionRequest{"activate", input.tree->get(menu.trigger)->events.at("activate"), menu.trigger};
    };
    const auto* key = std::get_if<KeyDown>(&event.data);
    const bool f10 = key && key->key == Key::f10 && key->modifiers == Modifiers{} && !key->repeat;
    const auto direction = arrow(event);
    if (open == menus.end()) {
        const auto trigger = trigger_at(focused);
        const bool on_trigger = trigger != menus.end() && focused == trigger->trigger;
        if (f10) {
            const auto first =
                std::find_if(menus.begin(), menus.end(), [](const BarMenu& entry) { return entry.usable; });
            result.focus = trigger != menus.end() ? origin
                           : first != menus.end() ? std::optional(first->trigger)
                                                  : std::nullopt;
            result.consumed = trigger != menus.end() || first != menus.end();
        } else if (on_trigger && direction == Direction::down) {
            result.consumed = true;
            request(*trigger);
        } else if (on_trigger && cancel(event)) {
            result.consumed = true;
            result.focus = origin;
        }
        return {result, {}};
    }
    // A menu is open.
    quiet_ = false;
    const auto dismiss = [&](bool to_trigger) {
        result.dismiss = result.consumed = true;
        to_trigger_ = to_trigger;
        result.focus = to_trigger || !origin ? std::optional(open->trigger) : origin;
    };
    // Requests a submenu item's action, which opens its submenu or closes it while open. A request the pointer
    // makes keeps the focus hovering gave once the host publishes it.
    const auto toggle = [&](const BarMenu& item, bool pointer) {
        result.action = ActionRequest{"activate", input.tree->get(item.trigger)->events.at("activate"), item.trigger};
        quiet_ = pointer;
    };
    // The usable submenu item that is `node`, at the given level.
    const auto submenu_item = [&](std::optional<NodeHandle> node, std::size_t level) -> std::optional<BarMenu> {
        for (auto& item : submenu_items(input, targeting, levels[level]))
            if (node && item.trigger == *node && item.usable) return item;
        return std::nullopt;
    };
    const auto level = level_of(focused);
    const auto focused_submenu = level ? submenu_item(focused, *level) : std::nullopt;
    const bool vertical = direction == Direction::up || direction == Direction::down ||
                          (key && (key->key == Key::home || key->key == Key::end) && key->modifiers == Modifiers{});
    if (cancel(event)) {
        // Escape closes the innermost submenu first, then the menu.
        if (!submenus.path.empty()) {
            result.consumed = true;
            toggle(submenus.path.back(), false);
        } else {
            dismiss(true);
        }
    } else if (f10) {
        dismiss(false);
    } else if (sequential(event)) {
        dismiss(true);
        // Publish the closed view before forwarding the sequential focus command.
        result.consumed = false;
    } else if (direction == Direction::right && focused_submenu) {
        // Right on a submenu item opens its submenu, or enters it while open.
        result.consumed = true;
        if (focused_submenu->expanded)
            result.focus = first_focusable(input, targeting, *focused_submenu->menu);
        else
            toggle(*focused_submenu, false);
    } else if (direction == Direction::left && level && *level > 0) {
        // Left in a submenu closes it.
        result.consumed = true;
        toggle(submenus.path[*level - 1], false);
    } else if ((direction == Direction::left || direction == Direction::right) && (!focused || inside(focused))) {
        result.consumed = true;
        const auto at = static_cast<std::size_t>(open - menus.begin());
        const auto count = menus.size();
        for (std::size_t step = 1; step < count; ++step) {
            const auto next = direction == Direction::right ? (at + step) % count : (at + count - step) % count;
            if (menus[next].usable) {
                request(menus[next]);
                break;
            }
        }
    } else if (vertical && level && submenus.path.size() > *level) {
        // Moving within a level closes the submenu open beside it; the host publishes the closed view first,
        // then routes the movement.
        toggle(submenus.path[*level], true);
    } else if (std::holds_alternative<Activate>(event.data) && focused_submenu) {
        // Activating a submenu item opens its submenu, or enters it while open.
        result.consumed = true;
        if (focused_submenu->expanded)
            result.focus = first_focusable(input, targeting, *focused_submenu->menu);
        else
            toggle(*focused_submenu, false);
    } else if (const auto* press = std::get_if<PointerDown>(&event.data)) {
        const auto hit = targeting.hit(press->position);
        const auto trigger = trigger_at(hit);
        const auto at = level_of(hit);
        if (trigger == open) {
            dismiss(false);
        } else if (trigger != menus.end() && press->button == PointerButton::primary) {
            result.consumed = true;
            request(*trigger);
        } else if (!at) {
            dismiss(false);
        } else if (const auto item = submenu_item(targeting.binding_owner(hit), *at);
                   item && press->button == PointerButton::primary) {
            // A press on a submenu item opens its submenu and keeps it open.
            result.consumed = true;
            if (!item->expanded) toggle(*item, true);
        }
    } else if (const auto* move = std::get_if<PointerMove>(&event.data)) {
        if (const auto trigger = trigger_at(targeting.hit(move->position)); trigger != menus.end() && trigger != open) {
            request(*trigger);
        } else {
            const auto hit = targeting.hit(move->position);
            for (std::size_t at = levels.size(); at-- > 0;) {
                if (!hit || !descendant(input, *hit, levels[at])) continue;
                // The row under the pointer, eligible or not: hit testing skips disabled rows.
                std::optional<NodeHandle> row;
                for (const auto child : input.tree->children(levels[at])) {
                    const auto box = targeting.box(child);
                    if (!detail::menu_item(detail::collection_role(*input.tree->get(child))) || box == no_layout_parent)
                        continue;
                    const auto& placed = input.layout->boxes[box];
                    if (placed.visible && detail::inside(placed.visible_bounds(), move->position)) row = child;
                }
                if (!row) break;
                result.focus = hovered_item(input, event, levels[at], "menu_item");
                // Hovering a row shows its submenu, if it has one, and closes every other at and below its level;
                // a disabled row closes the submenu at its level without taking focus.
                const auto item = submenu_item(row, at);
                if (item && !item->expanded)
                    toggle(*item, true);
                else if (item && submenus.path.size() > at + 1)
                    toggle(submenus.path[at + 1], true);
                else if (!item && submenus.path.size() > at)
                    toggle(submenus.path[at], true);
                break;
            }
        }
    }
    return {result, {}};
}

Result<ComboBoxDispatchResult> ComboBoxDispatcher::refresh(const HitTestInput& input) {
    auto errors = validate(input);
    check_combobox(errors, input, id_);
    if (!errors.empty()) return {std::nullopt, std::move(errors)};
    auto result = popup_.refresh(input);
    if (!result) return {std::nullopt, std::move(result.diagnostics)};
    return {ComboBoxDispatchResult{result.value->dismiss, result.value->consumed, result.value->focus}, {}};
}

Result<ComboBoxDispatchResult> ComboBoxDispatcher::dispatch(const HitTestInput& input, const InputEvent& event,
                                                            std::optional<NodeHandle> focused) {
    auto errors = validate(input);
    check_combobox(errors, input, id_);
    check_focus(errors, input, focused);
    if (!errors.empty()) return {std::nullopt, std::move(errors)};
    auto popup = popup_.dispatch(input, event);
    if (!popup) return {std::nullopt, std::move(popup.diagnostics)};
    ComboBoxDispatchResult result{popup.value->dismiss, popup.value->consumed, popup.value->focus};
    const auto list = input.tree->find(id_ + "-list");
    const auto trigger = input.tree->find(id_);
    const detail::Targeting targeting(input);
    const bool shown = list && targeting.box(*list) != no_layout_parent && targeting.eligible(*list) &&
                       detail::popup_anchor_box(*input.tree, *input.layout, *input.tree->get(*list));
    const auto* key = std::get_if<KeyDown>(&event.data);
    const bool alt = key && key->modifiers == Modifiers{.alt = true} && !key->repeat;
    if (!shown) {
        // Alt+Down on the focused, eligible trigger opens the list.
        if (alt && key->key == Key::down && trigger && focused == trigger &&
            targeting.box(*trigger) != no_layout_parent && targeting.focusable(targeting.box(*trigger)))
            result.open = result.consumed = true;
        return {result, {}};
    }
    if (result.dismiss) return {result, {}};
    if (alt && key->key == Key::up) {
        result.dismiss = result.consumed = true;
        result.focus = anchor_focus(input, id_);
    } else if (sequential(event)) {
        result.dismiss = true;
        result.focus = anchor_focus(input, id_);
        // Publish the closed view before forwarding the sequential focus command.
        result.consumed = false;
    } else if (const auto item = hovered_item(input, event, *list, "option")) {
        result.focus = item;
    }
    return {result, {}};
}

namespace {

void check_searchable_combobox(std::vector<Diagnostic>& errors, const HitTestInput& input, const std::string& id) {
    check_id(errors, id);
    if (!input.tree) return;
    if (const auto node = input.tree->find(id)) {
        const auto* role = effective_property(*input.tree->get(*node), property_names::edit_role);
        if (!role || !std::holds_alternative<std::string>(*role) || std::get<std::string>(*role) != "combobox")
            errors.push_back(
                {"searchable_combobox_target", Severity::error, "/id", "Identify a SearchableComboBox field."});
    }
    check_popup(errors, input, id + "-list");
    if (const auto node = input.tree->find(id + "-list");
        node && detail::collection_role(*input.tree->get(*node)) != "listbox")
        errors.push_back(
            {"searchable_combobox_target", Severity::error, "/id", "The SearchableComboBox list must be a listbox."});
}

// Whether a press lands on `ancestor` or one of its descendants.
bool pressed_in(const HitTestInput& input, const PointerDown& press, std::optional<NodeHandle> ancestor) {
    if (!ancestor) return false;
    const auto target = detail::Targeting(input).hit(press.position);
    return target && descendant(input, *target, *ancestor);
}

} // namespace

Result<SearchableComboBoxDispatchResult> SearchableComboBoxDispatcher::refresh(const HitTestInput& input) {
    auto errors = validate(input);
    check_searchable_combobox(errors, input, id_);
    if (!errors.empty()) return {std::nullopt, std::move(errors)};
    auto result = popup_.refresh(input);
    if (!result) return {std::nullopt, std::move(result.diagnostics)};
    return {SearchableComboBoxDispatchResult{result.value->dismiss, result.value->consumed, result.value->focus}, {}};
}

Result<SearchableComboBoxDispatchResult> SearchableComboBoxDispatcher::dispatch(const HitTestInput& input,
                                                                                const InputEvent& event,
                                                                                std::optional<NodeHandle> focused) {
    auto errors = validate(input);
    check_searchable_combobox(errors, input, id_);
    check_focus(errors, input, focused);
    if (!errors.empty()) return {std::nullopt, std::move(errors)};
    auto popup = popup_.dispatch(input, event);
    if (!popup) return {std::nullopt, std::move(popup.diagnostics)};
    SearchableComboBoxDispatchResult result{popup.value->dismiss, popup.value->consumed, popup.value->focus};
    const auto list = input.tree->find(id_ + "-list");
    const auto field = input.tree->find(id_);
    const auto arrow = input.tree->find(id_ + "-arrow");
    const detail::Targeting targeting(input);
    const bool shown = list && targeting.box(*list) != no_layout_parent && targeting.eligible(*list) &&
                       detail::popup_anchor_box(*input.tree, *input.layout, *input.tree->get(*list));
    const bool usable =
        field && targeting.box(*field) != no_layout_parent && targeting.focusable(targeting.box(*field));
    const bool in_field = usable && focused == field;
    const auto* key = std::get_if<KeyDown>(&event.data);
    const auto* press = std::get_if<PointerDown>(&event.data);
    const bool on_arrow = press && press->button == PointerButton::primary && pressed_in(input, *press, arrow);
    if (!shown) {
        const bool down = key && key->key == Key::down && !key->repeat &&
                          (key->modifiers == Modifiers{} || key->modifiers == Modifiers{.alt = true});
        if (usable && (on_arrow || (in_field && down))) {
            result.open = result.consumed = true;
            if (on_arrow) result.focus = field;
        }
        return {result, {}};
    }
    if (press && pressed_in(input, *press, field)) {
        // The list's popup counts the field as outside; there a press edits the query and the arrow closes.
        result = {};
        if (on_arrow) {
            result.dismiss = result.consumed = true;
            result.focus = anchor_focus(input, id_);
        }
        return {result, {}};
    }
    if (result.dismiss) return {result, {}};
    // Enabled options in list order, and the active one.
    const auto prefix = id_ + "-option-";
    std::vector<NodeHandle> options;
    std::optional<std::size_t> current;
    for (std::size_t i = 0; i < input.layout->boxes.size(); ++i) {
        const auto node = input.layout->boxes[i].node;
        const auto& item = *input.tree->get(node);
        if (detail::collection_role(item) != "option" || !item.id || !item.id->starts_with(prefix) ||
            !descendant(input, node, *list))
            continue;
        const auto* selected = effective_property(item, property_names::selected);
        const bool active = selected && std::get<bool>(*selected);
        if (!targeting.eligible(i)) continue;
        if (active) current = options.size();
        options.push_back(node);
    }
    const auto key_of = [&](NodeHandle option) { return input.tree->get(option)->id->substr(prefix.size()); };
    const auto activate = [&](std::size_t index) {
        if (index != current) result.active = key_of(options[index]);
    };
    const bool alt = key && key->modifiers == Modifiers{.alt = true} && !key->repeat;
    std::optional<Direction> direction;
    if (key && key->modifiers == Modifiers{} && (key->key == Key::up || key->key == Key::down))
        direction = key->key == Key::up ? Direction::up : Direction::down;
    if (const auto* navigate = std::get_if<Navigate>(&event.data);
        navigate && (navigate->direction == Direction::up || navigate->direction == Direction::down))
        direction = navigate->direction;
    if (alt && key->key == Key::up) {
        result.dismiss = result.consumed = true;
        result.focus = anchor_focus(input, id_);
    } else if (sequential(event)) {
        result.dismiss = true;
        result.focus = anchor_focus(input, id_);
        // Publish the closed view before forwarding the sequential focus command.
        result.consumed = false;
    } else if (in_field && direction) {
        result.consumed = true;
        if (!options.empty()) {
            const bool down = *direction == Direction::down;
            if (!current)
                activate(down ? 0 : options.size() - 1);
            else if (down && *current + 1 < options.size())
                activate(*current + 1);
            else if (!down && *current > 0)
                activate(*current - 1);
        }
    } else if (in_field && (std::holds_alternative<Activate>(event.data) ||
                            (key && key->key == Key::enter && key->modifiers == Modifiers{} && !key->repeat))) {
        result.consumed = true;
        if (current) {
            auto action =
                request_semantic_action({input.tree, input.styles, input.layout}, options[*current], "activate");
            if (!action) return {std::nullopt, std::move(action.diagnostics)};
            result.action = std::move(*action.value);
        }
    } else if (const auto* move = std::get_if<PointerMove>(&event.data)) {
        const auto owner = targeting.binding_owner(targeting.hit(move->position));
        const auto found = owner ? std::find(options.begin(), options.end(), *owner) : options.end();
        if (found != options.end()) activate(static_cast<std::size_t>(found - options.begin()));
    }
    return {result, {}};
}

namespace {

void check_color_picker(std::vector<Diagnostic>& errors, const HitTestInput& input, const std::string& id) {
    check_id(errors, id);
    if (!input.tree) return;
    if (const auto node = input.tree->find(id);
        node && detail::collection_role(*input.tree->get(*node)) != "color_picker")
        errors.push_back({"color_picker_target", Severity::error, "/id", "Identify a ColorPicker trigger."});
    check_popup(errors, input, id + "-panel");
    if (const auto node = input.tree->find(id + "-panel");
        node && detail::collection_role(*input.tree->get(*node)) != "group")
        errors.push_back({"color_picker_target", Severity::error, "/id", "The ColorPicker panel must be a group."});
}

void check_color_input(std::vector<Diagnostic>& errors, const ColorPickerSteps& steps, const HsvColor& current) {
    const auto positive = [](double step) { return std::isfinite(step) && step > 0; };
    if (!positive(steps.hue) || !positive(steps.saturation) || !positive(steps.value))
        errors.push_back(
            {"color_picker_steps", Severity::error, "/steps", "Supply finite positive ColorPicker adjustment steps."});
    if (!valid(current))
        errors.push_back({"color_picker_value", Severity::error, "/current",
                          "Supply the accepted color: a hue in [0, 360] and saturation and value in [0, 1]."});
}

double rounded(double value, double scale) { return std::round(value * scale) / scale; }

// Clamped and rounded, so repeated steps and pointer positions produce reproducible values.
HsvColor normalized(HsvColor color) {
    return {rounded(std::clamp(color.hue, 0., 360.), 100), rounded(std::clamp(color.saturation, 0., 1.), 10000),
            rounded(std::clamp(color.value, 0., 1.), 10000)};
}

} // namespace

Result<ColorPickerDispatchResult> ColorPickerDispatcher::refresh(const HitTestInput& input) {
    auto errors = validate(input);
    check_color_picker(errors, input, id_);
    if (!errors.empty()) return {std::nullopt, std::move(errors)};
    auto result = popup_.refresh(input);
    if (!result) return {std::nullopt, std::move(result.diagnostics)};
    const auto panel = input.tree->find(id_ + "-panel");
    if (!panel || !detail::Targeting(input).eligible(*panel) || result.value->dismiss) reset();
    return {ColorPickerDispatchResult{result.value->dismiss, result.value->consumed, result.value->focus}, {}};
}

Result<ColorPickerDispatchResult> ColorPickerDispatcher::dispatch(const HitTestInput& input, const InputEvent& event,
                                                                  std::optional<NodeHandle> focused, HsvColor current) {
    auto errors = validate(input);
    check_color_picker(errors, input, id_);
    check_focus(errors, input, focused);
    check_color_input(errors, steps_, current);
    if (!errors.empty()) return {std::nullopt, std::move(errors)};
    auto popup = popup_.dispatch(input, event);
    if (!popup) return {std::nullopt, std::move(popup.diagnostics)};
    ColorPickerDispatchResult result{popup.value->dismiss, popup.value->consumed, popup.value->focus};
    const auto panel = input.tree->find(id_ + "-panel");
    const auto trigger = input.tree->find(id_);
    const detail::Targeting targeting(input);
    const bool shown = panel && targeting.box(*panel) != no_layout_parent && targeting.eligible(*panel) &&
                       detail::popup_anchor_box(*input.tree, *input.layout, *input.tree->get(*panel));
    const auto* key = std::get_if<KeyDown>(&event.data);
    const bool alt = key && key->modifiers == Modifiers{.alt = true} && !key->repeat;
    if (!shown || result.dismiss) {
        reset();
        // Alt+Down on the focused, eligible trigger opens the panel.
        if (!shown && alt && key->key == Key::down && trigger && focused == trigger &&
            targeting.box(*trigger) != no_layout_parent && targeting.focusable(targeting.box(*trigger)))
            result.open = result.consumed = true;
        return {result, {}};
    }
    // Eligible panel controls in Tab order; a disabled picker has none.
    std::vector<NodeHandle> controls;
    for (const auto* suffix : {"-area", "-hue"})
        if (const auto node = input.tree->find(id_ + suffix);
            node && targeting.box(*node) != no_layout_parent && targeting.focusable(targeting.box(*node)))
            controls.push_back(*node);
    const auto area = input.tree->find(id_ + "-area");
    const auto hue = input.tree->find(id_ + "-hue");
    const auto usable = [&](std::optional<NodeHandle> node) {
        return node && std::find(controls.begin(), controls.end(), *node) != controls.end();
    };
    // Requests a changed color through the control's own command.
    const auto request = [&](NodeHandle control, HsvColor next) -> Result<ColorPickerDispatchResult> {
        next = normalized(next);
        result.consumed = true;
        if (next != current) {
            auto action = request_semantic_action({input.tree, input.styles, input.layout}, control, "activate");
            if (!action) return {std::nullopt, std::move(action.diagnostics)};
            result.color = next;
            result.action = std::move(*action.value);
        }
        return {result, {}};
    };
    const auto at = [&](bool strip, Point point) {
        const auto& box = input.layout->boxes[targeting.box(strip ? *hue : *area)];
        const auto content = box.content_box();
        point = box.transform.unmap(point);
        const auto fraction = [](float position, float origin, float extent) {
            return extent > 0 ? std::clamp((static_cast<double>(position) - origin) / extent, 0., 1.) : 0.;
        };
        auto next = current;
        if (strip)
            next.hue = 360 * fraction(point.x, content.origin.x, content.size.width);
        else {
            next.saturation = fraction(point.x, content.origin.x, content.size.width);
            next.value = 1 - fraction(point.y, content.origin.y, content.size.height);
        }
        return next;
    };
    if (drag_ && !usable(drag_->hue ? hue : area)) reset();
    if (const auto* lost = std::get_if<PointerCancel>(&event.data)) {
        if (drag_ && drag_->pointer == lost->pointer) {
            reset();
            result.consumed = true;
        }
        return {result, {}};
    }
    if (const auto* press = std::get_if<PointerDown>(&event.data)) {
        if (drag_ || press->button != PointerButton::primary) return {result, {}};
        const auto target = targeting.hit(press->position);
        if (!usable(target) || (target != area && target != hue)) return {result, {}};
        result.focus = target;
        auto pressed = request(*target, at(target == hue, press->position));
        // Capture only once the request succeeded, so a rejected dispatch leaves no drag behind.
        if (pressed) drag_ = Drag{press->pointer, target == hue};
        return pressed;
    }
    if (const auto* move = std::get_if<PointerMove>(&event.data)) {
        if (!drag_ || drag_->pointer != move->pointer) return {result, {}};
        return request(drag_->hue ? *hue : *area, at(drag_->hue, move->position));
    }
    if (const auto* release = std::get_if<PointerUp>(&event.data)) {
        if (!drag_ || drag_->pointer != release->pointer || release->button != PointerButton::primary)
            return {result, {}};
        const bool strip = drag_->hue;
        auto released = request(strip ? *hue : *area, at(strip, release->position));
        if (released) reset();
        return released;
    }
    const bool inside = focused && panel && descendant(input, *focused, *panel);
    if (alt && key->key == Key::up) {
        result.dismiss = result.consumed = true;
        result.focus = anchor_focus(input, id_);
    } else if (sequential(event)) {
        const bool backward = std::holds_alternative<FocusPrevious>(event.data) || (key && key->modifiers.shift);
        const auto found = focused ? std::find(controls.begin(), controls.end(), *focused) : controls.end();
        const auto index = found - controls.begin();
        const auto next = backward ? index - 1 : index + 1;
        if (found != controls.end() && next >= 0 && next < static_cast<std::ptrdiff_t>(controls.size())) {
            result.focus = controls[next];
            result.consumed = true;
        } else {
            result.dismiss = true;
            result.focus = anchor_focus(input, id_);
            // Publish the closed view before forwarding the sequential focus command.
            result.consumed = false;
        }
    } else if (inside && (std::holds_alternative<Activate>(event.data) ||
                          (key && key->key == Key::enter && key->modifiers == Modifiers{} && !key->repeat))) {
        result.dismiss = result.consumed = true;
        result.focus = anchor_focus(input, id_);
    } else if (usable(focused) && (focused == area || focused == hue)) {
        // Arrow keys and gamepad directions; other keys stay with ordinary routing.
        std::optional<Direction> direction;
        if (key && key->modifiers == Modifiers{}) {
            if (key->key == Key::left) direction = Direction::left;
            if (key->key == Key::right) direction = Direction::right;
            if (key->key == Key::up) direction = Direction::up;
            if (key->key == Key::down) direction = Direction::down;
        }
        if (const auto* navigate = std::get_if<Navigate>(&event.data)) direction = navigate->direction;
        auto next = current;
        if (focused == hue) {
            if (key && key->modifiers == Modifiers{} && key->key == Key::home)
                return request(*hue, {0, current.saturation, current.value});
            if (key && key->modifiers == Modifiers{} && key->key == Key::end)
                return request(*hue, {360, current.saturation, current.value});
            if (!direction) return {result, {}};
            const bool lower = *direction == Direction::left || *direction == Direction::down;
            next.hue += lower ? -steps_.hue : steps_.hue;
            return request(*hue, next);
        }
        if (!direction) return {result, {}};
        if (*direction == Direction::left || *direction == Direction::right)
            next.saturation += *direction == Direction::left ? -steps_.saturation : steps_.saturation;
        else
            next.value += *direction == Direction::down ? -steps_.value : steps_.value;
        return request(*area, next);
    }
    return {result, {}};
}

TooltipDispatchResult TooltipDispatcher::update(const HitTestInput& input, std::optional<NodeHandle> focused) {
    const detail::Targeting targeting(input);
    const auto anchor = input.tree->find(anchor_);
    bool active = false;
    if (anchor && targeting.eligible(*anchor)) {
        const auto at = targeting.box(*anchor);
        const auto& box = input.layout->boxes[at];
        const auto visible = box.visible_bounds();
        if (visible.size.width > 0 && visible.size.height > 0) {
            const auto hit = pointer_ ? targeting.hit(*pointer_) : std::nullopt;
            active = (hit && descendant(input, *hit, *anchor)) ||
                     (focused && targeting.eligible(*focused) && descendant(input, *focused, *anchor));
        }
    }
    if (!active) suppressed_ = false;
    return {active && !suppressed_};
}

Result<TooltipDispatchResult> TooltipDispatcher::refresh(const HitTestInput& input, std::optional<NodeHandle> focused) {
    auto errors = validate(input);
    check_focus(errors, input, focused);
    check_id(errors, anchor_);
    if (!errors.empty()) return {std::nullopt, std::move(errors)};
    return {update(input, focused), {}};
}

Result<TooltipDispatchResult> TooltipDispatcher::dispatch(const HitTestInput& input, const InputEvent& event,
                                                          std::optional<NodeHandle> focused) {
    auto errors = event_errors(input, event, timestamp_);
    check_id(errors, anchor_);
    check_focus(errors, input, focused);
    if (!errors.empty()) return {std::nullopt, std::move(errors)};
    if (const auto* move = std::get_if<PointerMove>(&event.data)) {
        pointer_ = move->position;
        pointer_id_ = move->pointer;
    } else if (const auto* press = std::get_if<PointerDown>(&event.data)) {
        pointer_ = press->position;
        pointer_id_ = press->pointer;
        suppressed_ = true;
    } else if (const auto* lost = std::get_if<PointerCancel>(&event.data); lost && pointer_id_ == lost->pointer) {
        pointer_.reset();
        pointer_id_.reset();
    }
    if (cancel(event)) suppressed_ = true;
    timestamp_ = event.timestamp;
    return {update(input, focused), {}};
}

} // namespace kumihimo
