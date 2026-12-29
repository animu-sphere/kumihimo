#pragma once

#include <span>
#include <string>
#include <string_view>

namespace kumihimo::authoring {

// What a property of a `.kumihimo` element reads, as docs/architecture/ui-model.md describes each form.
enum class ViewValueType {
    text,       // A string, an expression, or a name of a scope value or string state that the text follows.
    string,     // A string, or a name or expression read when the view is composed.
    identifier, // A bare name, which is itself, or a string.
    number,     // One finite number, or a name or expression that reads one.
    whole,      // A whole number, or a name or expression that reads one.
    boolean,    // A bool, or a name or expression that reads one.
    color,      // #RRGGBB, #RRGGBBAA, rgb(r, g, b) or rgba(r, g, b, a).
    size,       // Points, a percentage of the parent such as 50%, or min_content, max_content or fit_content.
    keyword,    // One of the bare words `accepts` lists.
    numbers,    // Several numbers, as many as `accepts` states.
    strings,    // One or more strings.
    range,      // Two numbers, the lowest and the highest.
    state,      // `bind(<state>)` naming a state of a type `states` holds.
    command,    // A registered command, given as `on <name>: <command>`.
    data,       // Host data of the C++ type `accepts` names, which the view names.
    tracks,     // Grid tracks: `auto` (content-sized), points or `<n>fr` (a share of the free space), each also kept
                // between limits as `clamp(<minimum>, <track>, <maximum>)`, such as `auto clamp(160, 1fr, none)`.
    track,      // One Grid track, as `tracks` writes each.
    records,    // A list of records the view names, such as an `input <name>: list<record>`.
    fill,       // A color, a gradient, or an imported shader's procedural fill: `<Alias> { <parameter>: <value> ... }`.
    shape,      // An imported shape shader's custom shape: `<Alias> { <parameter>: <value> ... }`.
    shadow,     // `shadow(<x> <y>, <softness>, <color>)`, or `none`.
    timings,    // A block of fields, `<name> { <field>: <time> [<easing>] [delay <time>] ... }`.
    element,    // An element the host composes in C++, which the view names, such as an `input <name>: element`.
    names,      // A list of strings the view names, such as an `input <name>: list<string>`.
    paint,      // A color or a gradient: `linear(...)`, `radial(...)` or `conic(...)`.
    gradient,   // A gradient, as `paint` writes one, or `none`.
    matrix,     // One or more of `saturation(<amount>)` and `brightness(<amount>)` in order, twelve numbers, or `none`.
    effect,     // An imported effect shader's instance: `<Alias> { <parameter>: <value> ... }`, or `none`.
};

// The state types a `bind(<state>)` property accepts.
enum class ViewStateTypes : unsigned {
    none = 0,
    boolean = 1,
    text_edit = 2,
    integer = 4,
    decimal = 8,
    string = 16,
    color = 32,
    real = 64, // A double.
    column_widths = 128,
};
constexpr ViewStateTypes operator|(ViewStateTypes a, ViewStateTypes b) {
    return static_cast<ViewStateTypes>(static_cast<unsigned>(a) | static_cast<unsigned>(b));
}
constexpr bool includes(ViewStateTypes set, ViewStateTypes type) {
    return (static_cast<unsigned>(set) & static_cast<unsigned>(type)) != 0;
}

// One property an element takes.
struct ViewPropertyDescriptor {
    std::string_view name;
    ViewValueType type = ViewValueType::string;
    bool required = false;
    bool event = false;        // Given as `on <name>: <command>`.
    std::string_view fallback; // The value an absent optional property takes, as a view writes it; empty if none.
    std::string_view accepts;  // What the property takes, in words, such as "an int or float state".
    ViewStateTypes states = ViewStateTypes::none; // For a state property, the state types it binds.
};

// What an element holds.
enum class ViewChildren {
    none,       // No child elements.
    elements,   // Any elements.
    two_panes,  // Exactly two elements.
    options,    // Option entries.
    tabs,       // Tab entries, whose children are the tab's panel.
    components, // Component entries, each a bound number field.
    sections,   // Section entries, whose children are the section's content.
    columns,    // TableColumn entries.
    menus,      // MenuBarMenu entries, whose children are the menu's items.
    menu_items, // MenuItem entries, and a MenuSeparator, which has no properties, between them.
};

// A built-in element kind of a `.kumihimo` view: its properties beside those every element takes, of which a
// HostElement, whose element is the host's, takes only `key`, what it holds and
// the public parts it composes, which a style's `part <name> { }` block styles, such as a Checkbox's "marker".
// A part inside a part is named by its path, such as a VectorInput's "component::field", which
// `part component { part field { } }` styles.
struct ViewWidgetDescriptor {
    std::string_view kind;
    std::span<const ViewPropertyDescriptor> properties;
    ViewChildren children = ViewChildren::none;
    std::span<const std::string_view> parts;
};

// The built-in element kinds, in a fixed order. The view loader validates and lowers each element through its
// descriptor, so the kinds, properties and children listed here are exactly what a view accepts. Descriptors have
// static storage duration.
std::span<const ViewWidgetDescriptor> view_widgets() noexcept;
// The descriptor of a built-in kind, by exact name, or null.
const ViewWidgetDescriptor* find_view_widget(std::string_view kind) noexcept;
// The properties every element takes, such as `id`, `padding` and `background`.
std::span<const ViewPropertyDescriptor> view_element_properties() noexcept;
// The properties of an Option or a Tab entry.
std::span<const ViewPropertyDescriptor> view_entry_properties() noexcept;
// The properties of a VectorInput's Component entry.
std::span<const ViewPropertyDescriptor> view_component_properties() noexcept;
// The properties of an Accordion's Section entry.
std::span<const ViewPropertyDescriptor> view_section_properties() noexcept;
// The properties of a Table's TableColumn entry.
std::span<const ViewPropertyDescriptor> view_column_properties() noexcept;
// The properties of a MenuBar's MenuBarMenu entry.
std::span<const ViewPropertyDescriptor> view_menu_properties() noexcept;
// The properties of a MenuItem entry of a MenuBarMenu, a Menu or a ContextMenu. In a MenuBar, one that holds MenuItem
// entries opens them as a submenu. A MenuSeparator beside them has no properties.
std::span<const ViewPropertyDescriptor> view_menu_item_properties() noexcept;
// Everything above as the JSON object `kumihimo_view schema` prints, ending with a newline.
std::string save_view_schema();

} // namespace kumihimo::authoring
