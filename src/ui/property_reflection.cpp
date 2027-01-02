#include <kumihimo/ui/property_reflection.hpp>

#include <algorithm>
#include <cmath>
#include <set>

namespace kumihimo::authoring {
namespace {

bool uses_choices(PropertyEditor editor) {
    return editor == PropertyEditor::choice || editor == PropertyEditor::combo ||
           editor == PropertyEditor::searchable_combo;
}
// Whether the editor generates a popup layer.
bool has_popup(PropertyEditor editor) {
    return editor == PropertyEditor::combo || editor == PropertyEditor::searchable_combo ||
           editor == PropertyEditor::color;
}
// Whether the editor is one control box that receives the control classes.
bool single_control(PropertyEditor editor) {
    return editor != PropertyEditor::vector && editor != PropertyEditor::choice && editor != PropertyEditor::file_path;
}
bool valid_range(const SliderRange& range) {
    return range.minimum < range.maximum && range.step > 0 && (range.maximum - range.minimum) % range.step == 0;
}
bool valid_range(const NumberRange& range) {
    return std::isfinite(range.minimum) && std::isfinite(range.maximum) && std::isfinite(range.step) &&
           range.minimum <= range.maximum && range.step > 0;
}
bool within(const NumberRange& range, double value) {
    return std::isfinite(value) && value >= range.minimum && value <= range.maximum;
}

class Checker {
public:
    void error(std::string code, std::string path, std::string message) {
        diagnostics.push_back({std::move(code), Severity::error, std::move(path), std::move(message)});
    }
    std::vector<Diagnostic> diagnostics;
};

// Whether a reset value fits the editor's alternative, range, choices or components.
void check_reset(Checker& check, const ReflectedProperty& property, const std::string& path) {
    if (!property.reset) return;
    const auto& reset = *property.reset;
    const auto wrong = [&](const char* expected) {
        check.error("property_schema_reset", path, std::string("Give this editor a ") + expected + " reset value.");
    };
    switch (property.editor) {
        case PropertyEditor::text:
        case PropertyEditor::multiline:
        case PropertyEditor::file_path:
            if (!std::holds_alternative<std::string>(reset)) wrong("string");
            break;
        case PropertyEditor::checkbox:
        case PropertyEditor::toggle:
            if (!std::holds_alternative<bool>(reset)) wrong("bool");
            break;
        case PropertyEditor::slider:
            if (const auto* value = std::get_if<int>(&reset)) {
                const auto& range = property.slider;
                if (valid_range(range) &&
                    (*value < range.minimum || *value > range.maximum || (*value - range.minimum) % range.step != 0))
                    check.error("property_schema_reset", path, "Choose a reset value on one of the slider's stops.");
            } else {
                wrong("int");
            }
            break;
        case PropertyEditor::number:
            if (const auto* value = std::get_if<double>(&reset)) {
                if (valid_range(property.number) && !within(property.number, *value))
                    check.error("property_schema_reset", path, "Choose a reset value within the number range.");
            } else {
                wrong("double");
            }
            break;
        case PropertyEditor::vector:
            if (const auto* values = std::get_if<std::vector<double>>(&reset)) {
                if (values->size() != property.components.size())
                    check.error("property_schema_reset", path, "Give the reset value one number per component.");
                else if (valid_range(property.number) &&
                         !std::all_of(values->begin(), values->end(),
                                      [&](double value) { return within(property.number, value); }))
                    check.error("property_schema_reset", path, "Choose reset components within the number range.");
            } else {
                wrong("vector");
            }
            break;
        case PropertyEditor::choice:
        case PropertyEditor::combo:
        case PropertyEditor::searchable_combo:
            if (const auto* key = std::get_if<std::string>(&reset)) {
                if (std::none_of(property.choices.begin(), property.choices.end(),
                                 [&](const PropertyChoice& choice) { return choice.key == *key; }))
                    check.error("property_schema_reset", path, "Choose a reset value among the declared choices.");
            } else {
                wrong("string");
            }
            break;
        case PropertyEditor::color:
            if (const auto* color = std::get_if<HsvColor>(&reset)) {
                if (!valid(*color)) check.error("property_schema_reset", path, "Choose a valid HSV reset color.");
            } else {
                wrong("HsvColor");
            }
            break;
    }
}

std::string caption_text(const ReflectedProperty& property, const PropertyValue& value) {
    return pending(value) ? property.caption + " *" : property.caption;
}

} // namespace

std::vector<std::string> property_actions(const ReflectedProperty& property) {
    const auto& base = property.command;
    switch (property.editor) {
        case PropertyEditor::vector: {
            std::vector<std::string> actions;
            for (const auto& component : property.components) actions.push_back(base + "." + component.key);
            return actions;
        }
        case PropertyEditor::choice:
        case PropertyEditor::combo:
        case PropertyEditor::searchable_combo: {
            std::vector<std::string> actions;
            if (property.editor == PropertyEditor::searchable_combo) actions.push_back(base + ".search");
            if (property.editor != PropertyEditor::choice) actions.push_back(base + ".toggle");
            if (property.editor == PropertyEditor::searchable_combo) actions.push_back(base + ".active");
            for (const auto& choice : property.choices) actions.push_back(base + "." + choice.key);
            return actions;
        }
        case PropertyEditor::color:
            return {base + ".toggle", base + ".area", base + ".hue"};
        case PropertyEditor::file_path:
            return {base, base + ".browse"};
        default:
            return {base};
    }
}

Result<PropertySchema> PropertySchema::create(std::vector<PropertySection> sections,
                                              std::vector<ReflectedProperty> properties) {
    Checker check;
    std::set<std::string, std::less<>> section_keys;
    for (std::size_t i = 0; i < sections.size(); ++i) {
        const auto path = "/sections/" + std::to_string(i);
        if (sections[i].key.empty() || !section_keys.insert(sections[i].key).second)
            check.error("property_schema_section", path + "/key", "Give every section a unique nonempty key.");
        if (sections[i].label.empty())
            check.error("property_schema_section", path + "/label", "Give every section a nonempty label.");
    }
    std::set<std::string, std::less<>> ids, actions;
    for (std::size_t i = 0; i < properties.size(); ++i) {
        const auto& property = properties[i];
        const auto path = "/properties/" + std::to_string(i);
        if (property.id.empty() || !ids.insert(property.id).second)
            check.error("property_schema_id", path + "/id", "Give every property a unique nonempty ID.");
        if (property.caption.empty())
            check.error("property_schema_caption", path + "/caption", "Give every property a nonempty caption.");
        if (property.command.empty())
            check.error("property_schema_command", path + "/command", "Give every property a base command.");
        if (sections.empty() ? !property.section.empty() : !section_keys.contains(property.section))
            check.error("property_schema_section", path + "/section",
                        sections.empty() ? "Leave the section empty; the schema declares no sections."
                                         : "Name one of the declared sections.");
        if (property.editor == PropertyEditor::slider && !valid_range(property.slider))
            check.error("property_schema_range", path + "/slider",
                        "Use a slider range whose positive step divides maximum - minimum exactly.");
        if ((property.editor == PropertyEditor::number || property.editor == PropertyEditor::vector) &&
            !valid_range(property.number))
            check.error("property_schema_range", path + "/number",
                        "Use finite number bounds in order and a finite positive step.");
        if (uses_choices(property.editor)) {
            std::set<std::string, std::less<>> keys;
            if (property.choices.empty())
                check.error("property_schema_choices", path + "/choices", "Declare at least one choice.");
            for (std::size_t c = 0; c < property.choices.size(); ++c) {
                const auto& choice = property.choices[c];
                // A combo's trigger already requests `command.toggle`, a searchable combo's also `command.search`
                // and `command.active`.
                const bool reserved = (property.editor != PropertyEditor::choice && choice.key == "toggle") ||
                                      (property.editor == PropertyEditor::searchable_combo &&
                                       (choice.key == "search" || choice.key == "active"));
                if (choice.key.empty() || choice.label.empty() || reserved || !keys.insert(choice.key).second)
                    check.error("property_schema_choices", path + "/choices/" + std::to_string(c),
                                "Give every choice a unique nonempty key and a label; a combo reserves `toggle` "
                                "and a searchable combo also `search` and `active`.");
            }
        } else if (!property.choices.empty()) {
            check.error("property_schema_metadata", path + "/choices",
                        "Only choice, combo and searchable combo editors use choices.");
        }
        if (property.editor == PropertyEditor::vector) {
            std::set<std::string, std::less<>> keys;
            if (property.components.size() < 2 || property.components.size() > 4)
                check.error("property_schema_components", path + "/components", "Declare two to four components.");
            for (std::size_t c = 0; c < property.components.size(); ++c) {
                const auto& component = property.components[c];
                if (component.key.empty() || component.label.empty() || !keys.insert(component.key).second)
                    check.error("property_schema_components", path + "/components/" + std::to_string(c),
                                "Give every component a unique nonempty key and a label.");
            }
        } else if (!property.components.empty()) {
            check.error("property_schema_metadata", path + "/components", "Only vector editors use components.");
        }
        if (property.editor == PropertyEditor::file_path) {
            for (auto& diagnostic : check_file_dialog_options(property.file))
                check.error("property_schema_file", path + "/file" + diagnostic.path, std::move(diagnostic.message));
        } else if (property.file != FileDialogOptions{}) {
            check.error("property_schema_metadata", path + "/file", "Only file path editors use file chooser options.");
        }
        check_reset(check, property, path + "/reset");
        if (!property.command.empty())
            for (const auto& action : property_actions(property))
                if (!actions.insert(action).second)
                    check.error("property_schema_action", path + "/command",
                                "Choose a base command whose actions no other property requests: " + action);
    }
    if (!check.diagnostics.empty()) return {std::nullopt, std::move(check.diagnostics)};
    PropertySchema schema;
    schema.sections_ = std::move(sections);
    schema.properties_ = std::move(properties);
    return {std::move(schema), {}};
}

const ReflectedProperty* PropertySchema::find(std::string_view id) const noexcept {
    const auto found = std::find_if(properties_.begin(), properties_.end(),
                                    [&](const ReflectedProperty& property) { return property.id == id; });
    return found == properties_.end() ? nullptr : &*found;
}

std::vector<std::string> PropertySchema::actions() const {
    std::vector<std::string> result;
    for (const auto& property : properties_)
        for (auto& action : property_actions(property)) result.push_back(std::move(action));
    return result;
}

std::vector<Diagnostic> check_observations(const PropertySchema& schema, const PropertyObservations& observations) {
    Checker check;
    for (const auto& property : schema.properties()) {
        const auto path = "/observations/" + property.id;
        const auto found = observations.find(property.id);
        if (found == observations.end()) {
            check.error("property_observation_missing", path, "Observe every property of the schema.");
            continue;
        }
        const auto& value = found->second;
        bool fits = false;
        switch (property.editor) {
            case PropertyEditor::text:
            case PropertyEditor::multiline:
            case PropertyEditor::file_path:
                fits = std::holds_alternative<TextEditState>(value);
                break;
            case PropertyEditor::checkbox:
            case PropertyEditor::toggle:
                fits = std::holds_alternative<bool>(value);
                break;
            case PropertyEditor::slider:
                fits = std::holds_alternative<int>(value);
                break;
            case PropertyEditor::number:
                fits = std::holds_alternative<NumberObservation>(value);
                break;
            case PropertyEditor::vector:
                fits = std::holds_alternative<std::vector<NumberObservation>>(value);
                break;
            case PropertyEditor::choice:
            case PropertyEditor::combo:
            case PropertyEditor::searchable_combo:
                fits = std::holds_alternative<std::string>(value);
                break;
            case PropertyEditor::color:
                fits = std::holds_alternative<HsvColor>(value);
                break;
        }
        if (!fits)
            check.error("property_observation_type", path, "Observe the value alternative this editor presents.");
        else if (const auto* components = std::get_if<std::vector<NumberObservation>>(&value);
                 components && components->size() != property.components.size())
            check.error("property_observation_components", path, "Observe one number per declared component.");
    }
    for (const auto& [id, value] : observations)
        if (!schema.find(id))
            check.error("property_observation_unknown", "/observations/" + id, "Observe only declared properties.");
    return std::move(check.diagnostics);
}

bool pending(const PropertyValue& value) {
    const auto differs = [](const NumberObservation& number) {
        return number.draft.text != format_number(number.value);
    };
    if (const auto* number = std::get_if<NumberObservation>(&value)) return differs(*number);
    if (const auto* components = std::get_if<std::vector<NumberObservation>>(&value))
        return std::any_of(components->begin(), components->end(), differs);
    return false;
}

bool modified(const ReflectedProperty& property, const PropertyValue& value) {
    if (!property.reset) return false;
    const auto& reset = *property.reset;
    const auto number_differs = [](const NumberObservation& number, double target) {
        return number.value != target || number.draft.text != format_number(target);
    };
    return std::visit(
        [&](const auto& observed) -> bool {
            using T = std::decay_t<decltype(observed)>;
            if constexpr (std::is_same_v<T, TextEditState>) {
                const auto* text = std::get_if<std::string>(&reset);
                return text && observed.text != *text;
            } else if constexpr (std::is_same_v<T, NumberObservation>) {
                const auto* target = std::get_if<double>(&reset);
                return target && number_differs(observed, *target);
            } else if constexpr (std::is_same_v<T, std::vector<NumberObservation>>) {
                const auto* targets = std::get_if<std::vector<double>>(&reset);
                if (!targets) return false;
                if (targets->size() != observed.size()) return true;
                for (std::size_t i = 0; i < observed.size(); ++i)
                    if (number_differs(observed[i], (*targets)[i])) return true;
                return false;
            } else {
                const auto* target = std::get_if<T>(&reset);
                return target && observed != *target;
            }
        },
        value);
}

bool modified(const PropertySchema& schema, const PropertyObservations& observations) {
    for (const auto& property : schema.properties())
        if (const auto found = observations.find(property.id);
            found != observations.end() && modified(property, found->second))
            return true;
    return false;
}

Result<PropertyFieldParts> PropertyFields(const PropertySchema& schema, const PropertyObservations& observations,
                                          PropertyFieldsProps props) {
    Checker check;
    check.diagnostics = check_observations(schema, observations);
    const auto sections = schema.sections();
    if (!props.section.empty() && std::none_of(sections.begin(), sections.end(), [&](const PropertySection& section) {
            return section.key == props.section;
        }))
        check.error("property_fields_section", "/section", "Compose a section the schema declares.");
    for (const auto& [id, caption] : props.captions)
        if (!schema.find(id))
            check.error("property_fields_caption", "/captions/" + id, "Replace captions of declared properties only.");
    for (const auto& [id, style] : props.styles)
        if (!schema.find(id))
            check.error("property_fields_style", "/styles/" + id, "Style editors of declared properties only.");
    if (props.open) {
        const auto* open = schema.find(*props.open);
        if (!open || !has_popup(open->editor))
            check.error("property_fields_open", "/open", "Open only a combo, searchable combo or color property.");
    }
    for (const auto& [id, query] : props.queries)
        if (const auto* property = schema.find(id); !property || property->editor != PropertyEditor::searchable_combo)
            check.error("property_fields_query", "/queries/" + id, "Give queries to searchable combo properties only.");
    for (const auto& [id, status] : props.statuses)
        if (const auto* property = schema.find(id); !property || property->editor != PropertyEditor::file_path)
            check.error("property_fields_status", "/statuses/" + id, "Give statuses to file path properties only.");
    for (const auto& property : schema.properties())
        if (property.editor == PropertyEditor::searchable_combo &&
            (props.section.empty() || property.section == props.section) && !props.queries.contains(property.id))
            check.error("property_fields_query", "/queries/" + property.id,
                        "Give every composed searchable combo property its presented query.");
    if (!check.diagnostics.empty()) return {std::nullopt, std::move(check.diagnostics)};

    PropertyFieldParts parts;
    for (const auto& property : schema.properties()) {
        if (!props.section.empty() && property.section != props.section) continue;
        const auto& value = observations.find(property.id)->second;
        const auto& name = property.name.empty() ? property.caption : property.name;
        const auto& command = property.command;
        Props node{.id = property.id};
        if (single_control(property.editor)) node.classes = props.control_classes;
        if (const auto style = props.styles.find(property.id); style != props.styles.end()) node.style = style->second;
        const bool open = props.open == property.id;
        auto popup = props.popup;
        // The caption names the editor's own Tab stop.
        std::string target = property.id;
        std::optional<Element> control;
        switch (property.editor) {
            case PropertyEditor::text:
                control = TextInput(name, std::get<TextEditState>(value), command, {.node = std::move(node)});
                break;
            case PropertyEditor::multiline:
                control = TextEditor(name, std::get<TextEditState>(value), command,
                                     {.node = std::move(node), .max_field_height = props.max_field_height});
                break;
            case PropertyEditor::checkbox:
                control = Checkbox(name, std::get<bool>(value), command, {.node = std::move(node)});
                break;
            case PropertyEditor::toggle:
                control = Switch(name, std::get<bool>(value), command, {.node = std::move(node)});
                break;
            case PropertyEditor::slider:
                control = Slider(name, std::get<int>(value), property.slider, command, {.node = std::move(node)});
                break;
            case PropertyEditor::number:
                control =
                    NumberInput(name, std::get<NumberObservation>(value).draft, command, {.node = std::move(node)});
                break;
            case PropertyEditor::vector: {
                const auto& observed = std::get<std::vector<NumberObservation>>(value);
                std::vector<VectorComponent> components;
                for (std::size_t i = 0; i < property.components.size(); ++i) {
                    const auto& component = property.components[i];
                    components.push_back(
                        {component.key, component.label, observed[i].draft, command + "." + component.key});
                }
                // The group takes no focus; its caption names the first component.
                target = property.id + "-" + property.components.front().key;
                control = VectorInput(name, std::move(components), {.node = std::move(node)});
                break;
            }
            case PropertyEditor::choice: {
                const auto& chosen = std::get<std::string>(value);
                std::vector<RadioOption> options;
                for (const auto& choice : property.choices)
                    options.push_back({choice.key, choice.label, command + "." + choice.key});
                // Like Tab entry, the caption reaches the checked choice.
                target = property.id + "-option-" + chosen;
                control = RadioGroup(name, chosen, std::move(options), {.node = std::move(node)});
                break;
            }
            case PropertyEditor::combo: {
                std::vector<ComboBoxOption> options;
                for (const auto& choice : property.choices)
                    options.push_back({choice.key, choice.label, command + "." + choice.key});
                auto combo = ComboBox(name, std::get<std::string>(value), std::move(options), command + ".toggle",
                                      {.node = std::move(node), .list = std::move(popup), .open = open});
                control = std::move(combo.field);
                parts.layers.push_back(std::move(combo.list));
                break;
            }
            case PropertyEditor::searchable_combo: {
                const auto& chosen = std::get<std::string>(value);
                const auto& query = props.queries.find(property.id)->second;
                std::vector<ComboBoxOption> options;
                for (const auto& choice : property.choices)
                    options.push_back({choice.key, choice.label, command + "." + choice.key});
                auto combo = SearchableComboBox(
                    name, query, chosen, search_options(std::move(options), query.text, chosen),
                    {.query = command + ".search", .toggle = command + ".toggle", .active = command + ".active"},
                    {.node = std::move(node),
                     .list = std::move(popup),
                     .open = open,
                     .active = open ? props.active : std::nullopt});
                control = std::move(combo.field);
                parts.layers.push_back(std::move(combo.list));
                break;
            }
            case PropertyEditor::file_path: {
                const auto status = props.statuses.find(property.id);
                // The group takes no focus; its caption names the path field.
                target = property.id + "-path";
                control = FilePathInput(name, std::get<TextEditState>(value),
                                        {.edit = command, .browse = command + ".browse"},
                                        {.node = std::move(node),
                                         .status = status == props.statuses.end() ? std::string() : status->second,
                                         .part_classes = props.control_classes});
                break;
            }
            case PropertyEditor::color: {
                auto color =
                    ColorPicker(name, std::get<HsvColor>(value),
                                {.toggle = command + ".toggle", .area = command + ".area", .hue = command + ".hue"},
                                {.node = std::move(node), .panel = std::move(popup), .open = open});
                control = std::move(color.field);
                parts.layers.push_back(std::move(color.panel));
                break;
            }
        }
        if (const auto caption = props.captions.find(property.id); caption != props.captions.end())
            parts.rows.emplace_back(caption->second, std::move(*control));
        else
            parts.rows.emplace_back(caption_text(property, value), std::move(target), std::move(*control),
                                    Props{.id = property.id + "-caption"});
        if (!property.hint.empty())
            parts.rows.emplace_back(Text(property.hint, {.id = property.id + "-hint", .classes = props.hint_classes}));
    }
    return {std::move(parts), {}};
}

} // namespace kumihimo::authoring
