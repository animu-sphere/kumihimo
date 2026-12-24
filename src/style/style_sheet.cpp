#include <kumihimo/style/style_sheet.hpp>
#include <kumihimo/ui/property_metadata.hpp>
#include "../detail/collection.hpp"
#include "../detail/checks.hpp"
#include "../ui/json_detail.hpp"
#include "theme_detail.hpp"
#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace kumihimo {
namespace {

std::string index_path(std::string_view base, std::size_t index) {
    return std::string(base) + "/" + std::to_string(index);
}

void check_handle(const UiTree& tree, NodeHandle node, const std::string& path, detail::Checker& check) {
    if (node.tree != tree.root().tree || !tree.get(node))
        check.error("stale_target", path,
                    "Resolve the node again in the current tree; this handle belongs to another tree.");
}

struct NodeStates {
    bool hover = false, active = false, focus = false, disabled = false, drop_target = false, drop_over = false,
         selected = false;
};

bool matches(const StyleStates& required, const NodeStates& states) {
    return (!required.hover || states.hover) && (!required.active || states.active) &&
           (!required.focus || states.focus) && (!required.disabled || states.disabled) &&
           (!required.drop_target || states.drop_target) && (!required.drop_over || states.drop_over) &&
           (!required.selected || states.selected);
}

bool matches(const StyleSelector& selector, const UiNode& node, const NodeStates& states) {
    switch (selector.kind) {
        case StyleSelector::Kind::type:
            if (node.kind != selector.type) return false;
            break;
        case StyleSelector::Kind::class_name:
            if (std::find(node.classes.begin(), node.classes.end(), selector.name) == node.classes.end()) return false;
            break;
        case StyleSelector::Kind::id:
            if (node.id != selector.name) return false;
            break;
    }
    return matches(selector.states, states);
}

// The rules a node can match, found by its kind, classes and id instead of by testing every rule. Every selector
// names exactly one of them, so a rule outside a node's candidates cannot match it.
class RuleIndex {
public:
    explicit RuleIndex(const std::vector<StyleRule>& rules) {
        for (std::uint32_t r = 0; r < rules.size(); ++r) {
            const auto& selector = rules[r].selector;
            switch (selector.kind) {
                case StyleSelector::Kind::type:
                    by_type_[static_cast<int>(selector.type)].push_back(r);
                    break;
                case StyleSelector::Kind::class_name:
                    by_class_[selector.name].push_back(r);
                    break;
                case StyleSelector::Kind::id:
                    by_id_[selector.name].push_back(r);
                    break;
            }
        }
    }
    // The indices of the rules naming the node's kind, one of its classes or its id, ascending and distinct.
    void candidates(const UiNode& node, std::vector<std::uint32_t>& out) const {
        out.clear();
        const auto add = [&](const auto& rules, const auto& key) {
            if (const auto found = rules.find(key); found != rules.end())
                out.insert(out.end(), found->second.begin(), found->second.end());
        };
        add(by_type_, static_cast<int>(node.kind));
        for (const auto& name : node.classes) add(by_class_, std::string_view(name));
        if (node.id) add(by_id_, std::string_view(*node.id));
        std::sort(out.begin(), out.end());
        out.erase(std::unique(out.begin(), out.end()), out.end());
    }

private:
    std::unordered_map<int, std::vector<std::uint32_t>> by_type_;
    // Keys view the selectors' names, which outlive the index.
    std::unordered_map<std::string_view, std::vector<std::uint32_t>> by_class_, by_id_;
};

// Copies each declared value into a resolved style or into other declarations, whose fields share the names.
template<class Target> void copy_declared(const StyleDeclarations& d, Target& s) {
    const auto set = [](const auto& declared, auto& value) {
        if (declared) value = *declared;
    };
    set(d.display, s.display);
    set(d.direction, s.direction);
    set(d.flex_wrap, s.flex_wrap);
    set(d.align_content, s.align_content);
    set(d.justify, s.justify);
    set(d.align, s.align);
    set(d.align_self, s.align_self);
    set(d.aspect_ratio, s.aspect_ratio);
    set(d.stack_horizontal, s.stack_horizontal);
    set(d.stack_vertical, s.stack_vertical);
    set(d.grid_columns, s.grid_columns);
    set(d.grid_rows, s.grid_rows);
    set(d.column_gap, s.column_gap);
    set(d.row_gap, s.row_gap);
    set(d.grid_horizontal, s.grid_horizontal);
    set(d.grid_vertical, s.grid_vertical);
    set(d.grid_column_span, s.grid_column_span);
    set(d.grid_row_span, s.grid_row_span);
    set(d.grid_auto_rows, s.grid_auto_rows);
    set(d.grid_auto_columns, s.grid_auto_columns);
    set(d.grid_auto_flow, s.grid_auto_flow);
    set(d.grid_fill_columns, s.grid_fill_columns);
    set(d.width_layouts, s.width_layouts);
    set(d.grid_column, s.grid_column);
    set(d.grid_row, s.grid_row);
    set(d.position, s.position);
    set(d.left, s.left);
    set(d.top, s.top);
    set(d.right, s.right);
    set(d.bottom, s.bottom);
    set(d.containing, s.containing);
    set(d.positioned, s.positioned);
    set(d.z_index, s.z_index);
    set(d.composition, s.composition);
    set(d.backdrop_blur, s.backdrop_blur);
    set(d.clip_shape, s.clip_shape);
    set(d.overflow, s.overflow);
    set(d.width, s.width);
    set(d.height, s.height);
    set(d.min_width, s.min_width);
    set(d.min_height, s.min_height);
    set(d.max_width, s.max_width);
    set(d.max_height, s.max_height);
    set(d.margin, s.margin);
    set(d.border, s.border);
    set(d.padding, s.padding);
    set(d.gap, s.gap);
    set(d.grow, s.grow);
    set(d.shrink, s.shrink);
    set(d.visibility, s.visibility);
    set(d.opacity, s.opacity);
    set(d.background, s.background);
    set(d.background_gradient, s.background_gradient);
    set(d.box_shadow, s.box_shadow);
    set(d.extra_shadows, s.extra_shadows);
    set(d.outline, s.outline);
    set(d.background_shape, s.background_shape);
    set(d.background_antialias, s.background_antialias);
    set(d.background_procedural, s.background_procedural);
    set(d.background_custom_shape, s.background_custom_shape);
    set(d.transition, s.transition);
    set(d.child_presence, s.child_presence);
    set(d.transform, s.transform);
    set(d.border_color, s.border_color);
    set(d.corner_radius, s.corner_radius);
    set(d.text.font, s.text.font);
    set(d.text.size, s.text.size);
    set(d.text.line_height, s.text.line_height);
    set(d.text.weight, s.text.weight);
    set(d.color, s.color);
}
} // namespace

void apply(const StyleDeclarations& d, ResolvedStyle& s) { copy_declared(d, s); }
void apply(const StyleDeclarations& d, StyleDeclarations& s) { copy_declared(d, s); }

// Primitive defaults are valid, so only declared values (and a min/max pair declared together) report.
std::vector<Diagnostic> validate(const StyleDeclarations& declarations, std::string_view path) {
    ResolvedStyle style;
    apply(declarations, style);
    return validate(style, path);
}

std::vector<Diagnostic> validate(const StyleSheet& sheet) {
    auto errors = detail::validate_theme_bindings(sheet);
    detail::Checker check(errors);
    for (std::size_t i = 0; i < sheet.rules.size(); ++i) {
        const auto& rule = sheet.rules[i];
        const auto path = index_path("/rules", i);
        const auto& selector = rule.selector;
        check.enumeration(selector.kind, StyleSelector::Kind::id, path + "/selector/kind");
        if (selector.kind == StyleSelector::Kind::type)
            check.enumeration(selector.type, NodeKind::text, path + "/selector/type");
        else if (selector.kind == StyleSelector::Kind::class_name || selector.kind == StyleSelector::Kind::id) {
            const auto& name = selector.name;
            if (!detail::valid_utf8(name))
                check.error("invalid_utf8", path + "/selector/name", "Use valid UTF-8 text.");
            else if (name.empty() ||
                     std::any_of(name.begin(), name.end(), [](unsigned char c) { return c < 0x20 || c == 0x7f; }))
                check.error("invalid_identifier", path + "/selector/name",
                            "Class names and IDs must be nonempty and contain no control characters.");
        }
        auto declared = validate(rule.declarations, path + "/declarations");
        errors.insert(errors.end(), declared.begin(), declared.end());
    }
    return errors;
}

namespace {
// Each node's parent by NodeHandle::index; tree indices are preorder, so every parent precedes its children.
std::vector<std::uint32_t> parent_indices(const UiTree& tree) {
    std::vector<std::uint32_t> parents(tree.size(), 0);
    for (std::uint32_t i = 0; i < tree.size(); ++i)
        for (const auto child : tree.children({tree.root().tree, i})) parents[child.index] = i;
    return parents;
}

// Each distinct widget look once, in node order, located at the first node that has it. Nodes share a look by
// pointer, so it is checked and its variables applied once per pass, not once per node.
std::vector<detail::LookSite> look_sites(std::span<const WidgetDefault> defaults) {
    std::vector<detail::LookSite> sites;
    std::unordered_map<const WidgetLook*, std::size_t> seen;
    for (std::size_t i = 0; i < defaults.size(); ++i)
        if (const auto* look = defaults[i].look.get(); look && seen.emplace(look, sites.size()).second)
            sites.push_back({look, index_path("/defaults", i) + "/look"});
    return sites;
}

// Limits a resolved style's timing to the motion preference; every presented value stays its own.
void limit_motion(ResolvedStyle& style, Motion motion) {
    if (motion == Motion::full) return;
    if (motion == Motion::none) {
        style.transition.reset();
        style.child_presence.reset();
        return;
    }
    const auto shorten = [](auto& timing) {
        timing.duration = std::min(timing.duration, reduced_motion_duration);
        timing.delay = 0;
    };
    if (style.transition) {
        const auto& named = style.transition->properties;
        const auto& own = style.transition->timings;
        Transition kept{.properties = {.opacity = named.opacity,
                                       .background = named.background,
                                       .border_color = named.border_color,
                                       .color = named.color,
                                       .corner_radius = named.corner_radius,
                                       .box_shadow = named.box_shadow,
                                       .outline = named.outline},
                        .duration = style.transition->duration,
                        .easing = style.transition->easing,
                        .timings = {.opacity = own.opacity,
                                    .background = own.background,
                                    .border_color = own.border_color,
                                    .color = own.color,
                                    .corner_radius = own.corner_radius,
                                    .box_shadow = own.box_shadow,
                                    .outline = own.outline},
                        .curve = style.transition->curve};
        shorten(kept);
        for (auto field :
             {&TransitionTimings::opacity, &TransitionTimings::background, &TransitionTimings::border_color,
              &TransitionTimings::color, &TransitionTimings::corner_radius, &TransitionTimings::box_shadow,
              &TransitionTimings::outline})
            if (auto& timing = kept.timings.*field) shorten(*timing);
        if (kept.properties.any())
            style.transition = kept;
        else
            style.transition.reset();
    }
    if (style.child_presence) {
        shorten(style.child_presence->enter);
        shorten(style.child_presence->exit);
    }
}

std::vector<Diagnostic> validate_input_shape(const StyleInput& input) {
    std::vector<Diagnostic> errors;
    detail::Checker check(errors);
    if (!input.tree) check.error("missing_input", "/tree", "Provide the UiTree to style.");
    check.enumeration(input.motion, Motion::none, "/motion");
    if (!input.sheet)
        check.error("missing_input", "/sheet", "Provide a StyleSheet; it may have no rules.");
    else {
        auto sheet = validate(*input.sheet);
        for (auto& diagnostic : sheet) diagnostic.path = "/sheet" + diagnostic.path;
        errors.insert(errors.end(), sheet.begin(), sheet.end());
    }
    if (input.tree) {
        const auto& tree = *input.tree;
        for (std::size_t i = 0; i < input.state.hovered.size(); ++i)
            check_handle(tree, input.state.hovered[i], index_path("/state/hovered", i), check);
        for (std::size_t i = 0; i < input.state.active.size(); ++i)
            check_handle(tree, input.state.active[i], index_path("/state/active", i), check);
        if (input.state.focused) check_handle(tree, *input.state.focused, "/state/focused", check);
        for (std::size_t i = 0; i < input.state.drop_targets.size(); ++i)
            check_handle(tree, input.state.drop_targets[i], index_path("/state/drop_targets", i), check);
        if (input.state.drop_over) check_handle(tree, *input.state.drop_over, "/state/drop_over", check);
        if (!input.overrides.empty() && input.overrides.size() != tree.size())
            check.error("override_count", "/overrides",
                        "Provide no overrides or one per tree node (" + std::to_string(tree.size()) +
                            "), indexed by NodeHandle::index.");
        if (!input.defaults.empty() && input.defaults.size() != tree.size())
            check.error("default_count", "/defaults",
                        "Provide no widget defaults or one per tree node (" + std::to_string(tree.size()) +
                            "), indexed by NodeHandle::index.");
    }
    for (std::size_t i = 0; i < input.overrides.size(); ++i) {
        auto declared = validate(input.overrides[i], index_path("/overrides", i));
        errors.insert(errors.end(), declared.begin(), declared.end());
    }
    for (std::size_t i = 0; i < input.defaults.size(); ++i) {
        auto declared = validate(input.defaults[i].declarations, index_path("/defaults", i));
        errors.insert(errors.end(), declared.begin(), declared.end());
    }
    if (input.tree && input.defaults.size() == input.tree->size()) {
        const auto parents = parent_indices(*input.tree);
        for (std::uint32_t i = 0; i < input.defaults.size(); ++i) {
            const auto owner = input.defaults[i].owner;
            if (!owner) continue;
            auto at = i;
            while (at != 0 && at > *owner) at = parents[at];
            if (at != *owner || *owner == i)
                check.error("default_owner", index_path("/defaults", i) + "/owner",
                            "Name an ancestor of the node as its owner, by NodeHandle::index.");
        }
    }
    for (const auto& site : look_sites(input.defaults)) {
        auto looked = detail::validate_look(*site.look, site.path);
        errors.insert(errors.end(), looked.begin(), looked.end());
    }
    return errors;
}
} // namespace

std::vector<Diagnostic> validate(const StyleInput& input) {
    auto errors = validate_input_shape(input);
    if (errors.empty())
        errors = detail::prepare_theme(input.theme, *input.sheet, look_sites(input.defaults)).diagnostics;
    return errors;
}

Result<std::vector<ResolvedStyle>> resolve_styles(const StyleInput& input) {
    auto errors = validate_input_shape(input);
    if (!errors.empty()) return {std::nullopt, std::move(errors)};
    const auto& tree = *input.tree;
    const auto& rules = input.sheet->rules;
    const auto sites = look_sites(input.defaults);
    auto prepared = detail::prepare_theme(input.theme, *input.sheet, sites);
    if (!prepared) return {std::nullopt, std::move(prepared.diagnostics)};
    std::unordered_map<const WidgetLook*, const detail::PreparedLook*> looks;
    for (std::size_t i = 0; i < sites.size(); ++i) looks.emplace(sites[i].look, &prepared.value->looks[i]);

    const auto parents = parent_indices(tree);

    std::vector<NodeStates> states(tree.size());
    const auto mark = [&](const std::vector<NodeHandle>& nodes, bool NodeStates::* state) {
        for (const auto node : nodes) {
            for (auto index = node.index;; index = parents[index]) {
                if (states[index].*state) break; // Ancestors are already marked.
                states[index].*state = true;
                if (index == 0) break;
            }
        }
    };
    mark(input.state.hovered, &NodeStates::hover);
    mark(input.state.active, &NodeStates::active);
    if (input.state.focused) states[input.state.focused->index].focus = true;
    for (const auto node : input.state.drop_targets) states[node.index].drop_target = true;
    if (const auto over = input.state.drop_over) states[over->index].drop_target = states[over->index].drop_over = true;
    for (std::uint32_t i = 0; i < tree.size(); ++i) {
        auto& node = states[i];
        node.disabled =
            std::get<bool>(*effective_property(*tree.get({tree.root().tree, i}), property_names::disabled)) ||
            detail::tree_ancestor_disabled(tree, *tree.get({tree.root().tree, i})) ||
            (i != 0 && states[parents[i]].disabled);
        const auto& properties = tree.get({tree.root().tree, i})->properties;
        const auto selected = properties.find("selected");
        const auto* flag = selected == properties.end() ? nullptr : std::get_if<bool>(&selected->second);
        node.selected = flag ? *flag : i != 0 && states[parents[i]].selected;
        if (node.disabled) node.hover = node.active = node.focus = node.drop_target = node.drop_over = false;
    }

    const std::optional<RuleIndex> theme_index =
        input.theme ? std::optional<RuleIndex>(input.theme->defaults.rules) : std::nullopt;
    const RuleIndex sheet_index(rules);
    std::vector<std::uint32_t> candidates;
    std::vector<ResolvedStyle> styles(tree.size());
    for (std::uint32_t i = 0; i < tree.size(); ++i) {
        const auto& node = *tree.get({tree.root().tree, i});
        auto& style = styles[i];
        if (i != 0) {
            style.text = styles[parents[i]].text;
            style.color = styles[parents[i]].color;
        }
        // Scoped rules follow the others; in each group stateless rules apply before stateful ones, in rule order.
        const auto layer = [&](const auto& layer_rules, const RuleIndex& index, const auto& declarations) {
            index.candidates(node, candidates);
            for (const bool scoped : {false, true})
                for (const bool stateful : {false, true})
                    for (const auto r : candidates) {
                        const auto& rule = layer_rules[r];
                        if (rule.scoped == scoped && rule.selector.states.any() == stateful &&
                            matches(rule.selector, node, states[i]))
                            apply(declarations[r], style);
                    }
        };
        if (!input.defaults.empty()) {
            const auto& widget = input.defaults[i];
            apply(widget.declarations, style);
            if (widget.look) {
                const auto& look = *looks.at(widget.look.get());
                apply(look.declarations, style);
                const auto& states_looks = widget.look->states;
                const auto parent = i != 0 ? parents[i] : i;
                for (std::size_t s = 0; s < states_looks.size(); ++s) {
                    const auto subject = states_looks[s].subject;
                    const auto at = subject == StateSubject::self     ? i
                                    : subject == StateSubject::parent ? parent
                                                                      : widget.owner.value_or(parent);
                    if (matches(states_looks[s].states, states[at])) apply(look.states[s], style);
                }
            }
        }
        if (input.theme) layer(input.theme->defaults.rules, *theme_index, prepared.value->theme);
        layer(rules, sheet_index, prepared.value->sheet);
        if (!input.overrides.empty()) apply(input.overrides[i], style);
        auto resolved = validate(style, index_path("/nodes", i));
        errors.insert(errors.end(), resolved.begin(), resolved.end());
        limit_motion(style, input.motion); // After validation, so a declaration's errors do not depend on it.
    }
    if (!errors.empty()) return {std::nullopt, std::move(errors)};
    return {std::move(styles), {}};
}

} // namespace kumihimo
