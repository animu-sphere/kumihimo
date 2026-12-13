#include <kumihimo/semantics/semantics.hpp>
#include <kumihimo/ui/property_metadata.hpp>
#include "../detail/checks.hpp"
#include "../detail/layout_snapshot.hpp"
#include "../detail/semantic_projection.hpp"
#include "../detail/targeting.hpp"
#include "../detail/collection.hpp"
#include <algorithm>
#include <cmath>
#include <utility>

namespace kumihimo {
namespace {

const std::string* text_of(const UiNode& node) {
    if (node.kind != NodeKind::text) return nullptr;
    const auto property = node.properties.find(property_names::text);
    return property == node.properties.end() ? nullptr : std::get_if<std::string>(&property->second);
}

// Joins nonempty runs with one space; whitespace inside a run is preserved.
void append(std::string& name, std::string_view run) {
    if (run.empty()) return;
    if (!name.empty()) name += ' ';
    name += run;
}

// Explicit references include hidden and display-none content and never follow nested labelled_by.
void subtree_text(const UiNode& node, std::string& out) {
    if (const auto* text = text_of(node)) append(out, *text);
    for (const auto& child : node.children) subtree_text(child, out);
}

class Projection {
public:
    explicit Projection(const SemanticInput& input)
        : input_(input), snapshot_{input.tree, input.styles, input.layout}, targeting_(snapshot_) {}

    SemanticTree build() {
        const auto& boxes = input_.layout->boxes;
        // Nearest included entry for each box, or no_semantic_parent.
        std::vector<std::uint32_t> owner(boxes.size(), no_semantic_parent);
        std::vector<std::uint32_t> by_node(input_.tree->size(), no_semantic_parent);
        // A drag preview only presents the drag; its subtree has no semantic entries.
        std::vector<bool> presentation(boxes.size(), false);
        std::vector<std::string> content;
        // Nearest paragraph entry for each box, and each entry's text joined without separators: a paragraph is
        // named by all of its Text in order, including the text of its links and inline elements.
        std::vector<std::uint32_t> paragraph(boxes.size(), no_semantic_parent);
        std::vector<std::string> whole;
        // Entries follow tree preorder and logical parents, so a layer belongs where it is declared rather than
        // where it is presented.
        const auto declared = detail::logical_parents(*input_.tree, *input_.layout);
        for (const auto i : detail::logical_order(*input_.layout)) {
            const auto& box = boxes[i];
            const auto parent_box = declared[i];
            const auto& node = *input_.tree->get(box.node);
            auto inherited = parent_box == no_layout_parent ? no_semantic_parent : owner[parent_box];
            auto logical = effective_property(node, property_names::tree_parent);
            while (logical) {
                const auto parent = *input_.tree->find(std::get<NodeReference>(*logical).id);
                if (by_node[parent.index] != no_semantic_parent) {
                    inherited = by_node[parent.index];
                    break;
                }
                logical = effective_property(*input_.tree->get(parent), property_names::tree_parent);
            }
            owner[i] = inherited;
            if (parent_box != no_layout_parent) paragraph[i] = paragraph[parent_box];
            presentation[i] =
                detail::drag_preview(node) || (parent_box != no_layout_parent && presentation[parent_box]);
            if (!box.visible || presentation[i]) continue;

            const auto binding = node.events.find("activate");
            const auto* activate = binding == node.events.end() ? nullptr : &binding->second;
            const auto* text = text_of(node);
            std::optional<SemanticRole> role;
            const auto* separator = effective_property(node, property_names::separator);
            const auto* scrollbar = effective_property(node, property_names::scrollbar);
            const auto* toggle = effective_property(node, property_names::toggle_role);
            const auto* edit = effective_property(node, property_names::edit_role);
            const auto collection = detail::collection_role(node);
            if (detail::modal(node))
                role = SemanticRole::dialog;
            else if (collection == "list")
                role = SemanticRole::list;
            else if (collection == "tree")
                role = SemanticRole::tree;
            else if (collection == "list_item")
                role = SemanticRole::list_item;
            else if (collection == "tree_item")
                role = SemanticRole::tree_item;
            else if (collection == "menu")
                role = SemanticRole::menu;
            else if (collection == "menu_item")
                role = SemanticRole::menu_item;
            else if (collection == "radio_group")
                role = SemanticRole::radio_group;
            else if (collection == "radio")
                role = SemanticRole::radio;
            else if (collection == "tab_list")
                role = SemanticRole::tab_list;
            else if (collection == "tab")
                role = SemanticRole::tab;
            else if (collection == "toolbar")
                role = SemanticRole::toolbar;
            else if (collection == "menu_bar")
                role = SemanticRole::menu_bar;
            else if (collection == "status_bar")
                role = SemanticRole::status_bar;
            else if (collection == "breadcrumb")
                role = SemanticRole::breadcrumb;
            else if (collection == "table")
                role = SemanticRole::table;
            else if (collection == "data_grid")
                role = SemanticRole::data_grid;
            else if (collection == "table_row")
                role = SemanticRole::table_row;
            else if (collection == "column_header")
                role = SemanticRole::column_header;
            else if (collection == "cell")
                role = SemanticRole::cell;
            else if (collection == "grid_cell")
                role = SemanticRole::grid_cell;
            else if (collection == "tree_table")
                role = SemanticRole::tree_table;
            else if (collection == "paragraph")
                role = SemanticRole::paragraph;
            else if (collection == "link")
                role = SemanticRole::link;
            else if (collection == "combobox")
                role = SemanticRole::combobox;
            else if (collection == "listbox")
                role = SemanticRole::listbox;
            else if (collection == "option")
                role = SemanticRole::option;
            else if (collection == "group")
                role = SemanticRole::group;
            else if (collection == "color_picker")
                role = SemanticRole::color_picker;
            else if (separator && std::get<bool>(*separator))
                role = SemanticRole::separator;
            else if (scrollbar && std::get<bool>(*scrollbar))
                role = SemanticRole::scrollbar;
            else if (toggle && std::get<std::string>(*toggle) == "checkbox")
                role = SemanticRole::checkbox;
            else if (toggle && std::get<std::string>(*toggle) == "switch")
                role = SemanticRole::switch_;
            else if (edit && std::get<std::string>(*edit) == "text_input")
                role = SemanticRole::text_input;
            else if (edit && std::get<std::string>(*edit) == "number_input")
                role = SemanticRole::number_input;
            else if (edit && std::get<std::string>(*edit) == "text_editor")
                role = SemanticRole::text_editor;
            else if (edit && std::get<std::string>(*edit) == "search_input")
                role = SemanticRole::search_input;
            else if (edit && std::get<std::string>(*edit) == "combobox")
                role = SemanticRole::combobox;
            else if (node.properties.contains(property_names::external_texture))
                role = SemanticRole::image;
            else if (const auto* progress = effective_property(node, property_names::progress_bar);
                     progress && std::get<bool>(*progress))
                role = SemanticRole::progress_bar;
            else if (const auto* live = effective_property(node, property_names::live_region))
                role = std::get<std::string>(*live) == "alert" ? SemanticRole::alert : SemanticRole::status;
            else if (activate)
                role = SemanticRole::button;
            else if (text &&
                     !(inherited != no_semantic_parent && (tree_.nodes[inherited].role == SemanticRole::button ||
                                                           tree_.nodes[inherited].role == SemanticRole::separator ||
                                                           tree_.nodes[inherited].role == SemanticRole::scrollbar ||
                                                           tree_.nodes[inherited].role == SemanticRole::list_item ||
                                                           tree_.nodes[inherited].role == SemanticRole::tree_item ||
                                                           tree_.nodes[inherited].role == SemanticRole::menu_item ||
                                                           tree_.nodes[inherited].role == SemanticRole::radio ||
                                                           tree_.nodes[inherited].role == SemanticRole::tab ||
                                                           tree_.nodes[inherited].role == SemanticRole::checkbox ||
                                                           tree_.nodes[inherited].role == SemanticRole::switch_ ||
                                                           tree_.nodes[inherited].role == SemanticRole::text_input ||
                                                           tree_.nodes[inherited].role == SemanticRole::number_input ||
                                                           tree_.nodes[inherited].role == SemanticRole::text_editor ||
                                                           tree_.nodes[inherited].role == SemanticRole::search_input ||
                                                           tree_.nodes[inherited].role == SemanticRole::combobox ||
                                                           tree_.nodes[inherited].role == SemanticRole::color_picker ||
                                                           tree_.nodes[inherited].role == SemanticRole::option ||
                                                           tree_.nodes[inherited].role == SemanticRole::column_header ||
                                                           tree_.nodes[inherited].role == SemanticRole::cell ||
                                                           tree_.nodes[inherited].role == SemanticRole::grid_cell ||
                                                           tree_.nodes[inherited].role == SemanticRole::progress_bar ||
                                                           tree_.nodes[inherited].role == SemanticRole::status ||
                                                           tree_.nodes[inherited].role == SemanticRole::alert ||
                                                           tree_.nodes[inherited].role == SemanticRole::paragraph ||
                                                           tree_.nodes[inherited].role == SemanticRole::link)))
                role = SemanticRole::text;
            else if (box.parent == no_layout_parent && node.kind == NodeKind::box)
                role = SemanticRole::root;
            if (text && paragraph[i] != no_semantic_parent) whole[paragraph[i]] += *text;
            if (!role) {
                // Presentational text names its button; other Boxes are flattened.
                if (text) append(content[inherited], *text);
                continue;
            }

            SemanticNode entry{box.node, node.id, inherited, i, *role};
            entry.enabled = targeting_.eligible(i);
            // Entries are displayed and visible, so this is exactly focus dispatch eligibility.
            entry.focusable = targeting_.focusable(i);
            if (activate && entry.enabled) entry.actions.push_back({"activate", *activate});
            if (const auto* selected = effective_property(node, property_names::selected))
                entry.selected = std::get<bool>(*selected);
            if (const auto* value = effective_property(node, property_names::edit_value))
                entry.value = std::get<std::string>(*value);
            if (const auto* fraction = effective_property(node, property_names::progress_value);
                fraction && *role == SemanticRole::progress_bar)
                entry.value = progress_percent_text(std::get<double>(*fraction));
            if (const auto* count = effective_property(node, property_names::item_count))
                entry.item_count = static_cast<std::uint64_t>(std::get<double>(*count));
            if (const auto* position = effective_property(node, property_names::item_position))
                entry.item_position = static_cast<std::uint64_t>(std::get<double>(*position));
            if (const auto* multiple = effective_property(node, property_names::multiselectable))
                entry.multiselectable = std::get<bool>(*multiple);
            if (const auto* expanded = effective_property(node, property_names::expanded)) {
                entry.expanded = std::get<bool>(*expanded);
                const auto binding_name = *entry.expanded ? "collapse" : "expand";
                const auto action = node.events.find(binding_name);
                if (entry.enabled && action != node.events.end())
                    entry.actions.push_back({binding_name, action->second});
            }
            if (const auto* reference = effective_property(node, property_names::labelled_by)) {
                entry.labelled_by = input_.tree->find(std::get<NodeReference>(*reference).id);
                subtree_text(*input_.tree->get(*entry.labelled_by), entry.name);
                if (!entry.name.empty()) entry.name_source = NameSource::relationship;
            }
            owner[i] = static_cast<std::uint32_t>(tree_.nodes.size());
            by_node[box.node.index] = owner[i];
            if (*role == SemanticRole::paragraph) paragraph[i] = owner[i];
            tree_.nodes.push_back(std::move(entry));
            content.emplace_back(text ? *text : std::string());
            whole.emplace_back();
        }
        for (std::size_t i = 0; i < tree_.nodes.size(); ++i) {
            auto& entry = tree_.nodes[i];
            if (entry.role == SemanticRole::paragraph) content[i] = std::move(whole[i]);
            if (entry.name_source != NameSource::none || content[i].empty()) continue;
            entry.name = std::move(content[i]);
            entry.name_source = NameSource::content;
        }
        return std::move(tree_);
    }

private:
    const SemanticInput& input_;
    HitTestInput snapshot_;
    detail::Targeting targeting_;
    SemanticTree tree_;
};

} // namespace

std::vector<Diagnostic> validate(const SemanticInput& input) {
    auto errors = detail::validate_layout_snapshot(input.tree, input.styles, input.layout);
    if (errors.empty() && input.focused && !input.tree->get(*input.focused))
        detail::Checker(errors).error(
            "stale_target", "/focused",
            "Pass the focus reported for this snapshot; this handle belongs to another tree.");
    return errors;
}

Result<std::shared_ptr<const SemanticTree>> detail::shared_semantic_tree(const SemanticInput& input) {
    auto errors = validate(input);
    if (!errors.empty()) return {std::nullopt, std::move(errors)};
    return {std::static_pointer_cast<const SemanticTree>(
                snapshot_memo(input.tree, input.styles, input.layout, SnapshotMemo::semantics,
                              [&] {
                                  return std::make_shared<const SemanticTree>(
                                      Projection({input.tree, input.styles, input.layout}).build());
                              })),
            {}};
}

Result<SemanticTree> build_semantic_tree(const SemanticInput& input) {
    auto shared = detail::shared_semantic_tree(input);
    if (!shared) return {std::nullopt, std::move(shared.diagnostics)};
    auto tree = **shared.value;
    bool exposed = false;
    for (auto& entry : tree.nodes) {
        // Entries are displayed and visible, so a focusable entry is exactly a focus dispatch target.
        entry.focused = entry.focusable && input.focused == entry.node;
        exposed = exposed || entry.focused;
    }
    std::vector<Diagnostic> warnings;
    for (const auto& entry : tree.nodes) {
        // A static separator, one without an activate binding, divides content and needs no name.
        const bool static_separator =
            entry.role == SemanticRole::separator && !input.tree->get(entry.node)->events.contains("activate");
        if ((entry.role == SemanticRole::button || entry.role == SemanticRole::separator ||
             entry.role == SemanticRole::scrollbar || entry.role == SemanticRole::dialog ||
             entry.role == SemanticRole::list || entry.role == SemanticRole::tree ||
             entry.role == SemanticRole::list_item || entry.role == SemanticRole::tree_item ||
             entry.role == SemanticRole::menu || entry.role == SemanticRole::menu_item ||
             entry.role == SemanticRole::radio_group || entry.role == SemanticRole::radio ||
             entry.role == SemanticRole::checkbox || entry.role == SemanticRole::switch_ ||
             entry.role == SemanticRole::text_input || entry.role == SemanticRole::number_input ||
             entry.role == SemanticRole::tab_list || entry.role == SemanticRole::tab ||
             entry.role == SemanticRole::toolbar || entry.role == SemanticRole::combobox ||
             entry.role == SemanticRole::listbox || entry.role == SemanticRole::option ||
             entry.role == SemanticRole::group || entry.role == SemanticRole::color_picker ||
             entry.role == SemanticRole::text_editor || entry.role == SemanticRole::search_input ||
             entry.role == SemanticRole::progress_bar || entry.role == SemanticRole::menu_bar ||
             entry.role == SemanticRole::status || entry.role == SemanticRole::alert ||
             entry.role == SemanticRole::status_bar || entry.role == SemanticRole::breadcrumb ||
             entry.role == SemanticRole::table || entry.role == SemanticRole::data_grid ||
             entry.role == SemanticRole::column_header || entry.role == SemanticRole::cell ||
             entry.role == SemanticRole::grid_cell || entry.role == SemanticRole::tree_table ||
             entry.role == SemanticRole::paragraph || entry.role == SemanticRole::link) &&
            !static_separator && entry.name.empty())
            warnings.push_back({"missing_name",
                                Severity::warning,
                                "/nodes/" + std::to_string(entry.node.index),
                                "Give the control visible Text content or a labelled_by reference to named text.",
                                {}});
    }
    // An eligible focused node that has no entry, such as a focusable label or flattened Box.
    const auto unexposed = [&]() -> std::optional<NodeHandle> {
        if (!input.focused || exposed) return {};
        const detail::Targeting targeting(HitTestInput{input.tree, input.styles, input.layout});
        const auto box = targeting.box(*input.focused);
        if (box == no_layout_parent || !targeting.focusable(box)) return {};
        return input.focused;
    }();
    if (const auto focused = unexposed)
        warnings.push_back({"focus_not_exposed",
                            Severity::warning,
                            "/nodes/" + std::to_string(focused->index),
                            "Expose the focusable control with a control role, or move focusable to its control owner.",
                            {}});
    return {std::move(tree), std::move(warnings)};
}

std::string progress_percent_text(double fraction) {
    if (!std::isfinite(fraction) || fraction < 0 || fraction > 1) return {};
    // The tolerance keeps fractions such as 0.29, whose product is 28.999..., at their intended percent.
    return std::to_string(static_cast<int>(std::floor(fraction * 100 + 1e-9))) + "%";
}

Result<ActionRequest> request_semantic_action(const SemanticInput& input, NodeHandle target, std::string_view binding) {
    auto errors = validate(input);
    if (!errors.empty()) return {std::nullopt, std::move(errors)};
    detail::Checker check(errors);
    if (!input.tree->get(target)) {
        check.error("stale_target", "/target",
                    "Resolve the target again in the current snapshot; this handle belongs to another tree.");
        return {std::nullopt, std::move(errors)};
    }
    const auto& boxes = input.layout->boxes;
    const auto box =
        std::find_if(boxes.begin(), boxes.end(), [&](const LayoutBox& item) { return item.node == target; });
    if (box == boxes.end() || !box->visible) {
        check.error("hidden_target", "/target",
                    "The target is display-none or hidden and exposes no semantic actions.");
        return {std::nullopt, std::move(errors)};
    }
    const auto shared = detail::shared_semantic_tree(input);
    if (!shared) return {std::nullopt, std::move(shared.diagnostics)};
    const auto& tree = **shared.value;
    const auto entry = std::find_if(tree.nodes.begin(), tree.nodes.end(),
                                    [&](const SemanticNode& item) { return item.node == target; });
    if (entry != tree.nodes.end() && !entry->enabled) {
        check.error("disabled_target", "/target",
                    "The target or an ancestor is disabled, or blocked by an active Modal.");
        return {std::nullopt, std::move(errors)};
    }
    if (entry != tree.nodes.end()) {
        for (const auto& action : entry->actions) {
            if (action.binding == binding) return {ActionRequest{action.binding, action.action, target}, {}};
        }
    }
    check.error(
        "unsupported_action", "/binding",
        "The target does not expose this action; invoke a control's activate action, not its label or container.");
    return {std::nullopt, std::move(errors)};
}

} // namespace kumihimo
