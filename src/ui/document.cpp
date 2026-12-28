#include <kumihimo/ui/document.hpp>
#include <kumihimo/style/vector_image.hpp>
#include <kumihimo/ui/property_metadata.hpp>
#include "json_detail.hpp"
#include "../detail/collection.hpp"
#include "../detail/vector_image_cache.hpp"
#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <set>
#include <stdexcept>
#include <type_traits>
#include <unordered_map>
#include <utility>

namespace kumihimo {
namespace {
// Whether the node declares this flag true, for the flags whose absence means false.
bool declared_true(const UiNode& node, std::string_view name) {
    const auto found = node.properties.find(name);
    const auto* flag = found == node.properties.end() ? nullptr : std::get_if<bool>(&found->second);
    return flag && *flag;
}

std::string expected(PropertyType type) {
    switch (type) {
        case PropertyType::boolean:
            return "a boolean";
        case PropertyType::number:
            return "a finite number";
        case PropertyType::string:
            return "a UTF-8 string";
        case PropertyType::reference:
            return "an author-ID reference {\"ref\":\"id\"}";
    }
    return "a supported value";
}

// Toggle and edit role markers for one Box; returns whether it declares a toggle role.
// Tab list, toolbar, combobox, color picker and listbox structure, kept out of the recursive validation frame.
void check_tabs_toolbar(const UiNode& node, const std::string& path, std::string_view role,
                        std::string_view parent_role, bool in_toolbar, std::vector<Diagnostic>& errors) {
    const auto error = [&](const char* code, std::string at, const char* message) {
        errors.push_back({code, Severity::error, std::move(at), message, {}});
    };
    const auto* focusable = effective_property(node, property_names::focusable);
    const bool interactive =
        !node.events.empty() || (focusable && std::get_if<bool>(focusable) && std::get<bool>(*focusable));
    if (((parent_role == "tab_list" && role != "tab") || parent_role == "tab") &&
        (node.kind != NodeKind::text || interactive))
        error("tab_child", path, "Tab lists contain tabs and noninteractive Text; tabs contain only Text.");
    if (role == "tab" && !node.events.contains("activate"))
        error("tab_action", path + "/events/activate", "Give each tab a registered selection action.");
    if (in_toolbar && !role.empty() && role != "combobox" && role != "color_picker")
        error("toolbar_child", path + "/properties/collection_role",
              "Toolbars contain ordinary controls, not collections or nested toolbars.");
    // A menu bar holds its triggers: activate Boxes with expansion state, beside noninteractive Text.
    if (parent_role == "menu_bar" &&
        (node.kind == NodeKind::text ? interactive
                                     : !role.empty() || !node.events.contains("activate") ||
                                           !node.properties.contains(property_names::expanded)))
        error("menu_bar_child", path,
              "Menu bars contain menu triggers, activate Boxes with expanded state, and noninteractive Text.");
    // A combobox presents its value and arrow: noninteractive Text and presentational Boxes, such as the arrow icon.
    if (parent_role == "combobox" && (interactive || !role.empty()))
        error("combobox_child", path, "A combobox contains only noninteractive Text and presentational Boxes.");
    if (role == "combobox") {
        if (!node.events.contains("activate"))
            error("combobox_action", path + "/events/activate", "Give the combobox a registered toggle action.");
        if (!node.properties.contains(property_names::expanded))
            error("combobox_state", path + "/properties/expanded", "Give the combobox its list expansion state.");
    }
    // A color picker trigger presents its swatch and value; the popup panel holds its controls.
    if (parent_role == "color_picker" && (interactive || !role.empty()))
        error("color_picker_child", path, "A color picker contains only noninteractive parts.");
    if (role == "color_picker") {
        if (!node.events.contains("activate"))
            error("color_picker_action", path + "/events/activate",
                  "Give the color picker a registered toggle action.");
        if (!node.properties.contains(property_names::expanded))
            error("color_picker_state", path + "/properties/expanded",
                  "Give the color picker its panel expansion state.");
    }
    if (role == "listbox" && (!node.id || !node.properties.contains(property_names::popup_anchor)))
        error("listbox_popup", path, "Give the listbox a stable ID and popup_anchor.");
    // An option presents its label and check: noninteractive Text and presentational Boxes, such as the check icon.
    if ((parent_role == "listbox" && role != "option" && (node.kind != NodeKind::text || interactive)) ||
        (parent_role == "option" && (interactive || !role.empty())))
        error("listbox_child", path,
              "Listboxes contain options and noninteractive Text; options contain noninteractive Text and "
              "presentational Boxes.");
    if (role == "option" && !node.events.contains("activate"))
        error("option_action", path + "/events/activate", "Give each option a registered selection action.");
}

bool check_control_roles(const UiNode& node, const std::string& path, std::string_view role,
                         std::vector<Diagnostic>& errors) {
    const bool collection = !role.empty();
    const auto error = [&](const char* code, std::string at, const char* message) {
        errors.push_back({code, Severity::error, std::move(at), message, {}});
    };
    const auto marked = [&](std::string_view name) { return declared_true(node, name); };
    const bool other = collection || marked(property_names::modal) || marked(property_names::separator) ||
                       marked(property_names::scrollbar);
    const auto toggle_found = node.properties.find(property_names::toggle_role);
    const auto* toggle_name =
        toggle_found == node.properties.end() ? nullptr : std::get_if<std::string>(&toggle_found->second);
    const bool toggle = toggle_found != node.properties.end();
    if (toggle_name && *toggle_name != "checkbox" && *toggle_name != "switch")
        error("toggle_role", path + "/properties/toggle_role", "Choose checkbox or switch.");
    if (toggle && other)
        error("toggle_role", path + "/properties/toggle_role",
              "Do not combine a toggle role with a collection role or another semantic role marker.");
    if (toggle && !node.properties.contains(property_names::selected))
        error("toggle_state", path + "/properties/selected", "Give each checkbox or switch a checked state.");
    if (toggle && !node.events.contains("activate"))
        error("toggle_action", path + "/events/activate", "Give each checkbox or switch a registered command.");
    const auto edit_found = node.properties.find(property_names::edit_role);
    const auto* edit_name =
        edit_found == node.properties.end() ? nullptr : std::get_if<std::string>(&edit_found->second);
    const bool edit = edit_found != node.properties.end();
    if (edit_name && *edit_name != "text_input" && *edit_name != "number_input" && *edit_name != "text_editor" &&
        *edit_name != "search_input" && *edit_name != "combobox")
        error("edit_role", path + "/properties/edit_role",
              "Choose text_input, number_input, text_editor, search_input or combobox.");
    if (edit && (toggle || other))
        error("edit_role", path + "/properties/edit_role",
              "Do not combine an edit role with a toggle, collection role or another semantic role marker.");
    // A control without another role, such as a Slider, can present a value beside its name.
    const bool valued = edit || role == "combobox" || role == "color_picker" || detail::table_value_role(role);
    const bool plain = !other && !toggle && node.events.contains("activate");
    if (const bool value = node.properties.contains(property_names::edit_value); value ? !valued && !plain : valued)
        error("edit_value", path + "/properties/edit_value",
              "Give each text input or editor, number or search input, combobox, color picker and table cell "
              "its value, and values only to them and to controls with an activate action and no other role.");
    if (edit && !node.events.contains("activate"))
        error("edit_action", path + "/events/activate",
              "Give each text input or editor, number or search input and editable combobox a registered command.");
    // An editable combobox is a query field whose listbox popup it opens and closes.
    if (edit_name && *edit_name == "combobox" && !node.properties.contains(property_names::expanded))
        error("combobox_state", path + "/properties/expanded", "Give the combobox its list expansion state.");
    return toggle;
}

} // namespace

std::string detail::node_pointer(const UiNode& root, std::uint32_t index) {
    std::string path;
    std::uint32_t next = 0;
    const auto find = [&](const auto& self, const UiNode& node) -> bool {
        if (next++ == index) return true;
        for (std::size_t i = 0; i < node.children.size(); ++i) {
            const auto size = path.size();
            path += "/children/" + std::to_string(i);
            if (self(self, node.children[i])) return true;
            path.resize(size);
        }
        return false;
    };
    path = "/root";
    find(find, root);
    return path;
}

std::vector<Diagnostic> detail::validate_document_parts(std::uint32_t version, const UiNode& root,
                                                        const JsonValue::Object& document_extensions,
                                                        const ValidationContext& context,
                                                        std::span<const StandingSubtree> standing) {
    std::vector<Diagnostic> errors;
    auto error = [&](std::string code, std::string path, std::string message) {
        errors.push_back({std::move(code), Severity::error, std::move(path), std::move(message), {}});
    };
    auto check_string = [&](std::string_view value, const std::string& path, bool identifier) {
        if (!detail::valid_utf8(value)) error("invalid_utf8", path, "Use valid UTF-8 text.");
        const bool controls =
            std::any_of(value.begin(), value.end(), [](unsigned char c) { return c < 0x20 || c == 0x7f; });
        if (identifier && (value.empty() || controls))
            error("invalid_identifier", path, "Identifiers must be nonempty and contain no control characters.");
    };
    std::function<void(const JsonValue&, const std::string&, std::size_t)> metadata;
    metadata = [&](const JsonValue& value, const std::string& path, std::size_t depth) {
        if (depth > max_json_depth) {
            error("depth_limit", path, "Extension metadata exceeds the JSON nesting limit (256).");
            return;
        }
        std::visit(
            [&](const auto& data) {
                using T = std::decay_t<decltype(data)>;
                if constexpr (std::is_same_v<T, double>) {
                    if (!std::isfinite(data)) error("invalid_number", path, "Numbers must be finite.");
                } else if constexpr (std::is_same_v<T, std::string>) {
                    check_string(data, path, false);
                } else if constexpr (std::is_same_v<T, JsonValue::Array>) {
                    for (std::size_t i = 0; i < data.size(); ++i)
                        metadata(data[i], path + "/" + std::to_string(i), depth + 1);
                } else if constexpr (std::is_same_v<T, JsonValue::Object>) {
                    for (const auto& [key, child] : data) {
                        check_string(key, path, false);
                        metadata(child, path + "/" + detail::pointer_token(key), depth + 1);
                    }
                }
            },
            value.value);
    };
    auto extensions = [&](const JsonValue::Object& values, const std::string& path, std::size_t depth) {
        for (const auto& [key, value] : values) {
            const auto location = path + "/" + detail::pointer_token(key);
            check_string(key, location, true);
            const auto colon = key.find(':');
            if (colon == std::string::npos || colon == 0 || colon + 1 == key.size())
                error("invalid_extension", location, "Use a namespaced extension name, e.g. 'path-finder:editor'.");
            metadata(value, location, depth + 1);
        }
    };
    if (version != 1)
        error("unsupported_version", "/version", "Only document version 1 is supported; migrate explicitly.");
    // What the checks of the whole document read, by preorder index.
    std::unordered_map<std::string_view, std::uint32_t> ids;
    std::vector<std::pair<std::string_view, std::string>> references;
    std::vector<std::pair<std::string_view, std::uint32_t>> anchors;
    // Popups, Modals, drag previews and Portals in preorder, each with the index after its subtree.
    struct Layer {
        std::uint32_t index;
        std::uint32_t end;
        bool menu;
    };
    std::vector<Layer> layers;
    // The menu items with expansion state directly inside a menu popup: a submenu anchors to one.
    std::set<std::uint32_t> submenu_items;
    struct TreeEntry {
        const UiNode* node;
        const UiNode* owner;
        std::uint32_t index;
    };
    std::vector<TreeEntry> tree_entries;
    std::map<const UiNode*, std::size_t> selected_counts;
    std::map<const UiNode*, double> item_positions;
    std::size_t count = 0;
    std::size_t toolbars = 0; // Toolbar and menu bar ancestors of the visited node.
    std::size_t previews = 0; // Drag previews holding the visited node, including itself.
    // What the checks of the whole document read of a node, which they read of every node.
    const auto gather = [&](const UiNode& node, const UiNode* parent) {
        const auto index = static_cast<std::uint32_t>(count - 1);
        const auto role = detail::collection_role(node);
        const auto parent_role = parent ? detail::collection_role(*parent) : std::string_view{};
        const auto add_layer = [&](bool menu = false) { layers.push_back({index, index + 1, menu}); };
        if (declared_true(node, property_names::modal)) add_layer();
        if (const auto found = node.properties.find(property_names::popup_anchor); found != node.properties.end()) {
            if (const auto* anchor = std::get_if<std::string>(&found->second)) anchors.emplace_back(*anchor, index);
            add_layer(role == "menu");
        }
        if (node.properties.contains(property_names::drag_preview_x) ||
            node.properties.contains(property_names::drag_preview_y))
            add_layer();
        if (declared_true(node, property_names::portal)) add_layer();
        if (role == "menu_item" && parent_role == "menu" && node.properties.contains(property_names::expanded))
            submenu_items.insert(index);
        if (role == "tree_item" || detail::tree_owner_role(parent_role)) tree_entries.push_back({&node, parent, index});
    };
    // Checks one node and returns whether it is a toolbar or menu bar. It runs in its own frame, which returns before
    // visit() descends, so deep documents stay within the stack in unoptimized builds.
    const auto check_node = [&](const UiNode& node, const std::string& path, std::size_t depth,
                                const UiNode* parent) -> bool {
        if (node.kind != NodeKind::box && node.kind != NodeKind::text)
            error("unknown_node_kind", path + "/type", "Supported node kinds are Box and Text.");
        if (node.id) {
            check_string(*node.id, path + "/id", true);
            const auto [existing, inserted] = ids.emplace(*node.id, static_cast<std::uint32_t>(count - 1));
            if (!inserted)
                error("duplicate_id", path + "/id",
                      "ID already defined at " + node_pointer(root, existing->second) + "/id.");
        }
        std::set<std::string, std::less<>> classes;
        for (std::size_t i = 0; i < node.classes.size(); ++i) {
            const auto location = path + "/classes/" + std::to_string(i);
            check_string(node.classes[i], location, true);
            if (!classes.insert(node.classes[i]).second)
                error("duplicate_class", location, "Remove the duplicate class name.");
        }
        for (const auto& [name, value] : node.properties) {
            const auto location = path + "/properties/" + detail::pointer_token(name);
            const auto* descriptor = find_property_descriptor(name);
            if (!descriptor || !contains(descriptor->accepted, node.kind))
                error("unknown_property", location, "This property is not supported on this node kind.");
            else if (property_type(value) != descriptor->type)
                error("property_type", location,
                      "Expected " + expected(descriptor->type) + "; values are not coerced.");
            if (const auto* string = std::get_if<std::string>(&value)) check_string(*string, location, false);
            if (const auto* number = std::get_if<double>(&value); number && !std::isfinite(*number))
                error("invalid_number", location, "Numbers must be finite.");
            if (const auto* ref = std::get_if<NodeReference>(&value)) {
                check_string(ref->id, location + "/ref", true);
                references.emplace_back(ref->id, location + "/ref");
            }
        }
        for (const auto& descriptor : property_descriptors()) {
            if (contains(descriptor.required, node.kind) && !node.properties.contains(descriptor.name))
                error("missing_property", path + "/properties/" + detail::pointer_token(descriptor.name),
                      std::string(node.kind == NodeKind::box ? "Box" : "Text") + " nodes require the '" +
                          std::string(descriptor.name) + "' property: " + expected(descriptor.type) + ".");
        }
        if (node.kind == NodeKind::text && !node.children.empty())
            error("invalid_children", path + "/children", "Text is a leaf; place children in a Box.");
        const auto marker = node.properties.find(property_names::modal);
        if (marker != node.properties.end() && std::get_if<bool>(&marker->second) && std::get<bool>(marker->second)) {
            if (!node.id)
                error("modal_id", path + "/id", "Give the Modal a stable author ID for dismissal and focus recovery.");
            if (node.properties.contains(property_names::popup_anchor))
                error("modal_popup", path, "A Modal cannot also be an anchored Popup.");
            if (node.events.contains("activate"))
                error("modal_action", path + "/events/activate", "Put activate bindings on controls inside the Modal.");
        }
        if (const auto found = node.properties.find(property_names::popup_anchor); found != node.properties.end())
            if (const auto* anchor = std::get_if<std::string>(&found->second))
                check_string(*anchor, path + "/properties/popup_anchor", true);
        if (const auto found = node.properties.find(property_names::popup_side); found != node.properties.end()) {
            if (const auto* side = std::get_if<std::string>(&found->second);
                side && *side != "bottom" && *side != "top" && *side != "left" && *side != "right")
                error("popup_side", path + "/properties/popup_side", "Choose bottom, top, left, or right.");
        }
        if (const auto found = node.properties.find(property_names::popup_gap); found != node.properties.end()) {
            if (const auto* gap = std::get_if<double>(&found->second);
                gap && (!std::isfinite(*gap) || *gap < 0 || *gap > std::numeric_limits<float>::max()))
                error("popup_gap", path + "/properties/popup_gap",
                      "Use a finite, nonnegative logical gap within float range.");
        }
        const bool point_x = node.properties.contains(property_names::popup_x);
        const bool point_y = node.properties.contains(property_names::popup_y);
        if ((point_x || point_y) && (!point_x || !point_y || !node.properties.contains(property_names::popup_anchor)))
            error("popup_position", path + "/properties", "Supply popup_x and popup_y together on an anchored popup.");
        for (const auto coordinate : {property_names::popup_x, property_names::popup_y}) {
            const auto* value = effective_property(node, coordinate);
            const auto* number = value ? std::get_if<double>(value) : nullptr;
            if (number && (!std::isfinite(*number) || std::abs(*number) > std::numeric_limits<float>::max()))
                error("popup_position", path + "/properties/" + std::string(coordinate),
                      "Use a finite root-logical coordinate within float range.");
        }
        const auto marked = [&](std::string_view name) { return declared_true(node, name); };
        const bool preview_x = node.properties.contains(property_names::drag_preview_x);
        const bool preview_y = node.properties.contains(property_names::drag_preview_y);
        if (preview_x != preview_y)
            error("drag_preview_position", path + "/properties",
                  "Supply drag_preview_x and drag_preview_y together on a drag preview.");
        for (const auto coordinate : {property_names::drag_preview_x, property_names::drag_preview_y}) {
            const auto found = node.properties.find(coordinate);
            const auto* number = found == node.properties.end() ? nullptr : std::get_if<double>(&found->second);
            if (number && std::isfinite(*number) && std::abs(*number) > std::numeric_limits<float>::max())
                error("drag_preview_position", path + "/properties/" + std::string(coordinate),
                      "Use a finite root-logical pointer coordinate within float range.");
        }
        if (const auto found = node.properties.find(property_names::drag_preview_offset);
            found != node.properties.end()) {
            const auto location = path + "/properties/drag_preview_offset";
            const auto* offset = std::get_if<double>(&found->second);
            if (!preview_x && !preview_y)
                error("drag_preview_offset", location, "Give an offset only to a drag preview.");
            else if (offset && (!std::isfinite(*offset) || *offset < 0 || *offset > std::numeric_limits<float>::max()))
                error("drag_preview_offset", location, "Use a finite, nonnegative logical offset within float range.");
        }
        if ((preview_x || preview_y) &&
            (node.properties.contains(property_names::popup_anchor) || marked(property_names::modal)))
            error("drag_preview_layer", path, "A drag preview cannot also be a Popup or Modal.");
        if (marked(property_names::portal)) {
            if (node.properties.contains(property_names::popup_anchor) || marked(property_names::modal) || preview_x ||
                preview_y)
                error("portal_layer", path, "A Portal cannot also be a Popup, Modal or drag preview.");
            if (node.events.contains("activate"))
                error("portal_action", path + "/events/activate",
                      "Put activate bindings on controls inside the Portal.");
        }
        const bool floating_x = node.properties.contains(property_names::floating_x);
        const bool floating_y = node.properties.contains(property_names::floating_y);
        if (marked(property_names::floating)) {
            if (!marked(property_names::portal)) error("floating_layer", path, "Make a floating panel a Portal.");
            if (!node.id) error("floating_id", path + "/id", "Give the floating panel a stable author ID.");
            if (node.properties.contains(property_names::collection_role) ||
                node.properties.contains(property_names::toggle_role) ||
                node.properties.contains(property_names::edit_role) ||
                node.properties.contains(property_names::external_texture) || marked(property_names::separator) ||
                marked(property_names::scrollbar) || marked(property_names::progress_bar))
                error("floating_role", path,
                      "A floating panel is a dialog: do not combine it with another semantic role.");
        }
        if ((floating_x || floating_y) && (!floating_x || !floating_y || !marked(property_names::floating)))
            error("floating_position", path + "/properties",
                  "Supply floating_x and floating_y together on a floating panel.");
        for (const auto coordinate : {property_names::floating_x, property_names::floating_y}) {
            const auto found = node.properties.find(coordinate);
            const auto* number = found == node.properties.end() ? nullptr : std::get_if<double>(&found->second);
            if (number && std::isfinite(*number) && std::abs(*number) > std::numeric_limits<float>::max())
                error("floating_position", path + "/properties/" + std::string(coordinate),
                      "Use a finite root-logical coordinate within float range.");
        }
        if (depth == 1 && (marked(property_names::portal) || marked(property_names::modal) ||
                           node.properties.contains(property_names::popup_anchor) || preview_x || preview_y))
            error("layer_root", path,
                  "Declare a Portal, Popup, Modal or drag preview below the root, which presents it.");
        if (previews > 0 && (!node.events.empty() || marked(property_names::focusable) ||
                             node.properties.contains(property_names::collection_role) ||
                             node.properties.contains(property_names::toggle_role) ||
                             node.properties.contains(property_names::edit_role) ||
                             node.properties.contains(property_names::label_for)))
            error("drag_preview_content", path,
                  "Keep a drag preview presentational: no bindings, focusable nodes, labels or control roles.");
        const auto role = detail::collection_role(node);
        if (const auto found = node.properties.find(property_names::external_texture); found != node.properties.end()) {
            const auto location = path + "/properties/external_texture";
            if (const auto* name = std::get_if<std::string>(&found->second)) check_string(*name, location, true);
            if (node.properties.contains(property_names::collection_role) ||
                node.properties.contains(property_names::toggle_role) ||
                node.properties.contains(property_names::edit_role) || marked(property_names::modal) ||
                marked(property_names::separator) || marked(property_names::scrollbar) ||
                marked(property_names::progress_bar))
                error("external_texture", location,
                      "Do not combine an external texture with a collection, toggle or edit role or another "
                      "semantic role marker.");
        }
        if (marked(property_names::progress_bar) &&
            (node.properties.contains(property_names::collection_role) ||
             node.properties.contains(property_names::toggle_role) ||
             node.properties.contains(property_names::edit_role) ||
             node.properties.contains(property_names::edit_value) || !node.events.empty() ||
             marked(property_names::focusable) || marked(property_names::modal) || marked(property_names::separator) ||
             marked(property_names::scrollbar)))
            error("progress_bar", path + "/properties/progress_bar",
                  "Keep a progress bar a presentational indicator: no bindings, focus, collection, toggle or edit "
                  "role, or another semantic role marker.");
        if (const auto found = node.properties.find(property_names::progress_value); found != node.properties.end()) {
            const auto location = path + "/properties/progress_value";
            const auto* fraction = std::get_if<double>(&found->second);
            if (!marked(property_names::progress_bar))
                error("progress_value", location, "Give a progress value only to a progress_bar Box.");
            else if (fraction && (!std::isfinite(*fraction) || *fraction < 0 || *fraction > 1))
                error("progress_value", location, "Use a finite completed fraction in [0, 1].");
        }
        if (const auto found = node.properties.find(property_names::live_region); found != node.properties.end()) {
            const auto location = path + "/properties/live_region";
            if (const auto* kind = std::get_if<std::string>(&found->second);
                kind && *kind != "status" && *kind != "alert")
                error("live_region", location, "Choose status or alert.");
            if (node.properties.contains(property_names::collection_role) ||
                node.properties.contains(property_names::toggle_role) ||
                node.properties.contains(property_names::edit_role) ||
                node.properties.contains(property_names::edit_value) ||
                node.properties.contains(property_names::external_texture) || !node.events.empty() ||
                marked(property_names::focusable) || marked(property_names::modal) ||
                marked(property_names::separator) || marked(property_names::scrollbar) ||
                marked(property_names::progress_bar))
                error("live_region", location,
                      "Keep a live region a container of notice content: no bindings, focus, collection, toggle or "
                      "edit role, external texture or another semantic role marker. Put its controls inside it.");
        }
        if (const auto found = node.properties.find(property_names::external_texture_fit);
            found != node.properties.end()) {
            if (const auto* fit = std::get_if<std::string>(&found->second);
                fit && *fit != "fill" && *fit != "contain" && *fit != "cover")
                error("external_texture_fit", path + "/properties/external_texture_fit",
                      "Choose fill, contain or cover.");
        }
        if (const auto found = node.properties.find(property_names::vector_image); found != node.properties.end())
            if (const auto* svg = std::get_if<std::string>(&found->second)) {
                // The SVG is a string value: its own byte offsets go into the message.
                const auto parsed = detail::cached_svg_image(*svg);
                for (const auto& diagnostic : parsed->diagnostics)
                    error(diagnostic.code, path + "/properties/vector_image",
                          diagnostic.message + (diagnostic.byte_offset
                                                    ? " (SVG byte " + std::to_string(*diagnostic.byte_offset) + ")"
                                                    : std::string()));
            }
        if (node.properties.contains(property_names::collection_role) && !detail::collection_owner_role(role) &&
            !detail::collection_item(role) && role != "toolbar" && role != "combobox" && role != "group" &&
            role != "color_picker" && role != "menu_bar" && role != "status_bar" && role != "breadcrumb" &&
            !detail::table_owner_role(role) && !detail::table_value_role(role) && role != "table_row" &&
            role != "column_header" && role != "paragraph" && role != "link")
            error(
                "collection_role", path + "/properties/collection_role",
                "Choose list, tree, menu, radio_group, tab_list, listbox, toolbar, combobox, group, color_picker, "
                "menu_bar, status_bar, breadcrumb, list_item, tree_item, menu_item, menu_item_checkbox, menu_item_radio, radio, "
                "tab, option, table, data_grid, table_row, column_header, cell, grid_cell, tree_table, paragraph or link.");
        const auto parent_role = parent ? detail::collection_role(*parent) : std::string_view{};
        // A tree table's header is a table row of column headers; its body rows are tree items of grid cells.
        if ((role == "table_row" && !detail::table_owner_role(parent_role) && parent_role != "tree_table") ||
            (role == "grid_cell" && parent_role != "table_row" && parent_role != "tree_item") ||
            ((role == "cell" || role == "column_header") && parent_role != "table_row"))
            error("table_parent", path,
                  "Place table rows inside tables, grids or tree tables and cells inside their rows.");
        const bool interactive = !node.events.empty() || marked(property_names::focusable);
        if ((detail::table_owner_role(role) || role == "tree_table" || role == "table_row" || role == "column_header" ||
             role == "cell") &&
            interactive)
            error("table_action", path, "Put interactive controls and actions in DataGrid cells or tree table rows.");
        if (((detail::table_owner_role(parent_role) && role != "table_row") ||
             (parent_role == "tree_table" && role != "table_row" && role != "tree_item") ||
             (parent_role == "column_header" && !marked(property_names::separator)) || parent_role == "cell") &&
            (node.kind != NodeKind::text || interactive))
            error("table_child", path,
                  "Use table rows and noninteractive Text in tables, Text in static cells, and Text and the separator "
                  "that resizes the column in column headers.");
        if (role == "table_row") {
            const std::string_view cell_role = parent_role == "data_grid"    ? "grid_cell"
                                               : parent_role == "tree_table" ? "column_header"
                                                                             : "cell";
            for (const auto& child : node.children) {
                const auto child_role = detail::collection_role(child);
                if (child_role != "column_header" && child_role != cell_role)
                    error("table_child", path, "Use column headers or matching cells directly inside table rows.");
            }
        }
        // Grid cells belong in tree items only within a tree table, and there they are the only children.
        if (role == "tree_item" && std::any_of(node.children.begin(), node.children.end(), [&](const UiNode& child) {
                return (parent_role == "tree_table") != (detail::collection_role(child) == "grid_cell");
            }))
            error("table_child", path, "Give tree table rows only grid cells, and grid cells only to them.");
        if ((role == "list_item" && parent_role != "list") ||
            (role == "tree_item" && !detail::tree_owner_role(parent_role)) ||
            (detail::menu_item(role) && parent_role != "menu") || (role == "radio" && parent_role != "radio_group") ||
            (role == "tab" && parent_role != "tab_list") || (role == "option" && parent_role != "listbox"))
            error("collection_parent", path, "Place collection items directly under their matching collection.");
        // Virtual collections report their logical size and each realized item's logical position.
        const auto whole = [](double value, double minimum) {
            return std::isfinite(value) && value == std::floor(value) && value >= minimum &&
                   value <= 9007199254740991.0;
        };
        if (const auto found = node.properties.find(property_names::item_count); found != node.properties.end()) {
            const auto* count = std::get_if<double>(&found->second);
            if (!detail::counted_owner_role(role))
                error("collection_state", path + "/properties/item_count",
                      "Only lists, trees, tables and table rows report a logical item count.");
            else if (count && !whole(*count, 0))
                error("item_count", path + "/properties/item_count", "Use a whole logical item count within 2^53 - 1.");
        }
        const auto* parent_count = [&]() -> const double* {
            if (!parent || !detail::counted_item_role(role)) return nullptr;
            const auto found = parent->properties.find(property_names::item_count);
            return found == parent->properties.end() ? nullptr : std::get_if<double>(&found->second);
        }();
        if (const auto found = node.properties.find(property_names::item_position); found != node.properties.end()) {
            const auto* position = std::get_if<double>(&found->second);
            const auto location = path + "/properties/item_position";
            if (!detail::counted_item_role(role))
                error("collection_state", location,
                      "Only list items, tree items, table rows and column headers report a logical position.");
            else if (!parent_count)
                error("item_position", location, "A logical position requires the collection's item_count.");
            else if (position && (!whole(*position, 1) || *position > *parent_count))
                error("item_position", location, "Use a whole 1-based position within the collection's item_count.");
            else if (position) {
                auto& last = item_positions[parent];
                if (*position <= last)
                    error("item_position", location, "Keep logical positions strictly increasing in collection order.");
                last = *position;
            }
        }
        check_tabs_toolbar(node, path, role, parent_role, toolbars > 0, errors);
        if (role == "menu" && (!node.id || !node.properties.contains(property_names::popup_anchor)))
            error("menu_popup", path, "Give the Menu a stable ID and popup_anchor.");
        // A menu item presents its label, shortcut and submenu arrow: noninteractive Text and presentational Boxes.
        // Separators, which take no input either, group the items.
        const bool menu_interactive = !node.events.empty() || marked(property_names::focusable);
        if ((parent_role == "menu" && !detail::menu_item(role) &&
             ((node.kind != NodeKind::text && !(marked(property_names::separator) && node.children.empty())) ||
              menu_interactive)) ||
            (detail::menu_item(parent_role) && (menu_interactive || !role.empty())))
            error(
                "menu_child", path,
                "Menus contain command items, separators and noninteractive Text; items contain noninteractive Text and "
                "presentational Boxes, not nested controls or menus.");
        if (node.properties.contains(property_names::tree_parent) && role != "tree_item")
            error("collection_state", path + "/properties/tree_parent", "Only tree items have a logical tree parent.");
        const bool toggle = check_control_roles(node, path, role, errors);
        if (node.properties.contains(property_names::selected) && role != "list_item" && role != "tree_item" &&
            role != "radio" && role != "tab" && role != "option" && !detail::checkable_menu_item(role) && !toggle)
            error("collection_state", path + "/properties/selected",
                  "Only list/tree items, radios, tabs, options, checkable menu items and toggles have selection "
                  "state.");
        if (detail::checkable_menu_item(role) && !node.properties.contains(property_names::selected))
            error("menu_item_checked", path + "/properties/selected",
                  "Give a checkable menu item its checked state in selected.");
        // A disclosure button is an ordinary activate Box without another role or control marker.
        const bool disclosure = role.empty() && !toggle && node.events.contains("activate") &&
                                !node.properties.contains(property_names::edit_role) &&
                                !marked(property_names::modal) && !marked(property_names::separator) &&
                                !marked(property_names::scrollbar);
        const auto* edit = effective_property(node, property_names::edit_role);
        const bool editable_combobox =
            edit && std::get_if<std::string>(edit) && std::get<std::string>(*edit) == "combobox";
        // A menu item with expansion state opens a submenu.
        if (node.properties.contains(property_names::expanded) && role != "tree_item" && role != "menu_item" &&
            role != "combobox" && role != "color_picker" && !editable_combobox && !disclosure)
            error("collection_state", path + "/properties/expanded",
                  "Only tree items, submenu items, comboboxes, color pickers and disclosure buttons have expansion "
                  "state.");
        // A multiselectable list or tree may select any number of its items.
        if (const auto found = node.properties.find(property_names::multiselectable);
            found != node.properties.end() && role != "list" && role != "tree" && role != "tree_table")
            error("collection_state", path + "/properties/multiselectable",
                  "Only lists, trees and tree tables allow multiple selection.");
        const auto multiple = [](const UiNode* owner) {
            if (!owner) return false;
            const auto found = owner->properties.find(property_names::multiselectable);
            const auto* value = found == owner->properties.end() ? nullptr : std::get_if<bool>(&found->second);
            return value && *value;
        };
        if (const auto* selected = effective_property(node, property_names::selected);
            selected && std::get_if<bool>(selected) && std::get<bool>(*selected) && detail::collection_item(role) &&
            !detail::menu_item(role) && ++selected_counts[parent] > 1 && !multiple(parent))
            error("collection_selection", path + "/properties/selected",
                  "Select at most one item in each collection unless it is a multiselectable list or tree.");
        if ((detail::collection_owner_role(role) || role == "toolbar" || role == "group" || role == "menu_bar" ||
             role == "status_bar" || role == "breadcrumb" || role == "paragraph") &&
            node.events.contains("activate"))
            error("collection_action", path + "/events/activate", "Put actions on collection items.");
        if (role == "link" && !node.events.contains("activate"))
            error("link_action", path + "/events/activate", "Give each link a registered command action.");
        // A link is one control: its content is noninteractive Text and presentational Boxes.
        if (parent_role == "link" && (!node.events.empty() || marked(property_names::focusable) ||
                                      node.properties.contains(property_names::collection_role)))
            error("link_child", path, "Keep link content noninteractive Text and presentational Boxes, not controls.");
        if (detail::menu_item(role) && !node.events.contains("activate"))
            error("menu_action", path + "/events/activate", "Give each menu item a registered command action.");
        if (role == "radio" && !node.events.contains("activate"))
            error("radio_action", path + "/events/activate", "Give each radio a registered selection action.");
        if (marked(property_names::scrollbar) &&
            (marked(property_names::modal) || marked(property_names::separator) || !role.empty()))
            error("scrollbar_role", path + "/properties/scrollbar",
                  "Do not combine a scrollbar with another semantic role marker.");
        if (!role.empty() && (marked(property_names::modal) || marked(property_names::separator)))
            error("collection_role", path + "/properties/collection_role",
                  "Do not combine a collection role with modal or separator markers.");
        for (const auto& [event, action] : node.events) {
            const auto location = path + "/events/" + detail::pointer_token(event);
            if (event != "activate" && event != "cancel" && event != "expand" && event != "collapse")
                error("unknown_event", location, "Supported bindings are activate, cancel, expand, and collapse.");
            if ((event == "expand" || event == "collapse") &&
                ((role != "tree_item" && !editable_combobox) || !node.properties.contains(property_names::expanded)))
                error("collection_event", location,
                      "Expansion bindings require a tree item or editable combobox with expanded state.");
            check_string(action, location, true);
            if (!context.actions.contains(action))
                error("unknown_action", location,
                      "Register host action '" + action + "' in ValidationContext before loading.");
        }
        extensions(node.extensions, path + "/extensions", depth * 2);
        return role == "toolbar" || role == "menu_bar";
    };
    // The nodes inside a standing subtree passed their own checks there, so only the document's read them.
    const auto stand = [&](const auto& self, const UiNode& node, const UiNode* parent) -> void {
        ++count;
        if (node.id && !ids.emplace(*node.id, static_cast<std::uint32_t>(count - 1)).second)
            error("duplicate_id", {}, {});
        for (const auto& [name, value] : node.properties)
            if (const auto* ref = std::get_if<NodeReference>(&value)) references.emplace_back(ref->id, std::string{});
        const auto first = layers.size();
        gather(node, parent);
        const auto last = layers.size();
        for (const auto& child : node.children) self(self, child, &node);
        for (auto i = first; i < last; ++i) layers[i].end = static_cast<std::uint32_t>(count);
    };
    auto next_standing = standing.begin();
    // Only this small frame recurses.
    std::function<void(const UiNode&, const std::string&, std::size_t, const UiNode*)> visit;
    visit = [&](const UiNode& node, const std::string& path, std::size_t depth, const UiNode* parent) {
        if (++count > max_document_nodes) return;
        if (depth > max_document_depth) {
            error("depth_limit", path, "Document exceeds the node nesting limit (64).");
            return;
        }
        const bool preview = node.properties.contains(property_names::drag_preview_x) ||
                             node.properties.contains(property_names::drag_preview_y);
        const auto flag = [&](std::string_view name) {
            const auto found = node.properties.find(name);
            return found != node.properties.end() && std::get_if<bool>(&found->second) && std::get<bool>(found->second);
        };
        // A layer is not part of a toolbar or menu bar it is declared in, such as a ComboBox list beside its field.
        const bool layer = preview || node.properties.contains(property_names::popup_anchor) ||
                           flag(property_names::modal) || flag(property_names::portal);
        const auto outer = toolbars;
        if (layer) toolbars = 0;
        previews += preview;
        // A node's own checks read its parent and whether a toolbar or drag preview holds it, so the root of a
        // standing subtree is checked where it is now, and what is inside it where neither holds it.
        const auto index = count - 1;
        const bool stands = next_standing != standing.end() && next_standing->index == index;
        const bool inside_stands = stands && toolbars == 0 && previews == 0;
        if (stands) ++next_standing;
        const auto first = layers.size();
        gather(node, parent);
        const auto last = layers.size();
        const bool toolbar = check_node(node, path, depth, parent);
        toolbars += toolbar;
        if (inside_stands)
            for (const auto& child : node.children) stand(stand, child, &node);
        else
            for (std::size_t i = 0; i < node.children.size() && count <= max_document_nodes; ++i)
                visit(node.children[i], path + "/children/" + std::to_string(i), depth + 1, &node);
        for (auto i = first; i < last; ++i) layers[i].end = static_cast<std::uint32_t>(count);
        toolbars -= toolbar;
        toolbars = layer ? outer : toolbars;
        previews -= preview;
    };
    extensions(document_extensions, "/extensions", 1);
    visit(root, "/root", 1, nullptr);
    std::vector<const UiNode*> tree_ancestors;
    const UiNode* tree_owner = nullptr;
    for (const auto& entry : tree_entries) {
        if (entry.owner != tree_owner) tree_ancestors.clear();
        tree_owner = entry.owner;
        if (detail::collection_role(*entry.node) != "tree_item") {
            tree_ancestors.clear();
            continue;
        }
        const auto* value = effective_property(*entry.node, property_names::tree_parent);
        const auto* parent = value ? std::get_if<NodeReference>(value) : nullptr;
        if (!parent)
            tree_ancestors.clear();
        else {
            while (!tree_ancestors.empty() && tree_ancestors.back()->id != parent->id) tree_ancestors.pop_back();
            if (tree_ancestors.empty())
                error(
                    "tree_parent", node_pointer(root, entry.index) + "/properties/tree_parent",
                    "Reference an earlier ancestor item in the same tree; keep logical subtrees contiguous in preorder.");
            else if (!tree_ancestors.back()->properties.contains(property_names::expanded))
                error("tree_parent", node_pointer(root, entry.index) + "/properties/tree_parent",
                      "A logical parent must declare expanded state.");
        }
        tree_ancestors.push_back(entry.node);
        if (tree_ancestors.size() > max_tree_depth)
            error("depth_limit", node_pointer(root, entry.index) + "/properties/tree_parent",
                  "Keep logical tree depth within 256 levels.");
    }
    if (count > max_document_nodes) error("node_limit", "/root", "Document exceeds the node limit (10000).");
    for (const auto& [id, path] : references) {
        if (!ids.contains(id)) error("invalid_reference", path, "No node has author ID '" + std::string(id) + "'.");
    }
    for (const auto& [anchor, index] : anchors) {
        const auto found = ids.find(anchor);
        if (found == ids.end()) continue; // An unmounted anchor suppresses its popup during layout.
        const auto target = found->second;
        const bool menu = std::ranges::any_of(layers, [&](const Layer& l) { return l.menu && l.index == index; });
        for (const auto& layer : layers) {
            if (target < layer.index || target >= layer.end) continue;
            // A layer declared inside this one, outside the anchor, is placed after it.
            if (layer.index < index && index < layer.end) continue;
            // A submenu anchors to a submenu item of an earlier menu popup, which is placed before it.
            if (target != layer.index && menu && layer.menu && submenu_items.contains(target) && layer.index < index)
                continue;
            error("popup_anchor", node_pointer(root, index) + "/properties/popup_anchor",
                  "Anchor to ordinary content, to content of a layer that also declares this one, such as a Dialog, "
                  "or to a submenu item of an earlier Menu.");
        }
    }
    // Only checking every node tells where each error is.
    if (!errors.empty() && !standing.empty())
        return validate_document_parts(version, root, document_extensions, context);
    return errors;
}

NodeList::NodeList(std::initializer_list<UiNode> nodes) : NodeList(std::vector<UiNode>(nodes)) {}
NodeList::NodeList(std::vector<UiNode> nodes) {
    if (!nodes.empty()) block_ = std::make_shared<Block>(std::move(nodes));
}
NodeList::NodeList(const NodeList& other) {
    if (other.block_) block_ = other.block_->shared ? other.block_ : std::make_shared<Block>(other.block_->nodes);
}
NodeList& NodeList::operator=(const NodeList& other) {
    if (this != &other) block_ = NodeList(other).block_;
    return *this;
}
std::vector<UiNode>& NodeList::own() {
    if (!block_)
        block_ = std::make_shared<Block>();
    else if (block_->shared)
        block_ = std::make_shared<Block>(block_->nodes);
    return block_->nodes;
}
const UiNode& NodeList::at(size_type index) const {
    if (index >= size()) throw std::out_of_range("NodeList::at");
    return block_->nodes[index];
}
UiNode* NodeList::begin() { return empty() ? nullptr : own().data(); }
UiNode* NodeList::end() { return begin() + size(); }
UiNode& NodeList::operator[](size_type index) { return own()[index]; }
UiNode& NodeList::at(size_type index) { return own().at(index); }
UiNode& NodeList::front() { return own().front(); }
UiNode& NodeList::back() { return own().back(); }
void NodeList::reserve(size_type count) {
    if (count > size()) own().reserve(count);
}
void NodeList::resize(size_type count) { own().resize(count); }
void NodeList::push_back(UiNode node) { own().push_back(std::move(node)); }
void NodeList::pop_back() { own().pop_back(); }
UiNode* NodeList::insert(const_iterator before, UiNode node) {
    const auto at = before - std::as_const(*this).begin();
    auto& nodes = own();
    return &*nodes.insert(nodes.begin() + at, std::move(node));
}
UiNode* NodeList::erase(const_iterator node) { return erase(node, node + 1); }
UiNode* NodeList::erase(const_iterator first, const_iterator last) {
    const auto at = first - std::as_const(*this).begin(), count = last - first;
    auto& nodes = own();
    nodes.erase(nodes.begin() + at, nodes.begin() + at + count);
    return nodes.data() + at;
}
bool NodeList::operator==(const NodeList& other) const {
    return block_ == other.block_ || std::equal(std::as_const(*this).begin(), std::as_const(*this).end(),
                                                std::as_const(other).begin(), std::as_const(other).end());
}

std::vector<Diagnostic> validate(const UiDocument& document, const ValidationContext& context) {
    return detail::validate_document_parts(document.version, document.root, document.extensions, context);
}
} // namespace kumihimo
