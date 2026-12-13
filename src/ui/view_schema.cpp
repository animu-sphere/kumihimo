#include "view_widgets.hpp"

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

} // namespace kumihimo::authoring
