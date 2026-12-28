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

// Explicit references include hidden and display-none content and never follow nested labelled_by. A separator that
// takes input, such as the one that resizes a table's column in its header, is a control with a name of its own.
void subtree_text(const UiNode& node, std::string& out) {
    if (const auto* text = text_of(node)) append(out, *text);
    for (const auto& child : node.children) {
        const auto* separator = effective_property(child, property_names::separator);
        if (separator && std::get<bool>(*separator) && child.events.contains("activate")) continue;
        subtree_text(child, out);
    }
}

class Projection {
public:
    explicit Projection(const SemanticInput& input)
        : input_(input), snapshot_{input.tree, input.styles, input.layout}, targeting_(snapshot_) {}

    SemanticTree build() {
        const auto& boxes = input_.layout->boxes;
        const auto& tree = *input_.tree;
        tree_.nodes.reserve(boxes.size());
        // Nearest included entry for each box, or no_semantic_parent.
        std::vector<std::uint32_t> owner(boxes.size(), no_semantic_parent);
        // A drag preview only presents the drag; its subtree has no semantic entries.
        std::vector<unsigned char> presentation(boxes.size(), 0);
        // Nearest paragraph entry for each box: a paragraph is named by all of its Text in order, joined without
        // separators and including the text of its links and inline elements.
        std::vector<std::uint32_t> paragraph(boxes.size(), no_semantic_parent);
        // The entry of each node a tree_parent reference names, filled once the first one is met.
        std::vector<std::uint32_t> by_node;
        // Entries follow tree preorder and logical parents, so a layer belongs where it is declared rather than
        // where it is presented.
        for (const auto i : targeting_.logical_order()) {
            const auto& box = boxes[i];
            const auto& facts = targeting_.facts(i);
            const auto parent_box = targeting_.logical_parent(i);
            const auto& node = *tree.get(box.node);
            auto inherited = parent_box == no_layout_parent ? no_semantic_parent : owner[parent_box];
            if (facts.tree_parent) {
                if (by_node.empty()) {
                    by_node.assign(tree.size(), no_semantic_parent);
                    for (std::uint32_t entry = 0; entry < tree_.nodes.size(); ++entry)
                        by_node[tree_.nodes[entry].node.index] = entry;
                }
                for (auto logical = effective_property(node, property_names::tree_parent); logical;) {
                    const auto parent = *tree.find(std::get<NodeReference>(*logical).id);
                    if (by_node[parent.index] != no_semantic_parent) {
                        inherited = by_node[parent.index];
                        break;
                    }
                    logical = effective_property(*tree.get(parent), property_names::tree_parent);
                }
            }
            owner[i] = inherited;
            if (parent_box != no_layout_parent) {
                paragraph[i] = paragraph[parent_box];
                presentation[i] = presentation[parent_box];
            }
            if (facts.drag_preview) presentation[i] = 1;
            if (!box.visible || presentation[i]) continue;

            const auto* text = text_of(node);
            if (text && paragraph[i] != no_semantic_parent) {
                auto& whole = tree_.nodes[paragraph[i]];
                if (whole.name_source == NameSource::none) whole.name += *text;
            }
            auto role = facts.role;
            if (!role && text && (inherited == no_semantic_parent || !named_by_text(tree_.nodes[inherited].role)))
                role = SemanticRole::text;
            if (!role && box.parent == no_layout_parent && node.kind == NodeKind::box) role = SemanticRole::root;
            if (!role) {
                // Presentational text names its button; other Boxes are flattened.
                if (text) contribute(tree_.nodes[inherited], *text);
                continue;
            }

            owner[i] = static_cast<std::uint32_t>(tree_.nodes.size());
            if (!by_node.empty()) by_node[box.node.index] = owner[i];
            auto& entry = tree_.nodes.emplace_back(SemanticNode{box.node, node.id, inherited, i, *role});
            entry.enabled = targeting_.eligible(i);
            // Entries are displayed and visible, so this is exactly focus dispatch eligibility.
            entry.focusable = targeting_.focusable(i);
            if (entry.enabled)
                if (const auto activate = node.events.find("activate"); activate != node.events.end())
                    entry.actions.push_back({"activate", activate->second});
            if (facts.described) describe(node, entry);
            if (*role == SemanticRole::paragraph)
                paragraph[i] = owner[i];
            else if (text)
                contribute(entry, *text);
        }
        for (auto& entry : tree_.nodes)
            if (entry.name_source == NameSource::none && !entry.name.empty()) entry.name_source = NameSource::content;
        return std::move(tree_);
    }

private:
    // Whether Text inside an entry of this role names it instead of having an entry of its own.
    static bool named_by_text(SemanticRole role) {
        switch (role) {
            case SemanticRole::button:
            case SemanticRole::separator:
            case SemanticRole::scrollbar:
            case SemanticRole::list_item:
            case SemanticRole::tree_item:
            case SemanticRole::menu_item:
            case SemanticRole::menu_item_checkbox:
            case SemanticRole::menu_item_radio:
            case SemanticRole::radio:
            case SemanticRole::tab:
            case SemanticRole::checkbox:
            case SemanticRole::switch_:
            case SemanticRole::text_input:
            case SemanticRole::number_input:
            case SemanticRole::text_editor:
            case SemanticRole::search_input:
            case SemanticRole::combobox:
            case SemanticRole::color_picker:
            case SemanticRole::option:
            case SemanticRole::column_header:
            case SemanticRole::cell:
            case SemanticRole::grid_cell:
            case SemanticRole::progress_bar:
            case SemanticRole::status:
            case SemanticRole::alert:
            case SemanticRole::paragraph:
            case SemanticRole::link:
                return true;
            default:
                return false;
        }
    }

    // Text the entry presents names it, unless a relationship does or it is a paragraph, which joins its own.
    static void contribute(SemanticNode& entry, const std::string& text) {
        if (entry.name_source == NameSource::none && entry.role != SemanticRole::paragraph) append(entry.name, text);
    }

    // Fills what NodeFacts::described properties say.
    void describe(const UiNode& node, SemanticNode& entry) const {
        if (const auto* selected = effective_property(node, property_names::selected))
            entry.selected = std::get<bool>(*selected);
        if (const auto* value = effective_property(node, property_names::edit_value))
            entry.value = std::get<std::string>(*value);
        if (const auto* fraction = effective_property(node, property_names::progress_value);
            fraction && entry.role == SemanticRole::progress_bar)
            entry.value = progress_percent_text(std::get<double>(*fraction));
        if (const auto* count = effective_property(node, property_names::item_count))
            entry.item_count = static_cast<std::uint64_t>(std::get<double>(*count));
        if (const auto* position = effective_property(node, property_names::item_position))
            entry.item_position = static_cast<std::uint64_t>(std::get<double>(*position));
        if (const auto* multiple = effective_property(node, property_names::multiselectable))
            entry.multiselectable = std::get<bool>(*multiple);
        if (const auto* expanded = effective_property(node, property_names::expanded)) {
            entry.expanded = std::get<bool>(*expanded);
            const auto binding = *entry.expanded ? "collapse" : "expand";
            const auto action = node.events.find(binding);
            if (entry.enabled && action != node.events.end()) entry.actions.push_back({binding, action->second});
        }
        if (const auto* reference = effective_property(node, property_names::labelled_by)) {
            entry.labelled_by = input_.tree->find(std::get<NodeReference>(*reference).id);
            subtree_text(*input_.tree->get(*entry.labelled_by), entry.name);
            if (!entry.name.empty()) entry.name_source = NameSource::relationship;
        }
    }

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
             entry.role == SemanticRole::menu_item_checkbox || entry.role == SemanticRole::menu_item_radio ||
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
