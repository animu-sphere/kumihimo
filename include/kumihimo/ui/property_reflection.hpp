#pragma once

#include <kumihimo/style/color.hpp>
#include <kumihimo/ui/authoring.hpp>
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

// Host property reflection: a static schema describing a host object's editable properties, and the
// observations of one generation that the Inspector presents. The schema is the only table of types,
// ranges, choices, reset values and requested actions; Inspector rows, the Modified state and the
// action list are derived from it rather than written again per application.
namespace kumihimo::authoring {

// The editor a reflected property generates. It fixes the observation alternative, the metadata the
// property uses and the actions its editor requests, formed from the property's base `command`.
enum class PropertyEditor : std::uint8_t {
    text,      // TextInput over a single-line TextEditState; requests `command`.
    multiline, // TextEditor over a multiple-line TextEditState; requests `command`.
    checkbox,  // Checkbox over a bool; requests `command`.
    toggle,    // Switch over a bool; requests `command`.
    slider,    // Slider over an int within `slider`; requests `command`.
    number,    // NumberInput over a NumberObservation within `number`; requests `command`.
    vector,    // VectorInput over one NumberObservation per component; each requests `command.<key>`.
    choice,    // RadioGroup over the chosen key; each choice requests `command.<key>`.
    combo,     // ComboBox over the chosen key; the trigger requests `command.toggle`, choices `command.<key>`.
    color,     // ColorPicker over an HsvColor; requests `command.toggle`, `command.area` and `command.hue`.
    // SearchableComboBox over the chosen key, showing search_options of its query; the field requests
    // `command.search` for query edits, `command.toggle` and, through the runtime facade, `command.active`,
    // choices `command.<key>`.
    searchable_combo,
    // FilePathInput over a single-line TextEditState configured by `file`; the path field requests
    // `command` for edits and the browse button `command.browse`. The host opens its chooser.
    file_path,
};

// One choice of a choice, combo or searchable combo property; the key forms the requested action and
// generated IDs.
struct PropertyChoice {
    std::string key;
    std::string label;
};
// One component of a vector property; the key forms the requested action and generated IDs.
struct PropertyComponent {
    std::string key;
    std::string label;
};

// The value Reset restores. Its alternative follows the editor: string for text, multiline, file path,
// choice, combo and searchable combo; bool for checkbox and toggle; int for slider; double for number; one double per component
// for vector; HsvColor for color.
using PropertyDefault = std::variant<bool, int, double, std::vector<double>, std::string, HsvColor>;

// Static description of one host property. Nothing here depends on a generation.
struct ReflectedProperty {
    std::string id;      // Unique stable author ID of the editor; also forms <id>-caption and <id>-hint.
    std::string caption; // Inspector caption text, a display label rather than an identifier.
    std::string name;    // Accessible name of the editor; the caption when empty.
    std::string section; // A declared section key, or empty when the schema declares no sections.
    PropertyEditor editor = PropertyEditor::text;
    std::string command;                       // Base command; see PropertyEditor for the actions it forms.
    SliderRange slider{};                      // Slider stops; slider only.
    NumberRange number{};                      // Bounds and step; number and vector only.
    std::vector<PropertyChoice> choices;       // Choice, combo and searchable combo only; at least one.
    std::vector<PropertyComponent> components; // Vector only; two to four.
    FileDialogOptions file;                    // The chooser browse opens; file path only.
    std::optional<PropertyDefault> reset;      // What Reset restores; absent means Reset keeps the value.
    std::string hint;                          // Contextual help spanning both columns after the row.
};

// One Inspector section, such as a tab; its key is what properties name in `section`.
struct PropertySection {
    std::string key;
    std::string label;
};

// A validated, immutable host property schema. Properties keep their declaration order.
class PropertySchema final {
public:
    // Rejects empty or duplicate IDs, keys and labels, empty commands, undeclared sections, invalid
    // ranges, metadata an editor does not use, actions formed twice, and reset values of the wrong
    // alternative or outside the range, choices or components, and file chooser options that
    // check_file_dialog_options rejects. Codes start with `property_schema_`.
    static Result<PropertySchema> create(std::vector<PropertySection> sections,
                                         std::vector<ReflectedProperty> properties);

    std::span<const PropertySection> sections() const noexcept { return sections_; }
    std::span<const ReflectedProperty> properties() const noexcept { return properties_; }
    const ReflectedProperty* find(std::string_view id) const noexcept;
    // Every action the generated editors can request, by property in declaration order.
    std::vector<std::string> actions() const;

private:
    PropertySchema() = default;
    std::vector<PropertySection> sections_;
    std::vector<ReflectedProperty> properties_;
};

// The actions one property's editor can request.
std::vector<std::string> property_actions(const ReflectedProperty&);

// An accepted number and the pending text of its editor.
struct NumberObservation {
    double value = 0;
    TextEditState draft;
    bool operator==(const NumberObservation&) const = default;
};
// One property's value in one generation. Its alternative follows the editor: TextEditState for text,
// multiline and file path; bool for checkbox and toggle; int for slider; NumberObservation for number; one
// NumberObservation per component for vector; the chosen key for choice, combo and searchable combo;
// HsvColor for color.
using PropertyValue =
    std::variant<TextEditState, bool, int, NumberObservation, std::vector<NumberObservation>, std::string, HsvColor>;
// Observations keyed by property ID.
using PropertyObservations = std::map<std::string, PropertyValue, std::less<>>;

// Diagnoses observations that do not fit the schema: a property without one
// (`property_observation_missing`), an unknown ID (`property_observation_unknown`), the wrong
// alternative (`property_observation_type`) and a vector of the wrong size
// (`property_observation_components`). Values themselves are validated by the editors when lowered.
std::vector<Diagnostic> check_observations(const PropertySchema&, const PropertyObservations&);
// True when a number or any vector component has a draft other than its value's canonical text.
bool pending(const PropertyValue&);
// True when Reset would change the observation: the value differs from the reset value, or a number
// draft differs from the reset value's canonical text. A property without a reset value never counts.
bool modified(const ReflectedProperty&, const PropertyValue&);
// True when any observed property is modified.
bool modified(const PropertySchema&, const PropertyObservations&);

struct PropertyFieldsProps {
    std::string section; // Compose only this declared section's properties; empty composes every one.
    // Appended to every editor that is one control box. Vector and choice editors are groups whose
    // components and options keep their own generated IDs, so they receive none; a file path group
    // passes them to its path field and browse button.
    std::vector<std::string> control_classes;
    Props popup; // Classes, styles and source of ComboBox and SearchableComboBox lists and ColorPicker panels.
    std::optional<std::string> open; // The combo, searchable combo or color property whose popup is open.
    // The presented query of every composed searchable combo property, by property ID: view state the host
    // edits through `command.search`, such as the chosen label while nobody is searching.
    std::map<std::string, TextEditState, std::less<>> queries;
    // The active option of the open searchable combo property; nullopt for none.
    std::optional<std::string> active;
    std::vector<std::string> hint_classes; // Classes of the generated <id>-hint Text.
    // An authored caption replacing a property's generated Label, such as a Row holding a status mark
    // and a Label for the same editor. It is composed unchanged.
    std::map<std::string, Element, std::less<>> captions;
    // The instance style of a property's editor node, such as a choice group laid out in a row.
    std::map<std::string, StyleDeclarations, std::less<>> styles;
    // TextEditorProps::max_field_height of every multiple-line text property.
    std::optional<float> max_field_height;
    // The host's observation of a file path property's path, such as "File not found", by property ID;
    // composed as its <id>-status Text while nonempty. Kumihimo reads no file system.
    std::map<std::string, std::string, std::less<>> statuses;
};
// Generated Inspector parts. Compose `rows` in a PropertyGrid and `layers` anywhere below the root, such as right
// after the PropertyGrid.
struct PropertyFieldParts {
    std::vector<InspectorRow> rows;
    std::vector<Element> layers; // ComboBox and SearchableComboBox lists and ColorPicker panels, in declaration order.
};
// Generates one InspectorRow per property in declaration order, choosing each editor from the schema:
// its ID is the property ID, its name the property's name or caption, and its actions those of
// property_actions. Captions are Labels <id>-caption whose text gains " *" while the property is
// pending; a vector's caption names its first component, a choice's caption its chosen option and a file
// path's caption its <id>-path field. A
// property with a hint is followed by a wide <id>-hint Text. Rejects invalid observations, an
// undeclared section (`property_fields_section`), a caption or style for an unknown property
// (`property_fields_caption`, `property_fields_style`), an open property without a popup
// (`property_fields_open`), and a composed searchable combo property without a query or a query for any
// other property (`property_fields_query`), and a status for anything but a file path property
// (`property_fields_status`).
Result<PropertyFieldParts> PropertyFields(const PropertySchema&, const PropertyObservations&, PropertyFieldsProps = {});

} // namespace kumihimo::authoring
