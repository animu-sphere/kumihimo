#include "json_detail.hpp"
#include "view_widgets.hpp"
#include <kumihimo/ui/view_schema.hpp>
#include <sstream>
#include <utility>

namespace kumihimo::authoring {

std::span<const ViewWidgetDescriptor> view_widgets() noexcept { return widget_table::widgets; }
const ViewWidgetDescriptor* find_view_widget(std::string_view kind) noexcept { return widget_table::find(kind); }
std::span<const ViewPropertyDescriptor> view_element_properties() noexcept { return widget_table::element_properties; }
std::span<const ViewPropertyDescriptor> view_entry_properties() noexcept { return widget_table::entry_properties; }
std::span<const ViewPropertyDescriptor> view_component_properties() noexcept {
    return widget_table::component_properties;
}
std::span<const ViewPropertyDescriptor> view_section_properties() noexcept { return widget_table::section_properties; }
std::span<const ViewPropertyDescriptor> view_column_properties() noexcept { return widget_table::column_properties; }
std::span<const ViewPropertyDescriptor> view_menu_properties() noexcept {
    return widget_table::menu_bar_menu_properties;
}
std::span<const ViewPropertyDescriptor> view_menu_item_properties() noexcept {
    return widget_table::menu_item_properties;
}

std::string save_view_schema() {
    const auto json = [](std::string_view text) {
        return kumihimo::detail::write_json_value(JsonValue{std::string(text)});
    };
    std::ostringstream result;
    const char* const types[] = {"text",    "string",  "identifier", "number",  "whole",    "boolean", "color",
                                 "size",    "keyword", "numbers",    "strings", "range",    "state",   "command",
                                 "data",    "tracks",  "track",      "records", "fill",     "shape",   "shadow",
                                 "timings", "element", "names",      "paint",   "gradient", "matrix",  "effect"};
    const char* const children[] = {"none",       "elements", "two_panes", "options", "tabs",
                                    "components", "sections", "columns",   "menus",   "menu_items"};
    const std::pair<ViewStateTypes, const char*> states[] = {
        {ViewStateTypes::boolean, "bool"},  {ViewStateTypes::text_edit, "text_edit"},
        {ViewStateTypes::integer, "int"},   {ViewStateTypes::decimal, "float"},
        {ViewStateTypes::string, "string"}, {ViewStateTypes::color, "color"},
        {ViewStateTypes::real, "double"},   {ViewStateTypes::column_widths, "column_widths"}};
    const auto properties = [&](std::span<const ViewPropertyDescriptor> list, const char* indent) {
        std::string out = "[";
        for (std::size_t i = 0; i < list.size(); ++i) {
            const auto& property = list[i];
            out += std::string(i == 0 ? "\n" : ",\n") + indent + "{\"name\": " + json(property.name) +
                   ", \"type\": " + json(types[static_cast<int>(property.type)]) +
                   ", \"required\": " + (property.required ? "true" : "false") +
                   ", \"event\": " + (property.event ? "true" : "false");
            if (!property.fallback.empty()) out += ", \"default\": " + json(property.fallback);
            if (property.states != ViewStateTypes::none) {
                out += ", \"states\": [";
                bool first = true;
                for (const auto& [state, word] : states)
                    if (includes(property.states, state)) {
                        out += std::string(first ? "" : ", ") + json(word);
                        first = false;
                    }
                out += "]";
            }
            out += ", \"accepts\": " + json(property.accepts) + "}";
        }
        return out + (list.empty() ? "]" : std::string("\n") + std::string(std::string_view(indent).substr(4)) + "]");
    };
    result << "{\n  \"widgets\": [";
    const auto widgets = view_widgets();
    for (std::size_t i = 0; i < widgets.size(); ++i)
        result << (i == 0 ? "\n" : ",\n") << "    {\"kind\": " << json(widgets[i].kind)
               << ", \"children\": " << json(children[static_cast<int>(widgets[i].children)])
               << ", \"properties\": " << properties(widgets[i].properties, "        ") <<
            [&] {
                std::string parts;
                for (const auto part : widgets[i].parts) parts += (parts.empty() ? "" : ", ") + json(part);
                return widgets[i].parts.empty() ? std::string() : ", \"parts\": [" + parts + "]";
            }() << "}";
    result << "\n  ],\n  \"element_properties\": " << properties(view_element_properties(), "    ")
           << ",\n  \"entry_properties\": " << properties(view_entry_properties(), "    ")
           << ",\n  \"component_properties\": " << properties(view_component_properties(), "    ")
           << ",\n  \"section_properties\": " << properties(view_section_properties(), "    ")
           << ",\n  \"column_properties\": " << properties(view_column_properties(), "    ")
           << ",\n  \"menu_properties\": " << properties(view_menu_properties(), "    ")
           << ",\n  \"menu_item_properties\": " << properties(view_menu_item_properties(), "    ") << "\n}\n";
    return std::move(result).str();
}

} // namespace kumihimo::authoring
