#pragma once

#include <kumihimo/input/event.hpp>
#include <kumihimo/layout/layout_box.hpp>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace kumihimo {

// Prototype in-process projection; not a serialized schema or stable API. Roles are derived from the
// existing vocabulary, including Box control markers and bounded collection roles.
enum class SemanticRole : std::uint8_t {
    root,      // The document root when it has no other role.
    button,    // A node with an `activate` binding. Text descendants name it and get no entries.
    text,      // A Text node outside a button.
    separator, // A Box with separator=true; its activate binding requests host adjustment.
    dialog,    // The Modal; labelled_by supplies its title.
    list,
    tree,
    list_item,
    tree_item,
    menu,
    menu_item,
    scrollbar, // A Box with scrollbar=true; activation requests host-owned scrolling.
    radio_group,
    radio,        // A radio_group option; `selected` is its checked state.
    checkbox,     // A Box with toggle_role=checkbox; `selected` is its checked state.
    switch_,      // A Box with toggle_role=switch (encoded "switch"); `selected` is its on state.
    text_input,   // A Box with edit_role=text_input; `value` is its presented text.
    number_input, // A Box with edit_role=number_input; `value` is its presented draft text.
    tab_list,
    tab,          // A tab_list entry; `selected` marks the tab whose panel is shown.
    toolbar,      // A Box with collection_role=toolbar grouping ordinary controls.
    combobox,     // A select-only trigger (collection_role) or an editable query field (edit_role); `value` is the
                  // selected option label or the presented query, `expanded` its list state.
    listbox,      // The option list popup of a combobox.
    option,       // A listbox entry; `selected` marks the accepted choice.
    group,        // A Box with collection_role=group naming related ordinary controls, such as VectorInput components.
    color_picker, // A color trigger; `value` is its #RRGGBB color, `expanded` its panel state.
    text_editor,  // A Box with edit_role=text_editor; `value` is its presented multiple-line text.
    search_input, // A Box with edit_role=search_input; `value` is its presented query text.
    image,        // A Box with an external_texture; labelled_by names it and its children are separate entries. Also a
                  // Box whose vector_image a labelled_by names and that has no other role.
    progress_bar, // A Box with progress_bar=true; `value` is its completed percentage, absent while indeterminate.
    menu_bar,     // A Box with collection_role=menu_bar holding menu triggers: buttons with `expanded`.
    status,       // A Box with live_region=status: a polite notice, such as an operation's result.
    alert,        // A Box with live_region=alert: an assertive notice, such as an error.
    status_bar,   // A Box with collection_role=status_bar: an application's state along the bottom of its window.
    breadcrumb,   // A Box with collection_role=breadcrumb: the path to the current location, its ancestors buttons.
    table,        // A read-only table, named by its title.
    data_grid,    // A table with host-controlled cell actions and editors.
    table_row,    // Holds column headers or cells in column order.
    column_header,
    cell,
    grid_cell,
    tree_table,         // A tree whose tree_item rows hold grid cells aligned under one header row.
    paragraph,          // A Box with collection_role=paragraph, named by all its Text joined without separators.
    link,               // A Box with collection_role=link and an activate binding, named by its Text.
    menu_item_checkbox, // A menu_item that is on or off by itself; `selected` is its checked state.
    menu_item_radio,    // A menu_item of which one of several is chosen; `selected` is its checked state.
};
enum class NameSource : std::uint8_t { none, relationship, content };

inline constexpr std::uint32_t no_semantic_parent = std::numeric_limits<std::uint32_t>::max();

struct SemanticAction {
    std::string binding; // "activate", or the currently applicable tree "expand"/"collapse".
    std::string action;  // Host action name from the node's binding.
    bool operator==(const SemanticAction&) const = default;
};

// One included node. Handles and the layout index belong to the input snapshot.
struct SemanticNode {
    NodeHandle node;
    std::optional<std::string> id;             // Document-scoped author ID, when present.
    std::uint32_t parent = no_semantic_parent; // Index into SemanticTree::nodes.
    std::uint32_t layout_box = 0;              // Index into LayoutResult::boxes for bounds.
    SemanticRole role = SemanticRole::root;
    std::string name;
    NameSource name_source = NameSource::none;
    std::optional<NodeHandle> labelled_by; // Referenced node; it need not have an entry.
    bool enabled = true;                   // False when disabled or blocked by an active Modal.
    bool focusable = false;                // Focus eligibility, as FocusDispatcher decides it.
    bool focused = false;                  // The supplied focus is this eligible node.
    std::vector<SemanticAction> actions;   // Eligible actions only; empty when disabled.
    std::optional<bool>
        selected; // Collection items, radios, tabs, toggles and checkable menu items only; independent of
                  // focus.
    std::optional<bool> expanded; // Tree branches, comboboxes, color pickers and disclosure buttons; absent for leaves.
    std::optional<std::string> value; // Text inputs/editors and number inputs: presented text, never a parsed number;
                                      // comboboxes: the selected option label, or an editable one's presented
                                      // query; color pickers: #RRGGBB; table cells: the accepted cell value;
                                      // buttons that present one apart from their name, such as a Slider.
    // Virtual collections only: a list/tree's logical item count and each realized item's 1-based
    // logical position, so unrealized items remain observable as a count, never as entries.
    std::optional<std::uint64_t> item_count;
    std::optional<std::uint64_t> item_position;
    // Lists and trees that allow selecting several items at once; absent for single selection.
    std::optional<bool> multiselectable;
    // Resolve bounds in the matching generation, including any presented transform.
    Rect bounds(const LayoutResult& layout) const { return layout.boxes[layout_box].visual_bounds(); }
    // The part of bounds() its clipping ancestors leave visible, where it paints and takes pointer input: empty once a
    // clip or a scroll box's viewport leaves none of it.
    Rect visible_bounds(const LayoutResult& layout) const { return layout.boxes[layout_box].visible_bounds(); }
    bool operator==(const SemanticNode&) const = default;
};

// The presented text of a completed fraction in [0, 1]: whole percent rounded down, so "100%" means done,
// for example "42%". A progress_bar entry's `value`. Other inputs yield "".
std::string progress_percent_text(double fraction);

// Entries in tree preorder; non-semantic Boxes are flattened into their nearest included ancestor.
struct SemanticTree {
    std::vector<SemanticNode> nodes;
    bool operator==(const SemanticTree&) const = default;
};

// Borrowed for one projection or invocation; use a coherent tree/styles/layout snapshot.
struct SemanticInput {
    const UiTree* tree = nullptr;
    StyleView styles;
    const LayoutResult* layout = nullptr;
    std::optional<NodeHandle> focused; // Host focus for this snapshot, e.g. FocusDispatchResult::focused.
};

std::vector<Diagnostic> validate(const SemanticInput&);

// Display-none and locally hidden nodes are excluded; visible descendants of a hidden node attach to
// the nearest included ancestor. A successful result may carry missing_name warnings for buttons and a
// focus_not_exposed warning when an eligible focused node has no entry.
Result<SemanticTree> build_semantic_tree(const SemanticInput&);

// Invokes a semantic action through the ordinary eligibility rules and returns the same ActionRequest
// a pointer activation would. Rejects stale, hidden, and disabled targets and unexposed bindings.
Result<ActionRequest> request_semantic_action(const SemanticInput&, NodeHandle target, std::string_view binding);

} // namespace kumihimo
