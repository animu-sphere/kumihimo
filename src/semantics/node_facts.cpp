#include "../detail/node_facts.hpp"
#include "../detail/collection.hpp"
#include "../detail/modal.hpp"
#include "../detail/tree_match.hpp"
#include <algorithm>
#include <string_view>
#include <utility>

namespace kumihimo::detail {
namespace {

std::optional<SemanticRole> collection_semantics(std::string_view role) {
    using enum SemanticRole;
    static constexpr std::pair<std::string_view, SemanticRole> roles[] = {
        {"list", list},
        {"tree", tree},
        {"list_item", list_item},
        {"tree_item", tree_item},
        {"menu", menu},
        {"menu_item", menu_item},
        {"menu_item_checkbox", menu_item_checkbox},
        {"menu_item_radio", menu_item_radio},
        {"radio_group", radio_group},
        {"radio", radio},
        {"tab_list", tab_list},
        {"tab", tab},
        {"toolbar", toolbar},
        {"menu_bar", menu_bar},
        {"status_bar", status_bar},
        {"breadcrumb", breadcrumb},
        {"table", table},
        {"data_grid", data_grid},
        {"table_row", table_row},
        {"column_header", column_header},
        {"cell", cell},
        {"grid_cell", grid_cell},
        {"tree_table", tree_table},
        {"paragraph", paragraph},
        {"link", link},
        {"combobox", combobox},
        {"listbox", listbox},
        {"option", option},
        {"group", group},
        {"color_picker", color_picker},
    };
    const auto found = std::ranges::find(roles, role, &std::pair<std::string_view, SemanticRole>::first);
    return found == std::ranges::end(roles) ? std::nullopt : std::optional(found->second);
}

std::optional<SemanticRole> edit_semantics(std::string_view role) {
    if (role == "text_input") return SemanticRole::text_input;
    if (role == "number_input") return SemanticRole::number_input;
    if (role == "text_editor") return SemanticRole::text_editor;
    if (role == "search_input") return SemanticRole::search_input;
    if (role == "combobox") return SemanticRole::combobox;
    return {};
}

} // namespace

NodeFacts node_facts(const UiNode& node) {
    NodeFacts facts;
    std::string_view collection, toggle, edit;
    const std::string* live = nullptr;
    bool separator = false, scrollbar = false, image = false, progress = false, drawing = false, labelled = false,
         floating = false;
    // One pass over the few properties a node declares. An absent one has the value the fields start with.
    for (const auto& [name, value] : node.properties) {
        const auto on = [&] {
            const auto* flag = std::get_if<bool>(&value);
            return flag && *flag;
        };
        const auto text = [&]() -> std::string_view {
            const auto* string = std::get_if<std::string>(&value);
            return string ? std::string_view(*string) : std::string_view{};
        };
        if (name == property_names::text) continue;
        if (name == property_names::disabled)
            facts.disabled = on();
        else if (name == property_names::focusable)
            facts.focusable = on();
        else if (name == property_names::pointer_events)
            facts.pointer_events = on();
        else if (name == property_names::pointer_through)
            facts.pointer_through = on();
        else if (name == property_names::modal)
            facts.modal = on();
        else if (name == property_names::floating)
            floating = on();
        else if (name == property_names::drag_preview_x)
            facts.drag_preview = true;
        else if (name == property_names::tree_parent)
            facts.tree_parent = true;
        else if (name == property_names::collection_role)
            collection = text();
        else if (name == property_names::toggle_role)
            toggle = text();
        else if (name == property_names::edit_role)
            edit = text();
        else if (name == property_names::live_region)
            live = std::get_if<std::string>(&value);
        else if (name == property_names::separator)
            separator = on();
        else if (name == property_names::scrollbar)
            scrollbar = on();
        else if (name == property_names::external_texture)
            image = true;
        else if (name == property_names::progress_bar)
            progress = on();
        else if (name == property_names::vector_image)
            drawing = true;
        else if (name == property_names::labelled_by)
            labelled = facts.described = true;
        else if (name == property_names::selected || name == property_names::edit_value ||
                 name == property_names::progress_value || name == property_names::item_count ||
                 name == property_names::item_position || name == property_names::multiselectable ||
                 name == property_names::expanded)
            facts.described = true;
    }
    facts.layer = root_layer(node);
    if (facts.modal || floating)
        facts.role = SemanticRole::dialog;
    else if (const auto role = collection_semantics(collection))
        facts.role = role;
    else if (separator)
        facts.role = SemanticRole::separator;
    else if (scrollbar)
        facts.role = SemanticRole::scrollbar;
    else if (toggle == "checkbox")
        facts.role = SemanticRole::checkbox;
    else if (toggle == "switch")
        facts.role = SemanticRole::switch_;
    else if (const auto role = edit_semantics(edit))
        facts.role = role;
    else if (image)
        facts.role = SemanticRole::image;
    else if (progress)
        facts.role = SemanticRole::progress_bar;
    else if (live)
        facts.role = *live == "alert" ? SemanticRole::alert : SemanticRole::status;
    else if (node.events.contains("activate"))
        facts.role = SemanticRole::button;
    else if (drawing && labelled) // An icon that carries meaning; one without a name is decorative.
        facts.role = SemanticRole::image;
    return facts;
}

std::shared_ptr<const TreeFacts> tree_facts(const UiTree& tree, const PriorFacts* prior) {
    auto facts = std::make_shared<TreeFacts>();
    facts->reserve(tree.size());
    const auto identity = tree.root().tree;
    const bool follows = prior && prior->facts && prior->counterparts.size() == tree.size();
    const auto earlier = follows ? prior->tree->root().tree : 0;
    for (std::uint32_t i = 0; i < tree.size(); ++i) {
        const auto* node = tree.get({identity, i});
        if (follows)
            // Trees share only nodes that no longer change, so the same node declares the same.
            if (const auto from = prior->counterparts[i];
                from != no_counterpart && prior->tree->get({earlier, from}) == node) {
                facts->push_back((*prior->facts)[from]);
                continue;
            }
        facts->push_back(node_facts(*node));
    }
    return facts;
}

} // namespace kumihimo::detail
