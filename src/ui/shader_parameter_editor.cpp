#include <kumihimo/ui/shader_parameter_editor.hpp>
#include <limits>
#include <set>

namespace kumihimo::authoring {
namespace {
constexpr double float_bound = std::numeric_limits<float>::max();
constexpr std::string_view general = "General";
const std::vector<PropertyComponent> point_components{{"x", "X"}, {"y", "Y"}};
const std::vector<PropertyComponent> color_components{{"r", "R"}, {"g", "G"}, {"b", "B"}, {"a", "A"}};

Diagnostic error(std::string code, std::string path, std::string message) {
    return {std::move(code), Severity::error, std::move(path), std::move(message), {}};
}
template<class T> Result<T> failure(Diagnostic diagnostic) { return {std::nullopt, {std::move(diagnostic)}}; }

const std::vector<PropertyComponent>* components_of(ProceduralValueKind kind) {
    if (kind == ProceduralValueKind::point) return &point_components;
    if (kind == ProceduralValueKind::color) return &color_components;
    return nullptr;
}
// The value's numbers in component order: one for a number.
std::vector<double> numbers_of(const ProceduralValue& value) {
    if (const auto* number = std::get_if<float>(&value)) return {*number};
    if (const auto* point = std::get_if<Point>(&value)) return {point->x, point->y};
    if (const auto* color = std::get_if<Color>(&value)) return {color->r, color->g, color->b, color->a};
    return {};
}
ProceduralValue value_of(ProceduralValueKind kind, const std::vector<double>& numbers) {
    const auto at = [&](std::size_t i) { return float(numbers.at(i)); };
    if (kind == ProceduralValueKind::point) return Point{at(0), at(1)};
    if (kind == ProceduralValueKind::color) return Color{at(0), at(1), at(2), at(3)};
    return at(0);
}
std::string property_id(const ShaderParameterSchema& schema, std::string_view name) {
    return schema.options.id + "-" + std::string(name);
}
std::string action_of(const ShaderParameterSchema& schema, std::string_view name) {
    return schema.options.command + "." + std::string(name);
}
// Textures are selected by the host rather than edited.
bool edited(const ShaderParameter& parameter) { return parameter.kind != ProceduralValueKind::texture; }
} // namespace

Result<ShaderParameterSchema> shader_parameter_schema(const ShaderParameters& declaration,
                                                      ShaderParameterSchemaOptions options) {
    if (auto errors = validate(declaration); !errors.empty()) return {std::nullopt, std::move(errors)};
    bool grouped = false;
    for (const auto& parameter : declaration.parameters)
        grouped |= parameter.kind != ProceduralValueKind::texture && parameter.editor && parameter.editor->group;
    std::vector<PropertySection> sections;
    std::set<std::string, std::less<>> seen;
    std::vector<ReflectedProperty> properties;
    std::vector<std::string> unsupported;
    for (const auto& parameter : declaration.parameters) {
        if (parameter.kind == ProceduralValueKind::texture) {
            unsupported.push_back(parameter.name);
            continue;
        }
        const auto* editor = parameter.editor ? &*parameter.editor : nullptr;
        ReflectedProperty property{.id = options.id + "-" + parameter.name,
                                   .caption = editor && editor->label ? *editor->label : parameter.name,
                                   .command = options.command + "." + parameter.name};
        if (grouped) {
            property.section = editor && editor->group ? *editor->group : std::string(general);
            if (seen.insert(property.section).second) sections.push_back({property.section, property.section});
        }
        if (editor && editor->description) property.hint = *editor->description;
        if (parameter.kind == ProceduralValueKind::number) {
            property.editor = PropertyEditor::number;
            const auto& range = editor ? editor->range : std::nullopt;
            property.number = range ? NumberRange{range->min, range->max,
                                                  range->step.value_or((double(range->max) - range->min) / 100)}
                                    : NumberRange{-float_bound, float_bound, .1};
        } else {
            property.editor = PropertyEditor::vector;
            property.components = *components_of(parameter.kind);
            property.number = parameter.kind == ProceduralValueKind::color ? NumberRange{0, 1, .01}
                                                                            : NumberRange{-float_bound, float_bound, .1};
        }
        if (editor && editor->default_value) {
            const auto numbers = numbers_of(*editor->default_value);
            if (parameter.kind == ProceduralValueKind::number)
                property.reset = numbers.front();
            else
                property.reset = numbers;
        }
        properties.push_back(std::move(property));
    }
    auto schema = PropertySchema::create(std::move(sections), std::move(properties));
    if (!schema) return {std::nullopt, std::move(schema.diagnostics)};
    return {ShaderParameterSchema{declaration, std::move(options), std::move(*schema.value), std::move(unsupported)},
            {}};
}

Result<PropertyObservations> shader_parameter_observations(const ShaderParameterSchema& schema,
                                                           const NamedShaderParameters& values,
                                                           const ShaderParameterDrafts& drafts) {
    std::vector<Diagnostic> errors;
    std::set<std::string, std::less<>> actions;
    PropertyObservations observations;
    auto owner = schema.options.owner;
    const auto observe = [&](std::string action, double value) {
        const auto draft = drafts.find(action);
        actions.insert(action);
        auto shown = make_text_edit_state(owner++, format_number(value));
        if (draft != drafts.end()) return NumberObservation{value, draft->second};
        if (!shown) {
            errors.insert(errors.end(), shown.diagnostics.begin(), shown.diagnostics.end());
            return NumberObservation{value, {}};
        }
        return NumberObservation{value, std::move(*shown.value)};
    };
    for (const auto& parameter : schema.declaration.parameters) {
        if (!edited(parameter)) continue;
        const auto found = values.find(parameter.name);
        if (found == values.end() || kind_of(found->second) != parameter.kind) {
            const auto* components = components_of(parameter.kind);
            owner += components ? components->size() : 1;
            errors.push_back(error("shader_parameter_value", "/values/" + parameter.name,
                                   "Supply a value of the declared kind for parameter " + parameter.name + "."));
            continue;
        }
        const auto numbers = numbers_of(found->second);
        const auto action = action_of(schema, parameter.name);
        const auto* components = components_of(parameter.kind);
        if (!components) {
            observations.emplace(property_id(schema, parameter.name), observe(action, numbers.front()));
            continue;
        }
        std::vector<NumberObservation> observed;
        for (std::size_t i = 0; i < components->size(); ++i)
            observed.push_back(observe(action + "." + (*components)[i].key, numbers[i]));
        observations.emplace(property_id(schema, parameter.name), std::move(observed));
    }
    for (const auto& [action, draft] : drafts)
        if (!actions.contains(action))
            errors.push_back(error("shader_parameter_draft", "/drafts/" + action,
                                   "Keep drafts only for the actions of edited parameters."));
    if (!errors.empty()) return {std::nullopt, std::move(errors)};
    return {std::move(observations), {}};
}

Result<NamedShaderParameters> commit_shader_parameter(const ShaderParameterSchema& schema,
                                                      NamedShaderParameters values, std::string_view action,
                                                      std::string_view draft) {
    using R = NamedShaderParameters;
    for (const auto& parameter : schema.declaration.parameters) {
        if (!edited(parameter)) continue;
        const auto base = action_of(schema, parameter.name);
        if (!action.starts_with(base)) continue;
        const auto rest = action.substr(base.size());
        std::size_t component = 0;
        if (const auto* components = components_of(parameter.kind)) {
            if (!rest.starts_with('.')) continue;
            const auto key = rest.substr(1);
            while (component < components->size() && (*components)[component].key != key) ++component;
            if (component == components->size()) continue;
        } else if (!rest.empty()) {
            continue;
        }
        const auto* property = schema.schema.find(property_id(schema, parameter.name));
        auto parsed = parse_number(property->number, draft);
        if (!parsed) return {std::nullopt, std::move(parsed.diagnostics)};
        auto& value = values[parameter.name];
        auto numbers = kind_of(value) == parameter.kind ? numbers_of(value) : numbers_of(value_of(parameter.kind, {0, 0, 0, 0}));
        numbers[component] = *parsed.value;
        value = value_of(parameter.kind, numbers);
        return {std::move(values), {}};
    }
    return failure<R>(error("shader_parameter_action", "/action",
                            "'" + std::string(action) + "' edits no parameter of this shader."));
}

Result<Element> ShaderParameterEditor(const ShaderParameterSchema& schema, const PropertyObservations& observations,
                                      PropertyFieldsProps props) {
    auto fields = PropertyFields(schema.schema, observations, std::move(props));
    if (!fields) return {std::nullopt, std::move(fields.diagnostics)};
    std::vector<Element> children{PropertyGrid(std::move(fields.value->rows), {.node = {.id = schema.options.id + "-grid"}})};
    for (const auto& name : schema.unsupported) {
        const auto& parameter = schema.declaration.parameters[*find_parameter(schema.declaration, name)];
        const auto caption = parameter.editor && parameter.editor->label ? *parameter.editor->label : name;
        children.push_back(Text(caption + ": supplied by the host", {.id = property_id(schema, name) + "-unsupported"}));
    }
    return {Column(std::move(children), {.id = schema.options.id}), {}};
}

} // namespace kumihimo::authoring
