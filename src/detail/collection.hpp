#pragma once

#include <kumihimo/ui/property_metadata.hpp>
#include <kumihimo/ui/tree.hpp>

namespace kumihimo::detail {

inline std::string_view collection_role(const UiNode& node) {
    const auto* value = effective_property(node, property_names::collection_role);
    const auto* role = value ? std::get_if<std::string>(value) : nullptr;
    return role ? std::string_view(*role) : std::string_view{};
}

// Menu items that show whether they are checked.
inline bool checkable_menu_item(std::string_view role) {
    return role == "menu_item_checkbox" || role == "menu_item_radio";
}
inline bool menu_item(std::string_view role) { return role == "menu_item" || checkable_menu_item(role); }

inline bool collection_item(std::string_view role) {
    return role == "list_item" || role == "tree_item" || menu_item(role) || role == "radio" || role == "tab" ||
           role == "option";
}

inline bool collection_owner_role(std::string_view role) {
    return role == "list" || role == "tree" || role == "menu" || role == "radio_group" || role == "tab_list" ||
           role == "listbox" || role == "tree_table";
}

// Collections whose items are tree items with logical parents and expansion.
inline bool tree_owner_role(std::string_view role) { return role == "tree" || role == "tree_table"; }

inline bool table_owner_role(std::string_view role) { return role == "table" || role == "data_grid"; }
inline bool table_value_role(std::string_view role) { return role == "cell" || role == "grid_cell"; }

// Collections that report how many logical items they have, and items that report which one they are. A table's header
// row counts its columns.
inline bool counted_owner_role(std::string_view role) {
    return role == "list" || tree_owner_role(role) || table_owner_role(role) || role == "table_row";
}
inline bool counted_item_role(std::string_view role) {
    return role == "list_item" || role == "tree_item" || role == "table_row" || role == "column_header";
}

// Items whose group is one sequential focus stop and whose movement requests selection.
inline bool roving_item(std::string_view role) { return role == "radio" || role == "tab"; }

// The item a tree item names as its logical parent, which precedes it.
inline std::optional<NodeHandle> tree_parent_of(const UiTree& tree, const UiNode& node) {
    const auto parent = effective_property(node, property_names::tree_parent);
    return parent ? tree.find(std::get<NodeReference>(*parent).id) : std::nullopt;
}

// Flat layout rows retain logical ancestry for disabled state as well as semantics.
inline bool tree_ancestor_disabled(const UiTree& tree, const UiNode& node) {
    auto parent = effective_property(node, property_names::tree_parent);
    while (parent) {
        const auto& ancestor = *tree.get(*tree.find(std::get<NodeReference>(*parent).id));
        if (std::get<bool>(*effective_property(ancestor, property_names::disabled))) return true;
        parent = effective_property(ancestor, property_names::tree_parent);
    }
    return false;
}

} // namespace kumihimo::detail
