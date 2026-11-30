#include <kumihimo/ui/dock_layout.hpp>
#include <algorithm>
#include <cmath>
#include <set>

namespace kumihimo {
namespace {

constexpr std::size_t max_dock_depth = 64;
constexpr std::size_t max_dock_nodes = 1024;

Diagnostic error(const char* code, std::string path, std::string message) {
    return {code, Severity::error, std::move(path), std::move(message)};
}

void check(const DockNode& node, std::string path, std::size_t depth, std::size_t& count, std::set<std::string>& keys,
           std::set<std::string>& panels, std::vector<Diagnostic>& errors) {
    if (++count > max_dock_nodes) {
        if (count == max_dock_nodes + 1)
            errors.push_back(error("dock_layout", path, "Keep a dock layout within 1024 splits and stacks."));
        return;
    }
    if (depth > max_dock_depth) {
        errors.push_back(error("dock_layout", path, "Keep a dock layout within 64 nested levels."));
        return;
    }
    if (node.key.empty())
        errors.push_back(error("dock_layout", path + "/key", "Give every dock split and stack a nonempty key."));
    else if (!keys.insert(node.key).second)
        errors.push_back(error("dock_layout", path + "/key", "Use each dock split and stack key once: " + node.key));
    if (node.split()) {
        if (node.panes.size() != 2)
            errors.push_back(error("dock_layout", path + "/panes", "Give every dock split exactly two panes."));
        if (!std::isfinite(node.size) || node.size < 0)
            errors.push_back(
                error("dock_layout", path + "/size", "Give every dock split a finite nonnegative first-pane size."));
        if (!node.panels.empty() || !node.active.empty())
            errors.push_back(error("dock_layout", path + "/panels", "A dock split lists no panels of its own."));
        for (std::size_t i = 0; i < node.panes.size(); ++i)
            check(node.panes[i], path + "/panes/" + std::to_string(i), depth + 1, count, keys, panels, errors);
        return;
    }
    if (node.panels.empty())
        errors.push_back(error("dock_layout", path + "/panels", "Give every dock stack at least one panel."));
    for (std::size_t i = 0; i < node.panels.size(); ++i) {
        const auto& panel = node.panels[i];
        if (panel.empty())
            errors.push_back(
                error("dock_layout", path + "/panels/" + std::to_string(i), "Give every dock panel a nonempty key."));
        else if (!panels.insert(panel).second)
            errors.push_back(error("dock_layout", path + "/panels/" + std::to_string(i),
                                   "List each dock panel in one stack once: " + panel));
    }
    if (std::find(node.panels.begin(), node.panels.end(), node.active) == node.panels.end())
        errors.push_back(error("dock_layout", path + "/active", "Show a panel the dock stack lists."));
}

DockNode* find(DockNode& node, std::string_view key) {
    if (node.key == key) return &node;
    for (auto& pane : node.panes)
        if (auto* found = find(pane, key)) return found;
    return nullptr;
}
const DockNode* find(const DockNode& node, std::string_view key) { return find(const_cast<DockNode&>(node), key); }

DockNode* stack_of(DockNode& node, std::string_view panel) {
    if (!node.split())
        return std::find(node.panels.begin(), node.panels.end(), panel) != node.panels.end() ? &node : nullptr;
    for (auto& pane : node.panes)
        if (auto* found = stack_of(pane, panel)) return found;
    return nullptr;
}

void collect_keys(const DockNode& node, std::set<std::string, std::less<>>& keys) {
    keys.insert(node.key);
    for (const auto& pane : node.panes) collect_keys(pane, keys);
}

std::string free_key(const std::set<std::string, std::less<>>& keys, std::string_view prefix) {
    for (std::size_t n = 1;; ++n) {
        auto key = std::string(prefix) + std::to_string(n);
        if (!keys.contains(key)) return key;
    }
}

// Removes the emptied stack `key`: its parent split is replaced by the remaining pane.
bool collapse(DockNode& node, std::string_view key) {
    for (std::size_t i = 0; i < node.panes.size(); ++i) {
        if (node.panes[i].key == key) {
            auto remaining = std::move(node.panes[1 - i]);
            node = std::move(remaining);
            return true;
        }
        if (collapse(node.panes[i], key)) return true;
    }
    return false;
}

Result<DockLayout> rejected(const char* code, std::string message) {
    return {std::nullopt, {error(code, {}, std::move(message))}};
}

} // namespace

DockNode dock_stack(std::string key, std::vector<std::string> panels, std::string active) {
    if (active.empty() && !panels.empty()) active = panels.front();
    DockNode node;
    node.key = std::move(key);
    node.panels = std::move(panels);
    node.active = std::move(active);
    return node;
}

DockNode dock_split(std::string key, DockAxis axis, float size, DockNode first, DockNode second) {
    DockNode node;
    node.key = std::move(key);
    node.axis = axis;
    node.size = size;
    node.panes.push_back(std::move(first));
    node.panes.push_back(std::move(second));
    return node;
}

std::vector<Diagnostic> validate(const DockLayout& layout) {
    std::vector<Diagnostic> errors;
    std::set<std::string> keys, panels;
    std::size_t count = 0;
    check(layout.root, "/root", 1, count, keys, panels, errors);
    return errors;
}

const DockNode* find_dock_node(const DockLayout& layout, std::string_view key) { return find(layout.root, key); }

std::optional<std::string> dock_panel_stack(const DockLayout& layout, std::string_view panel) {
    if (const auto* stack = stack_of(const_cast<DockNode&>(layout.root), panel)) return stack->key;
    return std::nullopt;
}

std::vector<const DockNode*> dock_stacks(const DockLayout& layout) {
    std::vector<const DockNode*> result;
    std::vector<const DockNode*> pending{&layout.root};
    while (!pending.empty()) {
        const auto* node = pending.back();
        pending.pop_back();
        if (!node->split()) {
            result.push_back(node);
            continue;
        }
        for (auto pane = node->panes.rbegin(); pane != node->panes.rend(); ++pane) pending.push_back(&*pane);
    }
    return result;
}

std::vector<std::string> dock_panels(const DockLayout& layout) {
    std::vector<std::string> result;
    for (const auto* stack : dock_stacks(layout))
        result.insert(result.end(), stack->panels.begin(), stack->panels.end());
    return result;
}

Result<DockLayout> move_panel(const DockLayout& layout, const DockMove& move) {
    if (auto errors = validate(layout); !errors.empty()) return {std::nullopt, std::move(errors)};
    DockLayout result = layout;
    auto* source = stack_of(result.root, move.panel);
    if (!source) return rejected("dock_move", "Move a panel the dock layout lists: " + move.panel);
    const auto* target = find(result.root, move.target);
    if (!target || target->split()) return rejected("dock_move", "Move the panel onto a dock stack: " + move.target);
    const bool edge = move.placement != DockPlacement::center;
    if (!edge && source->key == move.target)
        return rejected("dock_move", "The panel is already in that stack: " + move.panel);
    if (edge && source->key == move.target && source->panels.size() == 1)
        return rejected("dock_move", "A panel cannot split its own single-panel stack: " + move.panel);
    if (edge && (!std::isfinite(move.size) || move.size < 0))
        return rejected("dock_move", "Supply a finite nonnegative first-pane size for the new split.");

    std::set<std::string, std::less<>> keys;
    collect_keys(result.root, keys);
    // Take the panel out of its stack, keeping a neighbor shown, and drop the stack once empty.
    const auto at = std::find(source->panels.begin(), source->panels.end(), move.panel) - source->panels.begin();
    source->panels.erase(source->panels.begin() + at);
    if (source->panels.empty()) {
        const auto emptied = source->key;
        collapse(result.root, emptied);
    } else if (source->active == move.panel) {
        source->active = source->panels[std::min<std::size_t>(at, source->panels.size() - 1)];
    }

    auto* landing = find(result.root, move.target);
    if (!edge) {
        landing->panels.push_back(move.panel);
        landing->active = move.panel;
        return {std::move(result), {}};
    }
    auto added = dock_stack(free_key(keys, "stack-"), {move.panel});
    keys.insert(added.key);
    const bool leading = move.placement == DockPlacement::left || move.placement == DockPlacement::top;
    const auto axis = move.placement == DockPlacement::left || move.placement == DockPlacement::right
                          ? DockAxis::horizontal
                          : DockAxis::vertical;
    auto existing = std::move(*landing);
    *landing = leading ? dock_split(free_key(keys, "split-"), axis, move.size, std::move(added), std::move(existing))
                       : dock_split(free_key(keys, "split-"), axis, move.size, std::move(existing), std::move(added));
    return {std::move(result), {}};
}

Result<DockLayout> activate_panel(const DockLayout& layout, std::string_view panel) {
    if (auto errors = validate(layout); !errors.empty()) return {std::nullopt, std::move(errors)};
    DockLayout result = layout;
    auto* stack = stack_of(result.root, panel);
    if (!stack) return rejected("dock_panel", "Show a panel the dock layout lists: " + std::string(panel));
    stack->active = std::string(panel);
    return {std::move(result), {}};
}

Result<DockLayout> resize_split(const DockLayout& layout, std::string_view split, float size) {
    if (auto errors = validate(layout); !errors.empty()) return {std::nullopt, std::move(errors)};
    DockLayout result = layout;
    auto* node = find(result.root, split);
    if (!node || !node->split())
        return rejected("dock_split", "Resize a split of the dock layout: " + std::string(split));
    if (!std::isfinite(size) || size < 0) return rejected("dock_split", "Supply a finite nonnegative first-pane size.");
    node->size = size;
    return {std::move(result), {}};
}

} // namespace kumihimo
