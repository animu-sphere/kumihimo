#include "theme_detail.hpp"
#include "../detail/checks.hpp"
#include "../ui/json_detail.hpp"
#include <algorithm>
#include <array>
#include <map>
#include <set>

namespace kumihimo {
namespace {

std::string at(std::string_view path, std::size_t index) { return std::string(path) + "/" + std::to_string(index); }
void append(std::vector<Diagnostic>& to, std::vector<Diagnostic> from, std::string_view prefix = {}) {
    for (auto& d : from) {
        d.path.insert(0, prefix);
        to.push_back(std::move(d));
    }
}
void name_check(std::string_view name, const std::string& path, detail::Checker& check) {
    if (name.size() > max_theme_name_bytes)
        check.error("theme_name_bound", path, "Use at most 128 UTF-8 bytes for a theme variable name.");
    else if (!detail::valid_utf8(name))
        check.error("invalid_utf8", path, "Use valid UTF-8 text.");
    else if (name.empty() ||
             std::any_of(name.begin(), name.end(), [](unsigned char c) { return c < 0x20 || c == 0x7f; }))
        check.error("invalid_identifier", path,
                    "Theme variable names must be nonempty and contain no control characters.");
}

enum class Assignment { ok, unknown, wrong_type };
// This table routes into the existing declaration contract rather than defining
// another numeric/unit policy. A null value performs only property lookup.
Assignment assign(StyleDeclarations& d, std::string_view property, const ThemeValue* value) {
#define FIELD(name, field)                                                                                             \
    if (property == name) {                                                                                            \
        if (!value) return Assignment::ok;                                                                             \
        using T = typename decltype(d.field)::value_type;                                                              \
        if (const auto* typed = std::get_if<T>(value)) {                                                               \
            d.field = *typed;                                                                                          \
            return Assignment::ok;                                                                                     \
        }                                                                                                              \
        return Assignment::wrong_type;                                                                                 \
    }
    FIELD("display", display)
    FIELD("direction", direction)
    FIELD("flex_wrap", flex_wrap)
    FIELD("align_content", align_content)
    FIELD("justify", justify)
    FIELD("align", align)
    FIELD("align_self", align_self)
    FIELD("stack_horizontal", stack_horizontal)
    FIELD("stack_vertical", stack_vertical)
    FIELD("grid_columns", grid_columns)
    FIELD("grid_rows", grid_rows)
    FIELD("column_gap", column_gap)
    FIELD("row_gap", row_gap)
    FIELD("grid_horizontal", grid_horizontal)
    FIELD("grid_vertical", grid_vertical)
    FIELD("grid_column_span", grid_column_span)
    FIELD("grid_row_span", grid_row_span)
    FIELD("grid_auto_rows", grid_auto_rows)
    FIELD("grid_auto_columns", grid_auto_columns)
    FIELD("grid_auto_flow", grid_auto_flow)
    FIELD("grid_fill_columns", grid_fill_columns)
    FIELD("grid_column", grid_column)
    FIELD("grid_row", grid_row)
    FIELD("position", position)
    FIELD("left", left)
    FIELD("top", top)
    FIELD("right", right)
    FIELD("bottom", bottom)
    FIELD("containing", containing)
    FIELD("positioned", positioned)
    FIELD("z_index", z_index)
    FIELD("overflow", overflow)
    FIELD("width", width)
    FIELD("height", height)
    FIELD("min_width", min_width)
    FIELD("min_height", min_height)
    FIELD("max_width", max_width)
    FIELD("max_height", max_height)
    FIELD("aspect_ratio", aspect_ratio)
    FIELD("margin", margin)
    FIELD("border", border)
    FIELD("padding", padding)
    FIELD("gap", gap)
    FIELD("grow", grow)
    FIELD("shrink", shrink)
    FIELD("visibility", visibility)
    FIELD("opacity", opacity)
    FIELD("background", background)
    FIELD("background_gradient", background_gradient)
    FIELD("border_gradient", border_gradient)
    FIELD("mask", mask)
    FIELD("box_shadow", box_shadow)
    FIELD("extra_shadows", extra_shadows)
    FIELD("outline", outline)
    FIELD("background_shape", background_shape)
    FIELD("background_antialias", background_antialias)
    FIELD("background_procedural", background_procedural)
    FIELD("transition", transition)
    FIELD("transform", transform)
    FIELD("child_presence", child_presence)
    FIELD("background_custom_shape", background_custom_shape)
    FIELD("border_color", border_color)
    FIELD("corner_radius", corner_radius)
    FIELD("text/font", text.font)
    FIELD("text/size", text.size)
    FIELD("text/line_height", text.line_height)
    FIELD("text/weight", text.weight)
    FIELD("text/letter_spacing", text.letter_spacing)
    FIELD("color", color)
#undef FIELD
    // One field of the outline: it refines the outline the same rule declares or binds, or makes a default one, so a
    // focus look can give its ring the theme's focus color without restating its width and offset.
#define OUTLINE_FIELD(name, field)                                                                                     \
    if (property == name) {                                                                                            \
        if (!value) return Assignment::ok;                                                                             \
        const auto* typed = std::get_if<decltype(Outline::field)>(value);                                              \
        if (!typed) return Assignment::wrong_type;                                                                     \
        if (!d.outline || !*d.outline) d.outline = std::optional<Outline>{Outline{}};                                  \
        (**d.outline).field = *typed;                                                                                  \
        return Assignment::ok;                                                                                         \
    }
    OUTLINE_FIELD("outline/color", color)
    OUTLINE_FIELD("outline/gradient", gradient)
    OUTLINE_FIELD("outline/width", width)
    OUTLINE_FIELD("outline/offset", offset)
#undef OUTLINE_FIELD
    return Assignment::unknown;
}
bool outline_field(std::string_view property) { return property.starts_with("outline/"); }
// Rule bindings may also name one parameter of the rule's shader request:
// background_procedural/parameters/<name>, background_custom_shape/parameters/<name> or effect/parameters/<name>.
struct ParameterProperty {
    std::string_view field;
    std::string_view name;
};
std::optional<ParameterProperty> parameter_property(std::string_view property) {
    constexpr std::string_view suffix = "/parameters/";
    for (std::string_view field : {std::string_view("background_procedural"),
                                   std::string_view("background_custom_shape"), std::string_view("effect")})
        if (property.starts_with(field) && property.substr(field.size()).starts_with(suffix))
            return ParameterProperty{field, property.substr(field.size() + suffix.size())};
    return std::nullopt;
}
std::optional<ProceduralValue> parameter_value(const ThemeValue& value) {
    if (const auto* number = std::get_if<float>(&value)) return ProceduralValue{*number};
    if (const auto* color = std::get_if<Color>(&value)) return ProceduralValue{*color};
    return std::nullopt;
}
template<class Request>
bool set_parameter(std::optional<std::optional<Request>>& field, std::string_view name, const ProceduralValue& value) {
    if (!field || !*field || !(**field).parameters.empty()) return false;
    auto& named = (**field).named_parameters;
    if (!named) named.emplace();
    named->insert_or_assign(std::string(name), value);
    return true;
}
bool assign_parameter(StyleDeclarations& d, const ParameterProperty& property, const ProceduralValue& value) {
    if (property.field == "effect") return set_parameter(d.effect, property.name, value);
    return property.field == "background_procedural" ? set_parameter(d.background_procedural, property.name, value)
                                                     : set_parameter(d.background_custom_shape, property.name, value);
}

void value_check(const ThemeValue& value, const std::string& path, std::vector<Diagnostic>& errors) {
    // Float tokens permit zero and +infinity, with the destination's stricter
    // constraints checked on binding. Other types use their ordinary rules.
    constexpr std::array<std::string_view, 34> representative{"max_width",
                                                              "background",
                                                              "width",
                                                              "padding",
                                                              "text/font",
                                                              "left",
                                                              "text/weight",
                                                              "display",
                                                              "direction",
                                                              "justify",
                                                              "align",
                                                              "overflow",
                                                              "visibility",
                                                              "grid_columns",
                                                              "background_gradient",
                                                              "box_shadow",
                                                              "outline",
                                                              "background_shape",
                                                              "background_antialias",
                                                              "position",
                                                              "flex_wrap",
                                                              "z_index",
                                                              "background_procedural",
                                                              "transition",
                                                              "background_custom_shape",
                                                              "transform",
                                                              "child_presence",
                                                              "align_self",
                                                              "grid_auto_rows",
                                                              "grid_column",
                                                              "align_content",
                                                              "grid_auto_flow",
                                                              "containing",
                                                              "extra_shadows"};
    static_assert(representative.size() == std::variant_size_v<ThemeValue>);
    StyleDeclarations d;
    const auto field = representative[value.index()];
    assign(d, field, &value);
    for (auto diagnostic : validate(d)) {
        diagnostic.path = path + diagnostic.path.substr(field.size() + 1);
        errors.push_back(std::move(diagnostic));
    }
}
void reference_check(const ThemeReference& r, const std::string& path, std::vector<Diagnostic>& errors) {
    detail::Checker check(errors);
    name_check(r.name, path + "/name", check);
    if (r.fallback) value_check(*r.fallback, path + "/fallback", errors);
}
bool binding_bound(const StyleSheet& sheet, std::size_t& remaining) {
    for (const auto& rule : sheet.rules) {
        if (rule.variables.size() > remaining) return false;
        remaining -= rule.variables.size();
    }
    return true;
}

class Variables {
public:
    Variables(const Theme* theme, std::vector<Diagnostic>& errors) : theme_(theme), errors_(errors) {
        if (theme) {
            values_.resize(theme->variables.size());
            states_.resize(theme->variables.size());
            for (std::size_t i = 0; i < theme->variables.size(); ++i) indices_.emplace(theme->variables[i].name, i);
        }
    }
    void settle() {
        for (std::size_t i = 0; i < states_.size(); ++i) variable(i);
    }
    std::optional<ThemeValue> reference(const ThemeReference& r, const std::string& path) {
        const auto found = indices_.find(r.name);
        if (found == indices_.end()) {
            if (r.fallback) return r.fallback;
            detail::Checker(errors_).error("theme_missing", path + "/name",
                                           "Declare theme variable '" + r.name + "' or supply a literal fallback.");
            return {};
        }
        if (states_[found->second] == 1) {
            detail::Checker(errors_).error("theme_cycle", path + "/name",
                                           "Remove the alias cycle through theme variable '" + r.name +
                                               "'; fallback cannot hide a cycle.");
            return {};
        }
        auto value = variable(found->second);
        if (!value)
            detail::Checker(errors_).error("theme_unavailable", path + "/name",
                                           "Fix the invalid alias dependency of theme variable '" + r.name + "'.");
        return value;
    }

private:
    std::optional<ThemeValue> variable(std::size_t index) {
        if (states_[index] == 2) return values_[index];
        states_[index] = 1;
        const auto& input = theme_->variables[index].value;
        if (const auto* literal = std::get_if<ThemeValue>(&input))
            values_[index] = *literal;
        else
            values_[index] = reference(std::get<ThemeReference>(input), at("/theme/variables", index) + "/value");
        states_[index] = 2;
        return values_[index];
    }
    const Theme* theme_;
    std::vector<Diagnostic>& errors_;
    std::map<std::string, std::size_t, std::less<>> indices_;
    std::vector<unsigned char> states_;
    std::vector<std::optional<ThemeValue>> values_;
};

// Applies a rule's or look's variables over its literal declarations, located under `path`/variables.
void bind_variables(StyleDeclarations& declarations, const std::vector<ThemeBinding>& bindings, Variables& variables,
                    const std::string& path, std::vector<Diagnostic>& errors) {
    // Whole fields bind first, so a parameter or outline field token refines the
    // request or outline the rule declares or binds regardless of binding order.
    for (const bool refinements : {false, true})
        for (std::size_t j = 0; j < bindings.size(); ++j) {
            const auto& binding = bindings[j];
            const auto parameter = parameter_property(binding.property);
            if ((parameter.has_value() || outline_field(binding.property)) != refinements) continue;
            const auto location = at(path + "/variables", j);
            auto value = variables.reference(binding.variable, location + "/variable");
            if (!value) continue;
            if (parameter) {
                const auto typed = parameter_value(*value);
                if (!typed)
                    detail::Checker(errors).error("theme_type", location + "/variable",
                                                  "Bind a number or color to shader parameter '" +
                                                      std::string(parameter->name) + "'.");
                else if (!assign_parameter(declarations, *parameter, *typed))
                    detail::Checker(errors).error(
                        "theme_parameter_request", location + "/property",
                        "Declare or bind a " + std::string(parameter->field) +
                            " request with named parameters in the same rule before binding its parameters.");
            } else if (assign(declarations, binding.property, &*value) == Assignment::wrong_type)
                detail::Checker(errors).error("theme_type", location + "/variable",
                                              "Use the exact declared style type for '" + binding.property +
                                                  "'; values are not converted.");
        }
    append(errors, validate(declarations, path + "/declarations"));
}

std::vector<StyleDeclarations> materialize(const StyleSheet& sheet, Variables& variables, std::string_view base,
                                           std::vector<Diagnostic>& errors) {
    std::vector<StyleDeclarations> result;
    result.reserve(sheet.rules.size());
    for (std::size_t i = 0; i < sheet.rules.size(); ++i) {
        const auto& rule = sheet.rules[i];
        auto declarations = rule.declarations;
        bind_variables(declarations, rule.variables, variables, at(std::string(base) + "/rules", i), errors);
        result.push_back(std::move(declarations));
    }
    return result;
}

detail::PreparedLook materialize(const WidgetLook& look, Variables& variables, const std::string& path,
                                 std::vector<Diagnostic>& errors) {
    detail::PreparedLook result{look.declarations, {}};
    bind_variables(result.declarations, look.variables, variables, path, errors);
    result.states.reserve(look.states.size());
    for (std::size_t i = 0; i < look.states.size(); ++i) {
        auto declarations = look.states[i].declarations;
        bind_variables(declarations, look.states[i].variables, variables, at(path + "/states", i), errors);
        result.states.push_back(std::move(declarations));
    }
    return result;
}
} // namespace

namespace detail {
std::vector<Diagnostic> check_bindings(const std::vector<ThemeBinding>& bindings, const std::string& base) {
    std::vector<Diagnostic> errors;
    Checker check(errors);
    std::set<std::string, std::less<>> properties;
    for (std::size_t j = 0; j < bindings.size(); ++j) {
        const auto path = at(base + "/variables", j);
        const auto& binding = bindings[j];
        StyleDeclarations d;
        if (const auto parameter = parameter_property(binding.property)) {
            if (!detail::shader_parameter_identifier(parameter->name))
                check.error("invalid_identifier", path + "/property",
                            std::string(detail::shader_parameter_identifier_hint));
            else if (!properties.insert(binding.property).second)
                check.error("theme_duplicate_binding", path + "/property", "Bind each property at most once per rule.");
            name_check(binding.variable.name, path + "/variable/name", check);
            if (binding.variable.fallback) {
                if (!parameter_value(*binding.variable.fallback))
                    check.error("theme_type", path + "/variable/fallback",
                                "Use a number or color for a shader parameter fallback.");
                else
                    value_check(*binding.variable.fallback, path + "/variable/fallback", errors);
            }
            continue;
        }
        if (assign(d, binding.property, nullptr) == Assignment::unknown)
            check.error(
                "theme_property", path + "/property",
                "Use a ResolvedStyle field name; text and outline fields use text/<field> and outline/<field>.");
        else if (!properties.insert(binding.property).second)
            check.error("theme_duplicate_binding", path + "/property", "Bind each property at most once per rule.");
        name_check(binding.variable.name, path + "/variable/name", check);
        if (binding.variable.fallback) {
            const auto assignment = assign(d, binding.property, &*binding.variable.fallback);
            if (assignment == Assignment::wrong_type)
                check.error("theme_type", path + "/variable/fallback",
                            "Use the property's exact style type for its fallback.");
            else if (assignment == Assignment::ok) {
                // Destination checks also apply to fallbacks that are not used.
                for (auto diagnostic : validate(d)) {
                    diagnostic.path = path + "/variable/fallback" + diagnostic.path;
                    errors.push_back(std::move(diagnostic));
                }
            } else
                value_check(*binding.variable.fallback, path + "/variable/fallback", errors);
        }
    }
    return errors;
}

std::vector<Diagnostic> validate_theme_bindings(const StyleSheet& sheet) {
    std::vector<Diagnostic> errors;
    Checker check(errors);
    std::size_t remaining = max_theme_bindings;
    if (!binding_bound(sheet, remaining)) {
        check.error("theme_binding_bound", "/rules", "Use at most 4096 variable bindings across the candidate.");
        return errors;
    }
    for (std::size_t i = 0; i < sheet.rules.size(); ++i)
        append(errors, check_bindings(sheet.rules[i].variables, at("/rules", i)));
    return errors;
}

std::vector<Diagnostic> validate_look(const WidgetLook& look, const std::string& path) {
    auto errors = validate(look.declarations, path + "/declarations");
    append(errors, check_bindings(look.variables, path));
    for (std::size_t i = 0; i < look.states.size(); ++i) {
        const auto state = at(path + "/states", i);
        append(errors, validate(look.states[i].declarations, state + "/declarations"));
        append(errors, check_bindings(look.states[i].variables, state));
    }
    return errors;
}

Result<PreparedStyles> prepare_theme(const Theme* theme, const StyleSheet& sheet, std::span<const LookSite> looks) {
    std::vector<Diagnostic> errors;
    Checker check(errors);
    std::size_t remaining = max_theme_bindings;
    if (!binding_bound(sheet, remaining) || (theme && !binding_bound(theme->defaults, remaining)))
        check.error("theme_binding_bound", "/theme/bindings",
                    "Use at most 4096 variable bindings shared by the theme and sheet.");
    if (theme && theme->variables.size() > max_theme_variables)
        check.error("theme_variable_bound", "/theme/variables", "Use at most 256 theme variables.");
    if (theme && theme->defaults.rules.size() > max_theme_rules)
        check.error("theme_rule_bound", "/theme/defaults/rules", "Use at most 1024 theme default rules.");
    if (!errors.empty()) return {std::nullopt, std::move(errors)};
    if (theme) {
        std::set<std::string, std::less<>> names;
        for (std::size_t i = 0; i < theme->variables.size(); ++i) {
            const auto& v = theme->variables[i];
            const auto path = at("/theme/variables", i);
            name_check(v.name, path + "/name", check);
            if (!names.insert(v.name).second)
                check.error("theme_duplicate_variable", path + "/name", "Declare each theme variable name once.");
            if (const auto* literal = std::get_if<ThemeValue>(&v.value))
                value_check(*literal, path + "/value", errors);
            else
                reference_check(std::get<ThemeReference>(v.value), path + "/value", errors);
        }
        append(errors, validate(theme->defaults), "/theme/defaults");
    }
    if (!errors.empty()) return {std::nullopt, std::move(errors)};
    Variables variables(theme, errors);
    variables.settle();
    PreparedStyles result;
    if (theme) result.theme = materialize(theme->defaults, variables, "/theme/defaults", errors);
    result.sheet = materialize(sheet, variables, "/sheet", errors);
    result.looks.reserve(looks.size());
    for (const auto& site : looks) result.looks.push_back(materialize(*site.look, variables, site.path, errors));
    if (!errors.empty()) return {std::nullopt, std::move(errors)};
    return {std::move(result), {}};
}
} // namespace detail

std::vector<Diagnostic> validate(const Theme& theme) { return detail::prepare_theme(&theme, {}).diagnostics; }
} // namespace kumihimo
