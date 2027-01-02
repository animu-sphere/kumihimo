#include <kumihimo/ui/dock_layout.hpp>
#include "json_detail.hpp"
#include <algorithm>
#include <cmath>
#include <iterator>
#include <limits>
#include <set>

namespace kumihimo {
namespace {

constexpr std::size_t max_dock_depth = 64;
constexpr std::size_t max_dock_nodes = 1024;
constexpr std::size_t max_dock_layout_values = 64 * 1024;

Diagnostic error(const char* code, std::string path, std::string message) {
    return {code, Severity::error, std::move(path), std::move(message)};
}

bool contains(const std::vector<std::string>& keys, std::string_view key) {
    return std::find(keys.begin(), keys.end(), key) != keys.end();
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
        if (!node.panels.empty() || !node.active.empty() || !node.closed.empty())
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
    std::set<std::string_view> closed;
    for (std::size_t i = 0; i < node.closed.size(); ++i)
        if (!contains(node.panels, node.closed[i]) || !closed.insert(node.closed[i]).second)
            errors.push_back(error("dock_layout", path + "/closed/" + std::to_string(i),
                                   "Close panels the dock stack lists, each once: " + node.closed[i]));
    if (node.displayed() ? !contains(node.panels, node.active) || closed.contains(node.active) : !node.active.empty())
        errors.push_back(error("dock_layout", path + "/active",
                               "Show an open panel the dock stack lists, and none while every one is closed."));
}

DockNode* find(DockNode& node, std::string_view key) {
    if (node.key == key) return &node;
    for (auto& pane : node.panes)
        if (auto* found = find(pane, key)) return found;
    return nullptr;
}
const DockNode* find(const DockNode& node, std::string_view key) { return find(const_cast<DockNode&>(node), key); }

DockNode* stack_of(DockNode& node, std::string_view panel) {
    if (!node.split()) return contains(node.panels, panel) ? &node : nullptr;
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

// Shows the next open panel after the one that was at `at`, which left or closed, or the previous one after the last.
void show_neighbor(DockNode& stack, std::size_t at) {
    const auto open = [&](const std::string& panel) { return !contains(stack.closed, panel); };
    const auto split = stack.panels.begin() + static_cast<std::ptrdiff_t>(std::min(at, stack.panels.size()));
    stack.active.clear();
    if (const auto next = std::find_if(split, stack.panels.end(), open); next != stack.panels.end())
        stack.active = *next;
    else if (const auto previous = std::find_if(std::reverse_iterator(split), stack.panels.rend(), open);
             previous != stack.panels.rend())
        stack.active = *previous;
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

// Takes the panels `known` does not hold out of the layout, with the stacks and splits they leave empty. Returns whether
// the node still lists a panel.
bool keep_known(DockNode& node, const std::set<std::string_view>& known, const std::string& path,
                std::vector<Diagnostic>& warnings) {
    if (node.split()) {
        const bool second = keep_known(node.panes[1], known, path + "/panes/1", warnings);
        const bool first = keep_known(node.panes[0], known, path + "/panes/0", warnings);
        if (first != second) {
            auto remaining = std::move(node.panes[first ? 0 : 1]);
            node = std::move(remaining);
        }
        return first || second;
    }
    // From the back, so an index still names the stored panel.
    for (auto i = node.panels.size(); i-- > 0;) {
        const auto panel = node.panels[i];
        if (known.contains(panel)) continue;
        warnings.push_back({"dock_layout_panel", Severity::warning, path + "/panels/" + std::to_string(i),
                            "The application has no such panel, so the layout opens without it: " + panel});
        node.panels.erase(node.panels.begin() + static_cast<std::ptrdiff_t>(i));
        std::erase(node.closed, panel);
        if (node.active == panel) show_neighbor(node, i);
    }
    return !node.panels.empty();
}

JsonValue strings_json(const std::vector<std::string>& values) {
    JsonValue::Array result;
    for (const auto& value : values) result.push_back(JsonValue{value});
    return JsonValue{std::move(result)};
}

JsonValue node_json(const DockNode& node) {
    JsonValue::Object result{{"key", JsonValue{node.key}}};
    if (node.split()) {
        JsonValue::Array panes;
        for (const auto& pane : node.panes) panes.push_back(node_json(pane));
        result.emplace("axis", JsonValue{std::string(node.axis == DockAxis::horizontal ? "horizontal" : "vertical")});
        result.emplace("size", JsonValue{static_cast<double>(node.size)});
        result.emplace("panes", JsonValue{std::move(panes)});
    } else {
        result.emplace("panels", strings_json(node.panels));
        result.emplace("active", JsonValue{node.active});
        result.emplace("closed", strings_json(node.closed));
    }
    return JsonValue{std::move(result)};
}

// Reads the stored form; validate() checks what the fields say together.
struct Reader {
    std::vector<Diagnostic> errors;

    void fail(const char* code, const std::string& path, std::string message) {
        errors.push_back(error(code, path, std::move(message)));
    }
    // The object with exactly these fields, or null.
    const JsonValue::Object* object(const JsonValue& value, const std::string& path,
                                    std::initializer_list<std::string_view> fields) {
        const auto* found = std::get_if<JsonValue::Object>(&value.value);
        if (!found) {
            fail("dock_layout_type", path, "Expected an object.");
            return nullptr;
        }
        const auto before = errors.size();
        for (const auto& [name, member] : *found)
            if (std::find(fields.begin(), fields.end(), name) == fields.end())
                fail("unknown_field", path + "/" + detail::pointer_token(name), "Remove the unknown field.");
        for (const auto field : fields)
            if (!found->contains(field))
                fail("missing_field", path + "/" + std::string(field), "Supply the required field.");
        return errors.size() == before ? found : nullptr;
    }
    template<class T> T read(const JsonValue& value, const std::string& path, const char* expected) {
        if (const auto* found = std::get_if<T>(&value.value)) return *found;
        fail("dock_layout_type", path, expected);
        return {};
    }
    std::vector<std::string> strings(const JsonValue& value, const std::string& path) {
        std::vector<std::string> result;
        const auto items = read<JsonValue::Array>(value, path, "Expected an array of panel keys.");
        for (std::size_t i = 0; i < items.size(); ++i)
            result.push_back(read<std::string>(items[i], path + "/" + std::to_string(i), "Expected a panel key."));
        return result;
    }
    DockNode node(const JsonValue& value, const std::string& path, std::size_t depth) {
        DockNode result;
        if (depth > max_dock_depth) {
            fail("dock_layout", path, "Keep a dock layout within 64 nested levels.");
            return result;
        }
        const auto* any = std::get_if<JsonValue::Object>(&value.value);
        const bool split = any && any->contains("panes");
        const auto* fields = split ? object(value, path, {"key", "axis", "size", "panes"})
                                   : object(value, path, {"key", "panels", "active", "closed"});
        if (!fields) return result;
        result.key = read<std::string>(fields->at("key"), path + "/key", "Expected a string.");
        if (!split) {
            result.panels = strings(fields->at("panels"), path + "/panels");
            result.active = read<std::string>(fields->at("active"), path + "/active", "Expected a string.");
            result.closed = strings(fields->at("closed"), path + "/closed");
            return result;
        }
        const auto axis = read<std::string>(fields->at("axis"), path + "/axis", "Expected a string.");
        if (axis != "horizontal" && axis != "vertical")
            fail("dock_layout_axis", path + "/axis", "Expected horizontal or vertical.");
        result.axis = axis == "vertical" ? DockAxis::vertical : DockAxis::horizontal;
        const auto size = read<double>(fields->at("size"), path + "/size", "Expected a number.");
        // Out of a float's range is out of any layout's, and the conversion would be undefined.
        if (std::abs(size) > std::numeric_limits<float>::max())
            fail("dock_layout", path + "/size", "Give every dock split a finite nonnegative first-pane size.");
        else
            result.size = static_cast<float>(size);
        const auto panes = read<JsonValue::Array>(fields->at("panes"), path + "/panes", "Expected an array.");
        // An empty array would read as a stack.
        if (panes.size() != 2)
            fail("dock_layout", path + "/panes", "Give every dock split exactly two panes.");
        else
            for (std::size_t i = 0; i < panes.size(); ++i)
                result.panes.push_back(node(panes[i], path + "/panes/" + std::to_string(i), depth + 1));
        return result;
    }
};

} // namespace

std::vector<std::string> DockNode::open_panels() const {
    std::vector<std::string> result;
    for (const auto& panel : panels)
        if (!contains(closed, panel)) result.push_back(panel);
    return result;
}

bool DockNode::displayed() const noexcept {
    return std::any_of(panes.begin(), panes.end(), [](const DockNode& pane) { return pane.displayed(); }) ||
           std::any_of(panels.begin(), panels.end(), [&](const auto& panel) { return !contains(closed, panel); });
}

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
    for (const auto* stack : dock_stacks(layout)) {
        const auto open = stack->open_panels();
        result.insert(result.end(), open.begin(), open.end());
    }
    return result;
}

bool dock_panel_open(const DockLayout& layout, std::string_view panel) {
    const auto* stack = stack_of(const_cast<DockNode&>(layout.root), panel);
    return stack && !contains(stack->closed, panel);
}

Result<DockLayout> move_panel(const DockLayout& layout, const DockMove& move) {
    if (auto errors = validate(layout); !errors.empty()) return {std::nullopt, std::move(errors)};
    DockLayout result = layout;
    auto* source = stack_of(result.root, move.panel);
    if (!source) return rejected("dock_move", "Move a panel the dock layout lists: " + move.panel);
    if (contains(source->closed, move.panel))
        return rejected("dock_move", "Open the panel before moving it: " + move.panel);
    const auto* target = find(result.root, move.target);
    if (!target || target->split()) return rejected("dock_move", "Move the panel onto a dock stack: " + move.target);
    if (!target->displayed())
        return rejected("dock_move", "Move the panel onto a stack with an open panel: " + move.target);
    const bool edge = move.placement != DockPlacement::center;
    if (!edge && source->key == move.target)
        return rejected("dock_move", "The panel is already in that stack: " + move.panel);
    if (edge && source->key == move.target && source->open_panels().size() == 1)
        return rejected("dock_move", "A panel cannot split its own stack without another open panel: " + move.panel);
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
        show_neighbor(*source, static_cast<std::size_t>(at));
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
    std::erase(stack->closed, panel);
    stack->active = std::string(panel);
    return {std::move(result), {}};
}

Result<DockLayout> close_panel(const DockLayout& layout, std::string_view panel) {
    if (auto errors = validate(layout); !errors.empty()) return {std::nullopt, std::move(errors)};
    DockLayout result = layout;
    auto* stack = stack_of(result.root, panel);
    if (!stack || contains(stack->closed, panel))
        return rejected("dock_panel", "Close an open panel of the dock layout: " + std::string(panel));
    const auto at = std::find(stack->panels.begin(), stack->panels.end(), panel) - stack->panels.begin();
    // In tab order, so the order panels were closed in does not tell two equal arrangements apart.
    std::vector<std::string> closed;
    for (const auto& listed : stack->panels)
        if (listed == panel || contains(stack->closed, listed)) closed.push_back(listed);
    stack->closed = std::move(closed);
    if (stack->active == panel) show_neighbor(*stack, static_cast<std::size_t>(at));
    return {std::move(result), {}};
}

Result<DockLayout> add_panel(const DockLayout& layout, std::string_view panel, std::string_view stack) {
    if (auto errors = validate(layout); !errors.empty()) return {std::nullopt, std::move(errors)};
    DockLayout result = layout;
    if (panel.empty() || stack_of(result.root, panel))
        return rejected("dock_panel", "Add a panel the dock layout does not list: " + std::string(panel));
    auto* target = find(result.root, stack);
    if (!target || target->split())
        return rejected("dock_panel", "Add the panel to a stack of the dock layout: " + std::string(stack));
    target->panels.emplace_back(panel);
    target->active = std::string(panel);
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

Result<std::string> write_dock_layout(const DockLayout& layout) {
    if (auto errors = validate(layout); !errors.empty()) return {std::nullopt, std::move(errors)};
    auto json = detail::write_json_value(JsonValue{JsonValue::Object{
        {"version", JsonValue{static_cast<double>(dock_layout_version)}}, {"root", node_json(layout.root)}}});
    if (json.size() >= max_dock_layout_bytes)
        return {std::nullopt, {error("size_limit", {}, "Keep a stored dock layout within 1 MiB.")}};
    json += '\n';
    return {std::move(json), {}};
}

Result<DockLayout> read_dock_layout(std::string_view json, std::span<const std::string> known) {
    auto parsed = detail::parse_json(json, max_dock_layout_bytes, max_dock_layout_values);
    if (!parsed) return {std::nullopt, std::move(parsed.diagnostics)};
    const auto located = [&](std::vector<Diagnostic> diagnostics) {
        detail::annotate_json(diagnostics, *parsed.value);
        return diagnostics;
    };
    Reader reader;
    // The version comes first: another one may have other fields.
    if (const auto* root = std::get_if<JsonValue::Object>(&parsed.value->root.value))
        if (const auto version = root->find("version");
            version != root->end() && version->second != JsonValue{static_cast<double>(dock_layout_version)}) {
            reader.fail("unsupported_version", "/version", "Expected dock layout version 1.");
            return {std::nullopt, located(std::move(reader.errors))};
        }
    DockLayout layout;
    if (const auto* fields = reader.object(parsed.value->root, "", {"version", "root"}))
        layout.root = reader.node(fields->at("root"), "/root", 1);
    if (reader.errors.empty()) reader.errors = validate(layout);
    if (!reader.errors.empty()) return {std::nullopt, located(std::move(reader.errors))};
    std::vector<Diagnostic> warnings;
    if (!keep_known(layout.root, {known.begin(), known.end()}, "/root", warnings)) {
        reader.fail("dock_layout_panels", "/root", "The stored layout has none of the application's panels.");
        return {std::nullopt, located(std::move(reader.errors))};
    }
    std::ranges::reverse(warnings);
    return {std::move(layout), located(std::move(warnings))};
}

} // namespace kumihimo
