#include <kumihimo/style/style_sheet.hpp>
#include <kumihimo/ui/property_metadata.hpp>
#include "../detail/collection.hpp"
#include "../detail/checks.hpp"
#include "../detail/style_resolution.hpp"
#include "../ui/json_detail.hpp"
#include "theme_detail.hpp"
#include <algorithm>
#include <cstdint>
#include <iterator>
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
         selected = false, open = false;
    bool operator==(const NodeStates&) const = default;
};

bool matches(const StyleStates& required, const NodeStates& states) {
    return (!required.hover || states.hover) && (!required.active || states.active) &&
           (!required.focus || states.focus) && (!required.disabled || states.disabled) &&
           (!required.drop_target || states.drop_target) && (!required.drop_over || states.drop_over) &&
           (!required.selected || states.selected) && (!required.open || states.open);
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
    set(d.blur, s.blur);
    set(d.effect, s.effect);
    set(d.clip_shape, s.clip_shape);
    set(d.mask, s.mask);
    set(d.color_matrix, s.color_matrix);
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
    set(d.border_gradient, s.border_gradient);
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
    set(d.text.letter_spacing, s.text.letter_spacing);
    set(d.text_overflow, s.text_overflow);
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
// Each distinct widget look once, in node order, located at the first node that has it. Nodes share a look by
// pointer, so it is checked and its variables applied once per pass, not once per node.
std::vector<detail::LookSite> look_sites(std::span<const detail::NodeStyles> nodes) {
    std::vector<detail::LookSite> sites;
    std::unordered_map<const WidgetLook*, std::size_t> seen;
    for (std::size_t i = 0; i < nodes.size(); ++i)
        if (const auto* look = nodes[i].widget_look(); look && seen.emplace(look, sites.size()).second)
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
                                       .outline = named.outline,
                                       .color_matrix = named.color_matrix,
                                       .blur = named.blur},
                        .duration = style.transition->duration,
                        .easing = style.transition->easing,
                        .timings = {.opacity = own.opacity,
                                    .background = own.background,
                                    .border_color = own.border_color,
                                    .color = own.color,
                                    .corner_radius = own.corner_radius,
                                    .box_shadow = own.box_shadow,
                                    .outline = own.outline,
                                    .color_matrix = own.color_matrix,
                                    .blur = own.blur},
                        .curve = style.transition->curve};
        shorten(kept);
        for (auto field :
             {&TransitionTimings::opacity, &TransitionTimings::background, &TransitionTimings::border_color,
              &TransitionTimings::color, &TransitionTimings::corner_radius, &TransitionTimings::box_shadow,
              &TransitionTimings::outline, &TransitionTimings::color_matrix, &TransitionTimings::blur})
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

// The interaction state names nodes of this tree.
void check_state(const UiTree& tree, const InteractionState& state, std::vector<Diagnostic>& errors) {
    detail::Checker check(errors);
    for (std::size_t i = 0; i < state.hovered.size(); ++i)
        check_handle(tree, state.hovered[i], index_path("/state/hovered", i), check);
    for (std::size_t i = 0; i < state.active.size(); ++i)
        check_handle(tree, state.active[i], index_path("/state/active", i), check);
    if (state.focused) check_handle(tree, *state.focused, "/state/focused", check);
    for (std::size_t i = 0; i < state.drop_targets.size(); ++i)
        check_handle(tree, state.drop_targets[i], index_path("/state/drop_targets", i), check);
    if (state.drop_over) check_handle(tree, *state.drop_over, "/state/drop_over", check);
    if (state.open) check_handle(tree, *state.open, "/state/open", check);
}

std::vector<Diagnostic> validate_input_shape(const detail::StyleRequest& input) {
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
        check_state(tree, input.state, errors);
        if (input.override_count != 0 && input.override_count != tree.size())
            check.error("override_count", "/overrides",
                        "Provide no overrides or one per tree node (" + std::to_string(tree.size()) +
                            "), indexed by NodeHandle::index.");
        if (input.default_count != 0 && input.default_count != tree.size())
            check.error("default_count", "/defaults",
                        "Provide no widget defaults or one per tree node (" + std::to_string(tree.size()) +
                            "), indexed by NodeHandle::index.");
    }
    for (std::size_t i = 0; i < input.override_count; ++i) {
        auto declared = validate(*input.nodes[i].overrides, index_path("/overrides", i));
        errors.insert(errors.end(), declared.begin(), declared.end());
    }
    for (std::size_t i = 0; i < input.default_count; ++i) {
        auto declared = validate(*input.nodes[i].defaults, index_path("/defaults", i));
        errors.insert(errors.end(), declared.begin(), declared.end());
    }
    if (input.tree && input.default_count == input.tree->size()) {
        const auto parents = detail::TreeShape(*input.tree).parents;
        for (std::uint32_t i = 0; i < input.default_count; ++i) {
            const auto owner = input.nodes[i].owner;
            if (!owner) continue;
            auto at = i;
            while (at != 0 && at > *owner) at = parents[at];
            if (at != *owner || *owner == i)
                check.error("default_owner", index_path("/defaults", i) + "/owner",
                            "Name an ancestor of the node as its owner, by NodeHandle::index.");
        }
    }
    for (const auto& site : look_sites(input.nodes)) {
        auto looked = detail::validate_look(*site.look, site.path);
        errors.insert(errors.end(), looked.begin(), looked.end());
    }
    return errors;
}
} // namespace

std::vector<Diagnostic> validate(const StyleInput& borrowed) {
    const detail::StyleRequest input(borrowed);
    auto errors = validate_input_shape(input);
    if (errors.empty()) errors = detail::prepare_theme(input.theme, *input.sheet, look_sites(input.nodes)).diagnostics;
    return errors;
}

namespace detail {

// What a sheet, a theme and the looks of a tree resolve with, whichever tree has those looks.
struct StyleResolution::Rules {
    const StyleSheet* sheet;
    const Theme* theme;
    PreparedStyles prepared;
    std::optional<RuleIndex> theme_index;
    RuleIndex sheet_index;
    std::unordered_map<const WidgetLook*, const PreparedLook*> looks;
    std::vector<std::shared_ptr<const WidgetLook>> held; // Keeps the looks, which their addresses identify.
};

struct StyleResolution::Kept {
    const UiTree* tree;
    std::shared_ptr<const Rules> rules;
    Motion motion;
    TreeShape shape;
    std::vector<NodeStates> settled;        // Each node's disabled and selected states, which no interaction changes.
    std::vector<const PreparedLook*> looks; // Each node's, or null; empty without widget defaults.

    Kept(const StyleRequest& input, std::shared_ptr<const Rules> shared, TreeShape tree_shape)
        : tree(input.tree), rules(std::move(shared)), motion(input.motion), shape(std::move(tree_shape)),
          settled(tree->size()) {
        if (input.default_count != 0) {
            looks.resize(tree->size());
            for (std::size_t i = 0; i < looks.size(); ++i)
                if (const auto* look = input.nodes[i].widget_look()) looks[i] = rules->looks.at(look);
        }
        for (std::uint32_t i = 0; i < settled.size(); ++i) {
            auto& state = settled[i];
            const auto parent = shape.parents[i];
            const auto& node = *tree->get({tree->root().tree, i});
            // A tree item's logical parent precedes it, as its parent does.
            const auto above = tree_parent_of(*tree, node);
            state.disabled = std::get<bool>(*effective_property(node, property_names::disabled)) ||
                             (above && settled[above->index].disabled) || (i != 0 && settled[parent].disabled);
            const auto selected = node.properties.find("selected");
            const auto* flag = selected == node.properties.end() ? nullptr : std::get_if<bool>(&selected->second);
            state.selected = flag ? *flag : i != 0 && settled[parent].selected;
        }
    }

    // Every node's states under this interaction.
    std::vector<NodeStates> states(const InteractionState& state) const {
        auto states = settled;
        const auto mark = [&](const std::vector<NodeHandle>& nodes, bool NodeStates::* flag) {
            for (const auto node : nodes) {
                for (auto index = node.index;; index = shape.parents[index]) {
                    if (states[index].*flag) break; // Ancestors are already marked.
                    states[index].*flag = true;
                    if (index == 0) break;
                }
            }
        };
        mark(state.hovered, &NodeStates::hover);
        mark(state.active, &NodeStates::active);
        if (state.focused) states[state.focused->index].focus = true;
        for (const auto node : state.drop_targets) states[node.index].drop_target = true;
        if (const auto over = state.drop_over) states[over->index].drop_target = states[over->index].drop_over = true;
        if (state.open) states[state.open->index].open = true;
        for (auto& node : states)
            if (node.disabled) node.hover = node.active = node.focus = node.drop_target = node.drop_over = false;
        return states;
    }

    // Resolves one node over the values it inherits, which `style` holds, and reports an invalid result.
    void resolve(const StyleRequest& input, std::span<const NodeStates> states, std::uint32_t i, ResolvedStyle& style,
                 std::vector<std::uint32_t>& candidates, std::vector<Diagnostic>& errors) const {
        const auto& node = *tree->get({tree->root().tree, i});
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
        if (input.default_count != 0) {
            const auto& widget = input.nodes[i];
            apply(*widget.defaults, style);
            if (const auto* widget_look = widget.widget_look()) {
                const auto& look = *looks[i];
                apply(look.declarations, style);
                const auto& states_looks = widget_look->states;
                const auto parent = shape.parents[i];
                for (std::size_t s = 0; s < states_looks.size(); ++s) {
                    const auto subject = states_looks[s].subject;
                    const auto at = subject == StateSubject::self     ? i
                                    : subject == StateSubject::parent ? parent
                                                                      : widget.owner.value_or(parent);
                    if (matches(states_looks[s].states, states[at])) apply(look.states[s], style);
                }
            }
        }
        if (rules->theme) layer(rules->theme->defaults.rules, *rules->theme_index, rules->prepared.theme);
        layer(rules->sheet->rules, rules->sheet_index, rules->prepared.sheet);
        if (input.override_count != 0) apply(*input.nodes[i].overrides, style);
        auto resolved = validate(style, index_path("/nodes", i));
        errors.insert(errors.end(), std::make_move_iterator(resolved.begin()), std::make_move_iterator(resolved.end()));
        limit_motion(style, motion); // After validation, so a declaration's errors do not depend on it.
    }
};

StyleResolution::StyleResolution() = default;
StyleResolution::~StyleResolution() = default;
StyleResolution::StyleResolution(StyleResolution&&) noexcept = default;
StyleResolution& StyleResolution::operator=(StyleResolution&&) noexcept = default;

Result<std::vector<std::shared_ptr<ResolvedStyle>>> StyleResolution::resolve_anew(const StyleRequest& input) {
    kept_.reset();
    auto errors = validate_input_shape(input);
    if (!errors.empty()) return {std::nullopt, std::move(errors)};
    const auto& tree = *input.tree;
    const auto sites = look_sites(input.nodes);
    auto prepared = prepare_theme(input.theme, *input.sheet, sites);
    if (!prepared) return {std::nullopt, std::move(prepared.diagnostics)};

    auto rules = std::make_shared<Rules>(
        Rules{input.sheet,
              input.theme,
              std::move(*prepared.value),
              input.theme ? std::optional<RuleIndex>(input.theme->defaults.rules) : std::nullopt,
              RuleIndex(input.sheet->rules),
              {},
              {}});
    for (std::size_t i = 0; i < sites.size(); ++i) rules->looks.emplace(sites[i].look, &rules->prepared.looks[i]);
    std::vector<bool> held(sites.size());
    for (const auto& node : input.nodes)
        if (const auto* look = node.widget_look()) {
            const auto at = static_cast<std::size_t>(rules->looks.at(look) - rules->prepared.looks.data());
            if (!held[at]) rules->held.push_back(*node.look);
            held[at] = true;
        }
    auto kept = std::make_unique<Kept>(input, std::move(rules), TreeShape(tree));
    const auto& parents = kept->shape.parents;
    const auto states = kept->states(input.state);
    std::vector<std::uint32_t> candidates;
    std::vector<std::shared_ptr<ResolvedStyle>> styles;
    styles.reserve(tree.size());
    for (std::uint32_t i = 0; i < tree.size(); ++i) {
        auto& style = *styles.emplace_back(std::make_shared<ResolvedStyle>());
        if (i != 0) {
            style.text = styles[parents[i]]->text;
            style.color = styles[parents[i]]->color;
        }
        kept->resolve(input, states, i, style, candidates, errors);
    }
    if (!errors.empty()) return {std::nullopt, std::move(errors)};
    kept_ = std::move(kept);
    return {std::move(styles), {}};
}

Result<SharedStyles> StyleResolution::resolve(const StyleRequest& input) {
    auto styles = resolve_anew(input);
    if (!styles) return {std::nullopt, std::move(styles.diagnostics)};
    return {SharedStyles(std::make_move_iterator(styles.value->begin()), std::make_move_iterator(styles.value->end())),
            {}};
}

std::optional<SharedStyles> StyleResolution::followed(const PriorStyles& prior, const TreeMatch& match,
                                                      const StyleRequest& input) {
    const auto* earlier = prior.resolution->kept_.get();
    const auto count = input.tree ? input.tree->size() : 0;
    if (!earlier || count == 0 || earlier->rules->sheet != input.sheet || earlier->rules->theme != input.theme ||
        earlier->motion != input.motion || match.from.size() != count || input.override_count != count ||
        input.default_count != count || prior.styles.size() != earlier->tree->size() ||
        prior.nodes.size() != prior.styles.size())
        return std::nullopt;
    const WidgetLook* seen = nullptr;
    for (const auto& node : input.nodes)
        if (const auto* look = node.widget_look(); look && look != seen) {
            if (!earlier->rules->looks.contains(look)) return std::nullopt;
            seen = look;
        }
    std::vector<Diagnostic> errors;
    check_state(*input.tree, input.state, errors);
    if (!errors.empty()) return std::nullopt;

    auto kept = std::make_unique<Kept>(input, earlier->rules, TreeShape(*input.tree));
    const auto& parents = kept->shape.parents;
    const auto before = earlier->states(*prior.state), states = kept->states(input.state);
    // Nodes that take what they declare from the same element share it.
    const auto same = [](const StyleDeclarations* a, const StyleDeclarations* b) { return a == b || *a == *b; };
    // Whether nothing the style of node `i` depends on differs from its counterpart's.
    const auto stands = [&](std::uint32_t i, const SharedStyles& styles) {
        const auto from = match.from[i];
        if (from == no_counterpart || before[from] != states[i]) return false;
        const auto& node = *input.tree->get({input.tree->root().tree, i});
        const auto& old = *earlier->tree->get({earlier->tree->root().tree, from});
        const auto &widget = input.nodes[i], &old_widget = prior.nodes[from];
        const auto* look = widget.widget_look();
        if (look != old_widget.widget_look() || node.id != old.id || node.classes != old.classes ||
            !same(widget.overrides, old_widget.overrides) || !same(widget.defaults, old_widget.defaults))
            return false;
        const auto parent = parents[i], old_parent = earlier->shape.parents[from];
        if (look && (states[parent] != before[old_parent] ||
                     states[widget.owner.value_or(parent)] != before[old_widget.owner.value_or(old_parent)]))
            return false;
        if (i == 0) return true;
        const auto &above = *styles[parent], &old_above = prior.styles[old_parent];
        return &above == &old_above || (above.text == old_above.text && above.color == old_above.color);
    };
    std::vector<std::uint32_t> candidates;
    SharedStyles styles;
    styles.reserve(count);
    for (std::uint32_t i = 0; i < count; ++i) {
        const auto parent = parents[i];
        if (const auto owner = input.nodes[i].owner) {
            auto at = i;
            while (at != 0 && at > *owner) at = parents[at];
            if (at != *owner || *owner == i) return std::nullopt;
        }
        if (stands(i, styles)) {
            styles.push_back(prior.styles.share(match.from[i]));
            continue;
        }
        if (!validate(*input.nodes[i].overrides, {}).empty() || !validate(*input.nodes[i].defaults, {}).empty())
            return std::nullopt;
        auto resolved = std::make_shared<ResolvedStyle>();
        auto& style = *resolved;
        if (i != 0) {
            style.text = styles[parent]->text;
            style.color = styles[parent]->color;
        }
        kept->resolve(input, states, i, style, candidates, errors);
        if (!errors.empty()) return std::nullopt;
        // Later stages compare styles, which costs nothing for one the presentations share.
        const auto from = match.from[i];
        if (from != no_counterpart && style == prior.styles[from])
            styles.push_back(prior.styles.share(from));
        else
            styles.push_back(std::move(resolved));
    }
    kept_ = std::move(kept);
    return styles;
}

Result<SharedStyles> StyleResolution::follow(const PriorStyles& prior, const TreeMatch& match,
                                             const StyleRequest& input) {
    // A rejected input is resolved in full, which reports every one of its diagnostics.
    if (auto styles = followed(prior, match, input)) return {std::move(*styles), {}};
    return resolve(input);
}

bool StyleResolution::keeps(const StyleRequest& input) const noexcept {
    return kept_ && kept_->tree == input.tree && kept_->rules->sheet == input.sheet &&
           kept_->rules->theme == input.theme && kept_->motion == input.motion;
}

Result<std::vector<RestyledNode>> StyleResolution::restyle(const StyleRequest& input, const InteractionState& from,
                                                           StyleView current) const {
    std::vector<Diagnostic> errors;
    check_state(*input.tree, input.state, errors);
    if (!errors.empty()) return {std::nullopt, std::move(errors)};
    const auto& parents = kept_->shape.parents;
    const auto before = kept_->states(from), states = kept_->states(input.state);
    const auto changed = [&](std::uint32_t node) { return before[node] != states[node]; };

    std::vector<RestyledNode> restyled;
    // Each node's place in `restyled` plus one, or zero while it keeps its style. Parents precede children, so what a
    // node inherits is settled before the node is reached.
    std::vector<std::uint32_t> place(states.size(), 0);
    std::vector<std::uint32_t> candidates;
    for (std::uint32_t i = 0; i < states.size(); ++i) {
        const auto parent = parents[i];
        bool reached = changed(i);
        // A part's look can match the states of its parent or its owner.
        if (!reached && !kept_->looks.empty() && kept_->looks[i])
            reached = (i != 0 && changed(parent)) || (input.nodes[i].owner && changed(*input.nodes[i].owner));
        const auto* inherited = i == 0 ? nullptr : &current[parent];
        if (i != 0 && place[parent] != 0) {
            const auto& style = *restyled[place[parent] - 1].style;
            reached = reached || style.text != inherited->text || style.color != inherited->color;
            inherited = &style;
        }
        if (!reached) continue;
        ResolvedStyle style;
        if (inherited) {
            style.text = inherited->text;
            style.color = inherited->color;
        }
        kept_->resolve(input, states, i, style, candidates, errors);
        if (style == current[i]) continue;
        restyled.push_back({i, std::make_shared<const ResolvedStyle>(std::move(style))});
        place[i] = static_cast<std::uint32_t>(restyled.size());
    }
    if (!errors.empty()) return {std::nullopt, std::move(errors)};
    return {std::move(restyled), {}};
}

} // namespace detail

Result<std::vector<ResolvedStyle>> resolve_styles(const StyleInput& input) {
    auto resolved = detail::StyleResolution().resolve_anew(input);
    if (!resolved) return {std::nullopt, std::move(resolved.diagnostics)};
    std::vector<ResolvedStyle> styles;
    styles.reserve(resolved.value->size());
    for (auto& style : *resolved.value) styles.push_back(std::move(*style));
    return {std::move(styles), {}};
}

} // namespace kumihimo
