#include <kumihimo/ui/property_metadata.hpp>
#include <algorithm>
#include <array>
#include <type_traits>

namespace kumihimo {

template<PropertyType type>
using PropertyAlternative = std::variant_alternative_t<static_cast<std::size_t>(type), Property>;
static_assert(std::is_same_v<PropertyAlternative<PropertyType::boolean>, bool>);
static_assert(std::is_same_v<PropertyAlternative<PropertyType::number>, double>);
static_assert(std::is_same_v<PropertyAlternative<PropertyType::string>, std::string>);
static_assert(std::is_same_v<PropertyAlternative<PropertyType::reference>, NodeReference>);

std::span<const PropertyDescriptor> property_descriptors() noexcept {
    using enum PropertyStages;
    static const std::array<PropertyDescriptor, 39> descriptors{{
        {property_names::collection_role, PropertyType::string, NodeKinds::box, NodeKinds::none, std::nullopt,
         input | semantics, PropertyCategory::accessibility},
        {property_names::disabled, PropertyType::boolean, NodeKinds::all, NodeKinds::none, Property{false},
         input | semantics, PropertyCategory::interaction},
        {property_names::drag_preview_offset, PropertyType::number, NodeKinds::box, NodeKinds::none, Property{14.0},
         layout | paint | input, PropertyCategory::interaction},
        {property_names::drag_preview_x, PropertyType::number, NodeKinds::box, NodeKinds::none, std::nullopt,
         layout | paint | input | semantics, PropertyCategory::interaction},
        {property_names::drag_preview_y, PropertyType::number, NodeKinds::box, NodeKinds::none, std::nullopt,
         layout | paint | input | semantics, PropertyCategory::interaction},
        {property_names::edit_role, PropertyType::string, NodeKinds::box, NodeKinds::none, std::nullopt, semantics,
         PropertyCategory::accessibility},
        {property_names::edit_value, PropertyType::string, NodeKinds::box, NodeKinds::none, std::nullopt, semantics,
         PropertyCategory::accessibility},
        {property_names::expanded, PropertyType::boolean, NodeKinds::box, NodeKinds::none, std::nullopt,
         input | semantics, PropertyCategory::accessibility},
        {property_names::external_texture, PropertyType::string, NodeKinds::box, NodeKinds::none, std::nullopt,
         paint | semantics, PropertyCategory::content},
        {property_names::external_texture_fit, PropertyType::string, NodeKinds::box, NodeKinds::none,
         Property{std::string("fill")}, paint, PropertyCategory::content},
        {property_names::floating, PropertyType::boolean, NodeKinds::box, NodeKinds::none, Property{false},
         layout | paint | input | semantics, PropertyCategory::interaction},
        {property_names::floating_x, PropertyType::number, NodeKinds::box, NodeKinds::none, std::nullopt,
         layout | paint | input | semantics, PropertyCategory::interaction},
        {property_names::floating_y, PropertyType::number, NodeKinds::box, NodeKinds::none, std::nullopt,
         layout | paint | input | semantics, PropertyCategory::interaction},
        {property_names::focusable, PropertyType::boolean, NodeKinds::all, NodeKinds::none, Property{false},
         input | semantics, PropertyCategory::interaction},
        {property_names::item_count, PropertyType::number, NodeKinds::box, NodeKinds::none, std::nullopt, semantics,
         PropertyCategory::accessibility},
        {property_names::item_position, PropertyType::number, NodeKinds::box, NodeKinds::none, std::nullopt, semantics,
         PropertyCategory::accessibility},
        {property_names::label_for, PropertyType::reference, NodeKinds::text, NodeKinds::none, std::nullopt, input,
         PropertyCategory::interaction},
        {property_names::labelled_by, PropertyType::reference, NodeKinds::all, NodeKinds::none, std::nullopt, semantics,
         PropertyCategory::accessibility},
        {property_names::live_region, PropertyType::string, NodeKinds::box, NodeKinds::none, std::nullopt, semantics,
         PropertyCategory::accessibility},
        {property_names::modal, PropertyType::boolean, NodeKinds::box, NodeKinds::none, Property{false},
         layout | paint | input | semantics, PropertyCategory::interaction},
        {property_names::multiselectable, PropertyType::boolean, NodeKinds::box, NodeKinds::none, std::nullopt,
         semantics, PropertyCategory::accessibility},
        {property_names::pointer_events, PropertyType::boolean, NodeKinds::all, NodeKinds::none, Property{true}, input,
         PropertyCategory::interaction},
        {property_names::pointer_through, PropertyType::boolean, NodeKinds::all, NodeKinds::none, Property{false},
         input, PropertyCategory::interaction},
        {property_names::popup_anchor, PropertyType::string, NodeKinds::box, NodeKinds::none, std::nullopt,
         layout | paint | input | semantics, PropertyCategory::interaction},
        {property_names::popup_gap, PropertyType::number, NodeKinds::box, NodeKinds::none, Property{4.0},
         layout | paint | input | semantics, PropertyCategory::interaction},
        {property_names::popup_match_width, PropertyType::boolean, NodeKinds::box, NodeKinds::none, Property{false},
         layout | paint | input | semantics, PropertyCategory::interaction},
        {property_names::popup_side, PropertyType::string, NodeKinds::box, NodeKinds::none,
         Property{std::string("bottom")}, layout | paint | input | semantics, PropertyCategory::interaction},
        {property_names::popup_x, PropertyType::number, NodeKinds::box, NodeKinds::none, std::nullopt,
         layout | paint | input | semantics, PropertyCategory::interaction},
        {property_names::popup_y, PropertyType::number, NodeKinds::box, NodeKinds::none, std::nullopt,
         layout | paint | input | semantics, PropertyCategory::interaction},
        {property_names::portal, PropertyType::boolean, NodeKinds::box, NodeKinds::none, Property{false},
         layout | paint | input | semantics, PropertyCategory::interaction},
        {property_names::progress_bar, PropertyType::boolean, NodeKinds::box, NodeKinds::none, Property{false},
         semantics, PropertyCategory::accessibility},
        {property_names::progress_value, PropertyType::number, NodeKinds::box, NodeKinds::none, std::nullopt, semantics,
         PropertyCategory::accessibility},
        {property_names::scrollbar, PropertyType::boolean, NodeKinds::box, NodeKinds::none, Property{false}, semantics,
         PropertyCategory::accessibility},
        {property_names::selected, PropertyType::boolean, NodeKinds::box, NodeKinds::none, std::nullopt, semantics,
         PropertyCategory::accessibility},
        {property_names::separator, PropertyType::boolean, NodeKinds::box, NodeKinds::none, Property{false}, semantics,
         PropertyCategory::accessibility},
        {property_names::text, PropertyType::string, NodeKinds::text, NodeKinds::text, std::nullopt,
         layout | paint | semantics, PropertyCategory::content},
        {property_names::toggle_role, PropertyType::string, NodeKinds::box, NodeKinds::none, std::nullopt, semantics,
         PropertyCategory::accessibility},
        {property_names::tree_parent, PropertyType::reference, NodeKinds::box, NodeKinds::none, std::nullopt,
         input | semantics, PropertyCategory::accessibility},
        {property_names::vector_image, PropertyType::string, NodeKinds::box, NodeKinds::none, std::nullopt, paint,
         PropertyCategory::content},
    }};
    return descriptors;
}

const PropertyDescriptor* find_property_descriptor(std::string_view name) noexcept {
    const auto descriptors = property_descriptors();
    // The descriptors are in ascending order of name.
    const auto found = std::ranges::lower_bound(descriptors, name, {}, &PropertyDescriptor::name);
    return found == descriptors.end() || found->name != name ? nullptr : &*found;
}

PropertyType property_type(const Property& value) noexcept { return static_cast<PropertyType>(value.index()); }

const Property* effective_property(const UiNode& node, std::string_view name) noexcept {
    if (const auto found = node.properties.find(name); found != node.properties.end()) return &found->second;
    const auto* descriptor = find_property_descriptor(name);
    return descriptor && descriptor->absent_value ? &*descriptor->absent_value : nullptr;
}

} // namespace kumihimo
