#include <kumihimo/ui/authoring.hpp>
#include <kumihimo/ui/property_metadata.hpp>
#include <kumihimo/semantics/semantics.hpp>
#include <kumihimo/style/widget_tokens.hpp>
#include <kumihimo/text/text_boundary.hpp>
#include "../detail/decode_scalar.hpp"
#include "../detail/trusted_document.hpp"
#include "json_detail.hpp"
#include "row_index.hpp"
#include "slider_stops.hpp"
#include <array>
#include <bit>
#include <charconv>
#include <cstdint>
#include <set>
#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <ranges>
#include <span>
#include <unordered_map>
#include <unordered_set>

namespace kumihimo::authoring {
namespace detail {
// The caller's node props and how to compose an element again from changed ones, for Element modifiers.
struct Again {
    Props props;
    std::function<Element(Props)> compose;
};
// Never copied with the data: a copied and changed element is a different composition.
struct AgainSlot {
    std::shared_ptr<const Again> value;
    AgainSlot() = default;
    AgainSlot(const AgainSlot&) noexcept {}
    AgainSlot& operator=(const AgainSlot&) noexcept {
        value.reset();
        return *this;
    }
};
// Whether the element is a reusable_element; a copied and changed element is not.
struct ReusableSlot {
    bool value = false;
    ReusableSlot() = default;
    ReusableSlot(const ReusableSlot&) noexcept {}
    ReusableSlot& operator=(const ReusableSlot&) noexcept {
        value = false;
        return *this;
    }
};
Again again(const Props& props, std::function<Element(Props)> compose) { return {props, std::move(compose)}; }
template<class NodeProps, class Compose>
    requires std::is_same_v<decltype(NodeProps::node), Props>
Again again(const NodeProps& props, Compose compose) {
    return {props.node, [props, compose = std::move(compose)](Props node) {
                auto changed = props;
                changed.node = std::move(node);
                return compose(std::move(changed));
            }};
}
// A choice of two styles that few elements have, kept out of line so that every other element stays small to make and
// copy. Copies share it.
using StylePair = std::shared_ptr<const std::array<StyleDeclarations, 2>>;
// The style few elements declare, kept out of line for the same reason. Copies share it until one is edited.
class OwnStyle {
public:
    OwnStyle& operator=(StyleDeclarations style) {
        style_ = std::make_shared<StyleDeclarations>(std::move(style));
        return *this;
    }
    const StyleDeclarations& get() const {
        static const StyleDeclarations none;
        return style_ ? *style_ : none;
    }
    StyleDeclarations& edit() {
        if (!style_ || style_.use_count() > 1) style_ = std::make_shared<StyleDeclarations>(get());
        return *style_;
    }
    bool operator==(const OwnStyle& other) const { return style_ == other.style_ || get() == other.get(); }

private:
    std::shared_ptr<StyleDeclarations> style_;
};
// What a deferred element composes from: the presentation's values, and, or null without the runtime facade, the
// trigger's author ID of the ComboBox whose list it keeps open and where the floating panels are.
struct Presenting {
    const ReactiveRuntime& runtime;
    const Signal<std::string>* open_list = nullptr;
    const Signal<PanelPlaces>* places = nullptr;
    Presenting(const ReactiveRuntime& values, const Signal<std::string>* open, const Signal<PanelPlaces>* placed)
        : runtime(values), open_list(open), places(placed) {}
    operator const ReactiveRuntime&() const { return runtime; }
};
struct ElementData {
    NodeKind kind = NodeKind::box;
    Props props;
    std::optional<Value<std::string>> text;
    // A toggle owner's controlled checked value, projected as its `selected` property. Its
    // generated parts choose styles from the same snapshot: [unchecked, checked].
    std::optional<Value<bool>> checked;
    StylePair checked_styles;
    // The widget defaults of a part whose look follows its owner's checked state, unchecked then checked.
    StylePair checked_defaults;
    std::optional<Value<bool>> disabled;
    // Controlled editing observation, presented as the value Text, the selection Text, the input
    // owner's semantic edit_value, or, for a presence part, only the choice of presence_styles.
    std::optional<Value<TextEditState>> editing;
    enum class EditPart : std::uint8_t { value, selection, owner, presence } edit_part = EditPart::value;
    // A presence part's styles while the presented text is [empty, not empty].
    StylePair presence_styles;
    // The line mode the generated value/selection parts require of the observation.
    TextLines edit_lines = TextLines::single;
    std::optional<std::string> action;
    std::map<std::string, std::string, std::less<>> events;
    std::map<std::string, Property, std::less<>> properties;
    std::vector<Element> children;
    std::vector<Diagnostic> diagnostics;
    // The public part this generated node is, such as "marker", or empty. It lowers with the class
    // `<class>::<part>` for each class of the nearest owner of parts above it, through other parts.
    std::string part;
    bool owns_parts = false;
    // The classes whose parts this node's part children are, when they are another node's, such as a ComboBox
    // list composed apart from the field whose classes name its options.
    std::optional<std::vector<std::string>> part_classes;
    // The look this node has unless theme or sheet rules replace it, lowered as its widget default.
    OwnStyle defaults;
    // The look the widget shares among every node of this kind, such as each Button's, after `defaults`.
    std::shared_ptr<const WidgetLook> look;
    AgainSlot again;
    ReusableSlot reusable;
    // A control whose pointer capture the runtime facade keeps, recorded under the element's author ID.
    std::optional<SliderControl> slider;
    std::optional<ScrollbarControl> scrollbar;
    std::optional<ColumnControl> column; // A table column's resize handle, under its author ID.
    bool split = false;
    bool combobox = false;                        // A ComboBox trigger, recorded under its author ID.
    std::string searchable;                       // A SearchableComboBox field's active command, under its author ID.
    std::optional<MenuActions> menu;              // A routed Menu's or ContextMenu's commands, under its author ID.
    bool menu_bar = false;                        // A MenuBar's bar, recorded under its author ID.
    std::optional<CommandPaletteActions> palette; // A routed CommandPalette's commands, under its author ID.
    std::string modal_close;                      // A routed Modal's or Dialog's close command, under its author ID.
    std::optional<std::string> floating_close;    // A FloatingPanel's close command, maybe empty, under its author ID.
    std::optional<HsvColor> color_picker;         // A ColorPicker trigger's presented color, under its author ID.
    std::optional<CollectionReorder> reorder;     // A ListView's or TreeView's row dragging, under its author ID.
    std::optional<DockControl> dock;              // A DockSpace's tab dragging, under its author ID.
    std::string dock_close;                       // A DockSpace tab's close command, under its author ID.
    std::shared_ptr<const VirtualControl> virtual_items; // A virtual collection's arrangement, under its author ID.
    std::optional<float> tooltip;                        // A routed Tooltip's delay, under its anchor's author ID.
    CommandArguments arguments; // What a Button's activation requests its command with, under its author ID.
    std::shared_ptr<const StyleSheet> sheet; // The rules of the loaded view this is the root of.
    // The generated actions a bound control requests and what their commands do.
    std::vector<std::pair<std::string, BoundCommand>> bindings;
    // A bound control that takes its state as a plain value: lowering composes it from the state as the
    // presentation runtime reads it and describes that element in place of this one.
    std::function<Element(const Presenting&)> deferred;
    // A loaded document's node: its extensions and its authored source, located in the document's file.
    JsonValue::Object extensions;
    std::optional<NodeSource> loaded;
};
// A collection's controlled selection: one optional key, or a multiselectable set of keys.
struct ChosenKeys {
    std::vector<std::string> keys;
    bool multiple = false;
    ChosenKeys() = default;
    ChosenKeys(std::optional<std::string> key) {
        if (key) keys.push_back(std::move(*key));
    }
    ChosenKeys(MultipleSelection selection) : keys(std::move(selection.keys)), multiple(true) {}
};
// Checks a selection against the rows of a collection.
class SelectionCheck {
public:
    SelectionCheck(const ChosenKeys& chosen, const RowIndex& rows) : multiple_(chosen.multiple) {
        for (const auto& key : chosen.keys) {
            if (!keys_.insert(key).second) duplicate_ = true;
            if (!rows.find_row(key)) unknown_ = true;
        }
    }
    bool selected(std::string_view key) const { return keys_.contains(key); }
    // The message for a repeated or unknown key, if any.
    const char* problem() const {
        if (duplicate_) return "List each selected key once.";
        if (unknown_) return multiple_ ? "Select existing item keys." : "Select an existing item key or use nullopt.";
        return nullptr;
    }

private:
    std::set<std::string, std::less<>> keys_;
    bool multiple_ = false;
    bool duplicate_ = false;
    bool unknown_ = false;
};

// The look every Button shares: its widget default, which theme tokens restyle.
std::shared_ptr<const WidgetLook> button_look();
// The look of a collection or table row: a quiet fill under the pointer and, when `selectable`, the selection fill
// and the focus ring; `divided` adds the row divider and `striped` the alternate row fill.
std::shared_ptr<const WidgetLook> row_look(bool selectable, bool divided, bool striped = false);
// A selectable row without a divider: a TreeView row, a CommandPalette row or a SearchableComboBox option.
std::shared_ptr<const WidgetLook> selectable_row_look();
// A table's header row and column headers.
std::shared_ptr<const WidgetLook> table_header_row_look();
std::shared_ptr<const WidgetLook> table_header_look();
// The handle that resizes a table's column: a line at its right.
std::shared_ptr<const WidgetLook> column_handle_look();
std::shared_ptr<const WidgetLook> menu_item_look();
// The way a chevron points: right for closed content, down for content that opens below, up for open content above.
enum class Chevron { right, down, up };
// The look of a disclosure triangle or chevron: text_secondary, text_disabled while its owner is disabled.
std::shared_ptr<const WidgetLook> disclosure_look();
// The look of a choice list's check mark: accent, text_disabled while its option is disabled.
std::shared_ptr<const WidgetLook> choice_check_look();
// The look of a focusable element without a look of its own, such as a Dropdown trigger or a Checkbox: the focus
// ring.
const std::shared_ptr<const WidgetLook>& focus_ring_look();

struct Lowerer {
    // LinePlot, or StackedBarPlot when stacked.
    static Element plot(std::string label, std::vector<PlotSeries> series, LinePlotProps props, bool stacked);
    // Makes this generated element the named public part of the widget that owns it.
    static Element part(Element element, std::string name) {
        auto data = element.data_.use_count() == 1 ? std::const_pointer_cast<ElementData>(element.data_)
                                                   : std::make_shared<ElementData>(*element.data_);
        data->part = std::move(name);
        return Element(std::move(data));
    }
    // An element in a line of text: one without any text to line up, such as an icon, is centered, unless it chooses
    // its own alignment.
    static Element in_text(Element element) {
        const auto shows_text = [](const auto& self, const Element& part) -> bool {
            if (!part.data_) return false;
            const auto& data = *part.data_;
            if (data.props.style.display == Display::none) return false;
            return data.kind == NodeKind::text || data.deferred ||
                   std::ranges::any_of(data.children, [&](const Element& child) { return self(self, child); });
        };
        if (!element.data_ || element.data_->props.style.align_self || shows_text(shows_text, element)) return element;
        return element.align_self(AlignSelf::center);
    }
    static Element reusable(Element element) {
        auto data = element.data_.use_count() == 1 ? std::const_pointer_cast<ElementData>(element.data_)
                                                   : std::make_shared<ElementData>(*element.data_);
        data->reusable.value = true;
        return Element(std::move(data));
    }
    // `element` with the rules of the loaded view it is the root of, or as it is without any.
    static Element styled(Element element, std::shared_ptr<const StyleSheet> sheet) {
        if (!sheet || !element.data_) return element;
        auto data = std::make_shared<ElementData>(*element.data_);
        // It is composed of the same, so modifiers and later lowerings take it as before.
        data->again.value = element.data_->again.value;
        data->reusable.value = element.data_->reusable.value;
        // A view whose root is another view's element brings the rules of both.
        if (data->sheet && *data->sheet != *sheet) {
            auto both = std::make_shared<StyleSheet>(*data->sheet);
            both->rules.insert(both->rules.end(), sheet->rules.begin(), sheet->rules.end());
            sheet = std::move(both);
        }
        data->sheet = std::move(sheet);
        return Element(std::move(data));
    }
    // Gives this generated element the look its widget shares among every node of its kind.
    static Element looked(Element element, std::shared_ptr<const WidgetLook> look) {
        auto data = element.data_.use_count() == 1 ? std::const_pointer_cast<ElementData>(element.data_)
                                                   : std::make_shared<ElementData>(*element.data_);
        data->look = std::move(look);
        return Element(std::move(data));
    }
    // `element`, whose node requests its command with `arguments` when activated, as composing it again does.
    static Element requesting(Element element, CommandArguments arguments) {
        if (arguments.empty()) return element;
        auto data = std::make_shared<ElementData>(*element.data_);
        data->arguments = arguments;
        if (const auto& again = element.data_->again.value)
            data->again.value =
                std::make_shared<const Again>(Again{again->props, [again, arguments](Props props) {
                                                        return requesting(again->compose(std::move(props)), arguments);
                                                    }});
        return Element(std::move(data));
    }
    // Names a control apart from its label through an undisplayed Text, or reports one that nothing would name.
    static void name_control(ElementData& control, const Value<std::string>& label,
                             std::optional<Value<std::string>> name) {
        const auto empty = [](const Value<std::string>& value) {
            const auto* literal = std::get_if<std::string>(&value.value_);
            return literal && literal->empty();
        };
        const auto error = [&](const char* message) {
            control.diagnostics.push_back({"accessible_name", Severity::error, {}, message});
        };
        if (!name) {
            if (empty(label)) error("Give a control that shows no label an accessible_name.");
            return;
        }
        if (empty(*name)) return error("Give accessible_name a nonempty text, or leave it out to use the label.");
        const auto id = control.props.id.value_or("");
        if (id.empty()) return error("Give a control with an accessible_name a stable nonempty author ID.");
        control.children.push_back(
            Text(std::move(*name),
                 {.id = id + "-name", .style = {.display = Display::none}, .source = control.props.source}));
        control.properties[std::string(property_names::labelled_by)] = NodeReference{id + "-name"};
    }
    // Lets modifiers compose `element` again from changed node props.
    static Element attach(const Again& again, Element element) {
        auto data = element.data_.use_count() == 1 ? std::const_pointer_cast<ElementData>(element.data_)
                                                   : std::make_shared<ElementData>(*element.data_);
        data->again.value = std::make_shared<const Again>(again);
        return Element(std::move(data));
    }
    static Element modified(const Element& element, const std::function<void(Props&)>& change) {
        const auto& again = element.data_->again.value;
        if (!again) {
            auto data = std::make_shared<ElementData>(*element.data_);
            data->diagnostics.push_back({"modifier_unsupported",
                                         Severity::error,
                                         {},
                                         "This composition cannot be composed again; pass the value in its props."});
            return Element(std::move(data));
        }
        auto props = again->props;
        change(props);
        return styled(again->compose(std::move(props)), element.data_->sheet);
    }
    static void add_number_input_parts(ElementData& owner, Value<std::string> label, const Value<TextEditState>& draft,
                                       std::optional<Overflow> overflow = {});
    static void add_edit_column_parts(ElementData& owner, Value<std::string> label, const Value<TextEditState>& value,
                                      TextLines lines, bool show_selection_details,
                                      std::optional<float> max_field_height = {});
    static Element presence_part(std::shared_ptr<ElementData> part, const Value<TextEditState>& query, bool when_empty);
    static Element split_pane(Element, Element, float, std::string, SplitPaneProps, FlexDirection);
    static Element tabs(std::string, std::string, std::vector<TabOption>, std::vector<Element>, CollectionProps,
                        bool fill);
    static Element dock_node(const std::string& id, const std::string& label, const DockNode&,
                             std::map<std::string, DockPanel, std::less<>>&, const DockSpaceProps&);
    static Element scrollbar(bool horizontal, std::string, float, ScrollGeometry, std::string, ScrollbarProps,
                             CommandArguments = {});
    // With `look`, the Button takes button_look() as its widget default; a disclosure toggle or an inline option
    // that lowers as a Button keeps the plain look of its own widget.
    static Element button(Value<std::string>, std::string, CommandArguments, ButtonProps, bool look = true);
    static void toast_card(ElementData& card, ElementData& owner, const std::string& id, Toast, const Props& buttons,
                           const std::optional<SourceLocation>&);
    // Reads a row as `Row`: the shared item itself, or `scratch` made from an item of another type.
    template<class Row> using ReadRow = std::function<const Row&(const void* item, Row& scratch)>;
    template<class Row> static const Row& read_row(const void* item, Row&) { return *static_cast<const Row*>(item); }
    template<class Item> static std::shared_ptr<const RowIndex> index(const SharedRows<Item>& rows) {
        return rows.index();
    }
    // With `bound`, a row whose item names no action requests that one with its key.
    static Element collection(std::string, ChosenKeys, const std::shared_ptr<const RowIndex>&, const ReadRow<TreeItem>&,
                              CollectionProps, std::string_view, const std::string& bound = {});
    // An `editable` table is a DataGrid. The rows of any other take no focus.
    static Element table(std::string, const std::vector<TableColumn>&, const std::shared_ptr<const RowIndex>&,
                         const ReadRow<DataGridRow>&, TableProps, bool editable, const std::string& resize = {});
    // `flat` rows have no branches, so their names start at the cell's edge instead of after a disclosure's space.
    static Element tree_table(std::string, ChosenKeys, const std::vector<TableColumn>&,
                              const std::shared_ptr<const RowIndex>&, const ReadRow<TreeTableRow>&, TreeTableProps,
                              bool flat = false, const std::string& bound = {}, const std::string& resize = {});
    // A table's columns at the widths a person gave them, and what its resize handles then request, which is nothing
    // without a state for the widths.
    struct SizedColumns {
        std::vector<TableColumn> columns;
        std::string resize;
        std::vector<std::pair<std::string, BoundCommand>> bindings;
    };
    static SizedColumns sized(std::vector<TableColumn>, const std::optional<Binding<ColumnWidths>>&,
                              const ReactiveRuntime&, std::vector<Diagnostic>&);
    // A table that is not bound to anything but its widths: `make` composes it from them.
    template<class P, class Make> static Element resizable(P props, std::vector<TableColumn> columns, Make make) {
        return deferred(std::move(props), [=](const ReactiveRuntime& runtime, P p) {
            std::vector<Diagnostic> errors;
            const auto widths = sized(columns, p.widths, runtime, errors);
            if (!errors.empty()) return rejected(std::move(errors), p.node);
            return bound_to(make(widths.columns, std::move(p), widths.resize), widths.bindings);
        });
    }
    // The columns a table's rows hold, in order, on their tracks. A column's track also spans the unrealized ones
    // before it, which its cells leave as a margin.
    struct TableTracks {
        struct Column {
            std::size_t index;
            float before = 0;
        };
        std::vector<Column> columns;
        std::vector<GridTrack> widths;
        // Of every column, when all are in points, or the least of them all, when a person sizes them: what a row takes.
        std::optional<float> width;
        std::size_t count = 0; // With virtual columns, how many there are, realized or not.
    };
    static TableTracks table_tracks(ElementData& owner, const std::string& label, const std::vector<TableColumn>&,
                                    bool virtual_rows, bool virtual_columns, bool resized);
    // Keeps the realized columns only, as realize_rows chose them for the owner.
    static void realize_columns(const ElementData& owner, const std::vector<TableColumn>&, TableTracks&);
    static std::shared_ptr<const TableColumns> virtual_columns(const ElementData& owner,
                                                               const std::vector<TableColumn>&, bool named);
    static std::shared_ptr<ElementData> table_cell(std::string id, StyleDeclarations,
                                                   const std::optional<SourceLocation>&, float before);
    static std::shared_ptr<ElementData> table_row(std::string id, StyleDeclarations, const TableTracks&,
                                                  const std::optional<SourceLocation>&);
    static void table_frame(ElementData& owner, std::string label, std::string_view role,
                            const std::vector<TableColumn>&, const TableTracks&, StyleDeclarations header,
                            const std::string& resize);
    static Element column_handle(const std::string& prefix, const TableColumn&, const std::string& resize,
                                 const std::optional<SourceLocation>&);
    static std::shared_ptr<ElementData> value_cell(const std::string& prefix, const std::string& row,
                                                   const TableColumn&, const DataGridCell&, StyleDeclarations,
                                                   float before, std::string_view role,
                                                   const std::optional<SourceLocation>&);
    // The Text a body cell shows without an editor, on one line in a column that does not wrap.
    static Element cell_text(const TableColumn&, const std::string& text, Props);
    static std::shared_ptr<ElementData>
    collection_row(const std::string& prefix, const std::optional<SourceLocation>& source, const TreeItem& value,
                   std::string action, CommandArguments arguments, const std::string& toggle_action, std::size_t depth,
                   bool disabled, bool branch, const std::optional<std::string>& parent, bool selected,
                   std::string_view role);
    static Element icon_box(std::string svg, std::optional<std::string> id, const std::optional<SourceLocation>&);
    // A 16-unit chevron icon in the disclosure look, pointing the way the shown content opens.
    static Element chevron(Chevron, std::optional<std::string> id, const std::optional<SourceLocation>&);
    // A choice list option's 16-unit check column: a check mark in the choice check look on the chosen option and
    // an empty Box on the others, so every label starts at the same place.
    static Element choice_check(bool chosen, const std::optional<SourceLocation>&, bool dot = false);
    // A tree branch's disclosure: a 16-unit Button that requests `action` and shows a triangle, right while
    // collapsed and down while expanded, named Expand or Collapse by the display-none <prefix>-disclosure-<key>.
    static std::shared_ptr<ElementData> disclosure_toggle(const std::string& prefix, const std::string& key,
                                                          bool expanded, std::string action,
                                                          const std::optional<SourceLocation>&);
    // A Slider as `control` places it, whose caption shows the value as `shown`.
    static Element slider(std::string label, std::string shown, SliderControl control, std::string action,
                          SliderProps props);
    // The action a bound choice with this key requests, state.<name>.<key>, adding binding_action when the choice
    // has an action of its own and binding_key when the key is no command segment. `kind` names the choice.
    static std::string choice(const std::string& selected, const std::string& key, const std::string& own,
                              const std::string& kind, std::vector<Diagnostic>& errors);
    // Composes a controlled form from the binding's state and generated action, and records the binding, or the
    // diagnostic that rejects it, on the composed owner; modifiers compose it again with the binding.
    template<class T, class P, class Make> static Element bound(Binding<T> binding, P props, Make make) {
        const auto again = detail::again(props, [=](P p) { return bound(binding, std::move(p), make); });
        auto element = make(Value<T>(binding.state_), binding.action_, std::move(props));
        auto data = std::make_shared<ElementData>(*element.data_);
        if (binding.error_)
            data->diagnostics.push_back(*binding.error_);
        else
            data->bindings.push_back({binding.action_, BoundCommand{.state = binding.state_}});
        return attach(again, Element(std::move(data)));
    }
    // A bound control that takes its state as a plain value. Lowering calls compose(runtime, props), which reads
    // the state with read() and composes the controlled form; modifiers compose it again with changed props.
    template<class P, class Compose> static Element deferred(P props, Compose compose) {
        const auto again = detail::again(props, [=](P p) { return deferred(std::move(p), compose); });
        auto data = std::make_shared<ElementData>();
        data->props = props.node;
        data->deferred = [compose, props](const Presenting& presenting) { return compose(presenting, props); };
        return attach(again, Element(std::move(data)));
    }
    // A bound part of a composition that cannot be composed again, such as a ComboBox's field or list. Lowering
    // composes it from the runtime; modifiers report modifier_unsupported.
    static Element deferred_part(Props node, std::function<Element(const Presenting&)> compose) {
        auto data = std::make_shared<ElementData>();
        data->props = std::move(node);
        data->deferred = std::move(compose);
        return Element(std::move(data));
    }
    // The binding's state as the presentation runtime holds it, or nullopt after adding the diagnostic that
    // rejects the binding to `errors`.
    template<class T>
    static std::optional<T> read(const Binding<T>& binding, const ReactiveRuntime& runtime,
                                 std::vector<Diagnostic>& errors) {
        if (binding.error_) {
            errors.push_back(*binding.error_);
            return std::nullopt;
        }
        try {
            return runtime.snapshot(binding.state_);
        } catch (const ReactiveError& error) {
            errors.push_back(error.diagnostic());
            return std::nullopt;
        }
    }
    template<class T> static const std::string& action(const Binding<T>& binding) { return binding.action_; }
    template<class T> static const Signal<T>& state(const Binding<T>& binding) { return binding.state_; }
    // The composed control with its bindings recorded.
    static Element bound_to(const Element& element, std::vector<std::pair<std::string, BoundCommand>> bindings) {
        auto data = std::make_shared<ElementData>(*element.data_);
        data->bindings = std::move(bindings);
        return Element(std::move(data));
    }
    // An empty Box with the control's node props, reporting why its bindings were rejected.
    static Element rejected(std::vector<Diagnostic> errors, Props node) {
        auto data = std::make_shared<ElementData>();
        data->props = std::move(node);
        data->diagnostics = std::move(errors);
        return Element(std::move(data));
    }
    static bool same_binding(const BoundCommand& a, const BoundCommand& b) {
        const auto closes = [](const BoundCommand& command) {
            try {
                return command.closes ? command.closes->path() : std::string{};
            } catch (const ReactiveError&) {
                return std::string{};
            }
        };
        const auto value = [](const BoundCommand& command) {
            try {
                return command.value ? std::visit([](const auto& held) { return held.path(); }, *command.value)
                                     : std::string{};
            } catch (const ReactiveError&) {
                return std::string{};
            }
        };
        return a.state.index() == b.state.index() && a.range == b.range && a.decimal == b.decimal && a.key == b.key &&
               a.focus == b.focus && a.apply_on_blur == b.apply_on_blur && a.toggles == b.toggles &&
               a.closes.has_value() == b.closes.has_value() && closes(a) == closes(b) &&
               a.value.has_value() == b.value.has_value() && value(a) == value(b);
    }
    // A VectorInput whose components are bound to their drafts and values: one binding per component.
    static Element vector(Value<std::string> label, std::vector<BoundVectorComponent> components, NumberRange range,
                          std::vector<Diagnostic> range_errors, VectorInputProps props) {
        const auto again = detail::again(
            props, [=](VectorInputProps p) { return vector(label, components, range, range_errors, std::move(p)); });
        const bool applies = std::exchange(props.apply_on_blur, false);
        std::vector<VectorComponent> shown;
        for (const auto& component : components)
            shown.push_back({component.key, component.label, Value<TextEditState>(component.draft.state_),
                             component.draft.action_});
        auto element = VectorInput(label, std::move(shown), std::move(props));
        auto data = std::make_shared<ElementData>(*element.data_);
        data->diagnostics.insert(data->diagnostics.end(), range_errors.begin(), range_errors.end());
        for (const auto& component : components) {
            if (component.draft.error_) data->diagnostics.push_back(*component.draft.error_);
            std::visit(
                [&](const auto& value) {
                    if (value.error_) data->diagnostics.push_back(*value.error_);
                    if (!component.draft.error_ && !value.error_ && range_errors.empty())
                        data->bindings.push_back({component.draft.action_, BoundCommand{.state = component.draft.state_,
                                                                                        .decimal = range,
                                                                                        .value = value.state_,
                                                                                        .apply_on_blur = applies}});
                },
                component.value);
        }
        return attach(again, Element(std::move(data)));
    }
    // A NumberInput bound to its draft and its accepted value: one binding whose command commits the draft.
    template<class T>
    static Element number(Value<std::string> label, Binding<TextEditState> draft, Binding<T> value, NumberRange range,
                          std::vector<Diagnostic> range_errors, NumberInputProps props) {
        const auto again = detail::again(
            props, [=](NumberInputProps p) { return number(label, draft, value, range, range_errors, std::move(p)); });
        const bool applies = std::exchange(props.apply_on_blur, false);
        auto element = NumberInput(label, Value<TextEditState>(draft.state_), draft.action_, std::move(props));
        auto data = std::make_shared<ElementData>(*element.data_);
        if (draft.error_) data->diagnostics.push_back(*draft.error_);
        if (value.error_) data->diagnostics.push_back(*value.error_);
        data->diagnostics.insert(data->diagnostics.end(), range_errors.begin(), range_errors.end());
        if (!draft.error_ && !value.error_ && range_errors.empty())
            data->bindings.push_back({draft.action_, BoundCommand{.state = draft.state_,
                                                                  .decimal = range,
                                                                  .value = value.state_,
                                                                  .apply_on_blur = applies}});
        return attach(again, Element(std::move(data)));
    }
    // The loaded node at preorder `index` of its document and its subtree, with their sources from `sources`.
    static Element document(const UiNode& node, const DocumentSourceMap& sources, std::size_t& index,
                            std::size_t depth) {
        auto data = std::make_shared<ElementData>();
        data->kind = node.kind;
        data->props.id = node.id;
        data->props.classes = node.classes;
        data->properties = node.properties;
        data->events = node.events;
        data->extensions = node.extensions;
        if (index < sources.nodes.size()) {
            data->loaded = sources.nodes[index];
            if (!data->loaded->file) data->loaded->file = sources.file;
        }
        ++index;
        // Lowering reports the depth bound; deeper nodes are not described.
        if (depth <= max_document_depth)
            for (const auto& child : node.children)
                data->children.push_back(document(child, sources, index, depth + 1));
        return Element(std::move(data));
    }
    Presentation result;
    // The elements, which this keeps alive, and what the next lowering needs to reuse them; see Lowered.
    std::vector<std::shared_ptr<const ElementData>> elements, authored;
    std::vector<bool> independent;
    std::vector<kumihimo::detail::NodeStyles> looks; // See Lowered::looks.
    // See Lowered.
    std::vector<std::uint32_t> late, binding, registering, ends;
    std::vector<std::uint8_t> depths;
    bool repeated = false; // Whether the whole document is the previous one, apart from its bound values.
    std::vector<Diagnostic> errors;
    std::optional<Presenting> presenting; // What deferred bound controls read.
    const Lowered* previous = nullptr;
    // Where the previous lowering has each element that takes nothing from above it, hashed by address, once an element
    // is not at the index it is looked for at. An index past the last node marks an empty slot.
    std::vector<std::uint32_t> places;
    std::vector<kumihimo::detail::StandingSubtree> standing; // The subtrees taken from the previous lowering.
    // The elements that say the same as one of the previous lowering, with that one's index; see match.
    std::unordered_map<const ElementData*, std::uint32_t> equals;
    bool sources_valid = true; // Whether every source an element names is a valid location.

    void reuse(const Lowered& lowered) {
        previous = &lowered;
        const auto count = lowered.elements.size();
        elements.reserve(count);
        authored.reserve(count);
        ends.reserve(count);
        depths.reserve(count);
        looks.reserve(count);
    }

    // Whether two elements made apart say the same, apart from their children. What is bound is the same when it is
    // the same signal, so this reads no state. An element with a function that composes it cannot be compared.
    template<class T> static bool same(const Signal<T>& a, const Signal<T>& b) {
        return kumihimo::detail::ReactiveIdentity::same(a, b);
    }
    template<class T> static bool same(const Computed<T>& a, const Computed<T>& b) {
        return kumihimo::detail::ReactiveIdentity::same(a, b);
    }
    template<class T> static bool same(const T& a, const T& b) { return a == b; }
    template<class... T> static bool same(const std::variant<T...>& a, const std::variant<T...>& b) {
        return a.index() == b.index() &&
               std::visit([&](const auto& value) { return same(value, std::get<std::decay_t<decltype(value)>>(b)); },
                          a);
    }
    template<class T> static bool same(const Value<T>& a, const Value<T>& b) { return same(a.value_, b.value_); }
    template<class T> static bool same(const std::optional<T>& a, const std::optional<T>& b) {
        return a.has_value() == b.has_value() && (!a || same(*a, *b));
    }
    template<class T> static bool same(const std::shared_ptr<const T>& a, const std::shared_ptr<const T>& b) {
        return a == b || (a && b && *a == *b);
    }
    static bool same(const Props& a, const Props& b) {
        const auto& [id, classes, style, source, font_role, pointer_through] = a;
        return id == b.id && classes == b.classes && source == b.source && font_role == b.font_role &&
               style == b.style && pointer_through == b.pointer_through;
    }
    static bool same(const SliderControl& a, const SliderControl& b) {
        const auto& [range, value, length, between] = a;
        return range == b.range && value == b.value && length == b.length && between == b.between;
    }
    static bool same(const ScrollbarControl& a, const ScrollbarControl& b) {
        const auto& [target, horizontal, viewport, scroll] = a;
        return target == b.target && horizontal == b.horizontal && viewport == b.viewport && scroll == b.scroll;
    }
    static bool same(const std::shared_ptr<const VirtualControl>& a, const std::shared_ptr<const VirtualControl>& b) {
        if (a == b || !a || !b) return a == b;
        const auto& [rows, layout, columns, min_item_width, estimate, column_gap, row_gap, overscan, follow_end, across,
                     lines, offset, lead, tail, header, prefix, disabled, kept, table, realized_columns, offset_x,
                     loading] = *a;
        // Which cells take focus is the rows' to tell, so virtual columns compare the rows themselves.
        if (table || b->table)
            if (!table || !b->table || rows != b->rows || *table != *b->table ||
                realized_columns != b->realized_columns || offset_x != b->offset_x)
                return false;
        return loading == b->loading && columns == b->columns && min_item_width == b->min_item_width &&
               estimate == b->estimate && column_gap == b->column_gap && row_gap == b->row_gap &&
               overscan == b->overscan && follow_end == b->follow_end && across == b->across && lines == b->lines &&
               offset == b->offset && lead == b->lead && tail == b->tail && header == b->header &&
               prefix == b->prefix && disabled == b->disabled && kept == b->kept && layout == b->layout &&
               rows->same_items(*b->rows);
    }
    static bool same(const MenuActions& a, const MenuActions& b) {
        const auto& [close, open] = a;
        return close == b.close && open == b.open;
    }
    static bool same(const CommandPaletteActions& a, const CommandPaletteActions& b) {
        const auto& [close, active] = a;
        return close == b.close && active == b.active;
    }
    static bool same(const CollectionReorder& a, const CollectionReorder& b) {
        const auto& [drag, command] = a;
        return same(drag, b.drag) && command == b.command;
    }
    static bool same(const DockRearrange& a, const DockRearrange& b) {
        const auto& [drag, command] = a;
        return same(drag, b.drag) && command == b.command;
    }
    static bool same(const DockControl& a, const DockControl& b) {
        const auto& [rearrange, layout, handle_size] = a;
        return same(rearrange, b.rearrange) && layout == b.layout && handle_size == b.handle_size;
    }
    static bool same(const BoundCommand& a, const BoundCommand& b) {
        const auto& [state, range, decimal, key, closes, focus, value, apply_on_blur, toggles] = a;
        return same(state, b.state) && range == b.range && decimal == b.decimal && key == b.key &&
               same(closes, b.closes) && focus == b.focus && same(value, b.value) && apply_on_blur == b.apply_on_blur &&
               toggles == b.toggles;
    }
    // Whether this element, or one in it, requests an action or edits text.
    static bool interactive(const Element& element) {
        const auto* data = element.data_.get();
        return data && (data->action || data->editing || data->deferred || !data->events.empty() ||
                        std::ranges::any_of(data->children, interactive));
    }
    static bool same(const ElementData& a, const ElementData& b) {
        // Names every member, so that one added later does not compile before it is compared here. What a modifier
        // composes again from, and whether an element is reusable, say nothing about what it lowers to.
        const auto& [kind, props, text, checked, checked_styles, checked_defaults, disabled, editing, edit_part,
                     presence_styles, edit_lines, action, events, properties, children, diagnostics, part, owns_parts,
                     part_classes, defaults, look, again, reusable, slider, scrollbar, column, split, combobox,
                     searchable, menu, menu_bar, palette, modal_close, floating_close, color_picker, reorder, dock,
                     dock_close, virtual_items, tooltip, arguments, sheet, bindings, deferred, extensions, loaded] = a;
        (void)children, (void)again, (void)reusable;
        return !deferred && !b.deferred && kind == b.kind && same(text, b.text) && action == b.action &&
               properties == b.properties && same(props, b.props) && same(checked, b.checked) &&
               same(checked_styles, b.checked_styles) && same(checked_defaults, b.checked_defaults) &&
               same(disabled, b.disabled) && same(editing, b.editing) && edit_part == b.edit_part &&
               same(presence_styles, b.presence_styles) && edit_lines == b.edit_lines && events == b.events &&
               diagnostics == b.diagnostics && part == b.part && owns_parts == b.owns_parts &&
               part_classes == b.part_classes && defaults == b.defaults && same(look, b.look) &&
               same(slider, b.slider) && same(scrollbar, b.scrollbar) && column == b.column && split == b.split &&
               combobox == b.combobox && searchable == b.searchable && same(menu, b.menu) && menu_bar == b.menu_bar &&
               same(palette, b.palette) && modal_close == b.modal_close && floating_close == b.floating_close &&
               color_picker == b.color_picker && same(reorder, b.reorder) && same(dock, b.dock) &&
               dock_close == b.dock_close && same(virtual_items, b.virtual_items) && tooltip == b.tooltip &&
               arguments == b.arguments && same(sheet, b.sheet) &&
               std::ranges::equal(
                   bindings, b.bindings,
                   [](const auto& x, const auto& y) { return x.first == y.first && same(x.second, y.second); }) &&
               extensions == b.extensions && loaded == b.loaded;
    }

    // What tells one child of a list from its siblings: its author ID, or else its kind and first literal texts. A few
    // nodes only, so that pairing two lists costs little beside comparing them.
    static std::size_t signature(const ElementData* data) {
        std::size_t hash = 0, nodes = 0;
        const auto mix = [&](std::size_t value) { hash = (hash ^ value) * 0x9E3779B97F4A7C15ull + (hash >> 29); };
        const auto visit = [&](const auto& self, const ElementData& at) -> bool {
            mix(static_cast<std::size_t>(at.kind) + 1);
            mix(at.children.size());
            if (at.props.id) {
                mix(std::hash<std::string>{}(*at.props.id));
                return false;
            }
            if (const auto* literal = at.text ? std::get_if<std::string>(&at.text->value_) : nullptr)
                mix(std::hash<std::string>{}(*literal));
            for (const auto& child : at.children)
                if (++nodes == 8 || !child.data_ || !self(self, *child.data_)) return false;
            return true;
        };
        if (data) (void)visit(visit, *data);
        return hash;
    }
    // Finds the elements that say the same as the ones their composition held where they stand now, in one pass over
    // both trees, for `reused` to take over. A list's children are paired with the previous ones each once: both ends
    // while they look alike, then what looks alike anywhere between, then the rest in order.
    void match(const Element& root) {
        if (!previous->elements.empty() && root.data_ && root.data_ != previous->authored[0] &&
            match(root.data_.get(), 0))
            equals.emplace(root.data_.get(), 0);
    }
    bool match(const ElementData* element, std::uint32_t from) {
        const auto* before = previous->authored[from].get();
        if (element == before) return true;
        // The previous nodes below one composed while lowering are not its children.
        if (!element || element->deferred || before->deferred) return false;
        const auto& now = element->children;
        const auto count = now.size(), had = before->children.size();
        if (count == 0 || had == 0) return count == had && same(*element, *before);
        std::vector<std::uint32_t> at(had); // Where each previous child was lowered.
        for (std::uint32_t i = 0, next = from + 1; i < had; next = previous->ends[next], ++i) at[i] = next;
        constexpr auto none = std::numeric_limits<std::uint32_t>::max();
        std::vector<std::uint32_t> pairs(count, none); // The previous child each child is compared with.
        const auto alike = [&](std::size_t i, std::size_t j) {
            const auto *a = now[i].data_.get(), *b = before->children[j].data_.get();
            return a == b || (a && a->kind == b->kind && signature(a) == signature(b));
        };
        std::size_t first = 0, last = count, old_last = had;
        for (; first < last && first < old_last && alike(first, first); ++first)
            pairs[first] = static_cast<std::uint32_t>(first);
        for (; first < last && first < old_last && alike(last - 1, old_last - 1); --last, --old_last)
            pairs[last - 1] = static_cast<std::uint32_t>(old_last - 1);
        if (first < last && first < old_last) {
            std::vector<std::uint32_t> left; // The previous children no child is paired with yet.
            for (auto j = first; j < old_last; ++j) left.push_back(static_cast<std::uint32_t>(j));
            if (last - first > 1 || left.size() > 1) {
                std::vector<std::pair<std::size_t, std::uint32_t>> known;
                for (const auto j : left) known.emplace_back(signature(before->children[j].data_.get()), j);
                std::ranges::sort(known);
                std::vector<bool> taken(had);
                std::unordered_map<std::size_t, std::size_t> next; // The first of each signature not yet taken.
                for (std::size_t i = known.size(); i-- > 0;) next[known[i].first] = i;
                for (auto i = first; i < last; ++i) {
                    const auto hash = signature(now[i].data_.get());
                    const auto found = next.find(hash);
                    if (found == next.end() || found->second == known.size() || known[found->second].first != hash)
                        continue;
                    pairs[i] = known[found->second++].second;
                    taken[pairs[i]] = true;
                }
                std::erase_if(left, [&](std::uint32_t j) { return taken[j]; });
            }
            auto rest = left.begin();
            for (auto i = first; i < last && rest != left.end(); ++i)
                if (pairs[i] == none) pairs[i] = *rest++;
        }
        bool equal = count == had;
        std::vector<bool> matched(count);
        for (std::size_t i = 0; i < count; ++i) {
            matched[i] = pairs[i] != none && match(now[i].data_.get(), at[pairs[i]]);
            equal = equal && matched[i] && pairs[i] == i;
        }
        if (equal && same(*element, *before)) return true;
        for (std::size_t i = 0; i < count; ++i)
            if (matched[i] && now[i].data_ != before->children[pairs[i]].data_)
                equals.emplace(now[i].data_.get(), at[pairs[i]]);
        return false;
    }
    // An element that says the same as a previous one but cannot take over what that lowered to, such as a part, whose
    // classes its owner decides. Its children still can.
    void match_children(const ElementData& element) {
        const auto found = equals.find(&element);
        if (found == equals.end()) return;
        auto at = found->second + 1;
        for (const auto& child : element.children) {
            equals.emplace(child.data_.get(), at);
            at = previous->ends[at];
        }
    }

    // The index this element was lowered at in the previous lowering without taking anything from above it, looking at
    // `index` first.
    std::optional<std::uint32_t> place(const ElementData* element, std::size_t index) {
        const auto count = previous->elements.size();
        const auto at = [&](std::size_t i) {
            return i < count && previous->independent[i] && previous->authored[i].get() == element;
        };
        if (at(index)) return static_cast<std::uint32_t>(index);
        if (const auto same = equals.find(element); same != equals.end())
            return previous->independent[same->second] ? std::optional(same->second) : std::nullopt;
        const auto slot = [&](const ElementData* key) {
            return static_cast<std::size_t>((reinterpret_cast<std::uintptr_t>(key) >> 4) * 0x9E3779B97F4A7C15ull >>
                                            32) &
                   (places.size() - 1);
        };
        const auto next = [&](std::size_t i) { return (i + 1) & (places.size() - 1); };
        if (places.empty()) {
            places.assign(std::bit_ceil(count * 2), static_cast<std::uint32_t>(count));
            for (std::uint32_t i = 0; i < count; ++i) {
                if (!previous->independent[i]) continue;
                auto to = slot(previous->authored[i].get());
                while (places[to] < count && previous->authored[places[to]] != previous->authored[i]) to = next(to);
                if (places[to] == count) places[to] = i;
            }
        }
        for (auto i = slot(element); places[i] < count; i = next(i))
            if (previous->authored[places[i]].get() == element) return places[i];
        return std::nullopt;
    }
    // Takes what this element lowered to in the previous lowering, wherever it stood there: an element never changes,
    // so only one composed while lowering, from states it read then, can lower to something else. A reusable_element
    // stands for those states too. Its values are bound again after the whole document is lowered, as every element's
    // are.
    bool reused(const std::shared_ptr<const ElementData>& element, UiNode& node, std::size_t depth) {
        if (!previous) return false;
        const auto index = elements.size();
        const auto found = place(element.get(), index);
        if (!found) return false;
        const auto from = *found, end = previous->ends[from];
        // No deeper than it stood, it is within the document's depth.
        if (index + (end - from) > max_document_nodes || depth > previous->depths[from]) return false;
        const auto first = std::ranges::lower_bound(previous->late, from),
                   last = std::ranges::lower_bound(previous->late, end);
        if (first != last && !element->reusable.value) return false;
        const auto moved = [&](std::uint32_t at) { return static_cast<std::uint32_t>(at - from + index); };
        const auto mark = [&](auto& to, const std::vector<std::uint32_t>& list) {
            for (auto at = std::ranges::lower_bound(list, from); at != list.end() && *at < end; ++at)
                to.push_back(moved(*at));
        };
        mark(late, previous->late);
        mark(binding, previous->binding);
        node = *previous->tree->get({previous->tree->root().tree, from});
        kumihimo::detail::TrustedDocument::restore_eligibility(node, from, previous->ends, previous->ineligible);
        repeated = index == 0 && from == 0;
        const auto take = [&](auto& to, const auto& list) {
            to.insert(to.end(), list.begin() + from, list.begin() + end);
        };
        take(elements, previous->elements);
        take(authored, previous->authored);
        take(independent, previous->independent);
        take(looks, previous->looks);
        take(depths, previous->depths);
        for (auto i = from; i < end; ++i) ends.push_back(moved(previous->ends[i]));
        // Parts name their owner, which is in the subtree, by its index.
        if (from != index)
            for (auto i = index; i < looks.size(); ++i)
                if (auto& owner = looks[i].owner) owner = moved(*owner);
        standing.push_back({static_cast<std::uint32_t>(index), moved(end)});
        const auto registered = registering.size();
        mark(registering, previous->registering);
        for (auto i = registered; i < registering.size(); ++i)
            record(*elements[registering[i]], registering[i], [&] { return pointer(registering[i]); });
        return true;
    }
    std::string pointer(std::size_t index) const {
        return kumihimo::detail::node_pointer(result.document.root, static_cast<std::uint32_t>(index));
    }
    // Records what the element registers beside its node: its bindings and the controls the runtime facade routes.
    // `path` gives the node's pointer, for an error.
    static bool registers(const ElementData& data) {
        return !data.bindings.empty() || data.tooltip || data.sheet ||
               (data.props.id &&
                (data.slider || data.scrollbar || data.column || data.split || data.combobox ||
                 !data.searchable.empty() || data.menu || data.menu_bar || data.palette || !data.modal_close.empty() ||
                 data.floating_close || data.color_picker || data.reorder || data.dock || !data.dock_close.empty() ||
                 data.virtual_items || !data.arguments.empty()));
    }
    template<class Path> void record(const ElementData& data, std::uint32_t index, const Path& path) {
        for (const auto& [action, command] : data.bindings) {
            const auto [bound, added] = result.bindings.emplace(action, command);
            if (!added && !same_binding(bound->second, command))
                errors.push_back({"binding_conflict", Severity::error, path(),
                                  "Controls request '" + action +
                                      "' for different work, such as Sliders with different ranges or Dropdowns "
                                      "with different open states or IDs; bind them to separate state."});
        }
        if (data.sheet && std::ranges::none_of(result.sheets, [&](const auto& held) { return same(held, data.sheet); }))
            result.sheets.push_back(data.sheet);
        if (data.tooltip)
            result.tooltips.emplace(std::get<std::string>(data.properties.find(property_names::popup_anchor)->second),
                                    TooltipControl{index, *data.tooltip});
        if (data.props.id) {
            if (data.slider) result.sliders[*data.props.id] = *data.slider;
            if (data.scrollbar) result.scrollbars[*data.props.id] = *data.scrollbar;
            if (data.column) result.columns[*data.props.id] = *data.column;
            if (data.split) result.splits.insert(*data.props.id);
            if (data.combobox) result.comboboxes.insert(*data.props.id);
            if (!data.searchable.empty()) result.searchable_comboboxes[*data.props.id] = data.searchable;
            if (data.menu) result.menus[*data.props.id] = *data.menu;
            if (data.menu_bar) result.menu_bars.insert(*data.props.id);
            if (data.palette) result.palettes[*data.props.id] = *data.palette;
            if (!data.modal_close.empty()) result.modals[*data.props.id] = data.modal_close;
            if (data.floating_close) result.floating_panels[*data.props.id] = *data.floating_close;
            if (data.color_picker) result.color_pickers[*data.props.id] = *data.color_picker;
            if (data.reorder) result.reorders.emplace(*data.props.id, *data.reorder);
            if (data.dock) result.docks.emplace(*data.props.id, *data.dock);
            if (!data.dock_close.empty()) result.dock_closes.emplace(*data.props.id, data.dock_close);
            if (data.virtual_items) result.virtuals.emplace(*data.props.id, *data.virtual_items);
            if (!data.arguments.empty()) result.arguments.emplace(*data.props.id, data.arguments);
        }
    }

    // Whether a presence part shows its [empty, not empty] style; an invalid state, which the
    // generated value Text reports, presents as empty.
    static bool presented(const TextEditState& state) {
        const auto display = display_text_edit(state);
        return display && !display.value->text.empty();
    }

    // `set` takes the property the part presents the state in.
    template<class Set, class Path>
    bool editing_value(const ElementData& data, const TextEditState& state, const Set& set, const Path& path) {
        // Reuse the logical editor's complete observation validation. Lowering
        // never mutates editing state; an open composition presents its preedit.
        using Part = ElementData::EditPart;
        if (data.edit_part == Part::presence) return true;
        auto display = display_text_edit(state);
        if (!display) {
            // The generated value/selection Text report the failure once each; the owner is silent.
            if (data.edit_part != Part::owner)
                for (auto& error : display.diagnostics) {
                    error.path = path() + "/properties/text";
                    errors.push_back(std::move(error));
                }
            return data.edit_part == Part::owner;
        }
        if (data.edit_part != Part::owner && state.lines != data.edit_lines) {
            errors.push_back({"edit_lines", Severity::error, path() + "/properties/text",
                              data.edit_lines == TextLines::multiple
                                  ? "TextEditor presents a multiple-line editing state."
                                  : "TextInput, NumberInput and SearchBox present a single-line editing state."});
            return false;
        }
        const auto& shown = *display.value;
        if (data.edit_part == Part::owner)
            set("edit_value", shown.text);
        else if (data.edit_part == Part::value)
            set("text", shown.text);
        else if (shown.composing)
            set("text", "Composition " + std::to_string(shown.preedit_begin) + ":" + std::to_string(shown.preedit_end) +
                            " caret " + std::to_string(shown.caret));
        else
            set("text", "Selection " + std::to_string(state.anchor) + ":" + std::to_string(state.caret));
        return true;
    }

    // `owner` holds the classes of the nearest owner of parts, whose parts take a class from each of them, and
    // `owner_index` that owner's node, which a part's state looks can follow.
    bool describe(const Element& element, UiNode& node, const std::string& path, std::size_t depth,
                  std::optional<bool> checked = {}, const std::vector<std::string>* owner = nullptr,
                  std::optional<std::uint32_t> owner_index = {}) {
        if (!element.data_) {
            errors.push_back({"authoring_empty_element", Severity::error, path,
                              "Supply a constructed element, not a moved-from description."});
            return false;
        }
        if (depth > max_document_depth || elements.size() >= max_document_nodes) {
            errors.push_back(
                {"authoring_limit", Severity::error, path, "Keep the form within document depth and node bounds."});
            return false;
        }
        // Only a part reads its owner, such as content a Card places does not. A deferred element may compose one.
        const auto& authors = *element.data_;
        const bool part = !authors.part.empty() || authors.part_classes || authors.deferred;
        const bool takes_nothing = !checked && (!part || (!owner && !owner_index));
        if (takes_nothing && reused(element.data_, node, depth)) return true;
        if (!equals.empty()) match_children(authors);
        if (authored.size() == elements.size()) {
            authored.push_back(element.data_);
            independent.push_back(takes_nothing);
        }
        if (element.data_->deferred) {
            // A deferred part that cannot be composed again carries the modifier's diagnostic itself.
            for (auto error : element.data_->diagnostics) {
                error.path = path;
                errors.push_back(std::move(error));
            }
            if (late.empty() || late.back() != elements.size())
                late.push_back(static_cast<std::uint32_t>(elements.size()));
            return describe(Lowerer::styled(element.data_->deferred(*presenting), element.data_->sheet), node, path,
                            depth, checked, owner, owner_index);
        }
        const auto& data = *element.data_;
        for (auto error : data.diagnostics) {
            error.path = path;
            if (data.props.source) error.source = DiagnosticSource{*data.props.source, DiagnosticOrigin::argument};
            errors.push_back(std::move(error));
        }
        const auto index = static_cast<std::uint32_t>(elements.size());
        elements.push_back(element.data_);
        ends.push_back(0);
        depths.push_back(static_cast<std::uint8_t>(depth));
        if (binds(data)) binding.push_back(index);
        const auto located = [&] { return path; };
        if (registers(data)) {
            registering.push_back(index);
            record(data, index, located);
        }
        node.kind = data.kind;
        node.id = data.props.id;
        node.classes = data.props.classes;
        if (data.props.font_role) {
            auto role = font_role_class(*data.props.font_role);
            if (std::find(node.classes.begin(), node.classes.end(), role) == node.classes.end())
                node.classes.push_back(std::move(role));
        }
        if (!data.part.empty() && owner)
            for (const auto& name : *owner) node.classes.push_back(name + "::" + data.part);
        node.properties = data.properties;
        if (data.props.pointer_through) node.properties[std::string(property_names::pointer_through)] = true;
        node.events = data.events;
        node.extensions = data.extensions;
        if (data.text) {
            const auto* literal = std::get_if<std::string>(&data.text->value_);
            node.properties["text"] = literal ? *literal : std::string{};
        }
        if (data.checked) {
            const auto* literal = std::get_if<bool>(&data.checked->value_);
            checked = literal && *literal;
            node.properties["selected"] = *checked;
        }
        const TextEditState* literal_editing =
            data.editing ? std::get_if<TextEditState>(&data.editing->value_) : nullptr;
        if (data.editing && data.edit_part != ElementData::EditPart::presence) {
            node.properties[data.edit_part == ElementData::EditPart::owner ? "edit_value" : "text"] = std::string{};
            if (literal_editing)
                (void)editing_value(
                    data, *literal_editing,
                    [&](const char* name, std::string value) { node.properties[name] = std::move(value); }, located);
        }
        if (data.action) {
            node.events["activate"] = *data.action;
            node.properties.try_emplace("focusable", true);
            node.properties["disabled"] = false;
        }
        // Owners without their own action, such as groups, still present the disabled state values() settles.
        if (data.disabled) {
            const auto* literal = std::get_if<bool>(&data.disabled->value_);
            node.properties["disabled"] = literal && *literal;
        }
        // A loaded node's source was checked with its document.
        if (data.props.source && !data.loaded && !validate_source_location(*data.props.source, {}).empty())
            sources_valid = false;
        const auto& style = data.presence_styles
                                ? (*data.presence_styles)[literal_editing && presented(*literal_editing)]
                            : data.checked_styles ? (*data.checked_styles)[checked.value_or(false)]
                                                  : data.props.style;
        // A control the person can focus shows it: one without a look of its own takes the focus ring.
        looks.push_back(
            {&style, data.checked_defaults ? &(*data.checked_defaults)[checked.value_or(false)] : &data.defaults.get(),
             data.look || !data.action ? &data.look : &focus_ring_look(),
             data.part.empty() ? std::nullopt : owner_index});
        auto style_errors = validate(style, path + "/style");
        for (auto& error : style_errors) {
            if (data.props.source) error.source = DiagnosticSource{*data.props.source, DiagnosticOrigin::argument};
            errors.push_back(std::move(error));
        }
        // Parts take the owner's classes through other parts only, never in content the owner places.
        const auto* parts = data.part_classes   ? &*data.part_classes
                            : data.owns_parts   ? &node.classes
                            : data.part.empty() ? nullptr
                                                : owner;
        // A node composed apart from its owner, such as a ComboBox list, stands in for it unless it is inside it.
        const auto parts_owner = data.owns_parts     ? std::optional(index)
                                 : data.part_classes ? std::optional(owner_index.value_or(index))
                                 : parts             ? owner_index
                                                     : std::nullopt;
        // Growing would copy every subtree lowered so far. The traversal guard bounds how many nodes can follow.
        node.children.reserve(std::min(data.children.size(), max_document_nodes - elements.size()));
        for (std::size_t i = 0; i < data.children.size(); ++i) {
            node.children.emplace_back();
            if (!describe(data.children[i], node.children.back(), path + "/children/" + std::to_string(i), depth + 1,
                          checked, parts, parts_owner))
                return false;
        }
        ends[index] = static_cast<std::uint32_t>(elements.size());
        return true;
    }
    // Whether values() has something to settle that describe() does not: a value the graph holds, a state a parent's
    // checked value decides, or an editing state, which the runtime reads.
    static bool binds(const ElementData& data) {
        return (data.text && !std::holds_alternative<std::string>(data.text->value_)) || data.checked ||
               data.checked_styles || data.checked_defaults ||
               (data.disabled && !std::holds_alternative<bool>(data.disabled->value_)) || data.editing;
    }

    // Document validation before binding saw every bound property with a placeholder of its type, and binding writes
    // only those properties. A bound string's text is all that validation reads of the bound values, so it is
    // checked here as validation checks it instead of validating the document again.
    void check_bound_text(std::string_view text, const char* name, std::size_t index) {
        if (!kumihimo::detail::valid_utf8(text))
            errors.push_back(
                {"invalid_utf8", Severity::error, pointer(index) + "/properties/" + name, "Use valid UTF-8 text.", {}});
    }

    // The properties that bound values change, by node, which settle() writes once every value is read.
    struct Settled {
        const char* name;
        Property value;
    };
    std::vector<std::pair<std::uint32_t, Settled>> settled;
    void settle(const UiNode& node, std::uint32_t index, const char* name, Property value) {
        const auto found = node.properties.find(name);
        if (found == node.properties.end() || found->second != value)
            settled.push_back({index, {name, std::move(value)}});
    }
    void settle() {
        std::ranges::stable_sort(settled, {}, &std::pair<std::uint32_t, Settled>::first);
        auto changes = std::span<const std::pair<std::uint32_t, Settled>>(settled);
        kumihimo::detail::TrustedDocument::edit(
            result.document.root, 0, ends, changes, [](UiNode& node, const std::pair<std::uint32_t, Settled>& change) {
                node.properties.insert_or_assign(change.second.name, change.second.value);
            });
    }

    // Reads the bound values in the subtree at `node`; `next` is the first of `binding` not yet read.
    bool values(const ReactiveRuntime& runtime, const UiNode& node, std::uint32_t current, std::size_t& next,
                std::optional<bool> checked = {}) {
        const auto& data = *elements[current];
        const bool binds = next < binding.size() && binding[next] == current;
        if (binds) ++next;
        const auto located = [&] { return pointer(current); };
        const auto set_text = [&](const char* name, std::string text) {
            check_bound_text(text, name, current);
            settle(node, current, name, std::move(text));
        };
        std::string property;
        if (binds) try {
                if (data.text) {
                    property = "text";
                    set_text("text", data.text->snapshot(runtime));
                }
                if (data.checked) {
                    property = "selected";
                    checked = data.checked->snapshot(runtime);
                    settle(node, current, "selected", *checked);
                }
                if (data.checked_styles && checked) looks[current].overrides = &(*data.checked_styles)[*checked];
                if (data.checked_defaults && checked) looks[current].defaults = &(*data.checked_defaults)[*checked];
                if (data.disabled) {
                    property = "disabled";
                    settle(node, current, "disabled", data.disabled->snapshot(runtime));
                }
                if (data.presence_styles && data.editing) {
                    property = "text";
                    looks[current].overrides = &(*data.presence_styles)[presented(data.editing->snapshot(runtime))];
                } else if (data.editing && data.edit_part != ElementData::EditPart::owner) {
                    property = "text";
                    if (!editing_value(data, data.editing->snapshot(runtime), set_text, located)) return false;
                }
            } catch (const ReactiveError& failure) {
                auto error = failure.diagnostic();
                error.message += " Binding graph location: " + error.path;
                error.path = pointer(current) + "/properties/" + property;
                errors.push_back(std::move(error));
                return false;
            }
        auto child = current + 1;
        for (std::size_t i = 0; next < binding.size() && binding[next] < ends[current]; child = ends[child], ++i)
            if (binding[next] < ends[child] && !values(runtime, node.children[i], child, next, checked)) return false;
        // The owner's value is read after its generated Text, which locates any binding failure.
        if (binds && data.editing && data.edit_part == ElementData::EditPart::owner) {
            auto state = data.editing->snapshot(runtime);
            (void)editing_value(data, state, set_text, located);
            if (data.props.id) result.edits[*data.props.id] = std::move(state);
        }
        return true;
    }
};

DocumentSourceMap Lowered::source_map(const UiDocument& document,
                                      std::span<const std::shared_ptr<const ElementData>> elements) {
    DocumentSourceMap map;
    map.nodes.reserve(elements.size());
    const auto visit = [&](const auto& self, const UiNode& node, const std::string& pointer) -> void {
        const auto& data = *elements[map.nodes.size()];
        NodeSource source;
        if (data.loaded) {
            source = *data.loaded;
            // Such as `disabled`, which command eligibility adds.
            for (const auto& [name, value] : node.properties)
                if (!source.properties.contains(name)) source.unmapped_properties.insert(name);
        } else {
            source.mapped = false;
            source.invocation = data.props.source;
            source.style_argument = data.props.source;
            for (const auto& [name, value] : node.properties) {
                source.unmapped_properties.insert(name);
                if (data.props.source) source.property_arguments[name] = *data.props.source;
            }
            if (data.props.source)
                for (const auto& [event, action] : node.events) source.event_arguments[event] = *data.props.source;
        }
        source.pointer = pointer;
        map.nodes.push_back(std::move(source));
        for (std::size_t i = 0; i < node.children.size(); ++i)
            self(self, node.children[i], pointer + "/children/" + std::to_string(i));
    };
    visit(visit, document.root, "/root");
    return map;
}
} // namespace detail

Element Element::id(std::string id) const {
    return detail::Lowerer::modified(*this, [&](Props& props) { props.id = std::move(id); });
}
Element Element::classes(std::vector<std::string> classes) const {
    return detail::Lowerer::modified(*this, [&](Props& props) {
        props.classes.insert(props.classes.end(), std::make_move_iterator(classes.begin()),
                             std::make_move_iterator(classes.end()));
    });
}
Element Element::style(const StyleDeclarations& style) const {
    return detail::Lowerer::modified(*this, [&](Props& props) { kumihimo::apply(style, props.style); });
}
Element Element::source(SourceLocation source) const {
    return detail::Lowerer::modified(*this, [&](Props& props) { props.source = std::move(source); });
}
Element Element::width(float width) const { return this->width(Dimension::points(width)); }
Element Element::width(Dimension width) const { return style({.width = width}); }
Element Element::height(float height) const { return this->height(Dimension::points(height)); }
Element Element::height(Dimension height) const { return style({.height = height}); }
Element Element::gap(float gap) const { return style({.gap = gap}); }
Element Element::padding(float all) const { return padding(Edges{all, all, all, all}); }
Element Element::padding(float vertical, float horizontal) const {
    return padding(Edges{vertical, horizontal, vertical, horizontal});
}
Element Element::padding(Edges padding) const { return style({.padding = padding}); }
Element Element::grow(float grow) const { return style({.grow = grow}); }
Element Element::align(Align align) const { return style({.align = align}); }
Element Element::align_self(AlignSelf align) const { return style({.align_self = align}); }
Element Element::aspect_ratio(float ratio) const { return style({.aspect_ratio = ratio}); }
Element Element::grid_cell(std::uint16_t column, std::uint16_t row) const {
    StyleDeclarations placed;
    placed.grid_column = std::optional<std::uint16_t>{column};
    placed.grid_row = std::optional<std::uint16_t>{row};
    return style(std::move(placed));
}
Element Element::justify(Justify justify) const { return style({.justify = justify}); }
Element Element::background(Color background) const { return style({.background = background}); }
Element Element::color(Color color) const { return style({.color = color}); }
Element Element::font_size(float size) const { return style({.text = {.size = size}}); }
Element Element::font_role(FontRole role) const {
    return detail::Lowerer::modified(*this, [&](Props& props) { props.font_role = role; });
}
Element Element::fill(const Fill& fill) const { return style(fill.declarations()); }
Element Element::transition(const Transition& transition) const {
    StyleDeclarations declarations;
    declarations.transition = transition;
    return style(declarations);
}
Element Element::shape(const Shape& shape) const { return style(shape.declarations()); }

Element Document(SourcedDocument loaded) {
    // A map for another document would locate diagnostics at the wrong bytes, so it is checked first.
    auto errors =
        loaded.sources.nodes.empty() ? std::vector<Diagnostic>{} : validate_sources(loaded.document, loaded.sources);
    std::size_t index = 0;
    auto element = detail::Lowerer::document(loaded.document.root,
                                             errors.empty() ? loaded.sources : DocumentSourceMap{}, index, 1);
    if (errors.empty()) return element;
    auto data = std::make_shared<detail::ElementData>(*element.data_);
    for (auto& error : errors) data->diagnostics.push_back(std::move(error));
    return Element(std::move(data));
}
Element Document(UiDocument document) { return Document(SourcedDocument{std::move(document), {}}); }
Element Text(Value<std::string> text, Props props) {
    const auto again = detail::again(props, [=](Props p) { return Text(text, std::move(p)); });
    auto data = std::make_shared<detail::ElementData>();
    data->kind = NodeKind::text;
    data->props = std::move(props);
    data->text = std::move(text);
    return detail::Lowerer::attach(again, Element(std::move(data)));
}
Element Label(Value<std::string> text, std::string target, Props props) {
    const auto again = detail::again(props, [=](Props p) { return Label(text, target, std::move(p)); });
    auto data = std::make_shared<detail::ElementData>();
    data->kind = NodeKind::text;
    // An empty target reports label_target alone instead of a second empty-reference error.
    if (target.empty())
        data->diagnostics.push_back(
            {"label_target", Severity::error, {}, "Name the author ID of the control this Label describes."});
    else
        data->properties["label_for"] = NodeReference{std::move(target)};
    data->props = std::move(props);
    data->text = std::move(text);
    return detail::Lowerer::attach(again, Element(std::move(data)));
}
Element Spacer(Props props) {
    const auto again = detail::again(props, [=](Props p) { return Spacer(std::move(p)); });
    if (!props.style.grow) props.style.grow = 1.f;
    auto data = std::make_shared<detail::ElementData>();
    data->props = std::move(props);
    data->properties["pointer_events"] = false;
    return detail::Lowerer::attach(again, Element(std::move(data)));
}
namespace {
// Looks defined below with the other widget looks.
std::shared_ptr<const WidgetLook> popup_surface_look();
std::shared_ptr<const WidgetLook> tooltip_look(bool routed);
std::shared_ptr<const WidgetLook> panel_look();
std::shared_ptr<const WidgetLook> dialog_panel_look();
// A FloatingPanel, its header, title, close button and body.
std::shared_ptr<const WidgetLook> floating_panel_look();
std::shared_ptr<const WidgetLook> floating_header_look();
std::shared_ptr<const WidgetLook> floating_title_look();
std::shared_ptr<const WidgetLook> floating_body_look();
std::shared_ptr<const WidgetLook> toast_dismiss_look();
std::shared_ptr<const WidgetLook> dialog_title_look();
std::shared_ptr<const WidgetLook> menu_trigger_look(bool open);
std::shared_ptr<const WidgetLook> separator_look();
std::shared_ptr<const WidgetLook> muted_look();
std::shared_ptr<const WidgetLook> shortcut_look();
constexpr std::size_t max_submenu_depth = 8; // Nested MenuBar submenu levels below a bar menu.
std::shared_ptr<detail::ElementData> separator(Props props, bool vertical) {
    auto& style = props.style;
    if (auto& thickness = vertical ? style.width : style.height; !thickness) thickness = Dimension::points(1);
    // Spans its Flex parent's cross axis whatever the parent's align, so a centered Toolbar still gets a full line.
    if (!style.align_self) style.align_self = AlignSelf::stretch;
    if (!style.shrink) style.shrink = 0.f;
    auto data = std::make_shared<detail::ElementData>();
    data->props = std::move(props);
    data->look = separator_look();
    data->properties[std::string(property_names::separator)] = true;
    data->properties[std::string(property_names::pointer_events)] = false;
    return data;
}
} // namespace
Element HorizontalSeparator(Props props) {
    const auto again = detail::again(props, [=](Props p) { return HorizontalSeparator(std::move(p)); });
    return detail::Lowerer::attach(again, Element(separator(std::move(props), false)));
}
Element VerticalSeparator(Props props) {
    const auto again = detail::again(props, [=](Props p) { return VerticalSeparator(std::move(p)); });
    return detail::Lowerer::attach(again, Element(separator(std::move(props), true)));
}
Element Portal(std::vector<Element> children, Props props) {
    const auto again = detail::again(props, [=](Props p) { return Portal(children, std::move(p)); });
    props.style.direction = FlexDirection::column;
    auto data = std::make_shared<detail::ElementData>();
    data->props = std::move(props);
    data->properties[std::string(property_names::portal)] = true;
    data->children = std::move(children);
    return detail::Lowerer::attach(again, Element(std::move(data)));
}
Element Popup(std::string anchor, std::vector<Element> children, PopupProps props) {
    const auto again = detail::again(props, [=](PopupProps p) { return Popup(anchor, children, std::move(p)); });
    auto data = std::make_shared<detail::ElementData>();
    data->props = std::move(props.node);
    data->props.style.direction = FlexDirection::column;
    if (!data->props.style.overflow) data->props.style.overflow = Overflow::clip;
    if (!props.open) data->props.style.display = Display::none;
    data->look = popup_surface_look();
    data->properties["popup_anchor"] = std::move(anchor);
    data->properties["popup_gap"] = static_cast<double>(props.gap);
    std::string side;
    switch (props.side) {
        case PopupSide::bottom:
            side = "bottom";
            break;
        case PopupSide::top:
            side = "top";
            break;
        case PopupSide::left:
            side = "left";
            break;
        case PopupSide::right:
            side = "right";
            break;
    }
    data->properties["popup_side"] = std::move(side);
    data->children = std::move(children);
    return detail::Lowerer::attach(again, Element(std::move(data)));
}
Element Tooltip(std::string anchor, Value<std::string> text, TooltipProps props) {
    const auto again = detail::again(props, [=](TooltipProps p) { return Tooltip(anchor, text, std::move(p)); });
    const auto source = props.node.source;
    const auto tooltip = Tooltip(std::move(anchor), {Text(std::move(text), {.source = source})}, std::move(props));
    return detail::Lowerer::attach(again, Element(std::make_shared<detail::ElementData>(*tooltip.data_)));
}
Element Tooltip(std::string anchor, std::vector<Element> children, TooltipProps props) {
    const auto again = detail::again(props, [=](TooltipProps p) { return Tooltip(anchor, children, std::move(p)); });
    const bool interactive = std::ranges::any_of(children, detail::Lowerer::interactive);
    const auto popup =
        Popup(std::move(anchor), std::move(children),
              {.node = std::move(props.node), .open = props.open.value_or(true), .side = props.side, .gap = props.gap});
    auto data = std::make_shared<detail::ElementData>(*popup.data_);
    // Without `open` its look hides it, until the runtime facade marks it open.
    data->look = tooltip_look(!props.open);
    data->properties[std::string(property_names::pointer_events)] = false;
    if (!props.open) data->tooltip = props.delay;
    if (!std::isfinite(props.delay) || props.delay < 0)
        data->diagnostics.push_back(
            {"tooltip_delay", Severity::error, {}, "Give a Tooltip a finite nonnegative delay in seconds."});
    if (interactive)
        data->diagnostics.push_back({"tooltip_content",
                                     Severity::error,
                                     {},
                                     "A Tooltip takes no input: leave controls out of it, or use a Popup."});
    return detail::Lowerer::attach(again, Element(std::move(data)));
}
namespace {
const TreeItem& read_list_item(const void* row, TreeItem& made) {
    const auto& item = *static_cast<const ListItem*>(row);
    made = {.key = item.key,
            .label = item.label,
            .action = item.action,
            .disabled = item.disabled,
            .icon = item.icon,
            .arguments = item.arguments};
    return made;
}
} // namespace

Element Menu(std::string label, std::string anchor, std::vector<MenuItem> items, PopupProps props,
             MenuActions actions) {
    const auto again =
        detail::again(props, [=](PopupProps p) { return Menu(label, anchor, items, std::move(p), actions); });
    std::vector<ListItem> commands;
    commands.reserve(items.size());
    for (const auto& item : items)
        if (!item.separator)
            commands.push_back({.key = item.key,
                                .label = item.label,
                                .action = item.action,
                                .disabled = item.disabled,
                                .icon = item.icon,
                                .arguments = item.arguments});
    const auto count = commands.size();
    auto content =
        detail::Lowerer::collection(std::move(label), {}, detail::Lowerer::index(share_rows(std::move(commands))),
                                    read_list_item, {.node = props.node}, "menu");
    // The menu's title, then its commands, unless they were rejected.
    auto rows = content.data_->children;
    if (rows.size() == count + 1) {
        const auto prefix = props.node.id.value_or("");
        const auto source = props.node.source;
        std::vector<Element> entries{std::move(rows.front())};
        std::size_t at = 1;
        bool divided = false; // A separator waits for a command after it.
        const bool checkable = std::ranges::any_of(
            items, [](const MenuItem& item) { return !item.separator && item.checked.has_value(); });
        for (const auto& item : items) {
            if (item.separator) {
                divided = at > 1;
                continue;
            }
            if (std::exchange(divided, false)) {
                auto line = separator({.source = source}, false);
                // Widget defaults, so that a rule for the part replaces them.
                line->defaults = StyleDeclarations{.height = std::exchange(line->props.style.height, std::nullopt),
                                                   .margin = Edges{4, 0, 4, 0}};
                line->part = "separator";
                entries.push_back(Element(std::move(line)));
            }
            auto row = std::move(rows[at++]);
            if (checkable) {
                auto data = std::make_shared<detail::ElementData>(*row.data_);
                if (item.checked) {
                    data->properties["collection_role"] =
                        std::string(item.radio ? "menu_item_radio" : "menu_item_checkbox");
                    data->properties["selected"] = *item.checked;
                }
                data->props.style.align = Align::center;
                data->children.insert(
                    data->children.begin(),
                    detail::Lowerer::part(
                        detail::Lowerer::choice_check(item.checked.value_or(false), source, item.radio), "check"));
                row = Element(std::move(data));
            }
            if (!item.shortcut.empty()) {
                auto data = std::make_shared<detail::ElementData>(*row.data_);
                auto text = std::make_shared<detail::ElementData>(*data->children.back().data_);
                text->props.style.grow = 1.f;
                data->children.back() = Element(std::move(text));
                if (!data->props.style.align) data->props.style.align = Align::center;
                auto shortcut = std::make_shared<detail::ElementData>(
                    *Text(item.shortcut, {.id = prefix + "-shortcut-" + item.key, .source = source}).data_);
                shortcut->defaults =
                    StyleDeclarations{.margin = Edges{0, 0, 0, 20}, .shrink = 0.f, .text = {.size = 12.f}};
                shortcut->look = shortcut_look();
                shortcut->part = "shortcut";
                data->children.push_back(Element(std::move(shortcut)));
                row = Element(std::move(data));
            }
            entries.push_back(std::move(row));
        }
        rows = std::move(entries);
    }
    if (!props.node.style.overflow) props.node.style.overflow = Overflow::scroll;
    auto popup = Popup(std::move(anchor), std::move(rows), std::move(props));
    auto data = std::make_shared<detail::ElementData>(*popup.data_);
    data->owns_parts = true;
    data->properties.insert(content.data_->properties.begin(), content.data_->properties.end());
    data->diagnostics = content.data_->diagnostics;
    if (std::ranges::any_of(items, [](const MenuItem& item) { return !item.separator && item.radio && !item.checked; }))
        data->diagnostics.push_back({"menu_item_checked",
                                     Severity::error,
                                     {},
                                     "Say with `checked` whether each radio item is the chosen one."});
    if (!actions.open.empty())
        data->diagnostics.push_back(
            {"menu_actions",
             Severity::error,
             {},
             "Open a Menu through its anchor's command; only a ContextMenu has an open action."});
    if (!actions.close.empty()) data->menu = std::move(actions);
    return detail::Lowerer::attach(again, Element(std::move(data)));
}
Element ContextMenu(std::string label, std::string target, Point position, std::vector<MenuItem> items,
                    PopupProps props, MenuActions actions) {
    const auto again = detail::again(
        props, [=](PopupProps p) { return ContextMenu(label, target, position, items, std::move(p), actions); });
    auto menu = Menu(std::move(label), std::move(target), std::move(items), std::move(props), {.close = actions.close});
    auto data = std::make_shared<detail::ElementData>(*menu.data_);
    data->properties["popup_x"] = static_cast<double>(position.x);
    data->properties["popup_y"] = static_cast<double>(position.y);
    if (!actions.open.empty() && actions.close.empty())
        data->diagnostics.push_back({"menu_actions",
                                     Severity::error,
                                     {},
                                     "Give a ContextMenu that opens through the runtime a close action too."});
    if (data->menu) data->menu->open = std::move(actions.open);
    return detail::Lowerer::attach(again, Element(std::move(data)));
}
MenuBarParts MenuBar(std::string label, std::vector<MenuBarMenu> menus, MenuBarProps props) {
    auto bar = std::make_shared<detail::ElementData>();
    const auto prefix = props.node.id.value_or("");
    const auto source = props.node.source;
    auto error = [&](const char* code, const char* message) {
        bar->diagnostics.push_back({code, Severity::error, {}, message});
    };
    if (prefix.empty()) error("menu_bar_id", "Give the MenuBar a stable nonempty author ID.");
    if (label.empty()) error("menu_bar_label", "Give the MenuBar a nonempty label.");
    if (menus.empty()) error("menu_bar_empty", "Supply at least one MenuBar menu.");
    if (menus.size() > max_document_nodes) error("menu_bar_limit", "Keep MenuBar menus within document limits.");
    if (props.trigger.id) error("menu_bar_trigger_id", "Leave the trigger ID unset; it is always <id>-<key>.");
    if (props.menu.id) error("menu_bar_menu_id", "Leave the menu ID unset; it is always <id>-<key>-menu.");
    Props title{.id = prefix + "-title", .source = source};
    title.style.display = Display::none;
    bar->children.push_back(Text(std::move(label), std::move(title)));
    std::set<std::string> keys;
    bool open_found = !props.open;
    std::vector<Element> layers;
    std::size_t reached = 0; // Leading submenu path keys that name an enabled submenu item of a shown menu.
    std::size_t count = 0;   // Items across every menu and submenu.
    // Appends the menu popup `id` and then, depth first, its submenus. A bar menu (depth 0) sits 2 units
    // below its trigger and at least as wide; a submenu sits beside its item, on the right unless it flips.
    std::function<void(std::string, std::string, std::string, std::vector<MenuBarItem>, bool, bool, std::size_t)>
        lower = [&](std::string id, std::string name, std::string anchor, std::vector<MenuBarItem> items, bool open,
                    bool disabled, std::size_t depth) {
            if (depth > max_submenu_depth) {
                error("menu_bar_depth", "Keep MenuBar submenus within 8 levels.");
                return;
            }
            count += items.size();
            if (count > max_document_nodes) {
                error("menu_bar_limit", "Keep MenuBar items within document limits.");
                return;
            }
            // The submenu item this menu shows open, if the path continues here.
            const auto* next = open && depth < props.submenus.size() ? &props.submenus[depth] : nullptr;
            std::vector<MenuItem> rows;
            rows.reserve(items.size());
            for (const auto& item : items)
                rows.push_back({.key = item.key,
                                .label = item.label,
                                .action = item.action,
                                .disabled = item.disabled || disabled,
                                .icon = item.icon,
                                .arguments = item.arguments,
                                .shortcut = item.items.empty() ? item.shortcut : std::string(),
                                .separator = item.separator,
                                .checked = item.checked,
                                .radio = item.radio});
            if (std::ranges::any_of(items, [](const MenuBarItem& item) {
                    return !item.separator && !item.items.empty() && (item.checked || item.radio);
                }))
                error("menu_item_checked", "A submenu item opens its submenu and has no checked state.");
            auto menu_props = props.menu;
            menu_props.id = id;
            // A menu is composed apart from the bar, so it and its items name the bar's classes explicitly.
            for (const auto& owner : props.node.classes) menu_props.classes.push_back(owner + "::menu");
            if (!menu_props.source) menu_props.source = source;
            auto popup = Menu(name, std::move(anchor), std::move(rows),
                              {.node = std::move(menu_props),
                               .open = open,
                               .side = depth == 0 ? PopupSide::bottom : PopupSide::right,
                               .gap = depth == 0 ? 2.f : 0.f});
            auto data = std::make_shared<detail::ElementData>(*popup.data_);
            // The trigger or submenu item shows the menu's name, so the menu's own title only names it.
            data->children.front() =
                Text(std::move(name), {.id = id + "-title", .style = {.display = Display::none}, .source = source});
            data->disabled = disabled;
            if (!props.node.classes.empty()) {
                auto owners = props.menu.classes;
                owners.insert(owners.end(), props.node.classes.begin(), props.node.classes.end());
                data->owns_parts = false;
                data->part_classes = std::move(owners);
            }
            if (depth == 0) data->properties["popup_match_width"] = true;
            std::vector<bool> shown(items.size());
            for (std::size_t i = 0; i < items.size(); ++i) {
                const auto& item = items[i];
                if (item.items.empty() || item.separator) continue;
                shown[i] = next && *next == item.key && !item.disabled && !disabled && reached == depth;
                if (shown[i]) reached = depth + 1;
                // The row presents its submenu's state and ends in an arrow after its growing label.
                const auto row_id = id + "-item-" + item.key;
                for (auto& child : data->children) {
                    if (!child.data_ || child.data_->props.id != row_id) continue;
                    auto row = std::make_shared<detail::ElementData>(*child.data_);
                    row->properties["expanded"] = shown[i];
                    auto text = std::make_shared<detail::ElementData>(*row->children.back().data_);
                    if (!text->props.style.grow) text->props.style.grow = 1.f;
                    row->children.back() = Element(std::move(text));
                    row->children.push_back(detail::Lowerer::part(
                        detail::Lowerer::chevron(detail::Chevron::right, id + "-arrow-" + item.key, source), "marker"));
                    child = Element(std::move(row));
                }
            }
            layers.push_back(Element(std::move(data)));
            for (std::size_t i = 0; i < items.size(); ++i) {
                auto& item = items[i];
                if (item.items.empty() || item.separator) continue;
                const auto row_id = id + "-item-" + item.key;
                lower(row_id + "-menu", std::move(item.label), row_id, std::move(item.items), shown[i],
                      disabled || item.disabled, depth + 1);
            }
        };
    for (std::size_t i = 0; i < menus.size() && i < max_document_nodes; ++i) {
        auto& menu = menus[i];
        if (menu.key.empty() || !keys.insert(menu.key).second)
            error("menu_bar_keys", "Supply unique nonempty MenuBar menu keys.");
        if (menu.label.empty()) error("menu_bar_menu_label", "Give each MenuBar menu a nonempty label.");
        if (menu.action.empty()) error("menu_bar_action", "Give each MenuBar menu a host open/close action.");
        if (std::ranges::all_of(menu.items, &MenuBarItem::separator))
            error("menu_bar_items", "Give each MenuBar menu at least one command.");
        const bool open = props.open == menu.key;
        if (open) open_found = !menu.disabled;
        const auto id = prefix + "-" + menu.key;

        auto trigger = std::make_shared<detail::ElementData>();
        trigger->props = props.trigger;
        trigger->props.id = id;
        if (!trigger->props.source) trigger->props.source = source;
        auto& generated = trigger->props.style;
        // Widget defaults, so that a rule for the trigger replaces them.
        trigger->defaults =
            StyleDeclarations{.align = Align::center, .padding = Edges{4, 10, 4, 10}, .corner_radius = 4.f};
        if (open) {
            auto style = props.open_style;
            if (!style.direction) style.direction = generated.direction;
            if (!style.align) style.align = generated.align;
            if (!style.padding) style.padding = generated.padding;
            if (!style.corner_radius) style.corner_radius = generated.corner_radius;
            generated = std::move(style);
        }
        trigger->look = menu_trigger_look(open);
        trigger->part = "trigger";
        trigger->action = menu.action;
        trigger->disabled = menu.disabled;
        trigger->properties["expanded"] = open;
        trigger->children.push_back(
            detail::Lowerer::part(Text(menu.label, {.source = trigger->props.source}), "trigger_label"));
        bar->children.push_back(Element(std::move(trigger)));
        lower(id + "-menu", std::move(menu.label), id, std::move(menu.items), open, menu.disabled, 0);
    }
    if (!open_found) error("menu_bar_open", "Open an enabled menu of the bar, or pass nullopt for none.");
    if (reached != props.submenus.size())
        error("menu_bar_submenu", "Open submenus along enabled submenu items, starting in the open menu.");
    bar->props = std::move(props.node);
    bar->props.style.direction = FlexDirection::row;
    if (!bar->props.style.align) bar->props.style.align = Align::center;
    bar->properties["collection_role"] = std::string("menu_bar");
    bar->properties["labelled_by"] = NodeReference{prefix + "-title"};
    bar->menu_bar = true;
    bar->owns_parts = true;
    return {Element(std::move(bar)), std::move(layers)};
}
Element DragPreview(Point pointer, std::vector<Element> children, DragPreviewProps props) {
    const auto again =
        detail::again(props, [=](DragPreviewProps p) { return DragPreview(pointer, children, std::move(p)); });
    auto data = std::make_shared<detail::ElementData>();
    data->props = std::move(props.node);
    data->props.style.direction = FlexDirection::column;
    data->properties[std::string(property_names::drag_preview_x)] = static_cast<double>(pointer.x);
    data->properties[std::string(property_names::drag_preview_y)] = static_cast<double>(pointer.y);
    data->properties[std::string(property_names::drag_preview_offset)] = static_cast<double>(props.offset);
    data->properties[std::string(property_names::pointer_events)] = false;
    data->children = std::move(children);
    return detail::Lowerer::attach(again, Element(std::move(data)));
}
Element Modal(std::vector<Element> children, ModalProps props) {
    const auto again = detail::again(props, [=](ModalProps p) { return Modal(children, std::move(p)); });
    auto data = std::make_shared<detail::ElementData>();
    data->props = std::move(props.node);
    data->props.style.display = props.open ? Display::stack : Display::none;
    data->props.style.overflow = Overflow::clip;
    if (!data->props.style.background) data->props.style.background = Color{0, 0, 0, 0.4f};
    data->properties["modal"] = true;
    data->modal_close = std::move(props.close);
    data->children = std::move(children);
    return detail::Lowerer::attach(again, Element(std::move(data)));
}
Element Dialog(Value<std::string> title, std::vector<Element> children, DialogProps props) {
    const auto again = detail::again(props, [=](DialogProps p) { return Dialog(title, children, std::move(p)); });
    const auto prefix = props.node.id.value_or("");
    if (!props.panel.id) props.panel.id = prefix + "-panel";
    if (!props.panel.source) props.panel.source = props.node.source;
    auto& style = props.panel.style;
    if (!style.stack_horizontal) style.stack_horizontal = Align::center;
    if (!style.stack_vertical) style.stack_vertical = Align::center;
    if (!style.overflow) style.overflow = Overflow::scroll;
    // The panel and title are the Dialog's parts, which a style's `part` blocks style over their look and width.
    children.insert(children.begin(),
                    detail::Lowerer::part(detail::Lowerer::looked(Text(std::move(title), {.id = prefix + "-title",
                                                                                          .source = props.node.source}),
                                                                  dialog_title_look()),
                                          "title"));
    auto panel = std::make_shared<detail::ElementData>(*Column(std::move(children), std::move(props.panel)).data_);
    panel->part = "panel";
    panel->look = dialog_panel_look();
    panel->defaults = StyleDeclarations{.max_width = 360.f};
    auto layer = Modal({Element(std::move(panel))},
                       {.node = std::move(props.node), .open = props.open, .close = std::move(props.close)});
    auto data = std::make_shared<detail::ElementData>(*layer.data_);
    data->owns_parts = true;
    data->properties["labelled_by"] = NodeReference{prefix + "-title"};
    return detail::Lowerer::attach(again, Element(std::move(data)));
}
Element FloatingPanel(Value<std::string> title, std::vector<Element> panel_children, FloatingPanelProps panel_props) {
    return detail::Lowerer::deferred(std::move(panel_props), [title = std::move(title),
                                                              panel_children = std::move(panel_children)](
                                                                 const detail::Presenting& presenting,
                                                                 FloatingPanelProps props) {
        using L = detail::Lowerer;
        const auto id = props.node.id.value_or("");
        const auto source = props.node.source;
        auto data = std::make_shared<detail::ElementData>();
        if (id.empty())
            data->diagnostics.push_back(
                {"floating_panel_id", Severity::error, {}, "Give the FloatingPanel a stable nonempty author ID."});
        const auto part = [&](const std::string& suffix, StyleDeclarations style) {
            return Props{.id = id + suffix, .style = std::move(style), .source = source};
        };
        std::vector<Element> header;
        // A long title wraps before it pushes the close button out.
        header.push_back(L::part(L::looked(Text(title, part("-title", {.min_width = 0.f, .grow = 1.f, .shrink = 1.f})),
                                           floating_title_look()),
                                 "title"));
        if (!props.close.empty()) {
            // The button shows a multiplication sign and is named by its hidden Close Text.
            auto close = std::make_shared<detail::ElementData>();
            close->props = part(
                "-close",
                {.direction = FlexDirection::row, .justify = Justify::center, .align = Align::center, .shrink = 0.f});
            close->part = "close";
            close->look = toast_dismiss_look();
            close->action = props.close;
            close->children.push_back(Text("\xc3\x97", {.source = source})); // U+00D7
            close->children.push_back(Text("Close", part("-close-label", {.display = Display::none})));
            close->properties[std::string(property_names::labelled_by)] = NodeReference{id + "-close-label"};
            header.push_back(Element(std::move(close)));
        }
        data->children.push_back(
            L::part(L::looked(Row(std::move(header), part("-header", {.align = Align::center, .shrink = 0.f})),
                              floating_header_look()),
                    "header"));
        data->children.push_back(L::part(
            L::looked(
                Column(panel_children,
                       part("-body", {.overflow = Overflow::scroll, .min_height = 0.f, .grow = 1.f, .shrink = 1.f})),
                floating_body_look()),
            "body"));
        data->props = std::move(props.node);
        auto& style = data->props.style;
        style.direction = FlexDirection::column;
        if (!style.overflow) style.overflow = Overflow::clip;
        if (!props.open) style.display = Display::none;
        data->look = floating_panel_look();
        data->defaults = StyleDeclarations{.max_width = 360.f};
        data->owns_parts = true;
        data->floating_close = std::move(props.close);
        data->properties[std::string(property_names::portal)] = true;
        data->properties[std::string(property_names::floating)] = true;
        data->properties[std::string(property_names::labelled_by)] = NodeReference{id + "-title"};
        if (presenting.places) {
            const auto& places = presenting.runtime.snapshot(*presenting.places);
            if (const auto place = places.find(id); place != places.end()) {
                data->properties[std::string(property_names::floating_x)] = static_cast<double>(place->second.x);
                data->properties[std::string(property_names::floating_y)] = static_cast<double>(place->second.y);
            }
        }
        return Element(std::move(data));
    });
}
Element CommandPalette(Value<std::string> title, Value<TextEditState> query, std::string query_action,
                       std::vector<CommandPaletteItem> items, std::optional<std::string> active,
                       CommandPaletteProps props) {
    const auto again = detail::again(props, [=](CommandPaletteProps p) {
        return CommandPalette(title, query, query_action, items, active, std::move(p));
    });
    const auto prefix = props.node.id.value_or("");
    const auto source = props.node.source;
    std::vector<ListItem> rows;
    rows.reserve(std::min(items.size(), max_document_nodes + 1));
    for (const auto& item : items) {
        if (rows.size() > max_document_nodes) break;
        rows.push_back({.key = item.key,
                        .label = item.label,
                        .action = item.action,
                        .disabled = item.disabled,
                        .arguments = item.arguments});
    }
    const bool empty = items.empty();
    auto list = ListView(props.list_label, active, std::move(rows),
                         {.node = {.id = prefix + "-list",
                                   .style = {.max_height = props.list_height, .gap = 2.f, .shrink = 1.f},
                                   .source = source}});
    // Rows keep their ListView roles, actions and names; they take no focus, no divider between them, and gain the
    // category and shortcut parts.
    auto collection = std::make_shared<detail::ElementData>(*list.data_);
    if (!collection->children.empty()) {
        auto heading = std::make_shared<detail::ElementData>(*collection->children.front().data_);
        heading->props.style.display = Display::none;
        collection->children.front() = Element(std::move(heading));
    }
    for (std::size_t i = 0; i < items.size() && i + 1 < collection->children.size(); ++i) {
        const auto& item = items[i];
        auto row = std::make_shared<detail::ElementData>(*collection->children[i + 1].data_);
        row->properties["focusable"] = false;
        row->look = detail::selectable_row_look();
        auto label = row->children.back();
        row->children.clear();
        if (!item.category.empty())
            row->children.push_back(detail::Lowerer::looked(
                Text(item.category + ":", {.id = prefix + "-list-category-" + item.key, .source = source}),
                muted_look()));
        row->children.push_back(std::move(label));
        if (!item.shortcut.empty()) {
            row->children.push_back(Spacer({.source = source}));
            row->children.push_back(
                detail::Lowerer::looked(Text(item.shortcut, {.id = prefix + "-list-shortcut-" + item.key,
                                                             .style = {.text = {.size = 12.f}},
                                                             .source = source}),
                                        muted_look()));
        }
        auto generated = row->props.style;
        generated.align = Align::center;
        generated.padding = Edges{4, 8, 4, 8};
        generated.gap = 6.f;
        if (active == item.key) {
            auto style = props.active;
            if (!style.direction) style.direction = generated.direction;
            if (!style.align) style.align = generated.align;
            if (!style.padding) style.padding = generated.padding;
            if (!style.gap) style.gap = generated.gap;
            generated = std::move(style);
        }
        row->props.style = std::move(generated);
        collection->children[i + 1] = Element(std::move(row));
    }
    if (!props.search.id) props.search.id = prefix + "-search";
    if (!props.search.source) props.search.source = source;
    std::vector<Element> content{
        Text(title, {.id = prefix + "-title", .style = {.display = Display::none}, .source = source}),
        SearchBox(title, std::move(query), std::move(query_action),
                  {.node = std::move(props.search), .placeholder = std::move(props.placeholder)}),
        Element(std::move(collection))};
    if (empty)
        content.push_back(detail::Lowerer::looked(
            Text(std::move(props.empty), {.id = prefix + "-empty", .source = source}), muted_look()));
    if (!props.detail.empty())
        content.push_back(detail::Lowerer::looked(
            Text(std::move(props.detail),
                 {.id = prefix + "-detail", .style = {.text = {.size = 12.f}}, .source = source}),
            muted_look()));
    if (!props.panel.id) props.panel.id = prefix + "-panel";
    if (!props.panel.source) props.panel.source = source;
    auto& style = props.panel.style;
    if (!style.width) style.width = Dimension::points(480);
    if (!style.max_width) style.max_width = 480.f;
    if (!style.stack_horizontal) style.stack_horizontal = Align::center;
    if (!style.stack_vertical) style.stack_vertical = Align::start;
    if (!style.overflow) style.overflow = Overflow::scroll;
    if (!style.padding) style.padding = Edges{8, 8, 8, 8};
    if (!style.gap) style.gap = 6.f;
    if (!props.node.style.padding) props.node.style.padding = Edges{24, 6, 6, 6};
    auto layer = Modal({detail::Lowerer::looked(Column(std::move(content), std::move(props.panel)), panel_look())},
                       {.node = std::move(props.node), .open = props.open});
    auto data = std::make_shared<detail::ElementData>(*layer.data_);
    if (prefix.empty())
        data->diagnostics.push_back(
            {"palette_id", Severity::error, {}, "Give the CommandPalette a stable nonempty author ID."});
    if (props.actions.close.empty() != props.actions.active.empty())
        data->diagnostics.push_back({"palette_actions",
                                     Severity::error,
                                     {},
                                     "Give the CommandPalette both a close and an active action, or neither."});
    else if (!props.actions.close.empty())
        data->palette = std::move(props.actions);
    data->properties["labelled_by"] = NodeReference{prefix + "-title"};
    return detail::Lowerer::attach(again, Element(std::move(data)));
}
// A decorative icon: a fixed 16-unit Box that paints the markup with its inherited color.
Element detail::Lowerer::icon_box(std::string svg, std::optional<std::string> id,
                                  const std::optional<SourceLocation>& source) {
    auto data = std::make_shared<detail::ElementData>();
    data->props = {.id = std::move(id),
                   .style = {.width = Dimension::points(16), .height = Dimension::points(16), .shrink = 0.f},
                   .source = source};
    data->properties[std::string(property_names::vector_image)] = std::move(svg);
    return Element(std::move(data));
}

Element Icon(std::string svg, IconProps props) {
    // The size is a widget default, below the sheet's rules, unlike that of an icon a control generates.
    static const auto look = std::make_shared<const WidgetLook>(
        WidgetLook{.declarations = {.width = Dimension::points(16), .height = Dimension::points(16), .shrink = 0.f}});
    const auto again = detail::again(props, [=](IconProps p) { return Icon(svg, std::move(p)); });
    auto data = std::make_shared<detail::ElementData>();
    data->props = std::move(props.node);
    data->look = look;
    if (!svg.empty()) data->properties[std::string(property_names::vector_image)] = std::move(svg);
    if (props.accessible_name) detail::Lowerer::name_control(*data, std::string(), std::move(props.accessible_name));
    return detail::Lowerer::attach(again, Element(std::move(data)));
}

namespace {
// Disclosure marks in a 16-unit box, painted in the box's text color: filled triangles for tree branches and
// stroked chevrons for sections and choice lists.
constexpr const char* triangle_right_svg =
    R"(<svg viewBox="0 0 16 16"><path d="M6 4.5 10.5 8 6 11.5Z" fill="currentColor"/></svg>)";
constexpr const char* triangle_down_svg =
    R"(<svg viewBox="0 0 16 16"><path d="M4.5 6 8 10.5 11.5 6Z" fill="currentColor"/></svg>)";
constexpr const char* chevron_svgs[] = {
    R"(<svg viewBox="0 0 16 16" fill="none" stroke="currentColor" stroke-width="1.5" stroke-linecap="round" )"
    R"(stroke-linejoin="round"><path d="M6 4 10 8 6 12"/></svg>)",
    R"(<svg viewBox="0 0 16 16" fill="none" stroke="currentColor" stroke-width="1.5" stroke-linecap="round" )"
    R"(stroke-linejoin="round"><path d="M4 6 8 10 12 6"/></svg>)",
    R"(<svg viewBox="0 0 16 16" fill="none" stroke="currentColor" stroke-width="1.5" stroke-linecap="round" )"
    R"(stroke-linejoin="round"><path d="M4 10 8 6 12 10"/></svg>)",
};
} // namespace

Element detail::Lowerer::chevron(Chevron direction, std::optional<std::string> id,
                                 const std::optional<SourceLocation>& source) {
    auto icon = icon_box(chevron_svgs[static_cast<std::size_t>(direction)], std::move(id), source);
    std::const_pointer_cast<ElementData>(icon.data_)->look = disclosure_look();
    return icon;
}

namespace {
// A choice list's check mark in a 16-unit box, painted in the box's text color.
constexpr const char* choice_check_svg =
    R"(<svg viewBox="0 0 16 16" fill="none" stroke="currentColor" stroke-width="1.75" stroke-linecap="round" )"
    R"(stroke-linejoin="round"><path d="M3.5 8.5 6.5 11.5 12.5 4.5"/></svg>)";
// The chosen one of a menu's radio items.
constexpr const char* choice_dot_svg =
    R"(<svg viewBox="0 0 16 16" fill="currentColor"><circle cx="8" cy="8" r="3"/></svg>)";
} // namespace

Element detail::Lowerer::choice_check(bool chosen, const std::optional<SourceLocation>& source, bool dot) {
    auto check =
        chosen ? icon_box(dot ? choice_dot_svg : choice_check_svg, std::nullopt, source)
               : Column({}, {.style = {.width = Dimension::points(16), .height = Dimension::points(16), .shrink = 0.f},
                             .source = source});
    std::const_pointer_cast<ElementData>(check.data_)->look = choice_check_look();
    return check;
}

std::shared_ptr<detail::ElementData> detail::Lowerer::disclosure_toggle(const std::string& prefix,
                                                                        const std::string& key, bool expanded,
                                                                        std::string action,
                                                                        const std::optional<SourceLocation>& source) {
    auto toggle = std::make_shared<ElementData>();
    toggle->props = {
        .id = prefix + "-toggle-" + key,
        .style = {.justify = Justify::center, .align = Align::center, .width = Dimension::points(16), .shrink = 0.f},
        .source = source};
    toggle->action = std::move(action);
    // The row takes focus and the arrow keys; the disclosure is for the pointer.
    toggle->properties["focusable"] = false;
    toggle->properties["labelled_by"] = NodeReference{prefix + "-disclosure-" + key};
    auto icon = icon_box(expanded ? triangle_down_svg : triangle_right_svg, std::nullopt, source);
    std::const_pointer_cast<ElementData>(icon.data_)->look = disclosure_look();
    toggle->children.push_back(std::move(icon));
    toggle->children.push_back(
        Text(expanded ? "Collapse" : "Expand",
             {.id = prefix + "-disclosure-" + key, .style = {.display = Display::none}, .source = source}));
    return toggle;
}

namespace {
// A theme binding of `property` to the token, falling back to its default value.
ThemeBinding token_binding(std::string property, WidgetToken token) {
    return {std::move(property), token_reference(token)};
}
StyleStates hovered() { return {.hover = true}; }
// A focus ring: a 2-unit outline in the focus color `offset` units outside the box, which takes no layout space, so
// focus moves nothing. A part shows its parent's or owner's focus by `subject`.
WidgetStateLook focus_ring(float offset = 1, StateSubject subject = StateSubject::self) {
    return {{.focus = true},
            {.outline = std::optional<Outline>{Outline{.width = 2, .offset = offset}}},
            {token_binding("outline/color", WidgetToken::focus)},
            subject};
}
} // namespace

const std::shared_ptr<const WidgetLook>& detail::focus_ring_look() {
    static const auto look = std::make_shared<const WidgetLook>(WidgetLook{.states = {focus_ring()}});
    return look;
}

std::shared_ptr<const WidgetLook> detail::button_look() {
    // A control fill inside a subtle 1-unit border, at least the control height with its content centered, the body
    // text color and the ui font role's size and weight, and the control radius, padding and gap; hover and press
    // change the fill, focus the border color and draws the focus ring, and disabled the text color, so no state moves the label.
    static const auto look = std::make_shared<const WidgetLook>(WidgetLook{
        .declarations = {.justify = Justify::center, .align = Align::center, .border = Edges{1, 1, 1, 1}},
        .variables = {token_binding("padding", WidgetToken::control_padding),
                      token_binding("min_height", WidgetToken::control_height),
                      token_binding("gap", WidgetToken::control_gap),
                      token_binding("corner_radius", WidgetToken::control_radius),
                      token_binding("background", WidgetToken::control),
                      token_binding("border_color", WidgetToken::border),
                      token_binding("color", WidgetToken::text),
                      {"text/size", font_role_size_reference(FontRole::ui)},
                      {"text/weight", font_role_weight_reference(FontRole::ui)}},
        .states = {
            {hovered(), {}, {token_binding("background", WidgetToken::control_hover)}},
            {{.active = true}, {}, {token_binding("background", WidgetToken::control_pressed)}},
            {{.focus = true},
             {.outline = std::optional<Outline>{Outline{.width = 2, .offset = 1}}},
             {token_binding("border_color", WidgetToken::focus), token_binding("outline/color", WidgetToken::focus)}},
            {{.disabled = true}, {}, {token_binding("color", WidgetToken::text_disabled)}}}});
    return look;
}

// A Menu item: control_radius corners that fill with control_hover under the pointer or while focused, and
// control_pressed while pressed; a disabled item's label is text_disabled.
std::shared_ptr<const WidgetLook> detail::menu_item_look() {
    static const auto look = std::make_shared<const WidgetLook>(
        WidgetLook{.variables = {token_binding("corner_radius", WidgetToken::control_radius)},
                   .states = {{hovered(), {}, {token_binding("background", WidgetToken::control_hover)}},
                              {{.focus = true}, {}, {token_binding("background", WidgetToken::control_hover)}},
                              {{.active = true}, {}, {token_binding("background", WidgetToken::control_pressed)}},
                              {{.disabled = true}, {}, {token_binding("color", WidgetToken::text_disabled)}}}});
    return look;
}

// A row of a collection or table. Under the pointer it fills with `control`, quieter than a control's hover; a
// selectable row then fills with `selection`, which a hovered selected row keeps, and shows the focus ring at its
// edge; a disabled row's text is `text_disabled`. A divided row draws a 1-unit `border` line along its bottom, the
// same in every state, so selection moves nothing; a striped row fills with `canvas` at rest.
std::shared_ptr<const WidgetLook> detail::row_look(bool selectable, bool divided, bool striped) {
    static const auto looks = [] {
        std::array<std::shared_ptr<const WidgetLook>, 8> made;
        for (std::size_t i = 0; i < made.size(); ++i) {
            const bool selects = i & 1, divides = i & 2, stripes = i & 4;
            WidgetLook look;
            if (divides) {
                look.declarations.border = Edges{0, 0, 1, 0};
                look.variables.push_back(token_binding("border_color", WidgetToken::border));
            }
            if (stripes) look.variables.push_back(token_binding("background", WidgetToken::canvas));
            look.states.push_back({hovered(), {}, {token_binding("background", WidgetToken::control)}});
            if (selects) {
                look.states.push_back({{.selected = true}, {}, {token_binding("background", WidgetToken::selection)}});
                look.states.push_back(focus_ring(0));
            }
            look.states.push_back({{.disabled = true}, {}, {token_binding("color", WidgetToken::text_disabled)}});
            made[i] = std::make_shared<const WidgetLook>(std::move(look));
        }
        return made;
    }();
    return looks[(selectable ? 1 : 0) | (divided ? 2 : 0) | (striped ? 4 : 0)];
}

std::shared_ptr<const WidgetLook> detail::selectable_row_look() { return row_look(true, false); }

std::shared_ptr<const WidgetLook> detail::disclosure_look() {
    static const auto look = std::make_shared<const WidgetLook>(
        WidgetLook{.variables = {token_binding("color", WidgetToken::text_secondary)},
                   .states = {{{.disabled = true}, {}, {token_binding("color", WidgetToken::text_disabled)}}}});
    return look;
}

std::shared_ptr<const WidgetLook> detail::choice_check_look() {
    static const auto look = std::make_shared<const WidgetLook>(
        WidgetLook{.variables = {token_binding("color", WidgetToken::accent)},
                   .states = {{{.disabled = true}, {}, {token_binding("color", WidgetToken::text_disabled)}}}});
    return look;
}

// A table's header row: a 1-unit `border` line under the column headers.
std::shared_ptr<const WidgetLook> detail::table_header_row_look() {
    static const auto look = std::make_shared<const WidgetLook>(
        WidgetLook{.declarations = {.border = Edges{0, 0, 1, 0}},
                   .variables = {token_binding("border_color", WidgetToken::border)}});
    return look;
}

// A column header: `text_secondary` text at weight 600, on no fill, so weight and color set it apart from the body.
std::shared_ptr<const WidgetLook> detail::table_header_look() {
    static const auto look = std::make_shared<const WidgetLook>(
        WidgetLook{.declarations = {.text = {.weight = std::uint16_t{600}}},
                   .variables = {token_binding("color", WidgetToken::text_secondary)}});
    return look;
}

// A column's resize handle: a `border` line along the header's right, wider and in `border_strong` under the pointer, in
// `focus` when focused and in `accent` while dragged.
std::shared_ptr<const WidgetLook> detail::column_handle_look() {
    const auto wide = [](StyleStates states, WidgetToken token) {
        return WidgetStateLook{states, {.border = Edges{0, 2, 0, 0}}, {token_binding("border_color", token)}};
    };
    static const auto look = std::make_shared<const WidgetLook>(
        WidgetLook{.declarations = {.border = Edges{0, 1, 0, 0}},
                   .variables = {token_binding("border_color", WidgetToken::border)},
                   .states = {wide(hovered(), WidgetToken::border_strong), wide({.focus = true}, WidgetToken::focus),
                              wide({.active = true}, WidgetToken::accent)}});
    return look;
}

Element detail::Lowerer::button(Value<std::string> label, std::string action, CommandArguments arguments,
                                ButtonProps props, bool look) {
    const auto again = detail::again(
        props, [=](ButtonProps p) { return Lowerer::button(label, action, arguments, std::move(p), look); });
    auto data = std::make_shared<detail::ElementData>();
    data->props = std::move(props.node);
    if (look) data->look = button_look();
    data->disabled = std::move(props.disabled);
    data->action = std::move(action);
    data->arguments = std::move(arguments);
    if (!data->arguments.empty() && (!data->props.id || data->props.id->empty()))
        data->diagnostics.push_back({"button_id",
                                     Severity::error,
                                     {},
                                     "Give a Button that requests its command with arguments a stable nonempty "
                                     "author ID, which records them."});
    if (!props.icon.empty()) {
        auto& style = data->props.style;
        if (!style.direction) style.direction = FlexDirection::row;
        if (!style.align) style.align = Align::center;
        // The Button look's control gap separates the icon from the label; a plain Button lowered without it
        // keeps a fixed one.
        if (!look && !style.gap) style.gap = 6.f;
        auto id = data->props.id ? std::optional(*data->props.id + "-icon") : std::nullopt;
        data->children.push_back(detail::Lowerer::part(
            detail::Lowerer::icon_box(std::move(props.icon), std::move(id), data->props.source), "icon"));
    }
    // The icon and the label are the Button's parts, which a style's `part icon` and `part label` blocks style.
    data->owns_parts = true;
    if (const auto* shown = std::get_if<std::string>(&label.value_); !shown || !shown->empty())
        data->children.push_back(detail::Lowerer::part(Text(label, {.source = data->props.source}), "label"));
    // A disclosure toggle or an inline option, which has no look of its own, is named by the widget it belongs to.
    if (look) name_control(*data, label, std::move(props.accessible_name));
    return detail::Lowerer::attach(again, Element(std::move(data)));
}
Element Button(Value<std::string> label, const CommandHandle& command, ButtonProps props) {
    return detail::Lowerer::button(std::move(label), command.id(), command.arguments(), std::move(props));
}
Element Button(Value<std::string> label, std::string action, ButtonProps props) {
    return detail::Lowerer::button(std::move(label), std::move(action), {}, std::move(props));
}
namespace {
// A Checkbox or radio marker: a 16-unit box with a 1-unit border_strong edge on the surface, whose markup (a check
// mark or a dot) paints in its text color, transparent until its owner is selected. A checked Checkbox fills with
// accent and paints the check in on_accent; a selected radio keeps the surface and paints an accent edge and dot. The
// owner's hover strengthens the edge and its focus gives the focus color and the focus ring; disabled halves the
// opacity, so the checked state stays visible.
WidgetLook toggle_marker_look(bool radio) {
    std::vector<ThemeBinding> selected{token_binding("border_color", WidgetToken::accent)};
    if (radio) {
        selected.push_back(token_binding("color", WidgetToken::accent));
    } else {
        selected.push_back(token_binding("background", WidgetToken::accent));
        selected.push_back(token_binding("color", WidgetToken::on_accent));
    }
    return WidgetLook{
        .declarations = {.width = Dimension::points(16),
                         .height = Dimension::points(16),
                         .border = Edges{1, 1, 1, 1},
                         .shrink = 0.f,
                         .corner_radius = radio ? 8.f : 4.f,
                         .color = Color{0, 0, 0, 0}},
        .variables = {token_binding("background", WidgetToken::surface),
                      token_binding("border_color", WidgetToken::border_strong)},
        .states = {
            {hovered(), {}, {token_binding("border_color", WidgetToken::text_muted)}, StateSubject::parent},
            {{.selected = true}, {}, std::move(selected)},
            {{.focus = true},
             {.outline = std::optional<Outline>{Outline{.width = 2, .offset = 1}}},
             {token_binding("border_color", WidgetToken::focus), token_binding("outline/color", WidgetToken::focus)},
             StateSubject::parent},
            {{.disabled = true}, {.opacity = .5f}, {}}}};
}
// A toggle owner or radio option, whose marker or track shows its focus: no focus ring of its own.
std::shared_ptr<const WidgetLook> toggle_owner_look() {
    static const auto look = std::make_shared<const WidgetLook>();
    return look;
}
std::shared_ptr<const WidgetLook> checkbox_marker_look() {
    static const auto look = std::make_shared<const WidgetLook>(toggle_marker_look(false));
    return look;
}
std::shared_ptr<const WidgetLook> radio_marker_look() {
    static const auto look = std::make_shared<const WidgetLook>(toggle_marker_look(true));
    return look;
}
// A Switch track: border_strong while off and accent while on, with the focus ring while its owner has focus;
// disabled halves the opacity. Its thumb is a knob disc, light in both palettes.
std::shared_ptr<const WidgetLook> switch_track_look() {
    static const auto look = std::make_shared<const WidgetLook>(
        WidgetLook{.variables = {token_binding("background", WidgetToken::border_strong)},
                   .states = {{{.selected = true}, {}, {token_binding("background", WidgetToken::accent)}},
                              focus_ring(1, StateSubject::parent),
                              {{.disabled = true}, {.opacity = .5f}, {}}}});
    return look;
}
std::shared_ptr<const WidgetLook> switch_thumb_look() {
    static const auto look =
        std::make_shared<const WidgetLook>(WidgetLook{.variables = {token_binding("background", WidgetToken::knob)}});
    return look;
}
// The check mark and dot, drawn in the marker's 14-unit content box.
constexpr const char* check_mark_svg =
    R"(<svg viewBox="0 0 14 14" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" )"
    R"(stroke-linejoin="round"><path d="M3.5 7.2 6 9.7 10.5 4.3"/></svg>)";
constexpr const char* radio_dot_svg =
    R"(<svg viewBox="0 0 14 14"><circle cx="7" cy="7" r="3.5" fill="currentColor"/></svg>)";
// Shared Checkbox/Switch owner: a focusable row named by its generated <id>-label Text.
std::shared_ptr<detail::ElementData> toggle_owner(const char* role, const char* name, Value<bool> checked,
                                                  std::string action, CheckboxProps& props) {
    auto data = std::make_shared<detail::ElementData>();
    const auto prefix = props.node.id.value_or("");
    if (prefix.empty())
        data->diagnostics.push_back({std::string(role) + "_id",
                                     Severity::error,
                                     {},
                                     std::string("Give the ") + name + " a stable nonempty author ID."});
    data->props = std::move(props.node);
    data->props.style.direction = FlexDirection::row;
    if (!data->props.style.gap) data->props.style.gap = 8.f;
    if (!data->props.style.align) data->props.style.align = Align::center;
    data->disabled = std::move(props.disabled);
    data->action = std::move(action);
    data->checked = std::move(checked);
    data->properties["toggle_role"] = std::string(role);
    data->look = toggle_owner_look();
    data->properties["labelled_by"] = NodeReference{prefix + "-label"};
    return data;
}
}

Element Checkbox(Value<std::string> label, Value<bool> checked, std::string action, CheckboxProps props) {
    const auto again =
        detail::again(props, [=](CheckboxProps p) { return Checkbox(label, checked, action, std::move(p)); });
    auto data = toggle_owner("checkbox", "Checkbox", std::move(checked), std::move(action), props);
    auto marker = std::make_shared<detail::ElementData>();
    marker->props = {.id = data->props.id.value_or("") + "-marker", .source = data->props.source};
    marker->properties[std::string(property_names::vector_image)] = std::string(check_mark_svg);
    marker->look = checkbox_marker_look();
    marker->part = "marker";
    data->owns_parts = true;
    data->children.push_back(Element(std::move(marker)));
    data->children.push_back(detail::Lowerer::part(
        Text(label, {.id = data->props.id.value_or("") + "-label", .source = data->props.source}), "label"));
    detail::Lowerer::name_control(*data, label, std::move(props.accessible_name));
    return detail::Lowerer::attach(again, Element(std::move(data)));
}

Result<std::string> detail::state_action(const std::string& path) {
    constexpr std::string_view root = "/reactive/root/values/";
    const auto fail = [](std::string code, std::string message) -> Result<std::string> {
        return {std::nullopt, {{std::move(code), Severity::error, {}, std::move(message)}}};
    };
    // A state of a component instance: its Scope's owner, named by a serial and the instance's path.
    constexpr std::string_view scope = "/reactive/root/owners/scope:";
    std::string local;
    std::string_view name;
    if (path.starts_with(scope)) {
        const auto values = path.rfind("/values/");
        const auto start = path.find(':', scope.size()) + 1;
        name = std::string_view(path).substr(values + 8);
        // One command ID segment for the instance: every byte but a lower-case letter or digit is written as `_xx`.
        constexpr std::string_view digits = "0123456789abcdef";
        std::uint64_t hash = 14695981039346656037ull;
        local = "i";
        for (auto i = start; i < values; ++i) {
            const auto c = path[i];
            hash = (hash ^ static_cast<unsigned char>(c)) * 1099511628211ull;
            if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'))
                local += c;
            else
                (((local += '_') += digits[static_cast<unsigned char>(c) >> 4]) +=
                 digits[static_cast<unsigned char>(c) & 15]);
        }
        // A command ID holds at most 128 bytes.
        if (local.size() + name.size() > 96) {
            local = "h";
            for (int shift = 60; shift >= 0; shift -= 4) local += digits[(hash >> shift) & 15];
        }
    } else if (path.starts_with(root)) {
        name = std::string_view(path).substr(root.size());
    } else {
        return fail("binding_state",
                    "Bind state that Runtime::state or Scope::state created, not a value of another owner.");
    }
    const std::size_t limit = local.empty() ? 122 : 100;
    const bool named = !name.empty() && name.size() <= limit && name.front() >= 'a' && name.front() <= 'z' &&
                       std::all_of(name.begin(), name.end(),
                                   [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_'; });
    if (!named)
        return fail("binding_name", "Name bound state '" + std::string(name) +
                                        "' with a lower-case letter followed by lower-case letters, digits or "
                                        "underscores, at most " +
                                        std::to_string(limit) + " bytes.");
    return {(local.empty() ? "state." : "local." + local + ".") + std::string(name), {}};
}

Element Checkbox(Value<std::string> label, Value<bool> checked, const CommandHandle& command, CheckboxProps props) {
    return detail::Lowerer::requesting(Checkbox(std::move(label), std::move(checked), command.id(), std::move(props)),
                                       command.arguments());
}

Element Checkbox(Value<std::string> label, Binding<bool> checked, CheckboxProps props) {
    return detail::Lowerer::bound(std::move(checked), std::move(props),
                                  [label](Value<bool> value, std::string action, CheckboxProps p) {
                                      return Checkbox(label, std::move(value), std::move(action), std::move(p));
                                  });
}

Element Switch(Value<std::string> label, Value<bool> on, std::string action, SwitchProps props) {
    const auto again = detail::again(props, [=](SwitchProps p) { return Switch(label, on, action, std::move(p)); });
    auto data = toggle_owner("switch", "Switch", std::move(on), std::move(action), props);
    const auto prefix = data->props.id.value_or("");
    StyleDeclarations track{.direction = FlexDirection::row,
                            .justify = Justify::start,
                            .align = Align::center,
                            .width = Dimension::points(32),
                            .height = Dimension::points(18),
                            .padding = Edges{3, 3, 3, 3},
                            .shrink = 0.f,
                            .corner_radius = 9.f};
    auto checked_track = track;
    checked_track.justify = Justify::end;
    // The track and thumb are parts whose look is the Switch's widget defaults, which a style's `part track` and
    // `part thumb` blocks replace, with `selected` blocks for the checked look.
    auto thumb = std::make_shared<detail::ElementData>();
    thumb->props = {.id = prefix + "-thumb", .source = data->props.source};
    thumb->defaults = StyleDeclarations{.width = Dimension::points(12),
                                        .height = Dimension::points(12),
                                        .shrink = 0.f,
                                        .background_shape = FillShape::ellipse};
    thumb->look = switch_thumb_look();
    thumb->part = "thumb";
    auto part = std::make_shared<detail::ElementData>();
    part->props = {.id = prefix + "-track", .source = data->props.source};
    part->checked_defaults = std::make_shared<const std::array<StyleDeclarations, 2>>(
        std::array<StyleDeclarations, 2>{std::move(track), std::move(checked_track)});
    part->look = switch_track_look();
    part->part = "track";
    part->children.push_back(Element(std::move(thumb)));
    data->owns_parts = true;
    data->children.push_back(Element(std::move(part)));
    data->children.push_back(
        detail::Lowerer::part(Text(label, {.id = prefix + "-label", .source = data->props.source}), "label"));
    detail::Lowerer::name_control(*data, label, std::move(props.accessible_name));
    return detail::Lowerer::attach(again, Element(std::move(data)));
}
Element Switch(Value<std::string> label, Value<bool> on, const CommandHandle& command, SwitchProps props) {
    return detail::Lowerer::requesting(Switch(std::move(label), std::move(on), command.id(), std::move(props)),
                                       command.arguments());
}
namespace {
// A text field: a surface fill inside a 1-unit border with the control radius, at least the control height and the
// control padding; hover strengthens the border and focus gives it the focus color, and disabled dims the text. No
// state moves the value. A field that is its own focus target sets the body text color; a field part matches its
// owner's hover and focus and inherits the owner's text color, so a rule on the owner still colors the value.
WidgetLook field_look(bool owner_states, Align align) {
    std::vector<ThemeBinding> variables{token_binding("padding", WidgetToken::control_padding),
                                        token_binding("min_height", WidgetToken::control_height),
                                        token_binding("corner_radius", WidgetToken::control_radius),
                                        token_binding("background", WidgetToken::surface),
                                        token_binding("border_color", WidgetToken::border)};
    if (!owner_states) variables.push_back(token_binding("color", WidgetToken::text));
    const auto subject = owner_states ? StateSubject::parent : StateSubject::self;
    return WidgetLook{.declarations = {.align = align, .border = Edges{1, 1, 1, 1}},
                      .variables = std::move(variables),
                      .states = {{hovered(), {}, {token_binding("border_color", WidgetToken::border_strong)}, subject},
                                 {{.focus = true}, {}, {token_binding("border_color", WidgetToken::focus)}, subject},
                                 {{.disabled = true}, {}, {token_binding("color", WidgetToken::text_disabled)}}}};
}
// A SearchBox or FilePathInput path field, which is its own focus target.
std::shared_ptr<const WidgetLook> own_field_look() {
    static const auto look = std::make_shared<const WidgetLook>(field_look(false, Align::center));
    return look;
}
// The <id>-field part of a TextInput or NumberInput, which shows its owner's hover and focus.
std::shared_ptr<const WidgetLook> field_part_look() {
    static const auto look = std::make_shared<const WidgetLook>(field_look(true, Align::center));
    return look;
}
// A TextEditor's <id>-field part, its lines from the top.
std::shared_ptr<const WidgetLook> editor_field_look() {
    static const auto look = std::make_shared<const WidgetLook>(field_look(true, Align::start));
    return look;
}
// A TextInput's or TextEditor's label above its field.
std::shared_ptr<const WidgetLook> edit_column_look() {
    static const auto look =
        std::make_shared<const WidgetLook>(WidgetLook{.variables = {token_binding("gap", WidgetToken::gap_small)}});
    return look;
}
// A card that floats over the content: a surface fill inside a 1-unit border with surface_radius corners, body text
// and a soft shadow.
WidgetLook floating_card(Edges padding, WidgetToken radius) {
    return WidgetLook{.declarations = {.border = Edges{1, 1, 1, 1}, .padding = padding},
                      .variables = {token_binding("background", WidgetToken::surface),
                                    token_binding("box_shadow", WidgetToken::elevation_floating),
                                    token_binding("border_color", WidgetToken::border),
                                    token_binding("corner_radius", radius), token_binding("color", WidgetToken::text)}};
}
// A Popup, and so a Menu or a choice list: the floating card with 4 units of padding.
std::shared_ptr<const WidgetLook> popup_surface_look() {
    static const auto look =
        std::make_shared<const WidgetLook>(floating_card(Edges{4, 4, 4, 4}, WidgetToken::surface_radius));
    return look;
}
// A Tooltip: the floating card with control_radius corners, 4 by 8 units of padding and the caption role's text. One the
// runtime facade shows is not laid out until it is open.
std::shared_ptr<const WidgetLook> tooltip_look(bool routed) {
    static const auto make = [](bool hidden) {
        auto result = floating_card(Edges{4, 8, 4, 8}, WidgetToken::control_radius);
        result.variables.push_back({"text/size", font_role_size_reference(FontRole::caption)});
        result.variables.push_back({"text/weight", font_role_weight_reference(FontRole::caption)});
        if (hidden) {
            result.declarations.display = Display::none;
            result.states.push_back({.states = {.open = true}, .declarations = {.display = Display::flex}});
        }
        return std::make_shared<const WidgetLook>(std::move(result));
    };
    static const auto controlled = make(false), hidden = make(true);
    return routed ? hidden : controlled;
}
// A CommandPalette's panel: the floating card without padding of its own.
std::shared_ptr<const WidgetLook> panel_look() {
    static const auto look = std::make_shared<const WidgetLook>(floating_card(Edges{}, WidgetToken::surface_radius));
    return look;
}
// A Dialog's panel: the floating card with surface_padding, and the group gap between its title and content.
std::shared_ptr<const WidgetLook> dialog_panel_look() {
    static const auto look = [] {
        auto result = floating_card(Edges{}, WidgetToken::surface_radius);
        result.variables.push_back(token_binding("padding", WidgetToken::surface_padding));
        result.variables.push_back(token_binding("gap", WidgetToken::gap));
        return std::make_shared<const WidgetLook>(std::move(result));
    }();
    return look;
}
// A FloatingPanel: the floating card without padding of its own.
std::shared_ptr<const WidgetLook> floating_panel_look() { return panel_look(); }
// Its header: 8 units of padding, 16 before its title as the body has, the group gap between its title and close button, and a divider under
// it.
std::shared_ptr<const WidgetLook> floating_header_look() {
    static const auto look = std::make_shared<const WidgetLook>(WidgetLook{
        .declarations = {.border = Edges{0, 0, 1, 0}, .padding = Edges{8, 8, 8, 16}},
        .variables = {token_binding("gap", WidgetToken::gap), token_binding("border_color", WidgetToken::border)}});
    return look;
}
// Its title: semibold body text.
std::shared_ptr<const WidgetLook> floating_title_look() {
    static const auto look = std::make_shared<const WidgetLook>(WidgetLook{.declarations = {.text = {.weight = 600}}});
    return look;
}
// Its body: surface_padding around the content and the group gap within it.
std::shared_ptr<const WidgetLook> floating_body_look() {
    static const auto look = std::make_shared<const WidgetLook>(WidgetLook{
        .variables = {token_binding("padding", WidgetToken::surface_padding), token_binding("gap", WidgetToken::gap)}});
    return look;
}
// A Dialog's title: the heading role's text size and weight.
std::shared_ptr<const WidgetLook> dialog_title_look() {
    static const auto look = std::make_shared<const WidgetLook>(
        WidgetLook{.variables = {{"text/size", font_role_size_reference(FontRole::heading)},
                                 {"text/weight", font_role_weight_reference(FontRole::heading)}}});
    return look;
}
// A Surface: a surface fill with surface_radius corners, surface_padding, the group gap and body text; a Card adds
// a 1-unit border in border.
WidgetLook surface(bool bordered) {
    WidgetLook result{.variables = {token_binding("background", WidgetToken::surface),
                                    token_binding("corner_radius", WidgetToken::surface_radius),
                                    token_binding("padding", WidgetToken::surface_padding),
                                    token_binding("gap", WidgetToken::gap), token_binding("color", WidgetToken::text)}};
    if (bordered) {
        result.declarations.border = Edges{1, 1, 1, 1};
        result.variables.push_back(token_binding("border_color", WidgetToken::border));
    }
    return result;
}
std::shared_ptr<const WidgetLook> surface_look() {
    static const auto look = std::make_shared<const WidgetLook>(surface(false));
    return look;
}
std::shared_ptr<const WidgetLook> card_look() {
    static const auto look = std::make_shared<const WidgetLook>(surface(true));
    return look;
}
// A MenuBar trigger: control_hover under the pointer and while its menu is open, control_pressed while pressed,
// text_disabled while disabled, and the focus ring.
std::shared_ptr<const WidgetLook> menu_trigger_look(bool open) {
    const auto make = [](bool shown) {
        WidgetLook result{
            .states = {{hovered(), {}, {token_binding("background", WidgetToken::control_hover)}},
                       {{.active = true}, {}, {token_binding("background", WidgetToken::control_pressed)}},
                       {{.disabled = true}, {}, {token_binding("color", WidgetToken::text_disabled)}},
                       focus_ring()}};
        if (shown) result.variables.push_back(token_binding("background", WidgetToken::control_hover));
        return std::make_shared<const WidgetLook>(std::move(result));
    };
    static const auto closed = make(false), opened = make(true);
    return open ? opened : closed;
}
// A separator line, in border.
std::shared_ptr<const WidgetLook> separator_look() {
    static const auto look =
        std::make_shared<const WidgetLook>(WidgetLook{.variables = {token_binding("background", WidgetToken::border)}});
    return look;
}
// Supporting text, such as a palette's categories, shortcuts and empty message, in text_muted.
std::shared_ptr<const WidgetLook> muted_look() {
    static const auto look =
        std::make_shared<const WidgetLook>(WidgetLook{.variables = {token_binding("color", WidgetToken::text_muted)}});
    return look;
}
// The shortcut that ends a menu item's row, muted, and disabled with its row.
std::shared_ptr<const WidgetLook> shortcut_look() {
    static const auto look = std::make_shared<const WidgetLook>(
        WidgetLook{.variables = {token_binding("color", WidgetToken::text_muted)},
                   .states = {{{.disabled = true}, {}, {token_binding("color", WidgetToken::text_disabled)}}}});
    return look;
}
// The muted hint a text field shows while it is empty.
std::shared_ptr<const WidgetLook> placeholder_look() {
    static const auto look =
        std::make_shared<const WidgetLook>(WidgetLook{.variables = {token_binding("color", WidgetToken::text_muted)}});
    return look;
}
// Shared TextInput/NumberInput owner: a focusable Box named by its generated <id>-label
// Text whose semantic edit_value is the presented text.
std::shared_ptr<detail::ElementData> edit_owner(const char* role, const char* name, const Value<TextEditState>& value,
                                                std::string action, Props node, Value<bool> disabled) {
    auto data = std::make_shared<detail::ElementData>();
    if (node.id.value_or("").empty())
        data->diagnostics.push_back({std::string(role) + "_id",
                                     Severity::error,
                                     {},
                                     std::string("Give the ") + name + " a stable nonempty author ID."});
    data->props = std::move(node);
    data->disabled = std::move(disabled);
    data->action = std::move(action);
    data->editing = value;
    data->edit_part = detail::ElementData::EditPart::owner;
    data->properties["edit_role"] = std::string(role);
    data->properties["labelled_by"] = NodeReference{data->props.id.value_or("") + "-label"};
    return data;
}
std::shared_ptr<detail::ElementData> edit_part_text(const Value<TextEditState>& value,
                                                    detail::ElementData::EditPart part, std::optional<std::string> id,
                                                    const std::optional<SourceLocation>& source,
                                                    TextLines lines = TextLines::single) {
    auto child = std::make_shared<detail::ElementData>();
    child->kind = NodeKind::text;
    child->props.id = std::move(id);
    child->props.source = source;
    child->editing = value;
    child->edit_part = part;
    child->edit_lines = lines;
    return child;
}
} // namespace

// A labelled column of <id>-label, <id>-value and the unnamed selection Text.
void detail::Lowerer::add_edit_column_parts(ElementData& owner, Value<std::string> label,
                                            const Value<TextEditState>& value, TextLines lines,
                                            bool show_selection_details, std::optional<float> max_field_height) {
    owner.props.style.direction = FlexDirection::column;
    owner.owns_parts = true;
    owner.look = edit_column_look();
    const auto prefix = owner.props.id.value_or("");
    const auto& source = owner.props.source;
    owner.children.push_back(part(Text(std::move(label), {.id = prefix + "-label", .source = source}), "label"));
    auto text = edit_part_text(value, ElementData::EditPart::value, prefix + "-value", source, lines);
    text->props.style.grow = 1.f;
    text->props.style.shrink = 1.f;
    text->part = "value";
    Props field{.id = prefix + "-field", .source = source};
    if (max_field_height) {
        if (!std::isfinite(*max_field_height) || *max_field_height <= 0)
            owner.diagnostics.push_back(
                {"text_editor_height", Severity::error, {}, "Give max_field_height a positive number of units."});
        field.style.overflow = Overflow::scroll;
        field.style.max_height = max_field_height;
    }
    // The value sits in a bordered <id>-field part that shows the owner's hover and focus.
    owner.children.push_back(looked(part(Row({Element(std::move(text))}, std::move(field)), "field"),
                                    lines == TextLines::multiple ? editor_field_look() : field_part_look()));
    if (show_selection_details)
        owner.children.push_back(
            Element(edit_part_text(value, ElementData::EditPart::selection, std::nullopt, source, lines)));
}

void detail::Lowerer::add_number_input_parts(ElementData& owner, Value<std::string> label,
                                             const Value<TextEditState>& draft, std::optional<Overflow> overflow) {
    const auto prefix = owner.props.id.value_or("");
    const auto& source = owner.props.source;
    owner.owns_parts = true;
    owner.children.push_back(part(Text(std::move(label), {.id = prefix + "-label", .source = source}), "label"));
    auto text = edit_part_text(draft, ElementData::EditPart::value, prefix + "-value", source);
    text->part = "value";
    owner.children.push_back(
        looked(part(Row({Element(std::move(text))},
                        {.id = prefix + "-field",
                         .style = {.align = Align::center, .overflow = overflow, .grow = 1.f, .shrink = 1.f},
                         .source = source}),
                    "field"),
               field_part_look()));
}

Element Switch(Value<std::string> label, Binding<bool> on, SwitchProps props) {
    return detail::Lowerer::bound(std::move(on), std::move(props),
                                  [label](Value<bool> value, std::string action, SwitchProps p) {
                                      return Switch(label, std::move(value), std::move(action), std::move(p));
                                  });
}

Element TextInput(Value<std::string> label, Value<TextEditState> value, std::string action, TextInputProps props) {
    const auto again =
        detail::again(props, [=](TextInputProps p) { return TextInput(label, value, action, std::move(p)); });
    auto data = edit_owner("text_input", "TextInput", value, std::move(action), std::move(props.node),
                           std::move(props.disabled));
    detail::Lowerer::add_edit_column_parts(*data, std::move(label), value, TextLines::single,
                                           props.show_selection_details);
    return detail::Lowerer::attach(again, Element(std::move(data)));
}

Element TextEditor(Value<std::string> label, Value<TextEditState> value, std::string action, TextEditorProps props) {
    const auto again =
        detail::again(props, [=](TextEditorProps p) { return TextEditor(label, value, action, std::move(p)); });
    auto data = edit_owner("text_editor", "TextEditor", value, std::move(action), std::move(props.node),
                           std::move(props.disabled));
    detail::Lowerer::add_edit_column_parts(*data, std::move(label), value, TextLines::multiple,
                                           props.show_selection_details, props.max_field_height);
    return detail::Lowerer::attach(again, Element(std::move(data)));
}

namespace {
// Only the generated command of an input bound to its value applies its draft when focus leaves it.
void check_apply_on_blur(const NumberInputProps& props, std::vector<Diagnostic>& diagnostics) {
    if (props.apply_on_blur)
        diagnostics.push_back({"number_apply_on_blur",
                               Severity::error,
                               {},
                               "Bind the input to its value to apply its draft when focus leaves it; a host that "
                               "writes the command also decides when to apply the draft."});
}
} // namespace

Element NumberInput(Value<std::string> label, Value<TextEditState> draft, std::string action, NumberInputProps props) {
    const auto again =
        detail::again(props, [=](NumberInputProps p) { return NumberInput(label, draft, action, std::move(p)); });
    auto data = edit_owner("number_input", "NumberInput", draft, std::move(action), std::move(props.node),
                           std::move(props.disabled));
    check_apply_on_blur(props, data->diagnostics);
    auto& style = data->props.style;
    style.direction = FlexDirection::row;
    if (!style.align) style.align = Align::center;
    if (!style.gap) style.gap = 6.f;
    detail::Lowerer::add_number_input_parts(*data, std::move(label), draft);
    const auto prefix = data->props.id.value_or("");
    const auto source = data->props.source;
    for (const auto& [part, glyph] : {std::pair{"-decrease", "-"}, std::pair{"-increase", "+"}})
        data->children.push_back(Column({Text(glyph, {.source = source})}, {.id = prefix + part,
                                                                            .style = {.justify = Justify::center,
                                                                                      .align = Align::center,
                                                                                      .width = Dimension::points(20),
                                                                                      .shrink = 0.f},
                                                                            .source = source}));
    return detail::Lowerer::attach(again, Element(std::move(data)));
}

// A generated part shown only while the observed query is empty (`when_empty`) or only while it is not.
Element detail::Lowerer::presence_part(std::shared_ptr<ElementData> part, const Value<TextEditState>& query,
                                       bool when_empty) {
    auto hidden = part->props.style;
    hidden.display = Display::none;
    part->editing = query;
    part->edit_part = ElementData::EditPart::presence;
    part->presence_styles = std::make_shared<const std::array<StyleDeclarations, 2>>(
        when_empty ? std::array{part->props.style, std::move(hidden)}
                   : std::array{std::move(hidden), part->props.style});
    return Element(std::move(part));
}

Element SearchBox(Value<std::string> label, Value<TextEditState> query, std::string action, SearchBoxProps props) {
    const auto again =
        detail::again(props, [=](SearchBoxProps p) { return SearchBox(label, query, action, std::move(p)); });
    auto placeholder = std::move(props.placeholder);
    auto data = edit_owner("search_input", "SearchBox", query, std::move(action), std::move(props.node),
                           std::move(props.disabled));
    data->look = own_field_look();
    data->owns_parts = true;
    auto& style = data->props.style;
    style.direction = FlexDirection::row;
    if (!style.align) style.align = Align::center;
    if (!style.gap) style.gap = 4.f;
    const auto prefix = data->props.id.value_or("");
    const auto source = data->props.source;
    // The label names the box without taking space; the placeholder carries the visible hint.
    data->children.push_back(
        Text(std::move(label), {.id = prefix + "-label", .style = {.display = Display::none}, .source = source}));
    auto text = edit_part_text(query, detail::ElementData::EditPart::value, prefix + "-value", source);
    text->part = "value";
    std::vector<Element> field{Element(std::move(text))};
    if (!placeholder.empty()) {
        auto hint = std::make_shared<detail::ElementData>();
        hint->kind = NodeKind::text;
        hint->props = {.id = prefix + "-placeholder", .source = source};
        hint->look = placeholder_look();
        hint->part = "placeholder";
        hint->text = Value<std::string>(std::move(placeholder));
        field.push_back(detail::Lowerer::presence_part(std::move(hint), query, true));
    }
    data->children.push_back(detail::Lowerer::part(
        Row(std::move(field),
            {.id = prefix + "-field",
             .style = {.align = Align::center, .overflow = Overflow::clip, .grow = 1.f, .shrink = 1.f},
             .source = source}),
        "field"));
    auto clear = std::make_shared<detail::ElementData>();
    clear->props = {
        .id = prefix + "-clear",
        .style = {.justify = Justify::center, .align = Align::center, .width = Dimension::points(20), .shrink = 0.f},
        .source = source};
    clear->part = "clear";
    clear->children.push_back(Text("\xc3\x97", {.source = source})); // U+00D7 MULTIPLICATION SIGN
    data->children.push_back(detail::Lowerer::presence_part(std::move(clear), query, false));
    return detail::Lowerer::attach(again, Element(std::move(data)));
}

Element TextInput(Value<std::string> label, Binding<TextEditState> value, TextInputProps props) {
    return detail::Lowerer::bound(std::move(value), std::move(props),
                                  [label](Value<TextEditState> state, std::string action, TextInputProps p) {
                                      return TextInput(label, std::move(state), std::move(action), std::move(p));
                                  });
}
Element TextEditor(Value<std::string> label, Binding<TextEditState> value, TextEditorProps props) {
    return detail::Lowerer::bound(std::move(value), std::move(props),
                                  [label](Value<TextEditState> state, std::string action, TextEditorProps p) {
                                      return TextEditor(label, std::move(state), std::move(action), std::move(p));
                                  });
}
Element NumberInput(Value<std::string> label, Binding<TextEditState> value, NumberInputProps props) {
    return detail::Lowerer::bound(std::move(value), std::move(props),
                                  [label](Value<TextEditState> state, std::string action, NumberInputProps p) {
                                      return NumberInput(label, std::move(state), std::move(action), std::move(p));
                                  });
}
Element SearchBox(Value<std::string> label, Binding<TextEditState> value, SearchBoxProps props) {
    return detail::Lowerer::bound(std::move(value), std::move(props),
                                  [label](Value<TextEditState> state, std::string action, SearchBoxProps p) {
                                      return SearchBox(label, std::move(state), std::move(action), std::move(p));
                                  });
}

Element FilePathInput(Value<std::string> label, Value<TextEditState> path, FilePathInputActions actions,
                      FilePathInputProps props) {
    const auto again =
        detail::again(props, [=](FilePathInputProps p) { return FilePathInput(label, path, actions, std::move(p)); });
    auto data = std::make_shared<detail::ElementData>();
    const auto prefix = props.node.id.value_or("");
    const auto source = props.node.source;
    if (prefix.empty())
        data->diagnostics.push_back(
            {"file_path_input_id", Severity::error, {}, "Give the FilePathInput a stable nonempty author ID."});
    // The label names the group and the field without taking space, as for a SearchBox.
    data->children.push_back(
        Text(std::move(label), {.id = prefix + "-label", .style = {.display = Display::none}, .source = source}));
    auto field = edit_owner("text_input", "FilePathInput path", path, std::move(actions.edit),
                            {.id = prefix + "-path",
                             .style = {.direction = FlexDirection::row,
                                       .align = Align::center,
                                       .overflow = Overflow::clip,
                                       .grow = 1.f,
                                       .shrink = 1.f},
                             .source = source},
                            false);
    field->props.classes = props.part_classes;
    field->look = own_field_look();
    field->properties["labelled_by"] = NodeReference{prefix + "-label"};
    field->children.push_back(
        Element(edit_part_text(path, detail::ElementData::EditPart::value, prefix + "-path-value", source)));
    if (!props.placeholder.empty()) {
        auto hint = std::make_shared<detail::ElementData>();
        hint->kind = NodeKind::text;
        hint->props = {.id = prefix + "-placeholder", .source = source};
        hint->look = placeholder_look();
        hint->text = Value<std::string>(std::move(props.placeholder));
        field->children.push_back(detail::Lowerer::presence_part(std::move(hint), path, true));
    }
    auto browse = Button(std::move(props.browse_label), std::move(actions.browse),
                         {.node = {.id = prefix + "-browse",
                                   .classes = std::move(props.part_classes),
                                   .style = {.shrink = 0.f},
                                   .source = source}});
    data->children.push_back(
        Row({Element(std::move(field)), std::move(browse)},
            {.id = prefix + "-row", .style = {.align = Align::center, .gap = 4.f}, .source = source}));
    if (!props.status.empty())
        data->children.push_back(Text(std::move(props.status), {.id = prefix + "-status", .source = source}));
    data->props = std::move(props.node);
    auto& style = data->props.style;
    style.direction = FlexDirection::column;
    if (!style.gap) style.gap = 2.f;
    // The browse button and the path field inherit the group's disabled state.
    data->disabled = std::move(props.disabled);
    data->properties["collection_role"] = std::string("group");
    data->properties["labelled_by"] = NodeReference{prefix + "-label"};
    return detail::Lowerer::attach(again, Element(std::move(data)));
}

Element VectorInput(Value<std::string> label, std::vector<VectorComponent> components, VectorInputProps props) {
    const auto again =
        detail::again(props, [=](VectorInputProps p) { return VectorInput(label, components, std::move(p)); });
    auto data = std::make_shared<detail::ElementData>();
    const auto prefix = props.node.id.value_or("");
    const auto source = props.node.source;
    auto error = [&](const char* code, const char* message) {
        data->diagnostics.push_back({code, Severity::error, {}, message});
    };
    check_apply_on_blur(props, data->diagnostics);
    if (prefix.empty()) error("vector_input_id", "Give the VectorInput a stable nonempty author ID.");
    if (components.size() < 2 || components.size() > 4)
        error("vector_input_components", "Supply two to four VectorInput components.");
    data->children.push_back(
        detail::Lowerer::part(Text(std::move(label), {.id = prefix + "-label", .source = source}), "label"));
    auto fields = std::make_shared<detail::ElementData>();
    fields->part = "fields";
    fields->props = {.id = prefix + "-fields",
                     .style = {.direction = FlexDirection::row, .grow = 1.f, .shrink = 1.f},
                     .source = source};
    // The components have no width of their own, so the fields fill a vector whose rules stack it in a column too.
    fields->defaults = StyleDeclarations{.align_self = AlignSelf::stretch, .gap = 4.f};
    std::set<std::string> keys;
    for (auto& component : components) {
        if (component.key.empty() || !keys.insert(component.key).second)
            error("vector_input_keys", "Supply unique nonempty VectorInput component keys.");
        const auto id = prefix + "-" + component.key;
        // A zero basis with equal grow shares the fields row equally, independent of the drafts' lengths.
        auto owner = edit_owner("number_input", "VectorInput component", component.draft, std::move(component.action),
                                {.id = id,
                                 .style = {.direction = FlexDirection::row,
                                           .align = Align::center,
                                           .width = Dimension::points(0),
                                           .grow = 1.f,
                                           .shrink = 1.f},
                                 .source = source},
                                false);
        owner->part = "component";
        owner->defaults.edit().gap = 4.f;
        detail::Lowerer::add_number_input_parts(*owner, std::move(component.label), component.draft, Overflow::clip);
        fields->children.push_back(Element(std::move(owner)));
    }
    data->children.push_back(Element(std::move(fields)));
    data->owns_parts = true;
    data->props = std::move(props.node);
    // Rules and props may arrange the label and the fields otherwise, such as in a column in a narrow panel.
    data->defaults = StyleDeclarations{.direction = FlexDirection::row, .align = Align::center, .gap = 6.f};
    data->disabled = std::move(props.disabled);
    data->properties["collection_role"] = std::string("group");
    data->properties["labelled_by"] = NodeReference{prefix + "-label"};
    return detail::Lowerer::attach(again, Element(std::move(data)));
}

namespace {
Result<double> number_failure(std::string code, std::string message) {
    return {std::nullopt, {{std::move(code), Severity::error, "/text", std::move(message), {}}}};
}
std::vector<Diagnostic> check_range(NumberRange range) {
    if (!std::isfinite(range.minimum) || !std::isfinite(range.maximum) || range.minimum > range.maximum ||
        !std::isfinite(range.step) || range.step <= 0)
        return {{"number_range",
                 Severity::error,
                 "/range",
                 "Use finite bounds with minimum <= maximum and a finite positive step.",
                 {}}};
    return {};
}
std::size_t fraction_digits(double value) {
    const auto text = format_number(value);
    const auto point = text.find('.');
    return point == std::string::npos ? 0 : text.size() - point - 1;
}
} // namespace

std::string format_number(double value) {
    if (value == 0) return "0";
    if (!std::isfinite(value)) return {};
    std::array<char, 400> buffer{};
    const auto written = std::to_chars(buffer.data(), buffer.data() + buffer.size(), value, std::chars_format::fixed);
    return written.ec == std::errc{} ? std::string(buffer.data(), written.ptr) : std::string{};
}

Result<double> parse_number(NumberRange range, std::string_view text) {
    if (auto errors = check_range(range); !errors.empty()) return {std::nullopt, std::move(errors)};
    const auto bounds = " from " + format_number(range.minimum) + " to " + format_number(range.maximum) + ".";
    std::size_t at = text.starts_with('-') ? 1 : 0;
    const auto digits = [&] {
        const auto begin = at;
        while (at < text.size() && text[at] >= '0' && text[at] <= '9') ++at;
        return at - begin;
    };
    const auto first = at;
    const auto whole = digits();
    bool valid = whole > 0 && !(whole > 1 && text[first] == '0');
    if (valid && at < text.size() && text[at] == '.') {
        ++at;
        valid = digits() > 0;
    }
    if (!valid || at != text.size())
        return number_failure("number_syntax", "Enter a plain decimal such as -1.25" + bounds);
    double parsed = 0;
    const auto converted = std::from_chars(text.data(), text.data() + text.size(), parsed);
    if (converted.ec != std::errc{} || !std::isfinite(parsed) || parsed < range.minimum || parsed > range.maximum)
        return number_failure("number_out_of_range", "Enter a number" + bounds);
    return {parsed == 0 ? 0.0 : parsed, {}};
}

Element NumberInput(Value<std::string> label, Binding<TextEditState> draft, Binding<double> value, NumberRange range,
                    NumberInputProps props) {
    auto errors = check_range(range);
    for (auto& error : errors) error.path.clear();
    return detail::Lowerer::number(std::move(label), std::move(draft), std::move(value), range, std::move(errors),
                                   std::move(props));
}
Element NumberInput(Value<std::string> label, Binding<TextEditState> draft, Binding<float> value, NumberRange range,
                    NumberInputProps props) {
    auto errors = check_range(range);
    for (auto& error : errors) error.path.clear();
    return detail::Lowerer::number(std::move(label), std::move(draft), std::move(value), range, std::move(errors),
                                   std::move(props));
}

Element VectorInput(Value<std::string> label, std::vector<BoundVectorComponent> components, NumberRange range,
                    VectorInputProps props) {
    auto errors = check_range(range);
    for (auto& error : errors) error.path.clear();
    return detail::Lowerer::vector(std::move(label), std::move(components), range, std::move(errors), std::move(props));
}

Result<double> step_number(NumberRange range, double value, int steps) {
    if (auto errors = check_range(range); !errors.empty()) return {std::nullopt, std::move(errors)};
    if (!std::isfinite(value)) return number_failure("number_value", "Step from a finite value.");
    double next = std::clamp(value + static_cast<double>(steps) * range.step, range.minimum, range.maximum);
    // Drop binary noise such as 0.1 + 0.2 by keeping the decimal places of the value and step.
    const auto digits = std::max(fraction_digits(value), fraction_digits(range.step));
    if (next != range.minimum && next != range.maximum && digits <= 17) {
        std::array<char, 400> buffer{};
        const auto written = std::to_chars(buffer.data(), buffer.data() + buffer.size(), next, std::chars_format::fixed,
                                           static_cast<int>(digits));
        if (written.ec == std::errc{}) (void)std::from_chars(buffer.data(), written.ptr, next);
    }
    return {next == 0 ? 0.0 : next, {}};
}

Element Box(std::vector<Element> children, Props props) {
    const auto again = detail::again(props, [=](Props p) { return Box(children, std::move(p)); });
    auto data = std::make_shared<detail::ElementData>();
    data->props = std::move(props);
    data->children = std::move(children);
    return detail::Lowerer::attach(again, Element(std::move(data)));
}
Element Row(std::vector<Element> children, Props props) {
    const auto again = detail::again(props, [=](Props p) { return Row(children, std::move(p)); });
    props.style.direction = FlexDirection::row;
    auto data = std::make_shared<detail::ElementData>();
    data->props = std::move(props);
    data->children = std::move(children);
    return detail::Lowerer::attach(again, Element(std::move(data)));
}
Element Column(std::vector<Element> children, Props props) {
    const auto again = detail::again(props, [=](Props p) { return Column(children, std::move(p)); });
    props.style.direction = FlexDirection::column;
    auto data = std::make_shared<detail::ElementData>();
    data->props = std::move(props);
    data->children = std::move(children);
    return detail::Lowerer::attach(again, Element(std::move(data)));
}

Element Stack(std::vector<Element> children, Props props) {
    const auto again = detail::again(props, [=](Props p) { return Stack(children, std::move(p)); });
    if (props.style.display != Display::none) props.style.display = Display::stack;
    auto data = std::make_shared<detail::ElementData>();
    data->props = std::move(props);
    data->children = std::move(children);
    return detail::Lowerer::attach(again, Element(std::move(data)));
}

Element ScrollView(std::vector<Element> children, Props props) {
    const auto again = detail::again(props, [=](Props p) { return ScrollView(children, std::move(p)); });
    props.style.overflow = Overflow::scroll;
    return detail::Lowerer::attach(again, Column(std::move(children), std::move(props)));
}

namespace {
constexpr std::size_t max_virtual_overscan = 64;
constexpr std::size_t max_virtual_pinned = 64;
// Float layout positions stay exact for integral extents while the stacked rows fit in 2^24 units.
constexpr double max_virtual_extent = 16777216.0;
using detail::max_virtual_columns, detail::max_virtual_lines, detail::max_virtual_realized, detail::no_row;
bool valid_layout(const VirtualLayout& layout) {
    const auto length = [](float value) { return std::isfinite(value) && value >= 0; };
    return length(layout.viewport.width) && length(layout.viewport.height) && length(layout.header) &&
           length(layout.covered) && std::isfinite(layout.offset) &&
           (!layout.requested || std::isfinite(*layout.requested)) && layout.pinned.size() <= max_virtual_pinned;
}
std::string tree_depth_message(const detail::RowIndex& index) {
    return "Keep logical tree depth within " + std::to_string(max_tree_depth) + " levels; item '" + *index.too_deep +
           "' lies below them.";
}
void visible_keys(const std::vector<TreeItem>& items, std::vector<std::string>& keys, std::size_t depth) {
    for (const auto& item : items) {
        keys.push_back(item.key);
        if (item.expanded && depth < max_tree_depth) visible_keys(item.children, keys, depth + 1);
    }
}
// A row to lower: the margins that stand for the unrealized rows beside it and its 1-based logical position. A row
// that is not shown has neither.
struct RealizedRow {
    std::size_t row = 0;
    float before = 0, after = 0;
    std::size_t position = 0;
};
// Chooses the rows of `owner`, whose props are set, that `props` realizes, and records how they are arranged.
// `header` is the author ID of the element above the rows, `prefix` what a row's key follows in its author ID, and
// `disabled` says that no row takes focus.
std::vector<RealizedRow> realize_rows(detail::ElementData& owner, VirtualRows props,
                                      const std::shared_ptr<const detail::RowIndex>& index, std::string header,
                                      std::string prefix, bool disabled,
                                      std::shared_ptr<const detail::TableColumns> columns = {}) {
    const auto error = [&](const char* code, const char* message) {
        owner.diagnostics.push_back({code, Severity::error, {}, message});
        return std::vector<RealizedRow>{};
    };
    auto& style = owner.props.style;
    if (!style.padding) style.padding = Edges{};
    if (!style.gap) style.gap = 0.f;
    if (!std::isfinite(props.estimate) || props.estimate <= 0 || props.overscan > max_virtual_overscan ||
        !valid_layout(props.layout))
        return error("virtual_window", "Use a positive finite estimate, at most 64 overscan rows and the layout "
                                       "Runtime::virtual_layout returns.");
    if (props.follow_end && props.loading.after)
        return error("virtual_load", "Rows loaded at an end that the collection follows would never stop; give only "
                                     "VirtualLoading::before with follow_end.");
    const auto displayed = [&](std::size_t row) {
        while (!index->row(row).shown) row = index->parent(row);
        return row;
    };
    auto control = std::make_shared<VirtualControl>();
    // A pinned row that a collapsed branch hides stays, not displayed, with its hidden ancestors, so focus finds its
    // logical parent. A leading row that is hidden leaves its place to the branch that hides it.
    std::set<std::size_t> hidden;
    for (const auto& key : props.layout.pinned) {
        const auto found = index->find_row(key);
        if (!found || index->row(*found).shown) continue;
        for (auto at = *found; !index->row(at).shown; at = index->parent(at)) hidden.insert(at);
        control->kept.push_back(index->item_of(displayed(*found)));
    }
    if (props.layout.anchor)
        if (const auto found = index->find_row(props.layout.anchor->key); found && !index->row(*found).shown)
            props.layout.anchor = VirtualAnchor{*index->row(displayed(*found)).key, 0};
    control->rows = index;
    control->disabled = disabled;
    control->table = std::move(columns);
    control->estimate = props.estimate;
    control->row_gap = *style.gap;
    control->overscan = props.overscan;
    control->follow_end = props.follow_end;
    control->loading = std::move(props.loading);
    control->lead = style.padding->top;
    control->tail = style.padding->bottom;
    control->header = std::move(header);
    control->prefix = std::move(prefix);
    detail::arrange_virtual(*control, std::move(props.layout));
    const auto top = [&](std::size_t line) { return detail::virtual_top(*control, line); };
    const auto count = index->items();
    if (top(count) > max_virtual_extent)
        return error("virtual_extent", "Keep the rows and their gaps within 2^24 logical units.");
    if (control->lines.size() + hidden.size() > max_virtual_realized)
        return error("collection_limit", "Keep the realized rows within 1024; reduce the viewport or overscan, or "
                                         "raise the estimate.");
    if (control->realized_columns.size() > max_grid_tracks)
        return error("collection_limit",
                     "Keep the realized columns within 256; reduce the viewport or overscan, or widen "
                     "the columns.");
    owner.properties["item_count"] = static_cast<double>(count);
    // Unrealized rows are the margins of the realized ones beside them, so the scroll extent and every position are
    // those of the whole collection, and nothing splits a logical subtree.
    std::vector<RealizedRow> realized;
    std::size_t next = 0;
    auto concealed = hidden.begin();
    for (const auto line : control->lines) {
        const auto row = index->row_of(line);
        for (; concealed != hidden.end() && *concealed < row; ++concealed) realized.push_back({*concealed});
        realized.push_back({row, static_cast<float>(top(line) - top(next)),
                            line == control->lines.back() ? static_cast<float>(top(count) - top(line + 1)) : 0.f,
                            line + 1});
        next = line + 1;
    }
    for (; concealed != hidden.end(); ++concealed) realized.push_back({*concealed});
    owner.virtual_items = std::move(control);
    return realized;
}
// Gives a realized row's element its place among the rows that are not.
void place_row(detail::ElementData& entry, const RealizedRow& place) {
    entry.props.style.margin = Edges{place.before, 0, place.after, 0};
    entry.props.style.shrink = 0.f;
    if (place.position) entry.properties["item_position"] = static_cast<double>(place.position);
}
} // namespace

Element detail::Lowerer::collection(std::string label, ChosenKeys chosen, const std::shared_ptr<const RowIndex>& index,
                                    const ReadRow<TreeItem>& read, CollectionProps props, std::string_view role,
                                    const std::string& bound) {
    const bool tree = role == "tree";
    const bool menu = role == "menu";
    auto data = std::make_shared<ElementData>();
    const auto prefix = props.node.id.value_or("");
    const auto source = props.node.source;
    // Large collections report each problem once rather than once per offending item.
    auto error = [&](const char* code, const char* message) {
        if (std::ranges::find(data->diagnostics, code, &Diagnostic::code) == data->diagnostics.end())
            data->diagnostics.push_back({code, Severity::error, {}, message});
    };
    if (prefix.empty()) error("collection_id", "Give the collection a stable nonempty author ID.");
    if (label.empty()) error("collection_label", "Give the collection a nonempty label.");
    const auto rows = std::views::iota(std::size_t{0}, index->size());
    if (index->bad_keys) error("collection_keys", "Supply unique nonempty item keys across the collection.");
    if (menu && std::ranges::any_of(rows, [&](std::size_t row) {
            TreeItem made;
            return read(index->row(row).item, made).label.empty();
        }))
        error("menu_label", "Give each menu command a nonempty label.");
    // Only a virtual collection holds more than a document does.
    const bool fits = !index->too_deep && (props.virtual_rows || index->size() <= max_document_nodes);
    if (index->too_deep)
        error("collection_limit", tree_depth_message(*index).c_str());
    else if (!fits)
        error("collection_limit", "Keep collection items within the document node limit, or give the collection "
                                  "virtual rows.");
    if (index->missing_toggle && !props.toggle) error("tree_toggle", "Give each tree branch a host toggle action.");
    if (props.toggle && !props.toggle->arguments().empty())
        error("tree_toggle_arguments", "Give CollectionProps::toggle a command without arguments.");
    if (index->bad_leaf) error("tree_leaf", "Leaves cannot be expanded or declare a toggle action.");
    const SelectionCheck selection(chosen, *index);
    if (const auto* problem = selection.problem()) error("collection_selection", problem);
    data->props = std::move(props.node);
    data->props.style.direction = FlexDirection::column;
    data->props.style.overflow = Overflow::scroll;
    data->disabled = props.disabled;
    if (props.reorder && props.reorder->command.empty())
        error("collection_reorder", "Name the typed command a row drop requests in CollectionReorder::command.");
    data->reorder = std::move(props.reorder);
    data->properties["collection_role"] = std::string(role);
    if (chosen.multiple) data->properties["multiselectable"] = true;
    data->properties["labelled_by"] = NodeReference{prefix + "-title"};
    data->owns_parts = !menu;
    auto title = Props{.id = prefix + "-title", .source = source};
    data->children.push_back(Text(std::move(label), std::move(title)));
    // `position` counts the rows expansion shows, for striping.
    const auto lower = [&](std::size_t at, std::size_t position) {
        const auto row = index->row(at);
        TreeItem made;
        std::optional<std::string> parent;
        if (const auto above = index->parent(at); above != no_row) parent = prefix + "-item-" + *index->row(above).key;
        const auto& value = read(row.item, made);
        auto action = value.action;
        auto arguments = value.arguments;
        if (action.empty() && !bound.empty()) {
            action = bound;
            arguments = {{"key", CommandValue(value.key)}};
        } else if (action.empty() && props.select) {
            action = props.select->id();
            arguments = props.select->arguments();
        }
        const auto& toggle = value.toggle_action.empty() && props.toggle ? props.toggle->id() : value.toggle_action;
        auto entry = collection_row(prefix, source, value, std::move(action), std::move(arguments), toggle, row.depth,
                                    row.disabled, row.branch, parent, selection.selected(*row.key),
                                    menu   ? "menu_item"
                                    : tree ? "tree_item"
                                           : "list_item");
        if (!row.shown) entry->props.style.display = Display::none;
        if (props.striped && !menu && row.shown && position % 2 == 1) entry->look = row_look(true, !tree, true);
        return entry;
    };
    if (!props.virtual_rows) {
        std::size_t position = 0;
        for (std::size_t at = 0; fits && at < index->size(); ++at)
            data->children.push_back(Element(lower(at, index->row(at).shown ? position++ : 0)));
    } else if (data->diagnostics.empty()) {
        for (const auto& place : realize_rows(*data, std::move(*props.virtual_rows), index, prefix + "-title",
                                              prefix + "-item-", props.disabled)) {
            auto entry = lower(place.row, place.position ? place.position - 1 : 0);
            place_row(*entry, place);
            data->children.push_back(Element(std::move(entry)));
        }
    }
    return Element(std::move(data));
}

std::shared_ptr<detail::ElementData>
detail::Lowerer::collection_row(const std::string& prefix, const std::optional<SourceLocation>& source,
                                const TreeItem& value, std::string action, CommandArguments arguments,
                                const std::string& toggle_action, std::size_t depth, bool disabled, bool branch,
                                const std::optional<std::string>& parent, bool selected, std::string_view role) {
    const bool menu = role == "menu_item";
    const bool tree = role == "tree_item";
    auto part = [&](std::string id) { return Props{.id = std::move(id), .source = source}; };
    auto entry = std::make_shared<ElementData>();
    entry->props = part(prefix + "-item-" + value.key);
    entry->props.style.direction = FlexDirection::row;
    // A tree leaf leaves the disclosure's 16 units and the gap empty, so the labels of one level line up.
    constexpr float disclosure = 16, gap = 4;
    const float gutter = tree && !branch ? disclosure + gap : 0;
    entry->props.style.padding = Edges{2, 4, 2, static_cast<float>(depth - 1) * 16 + 4 + gutter};
    entry->props.style.gap = gap;
    entry->action = std::move(action);
    entry->arguments = std::move(arguments);
    entry->disabled = disabled;
    entry->properties["collection_role"] = std::string(role);
    if (!menu) entry->properties["selected"] = selected;
    entry->part = menu ? "item" : "row";
    // Selection shows as the row's fill alone: no marker is added to the row, so selecting moves nothing. List rows
    // are divided; tree rows show the hierarchy by indentation and the disclosure alone.
    entry->look = menu ? menu_item_look() : row_look(true, !tree);
    entry->properties["labelled_by"] = NodeReference{prefix + "-label-" + value.key};
    if (parent) entry->properties["tree_parent"] = NodeReference{*parent};
    if (branch) {
        entry->properties["expanded"] = value.expanded;
        entry->events["expand"] = toggle_action;
        entry->events["collapse"] = toggle_action;
        auto toggle = disclosure_toggle(prefix, value.key, value.expanded, toggle_action, source);
        toggle->part = "toggle";
        entry->children.push_back(Element(std::move(toggle)));
    }
    const auto named = [](Element element, const char* name) { return Lowerer::part(std::move(element), name); };
    if (!value.icon.empty()) {
        entry->props.style.align = Align::center;
        entry->children.push_back(named(icon_box(value.icon, prefix + "-icon-" + value.key, source), "icon"));
    }
    entry->children.push_back(named(Text(value.label, part(prefix + "-label-" + value.key)), "label"));
    return entry;
}

namespace {
template<class Item, class Selection>
Element list_view(std::string label, Selection selected, SharedRows<Item> items, CollectionProps props) {
    using L = detail::Lowerer;
    const auto again =
        detail::again(props, [=](CollectionProps p) { return list_view(label, selected, items, std::move(p)); });
    if constexpr (std::is_same_v<Item, ListItem>)
        return L::attach(again, L::collection(std::move(label), std::move(selected), L::index(items), read_list_item,
                                              std::move(props), "list"));
    else
        return L::attach(again, L::collection(std::move(label), std::move(selected), L::index(items),
                                              L::read_row<TreeItem>, std::move(props), "tree"));
}
} // namespace

Element ListView(std::string label, std::optional<std::string> selected, std::vector<ListItem> items,
                 CollectionProps props) {
    return list_view(std::move(label), std::move(selected), share_rows(std::move(items)), std::move(props));
}

Element ListView(std::string label, std::optional<std::string> selected, SharedRows<ListItem> items,
                 CollectionProps props) {
    return list_view(std::move(label), std::move(selected), std::move(items), std::move(props));
}

Element ListView(std::string label, MultipleSelection selected, std::vector<ListItem> items, CollectionProps props) {
    return list_view(std::move(label), std::move(selected), share_rows(std::move(items)), std::move(props));
}

Element ListView(std::string label, MultipleSelection selected, SharedRows<ListItem> items, CollectionProps props) {
    return list_view(std::move(label), std::move(selected), std::move(items), std::move(props));
}

Element TreeView(std::string label, std::optional<std::string> selected, std::vector<TreeItem> items,
                 CollectionProps props) {
    return list_view(std::move(label), std::move(selected), share_rows(std::move(items)), std::move(props));
}

Element TreeView(std::string label, std::optional<std::string> selected, SharedRows<TreeItem> items,
                 CollectionProps props) {
    return list_view(std::move(label), std::move(selected), std::move(items), std::move(props));
}

Element TreeView(std::string label, Binding<std::string> selected, std::vector<TreeItem> items, CollectionProps props) {
    return TreeView(std::move(label), std::move(selected), share_rows(std::move(items)), std::move(props));
}

Element TreeView(std::string label, Binding<std::string> selected, SharedRows<TreeItem> items, CollectionProps props) {
    using L = detail::Lowerer;
    return L::deferred(std::move(props), [label, selected, items](const ReactiveRuntime& runtime, CollectionProps p) {
        std::vector<Diagnostic> errors;
        const auto key = L::read(selected, runtime, errors);
        if (!errors.empty()) return L::rejected(std::move(errors), p.node);
        const auto action = L::action(selected);
        const auto index = L::index(items);
        // The rows are the host's and may leave with their key still in the state.
        std::optional<std::string> chosen;
        if (!key->empty() && index->find_row(*key)) chosen = *key;
        return L::bound_to(
            L::collection(label, std::move(chosen), index, L::read_row<TreeItem>, std::move(p), "tree", action),
            {{action, BoundCommand{.state = L::state(selected)}}});
    });
}

Element TreeView(std::string label, MultipleSelection selected, std::vector<TreeItem> items, CollectionProps props) {
    return list_view(std::move(label), std::move(selected), share_rows(std::move(items)), std::move(props));
}

Element TreeView(std::string label, MultipleSelection selected, SharedRows<TreeItem> items, CollectionProps props) {
    return list_view(std::move(label), std::move(selected), std::move(items), std::move(props));
}

Element VirtualGrid(std::string label, std::vector<VirtualItem> items, std::function<Element(std::size_t)> item,
                    VirtualGridProps props) {
    return VirtualGrid(std::move(label), share_rows(std::move(items)), std::move(item), std::move(props));
}

Element VirtualGrid(std::string label, SharedRows<VirtualItem> items, std::function<Element(std::size_t)> item,
                    VirtualGridProps props) {
    const auto rows = detail::Lowerer::index(items);
    const auto again = detail::again(
        props, [label, items, item](VirtualGridProps p) { return VirtualGrid(label, items, item, std::move(p)); });
    auto data = std::make_shared<detail::ElementData>();
    const auto prefix = props.node.id.value_or("");
    const auto source = props.node.source;
    const auto error = [&](const char* code, const char* message) {
        data->diagnostics.push_back({code, Severity::error, {}, message});
    };
    const auto length = [](float value) { return std::isfinite(value) && value >= 0; };
    if (prefix.empty()) error("collection_id", "Give the collection a stable nonempty author ID.");
    if (label.empty()) error("collection_label", "Give the collection a nonempty label.");
    if (!item) error("virtual_item", "Give the VirtualGrid a function that composes an item.");
    const bool valid = props.columns >= 1 && props.columns <= max_virtual_columns && length(props.min_item_width) &&
                       length(props.estimate) && props.estimate > 0 && length(props.column_gap) &&
                       length(props.row_gap) && props.overscan <= max_virtual_overscan && valid_layout(props.layout);
    if (!valid)
        error("virtual_window", "Use 1 to 64 columns, a positive finite estimate, finite nonnegative widths and gaps, "
                                "at most 64 overscan lines and the layout Runtime::virtual_layout returns.");
    if (props.follow_end && props.loading.after)
        error("virtual_load", "Rows loaded at an end that the collection follows would never stop; give only "
                              "VirtualLoading::before with follow_end.");
    if (rows->bad_keys) error("collection_keys", "Supply unique nonempty item keys across the collection.");
    auto control = std::make_shared<VirtualControl>();
    const auto top = [&](std::size_t line) { return detail::virtual_top(*control, line); };
    control->rows = rows;
    control->prefix = prefix + "-item-";
    if (data->diagnostics.empty()) {
        control->columns = props.columns;
        control->min_item_width = props.min_item_width;
        control->estimate = props.estimate;
        control->column_gap = props.column_gap;
        control->row_gap = props.row_gap;
        control->overscan = props.overscan;
        control->follow_end = props.follow_end;
        control->loading = std::move(props.loading);
        detail::arrange_virtual(*control, std::move(props.layout));
        if (top(control->layout.heights->lines()) > max_virtual_extent) {
            error("virtual_extent", "Keep the lines and their gaps within 2^24 logical units.");
            control->lines.clear();
        } else if (control->lines.size() > max_virtual_lines ||
                   control->lines.size() * control->across > max_virtual_realized) {
            error("collection_limit", "Keep the realized lines within 256 and their items within 1024; reduce the "
                                      "viewport, overscan or columns, or raise the estimate.");
            control->lines.clear();
        }
    }
    data->children.push_back(
        Text(std::move(label), {.id = prefix + "-title", .style = {.display = Display::none}, .source = source}));
    // Unrealized lines are the margins of the realized ones beside them, so the scroll extent and every position are
    // those of the whole grid.
    std::size_t next = 0;
    for (const auto line : control->lines) {
        const auto before = static_cast<float>(top(line) - top(next));
        const auto after = line == control->lines.back()
                               ? static_cast<float>(top(control->layout.heights->lines()) - top(line + 1))
                               : 0.f;
        next = line + 1;
        for (auto i = line * control->across; i < std::min(rows->items(), next * control->across); ++i) {
            const auto& value = *static_cast<const VirtualItem*>(rows->row(i).item);
            auto entry = std::make_shared<detail::ElementData>();
            const auto id = prefix + "-item-" + value.key;
            entry->props = {.id = id, .style = {.margin = Edges{before, 0, after, 0}}, .source = source};
            entry->props.style.direction = FlexDirection::column;
            entry->properties["collection_role"] = std::string("list_item");
            entry->properties["item_position"] = static_cast<double>(i + 1);
            if (!value.label.empty()) {
                entry->children.push_back(
                    Text(value.label, {.id = id + "-name", .style = {.display = Display::none}, .source = source}));
                entry->properties["labelled_by"] = NodeReference{id + "-name"};
            }
            entry->children.push_back(item(i));
            data->children.push_back(Element(std::move(entry)));
        }
    }
    data->props = std::move(props.node);
    auto& style = data->props.style;
    if (style.display != Display::none) style.display = Display::grid;
    style.grid_columns = std::vector<GridTrack>(control->across, GridTrack::fraction(1));
    style.grid_auto_rows = std::optional<GridTrack>(GridTrack{});
    style.column_gap = control->column_gap;
    style.row_gap = control->row_gap;
    style.overflow = Overflow::scroll;
    style.padding = Edges{};
    data->properties["collection_role"] = std::string("list");
    data->properties["labelled_by"] = NodeReference{prefix + "-title"};
    data->properties["item_count"] = static_cast<double>(rows->items());
    data->virtual_items = std::move(control);
    return detail::Lowerer::attach(again, Element(std::move(data)));
}

std::vector<std::string> virtual_keys(const std::vector<ListItem>& items) {
    std::vector<std::string> keys;
    keys.reserve(items.size());
    for (const auto& item : items) keys.push_back(item.key);
    return keys;
}

std::vector<std::string> virtual_keys(const std::vector<TreeItem>& items) {
    std::vector<std::string> keys;
    visible_keys(items, keys, 1);
    return keys;
}

std::vector<std::string> selectable_keys(const std::vector<ListItem>& items) {
    std::vector<std::string> keys;
    for (const auto& item : items)
        if (!item.disabled) keys.push_back(item.key);
    return keys;
}

std::vector<std::string> selectable_keys(const std::vector<TreeItem>& items) {
    std::vector<std::string> keys;
    std::function<void(const std::vector<TreeItem>&, std::size_t)> walk = [&](const auto& level, std::size_t depth) {
        for (const auto& item : level) {
            if (item.disabled) continue;
            keys.push_back(item.key);
            if (item.expanded && depth < max_tree_depth) walk(item.children, depth + 1);
        }
    };
    walk(items, 1);
    return keys;
}

namespace {
char fold_ascii(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }
bool ascii_space(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\v' || c == '\f' || c == '\r'; }
std::string_view trimmed(std::string_view query) {
    while (!query.empty() && ascii_space(query.front())) query.remove_prefix(1);
    while (!query.empty() && ascii_space(query.back())) query.remove_suffix(1);
    return query;
}
// Keeps matching items and their ancestors, with only the children that stay.
void filter_level(std::vector<TreeItem>& level, std::string_view query, std::size_t depth) {
    std::vector<TreeItem> kept;
    for (auto& item : level) {
        if (item.children.empty() && item.unloaded_children) {
            if (search_matches(query, item.label)) kept.push_back(std::move(item));
            continue;
        }
        if (depth < max_tree_depth)
            filter_level(item.children, query, depth + 1);
        else
            item.children.clear();
        if (item.children.empty()) {
            if (!search_matches(query, item.label)) continue;
            item.expanded = false;
            item.toggle_action.clear();
            item.unloaded_children = false;
        } else {
            item.expanded = true;
        }
        kept.push_back(std::move(item));
    }
    level = std::move(kept);
}
} // namespace

bool search_matches(std::string_view query, std::string_view text) {
    query = trimmed(query);
    if (query.empty()) return true;
    if (query.size() > text.size()) return false;
    for (std::size_t at = 0; at + query.size() <= text.size(); ++at) {
        std::size_t i = 0;
        while (i < query.size() && fold_ascii(text[at + i]) == fold_ascii(query[i])) ++i;
        if (i == query.size()) return true;
    }
    return false;
}

namespace {
bool valid_extension(std::string_view extension) {
    return !extension.empty() && std::none_of(extension.begin(), extension.end(), [](char c) {
        const auto byte = static_cast<unsigned char>(c);
        return byte < 0x20 || byte == 0x7f || c == '.' || c == '/' || c == '\\' || c == '*' || c == '?';
    });
}
bool equal_ascii(std::string_view a, std::string_view b) {
    return a.size() == b.size() &&
           std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) { return fold_ascii(x) == fold_ascii(y); });
}
} // namespace

std::vector<Diagnostic> check_file_dialog_options(const FileDialogOptions& options) {
    std::vector<Diagnostic> diagnostics;
    const auto error = [&](const char* code, std::string path, const char* message) {
        diagnostics.push_back({code, Severity::error, std::move(path), message});
    };
    if (options.mode == FileDialogMode::choose_folder && !options.filters.empty())
        error("file_dialog_folder_filters", "/filters", "A folder chooser takes no file type filters.");
    for (std::size_t i = 0; i < options.filters.size(); ++i) {
        const auto& filter = options.filters[i];
        const auto path = "/filters/" + std::to_string(i);
        if (filter.label.empty()) error("file_dialog_filter", path + "/label", "Give every file type filter a label.");
        for (std::size_t e = 0; e < filter.extensions.size(); ++e)
            if (!valid_extension(filter.extensions[e]))
                error("file_dialog_extension", path + "/extensions/" + std::to_string(e),
                      "Give extensions without the leading dot, separators, wildcards or control bytes, such as "
                      "\"png\".");
    }
    return diagnostics;
}

FileDialogRequest file_dialog_request(const TextEditState& path, FileDialogOptions options) {
    return {std::move(options), path.text, path.owner, path.revision};
}

Result<TextEditState> apply_file_dialog_choice(const TextEditState& path, const FileDialogRequest& request,
                                               std::string chosen) {
    if (path.owner != request.owner || path.revision != request.revision || path.composition)
        return {std::nullopt,
                {{"file_dialog_stale", Severity::error, "/path", "The path changed while the chooser was open."}}};
    if (chosen.find('\0') != std::string::npos)
        return {std::nullopt, {{"file_dialog_nul", Severity::error, "/chosen", "A chosen path has no NUL byte."}}};
    auto replaced = make_text_edit_state(path.owner, std::move(chosen));
    if (replaced) replaced.value->revision = path.revision + 1;
    return replaced;
}

bool file_type_accepts(std::span<const FileTypeFilter> filters, std::string_view path) {
    if (filters.empty()) return true;
    const auto separator = path.find_last_of("/\\");
    const auto name = separator == std::string_view::npos ? path : path.substr(separator + 1);
    const auto dot = name.rfind('.');
    const auto extension = dot == std::string_view::npos ? std::string_view{} : name.substr(dot + 1);
    return std::any_of(filters.begin(), filters.end(), [&](const FileTypeFilter& filter) {
        return filter.extensions.empty() ||
               std::any_of(filter.extensions.begin(), filter.extensions.end(),
                           [&](const std::string& accepted) { return equal_ascii(accepted, extension); });
    });
}

std::vector<ListItem> filter_items(std::vector<ListItem> items, std::string_view query) {
    std::erase_if(items, [&](const ListItem& item) { return !search_matches(query, item.label); });
    return items;
}

std::vector<TreeItem> filter_items(std::vector<TreeItem> items, std::string_view query) {
    if (trimmed(query).empty()) return items;
    filter_level(items, query, 1);
    return items;
}

Element RadioGroup(std::string label, std::optional<std::string> selected, std::vector<RadioOption> options,
                   CollectionProps props) {
    const auto again =
        detail::again(props, [=](CollectionProps p) { return RadioGroup(label, selected, options, std::move(p)); });
    auto data = std::make_shared<detail::ElementData>();
    const auto prefix = props.node.id.value_or("");
    const auto source = props.node.source;
    auto error = [&](const char* code, const char* message) {
        data->diagnostics.push_back({code, Severity::error, {}, message});
    };
    if (prefix.empty()) error("radio_group_id", "Give the RadioGroup a stable nonempty author ID.");
    if (label.empty()) error("radio_group_label", "Give the RadioGroup a nonempty label.");
    if (props.virtual_rows) error("collection_virtual_rows", "Only ListView and TreeView have virtual rows.");
    if (options.size() > max_document_nodes)
        error("radio_group_limit", "Keep RadioGroup options within document node limits.");
    auto part = [&](std::string id) { return Props{.id = std::move(id), .source = source}; };
    std::set<std::string> keys;
    bool found_selection = !selected;
    data->children.push_back(detail::Lowerer::part(Text(std::move(label), part(prefix + "-title")), "title"));
    for (std::size_t i = 0; i < options.size() && i < max_document_nodes; ++i) {
        auto& option = options[i];
        if (option.key.empty() || !keys.insert(option.key).second)
            error("radio_group_keys", "Supply unique nonempty RadioGroup option keys.");
        if (option.label.empty()) error("radio_group_option_label", "Give each RadioGroup option a nonempty label.");
        const bool checked = selected == option.key;
        found_selection = found_selection || checked;
        auto entry = std::make_shared<detail::ElementData>();
        entry->props = part(prefix + "-option-" + option.key);
        entry->props.style.direction = FlexDirection::row;
        entry->props.style.align = Align::center;
        entry->props.style.gap = 6.f;
        entry->part = "option";
        entry->action = std::move(option.action);
        entry->disabled = option.disabled;
        entry->properties["collection_role"] = std::string("radio");
        entry->look = toggle_owner_look();
        entry->properties["selected"] = checked;
        entry->properties["labelled_by"] = NodeReference{prefix + "-label-" + option.key};
        auto marker = std::make_shared<detail::ElementData>();
        marker->props = part(prefix + "-marker-" + option.key);
        marker->properties[std::string(property_names::vector_image)] = std::string(radio_dot_svg);
        marker->look = radio_marker_look();
        marker->part = "marker";
        entry->children.push_back(Element(std::move(marker)));
        entry->children.push_back(
            detail::Lowerer::part(Text(std::move(option.label), part(prefix + "-label-" + option.key)), "label"));
        data->children.push_back(Element(std::move(entry)));
    }
    if (!found_selection) error("radio_group_selection", "Select an existing RadioGroup option key or use nullopt.");
    data->props = std::move(props.node);
    if (!data->props.style.direction) data->props.style.direction = FlexDirection::column;
    if (!data->props.style.gap) data->props.style.gap = 4.f;
    data->disabled = props.disabled;
    data->properties["collection_role"] = std::string("radio_group");
    data->owns_parts = true;
    data->properties["labelled_by"] = NodeReference{prefix + "-title"};
    return detail::Lowerer::attach(again, Element(std::move(data)));
}

Element RadioGroup(std::string label, Binding<std::string> selected, std::vector<RadioOption> options,
                   CollectionProps props) {
    using L = detail::Lowerer;
    return L::deferred(std::move(props), [label, selected, options](const ReactiveRuntime& runtime, CollectionProps p) {
        std::vector<Diagnostic> errors;
        const auto key = L::read(selected, runtime, errors);
        const auto node = p.node;
        auto shown = options;
        std::vector<std::pair<std::string, BoundCommand>> bindings;
        if (key)
            for (auto& option : shown) {
                option.action = L::choice(L::action(selected), option.key, option.action, "option", errors);
                bindings.push_back({option.action, BoundCommand{.state = L::state(selected), .key = option.key}});
            }
        if (!errors.empty()) return L::rejected(std::move(errors), node);
        const auto checked = key->empty() ? std::nullopt : std::optional{*key};
        return L::bound_to(RadioGroup(label, checked, std::move(shown), std::move(p)), std::move(bindings));
    });
}

// Tabs, and with `fill` a dock stack whose panel part takes the remaining height and clips.
namespace {
// A tab: 4 by 10 units of padding over a transparent 2-unit underline, in text_secondary; hover brings the label to
// text, the selected tab underlines in accent with a text label, focus draws the focus ring, and a disabled tab dims
// to text_disabled. The underline's space is always reserved, so no state moves a label.
std::shared_ptr<const WidgetLook> tab_look() {
    static const auto look = std::make_shared<const WidgetLook>(WidgetLook{
        .declarations = {.border = Edges{0, 0, 2, 0},
                         .padding = Edges{4, 10, 4, 10},
                         .border_color = Color{0, 0, 0, 0}},
        .variables = {token_binding("color", WidgetToken::text_secondary)},
        .states = {{hovered(), {}, {token_binding("color", WidgetToken::text)}},
                   {{.selected = true},
                    {},
                    {token_binding("border_color", WidgetToken::accent), token_binding("color", WidgetToken::text)}},
                   focus_ring(0),
                   {{.disabled = true}, {}, {token_binding("color", WidgetToken::text_disabled)}}}});
    return look;
}
} // namespace

Element detail::Lowerer::tabs(std::string label, std::string selected, std::vector<TabOption> tabs,
                              std::vector<Element> panel, CollectionProps props, bool fill) {
    auto data = std::make_shared<detail::ElementData>();
    const auto prefix = props.node.id.value_or("");
    const auto source = props.node.source;
    auto error = [&](const char* code, const char* message) {
        data->diagnostics.push_back({code, Severity::error, {}, message});
    };
    if (prefix.empty()) error("tabs_id", "Give the Tabs a stable nonempty author ID.");
    if (label.empty()) error("tabs_label", "Give the Tabs a nonempty label.");
    if (tabs.empty()) error("tabs_empty", "Supply at least one tab.");
    if (tabs.size() > max_document_nodes) error("tabs_limit", "Keep tabs within document node limits.");
    if (props.reorder) error("collection_reorder", "Only ListView and TreeView rows reorder.");
    if (props.virtual_rows) error("collection_virtual_rows", "Only ListView and TreeView have virtual rows.");
    auto part = [&](std::string id) { return Props{.id = std::move(id), .source = source}; };
    auto list = std::make_shared<detail::ElementData>();
    list->props = part(prefix + "-list");
    list->part = "list";
    list->props.style.direction = FlexDirection::row;
    list->props.style.gap = 2.f;
    list->disabled = props.disabled;
    list->properties["collection_role"] = std::string("tab_list");
    list->properties["labelled_by"] = NodeReference{prefix + "-title"};
    auto title = part(prefix + "-title");
    title.style.display = Display::none;
    list->children.push_back(Text(std::move(label), std::move(title)));
    std::set<std::string> keys;
    bool found_selection = false;
    for (std::size_t i = 0; i < tabs.size() && i < max_document_nodes; ++i) {
        auto& tab = tabs[i];
        if (tab.key.empty() || !keys.insert(tab.key).second) error("tabs_keys", "Supply unique nonempty tab keys.");
        if (tab.label.empty()) error("tabs_tab_label", "Give each tab a nonempty label.");
        const bool current = selected == tab.key;
        found_selection = found_selection || current;
        auto entry = std::make_shared<detail::ElementData>();
        entry->props = part(prefix + "-tab-" + tab.key);
        entry->part = "tab";
        entry->look = tab_look();
        entry->action = std::move(tab.action);
        entry->disabled = tab.disabled;
        entry->properties["collection_role"] = std::string("tab");
        entry->properties["selected"] = current;
        entry->properties["labelled_by"] = NodeReference{prefix + "-label-" + tab.key};
        entry->children.push_back(
            Lowerer::part(Text(std::move(tab.label), part(prefix + "-label-" + tab.key)), "label"));
        list->children.push_back(Element(std::move(entry)));
    }
    if (!tabs.empty() && !found_selection) error("tabs_selection", "Select an existing tab key.");
    data->children.push_back(Element(std::move(list)));
    auto content = std::make_shared<detail::ElementData>();
    content->props = part(prefix + "-panel");
    content->part = "panel";
    content->props.style.direction = FlexDirection::column;
    if (fill) {
        content->props.style.grow = 1.f;
        content->props.style.shrink = 1.f;
        content->props.style.min_height = 0.f;
        content->props.style.overflow = Overflow::clip;
    }
    content->children = std::move(panel);
    data->children.push_back(Element(std::move(content)));
    data->props = std::move(props.node);
    data->owns_parts = true;
    if (!data->props.style.direction) data->props.style.direction = FlexDirection::column;
    if (!data->props.style.gap) data->props.style.gap = 8.f;
    return Element(std::move(data));
}

Element Tabs(std::string label, std::string selected, std::vector<TabOption> tabs, std::vector<Element> panel,
             CollectionProps props) {
    const auto again =
        detail::again(props, [=](CollectionProps p) { return Tabs(label, selected, tabs, panel, std::move(p)); });
    return detail::Lowerer::attach(again, detail::Lowerer::tabs(std::move(label), std::move(selected), std::move(tabs),
                                                                std::move(panel), std::move(props), false));
}

Element Tabs(std::string label, Binding<std::string> selected, std::vector<TabOption> tabs, std::vector<Element> panel,
             CollectionProps props) {
    using L = detail::Lowerer;
    return L::deferred(
        std::move(props), [label, selected, tabs, panel](const ReactiveRuntime& runtime, CollectionProps p) {
            std::vector<Diagnostic> errors;
            const auto key = L::read(selected, runtime, errors);
            const auto node = p.node;
            auto shown = tabs;
            std::vector<std::pair<std::string, BoundCommand>> bindings;
            if (key)
                for (auto& tab : shown) {
                    tab.action = L::choice(L::action(selected), tab.key, tab.action, "tab", errors);
                    bindings.push_back({tab.action, BoundCommand{.state = L::state(selected), .key = tab.key}});
                }
            if (!errors.empty()) return L::rejected(std::move(errors), node);
            return L::bound_to(Tabs(label, *key, std::move(shown), panel, std::move(p)), std::move(bindings));
        });
}

Element detail::reusable_element(Element element) { return Lowerer::reusable(std::move(element)); }
Element detail::styled_element(Element element, StyleSheet sheet) {
    if (sheet.rules.empty()) return element;
    return Lowerer::styled(std::move(element), std::make_shared<const StyleSheet>(std::move(sheet)));
}
Element detail::rejected_element(std::vector<Diagnostic> errors) { return Lowerer::rejected(std::move(errors), {}); }

Element Tabs(std::string label, Binding<std::string> selected, std::vector<TabPanel> tabs, CollectionProps props) {
    using L = detail::Lowerer;
    return L::deferred(std::move(props), [label, selected, tabs](const ReactiveRuntime& runtime, CollectionProps p) {
        std::vector<Diagnostic> errors;
        const auto key = L::read(selected, runtime, errors);
        const auto node = p.node;
        std::vector<TabOption> shown;
        std::vector<Element> panel;
        std::vector<std::pair<std::string, BoundCommand>> bindings;
        for (const auto& tab : tabs) {
            TabOption option{tab.key, tab.label, {}, tab.disabled};
            if (key) {
                option.action = L::choice(L::action(selected), tab.key, option.action, "tab", errors);
                bindings.push_back({option.action, BoundCommand{.state = L::state(selected), .key = tab.key}});
                if (tab.key == *key) panel = tab.panel;
            }
            shown.push_back(std::move(option));
        }
        if (!errors.empty()) return L::rejected(std::move(errors), node);
        return L::bound_to(Tabs(label, *key, std::move(shown), std::move(panel), std::move(p)), std::move(bindings));
    });
}

Element Accordion(std::vector<BoundAccordionSection> sections, CollectionProps props) {
    using L = detail::Lowerer;
    return L::deferred(std::move(props), [sections](const ReactiveRuntime& runtime, CollectionProps p) {
        std::vector<Diagnostic> errors;
        std::vector<AccordionSection> shown;
        std::vector<std::pair<std::string, BoundCommand>> bindings;
        for (const auto& section : sections) {
            const auto expanded = L::read(section.expanded, runtime, errors);
            shown.push_back({.key = section.key,
                             .label = section.label,
                             .action = L::action(section.expanded),
                             .expanded = expanded.value_or(false),
                             .disabled = section.disabled,
                             .content = section.content});
            if (expanded)
                bindings.push_back({L::action(section.expanded), BoundCommand{.state = L::state(section.expanded)}});
        }
        const auto node = p.node;
        if (!errors.empty()) return L::rejected(std::move(errors), node);
        return L::bound_to(Accordion(std::move(shown), std::move(p)), std::move(bindings));
    });
}

Element Accordion(std::vector<AccordionSection> sections, CollectionProps props) {
    const auto again = detail::again(props, [=](CollectionProps p) { return Accordion(sections, std::move(p)); });
    auto data = std::make_shared<detail::ElementData>();
    const auto prefix = props.node.id.value_or("");
    const auto source = props.node.source;
    auto error = [&](const char* code, const char* message) {
        data->diagnostics.push_back({code, Severity::error, {}, message});
    };
    if (prefix.empty()) error("accordion_id", "Give the Accordion a stable nonempty author ID.");
    if (sections.empty()) error("accordion_empty", "Supply at least one Accordion section.");
    if (sections.size() > max_document_nodes) error("accordion_limit", "Keep sections within document node limits.");
    auto part = [&](std::string id) { return Props{.id = std::move(id), .source = source}; };
    std::set<std::string> keys;
    for (std::size_t i = 0; i < sections.size() && i < max_document_nodes; ++i) {
        auto& section = sections[i];
        if (section.key.empty() || !keys.insert(section.key).second)
            error("accordion_keys", "Supply unique nonempty Accordion section keys.");
        if (section.label.empty()) error("accordion_label", "Give each Accordion section a nonempty label.");
        const auto id = [&](const char* name) { return prefix + "-" + name + "-" + section.key; };
        // The header is a disclosure button: the marker is presentational and the label names it.
        auto header = std::make_shared<detail::ElementData>();
        header->props = part(id("header"));
        header->props.style.direction = FlexDirection::row;
        header->props.style.align = Align::center;
        header->props.style.gap = 6.f;
        header->action = std::move(section.action);
        header->disabled = props.disabled || section.disabled;
        header->properties["expanded"] = section.expanded;
        header->properties["labelled_by"] = NodeReference{id("label")};
        header->part = "header";
        header->children.push_back(detail::Lowerer::part(
            detail::Lowerer::chevron(section.expanded ? detail::Chevron::down : detail::Chevron::right, id("marker"),
                                     source),
            "marker"));
        header->children.push_back(detail::Lowerer::part(Text(std::move(section.label), part(id("label"))), "label"));
        auto entry = std::make_shared<detail::ElementData>();
        entry->props = part(id("section"));
        entry->part = "section";
        entry->props.style.direction = FlexDirection::column;
        entry->props.style.gap = 4.f;
        entry->children.push_back(Element(std::move(header)));
        if (section.expanded)
            entry->children.push_back(
                detail::Lowerer::part(Column(std::move(section.content), part(id("panel"))), "panel"));
        data->children.push_back(Element(std::move(entry)));
    }
    data->props = std::move(props.node);
    data->props.style.direction = FlexDirection::column;
    if (!data->props.style.gap) data->props.style.gap = 4.f;
    data->owns_parts = true;
    return detail::Lowerer::attach(again, Element(std::move(data)));
}

Element Toolbar(std::string label, std::vector<Element> controls, Props props) {
    const auto again = detail::again(props, [=](Props p) { return Toolbar(label, controls, std::move(p)); });
    auto data = std::make_shared<detail::ElementData>();
    const auto prefix = props.id.value_or("");
    if (prefix.empty())
        data->diagnostics.push_back(
            {"toolbar_id", Severity::error, {}, "Give the Toolbar a stable nonempty author ID."});
    if (label.empty())
        data->diagnostics.push_back({"toolbar_label", Severity::error, {}, "Give the Toolbar a nonempty label."});
    Props title{.id = prefix + "-title", .source = props.source};
    title.style.display = Display::none;
    data->children.push_back(Text(std::move(label), std::move(title)));
    for (auto& control : controls) data->children.push_back(std::move(control));
    data->props = std::move(props);
    data->props.style.direction = FlexDirection::row;
    if (!data->props.style.align) data->props.style.align = Align::center;
    if (!data->props.style.gap) data->props.style.gap = 4.f;
    data->properties["collection_role"] = std::string("toolbar");
    data->properties["labelled_by"] = NodeReference{prefix + "-title"};
    return detail::Lowerer::attach(again, Element(std::move(data)));
}

Element ExternalTextureView(std::string label, std::string texture, std::vector<Element> overlay,
                            ExternalTextureProps props) {
    const auto again = detail::again(
        props, [=](ExternalTextureProps p) { return ExternalTextureView(label, texture, overlay, std::move(p)); });
    auto data = std::make_shared<detail::ElementData>();
    const auto prefix = props.node.id.value_or("");
    if (prefix.empty())
        data->diagnostics.push_back(
            {"external_texture_id", Severity::error, {}, "Give the ExternalTextureView a stable nonempty author ID."});
    if (label.empty())
        data->diagnostics.push_back(
            {"external_texture_label", Severity::error, {}, "Give the ExternalTextureView a nonempty label."});
    Props title{.id = prefix + "-title", .source = props.node.source};
    title.style.display = Display::none;
    data->children.push_back(Text(std::move(label), std::move(title)));
    for (auto& child : overlay) data->children.push_back(std::move(child));
    data->props = std::move(props.node);
    if (data->props.style.display != Display::none) data->props.style.display = Display::stack;
    data->properties[std::string(property_names::external_texture)] = std::move(texture);
    if (props.fit == ExternalTextureFit::contain)
        data->properties[std::string(property_names::external_texture_fit)] = std::string("contain");
    else if (props.fit == ExternalTextureFit::cover)
        data->properties[std::string(property_names::external_texture_fit)] = std::string("cover");
    data->properties[std::string(property_names::labelled_by)] = NodeReference{prefix + "-title"};
    return detail::Lowerer::attach(again, Element(std::move(data)));
}

Element Grid(std::vector<Element> children, Props props) {
    const auto again = detail::again(props, [=](Props p) { return Grid(children, std::move(p)); });
    if (props.style.display != Display::none) props.style.display = Display::grid;
    auto data = std::make_shared<detail::ElementData>();
    data->props = std::move(props);
    data->children = std::move(children);
    return detail::Lowerer::attach(again, Element(std::move(data)));
}
Element Center(std::vector<Element> children, Props props) {
    const auto again = detail::again(props, [=](Props p) { return Center(children, std::move(p)); });
    props.style.justify = Justify::center;
    props.style.align = Align::center;
    auto data = std::make_shared<detail::ElementData>();
    data->props = std::move(props);
    data->children = std::move(children);
    return detail::Lowerer::attach(again, Element(std::move(data)));
}
Element Surface(std::vector<Element> children, Props props) {
    const auto again = detail::again(props, [=](Props p) { return Surface(children, std::move(p)); });
    auto data = std::make_shared<detail::ElementData>();
    data->props = std::move(props);
    data->children = std::move(children);
    data->look = surface_look();
    return detail::Lowerer::attach(again, Element(std::move(data)));
}
Element Card(std::vector<Element> children, CardProps props) {
    const auto again = detail::again(props, [=](CardProps p) { return Card(children, std::move(p)); });
    auto data = std::make_shared<detail::ElementData>();
    // The title is the Card's part, which a style's `part title` block styles.
    data->owns_parts = true;
    if (props.title) {
        auto id = props.node.id ? std::optional(*props.node.id + "-title") : std::nullopt;
        data->children.push_back(detail::Lowerer::part(
            detail::Lowerer::looked(
                Text(std::move(*props.title),
                     {.id = std::move(id), .source = props.node.source, .pointer_through = props.node.pointer_through}),
                dialog_title_look()),
            "title"));
    }
    data->children.insert(data->children.end(), std::make_move_iterator(children.begin()),
                          std::make_move_iterator(children.end()));
    data->props = std::move(props.node);
    data->look = card_look();
    return detail::Lowerer::attach(again, Element(std::move(data)));
}

std::string table_cell_id(std::string_view table, std::string_view row, std::string_view column) {
    return std::string(table) + "-cell-" + std::to_string(row.size()) + "-" + std::string(row) + "-" +
           std::string(column);
}

// Checks the ID, label and columns every table widget shares and returns the column tracks.
detail::Lowerer::TableTracks detail::Lowerer::table_tracks(ElementData& owner, const std::string& label,
                                                           const std::vector<TableColumn>& columns, bool virtual_rows,
                                                           bool virtual_columns, bool resized) {
    const auto error = [&](const char* code, const char* message) {
        owner.diagnostics.push_back({code, Severity::error, {}, message});
    };
    if (owner.props.id.value_or("").empty()) error("table_id", "Give the table a stable nonempty author ID.");
    if (label.empty()) error("table_label", "Give the table a nonempty label.");
    if (columns.empty() || columns.size() > (virtual_columns ? max_virtual_table_columns : max_grid_tracks)) {
        error("table_columns", virtual_columns ? "Give the table between 1 and 4096 columns."
                                               : "Give the table between 1 and 256 columns.");
        return {};
    }
    std::unordered_set<std::string_view> keys;
    TableTracks tracks;
    double width = 0, shares = 0, share = 0; // A share is as wide as the least width of each fr column asks for.
    bool fixed = true;
    for (const auto& column : columns) {
        if (column.key.empty() || !keys.insert(column.key).second)
            error("table_column_key", "Give each table column a unique nonempty key.");
        if (column.label.empty()) error("table_column_label", "Give each table column a nonempty label.");
        if (column.width.kind != GridTrack::Kind::points && column.width.kind != GridTrack::Kind::fraction)
            error("table_column_width", "Use point or fractional widths for table columns.");
        if (!std::isfinite(column.min_width) || column.min_width < 0)
            error("table_column_min_width", "Give each table column a finite nonnegative least width.");
        const bool points = column.width.kind == GridTrack::Kind::points;
        fixed = fixed && points;
        width += points ? column.width.value : column.width.minimum;
        if (!points && column.width.value > 0) {
            shares += column.width.value;
            share = std::max(share, (double(column.min_width) - column.width.minimum) / column.width.value);
        }
        tracks.columns.push_back({tracks.columns.size()});
        tracks.widths.push_back(column.width);
    }
    if (virtual_columns && (!virtual_rows || !fixed))
        error("table_virtual_columns",
              "Give a table with virtual columns virtual rows too, and every column a width in "
              "points.");
    if (virtual_columns && width > max_virtual_extent)
        error("virtual_extent", "Keep the columns within 2^24 logical units.");
    if (fixed || resized) tracks.width = static_cast<float>(width + shares * share);
    if (virtual_columns) tracks.count = columns.size();
    return tracks;
}

std::shared_ptr<const detail::TableColumns>
detail::Lowerer::virtual_columns(const ElementData& owner, const std::vector<TableColumn>& columns, bool named) {
    auto made = std::make_shared<TableColumns>();
    made->named = named;
    if (const auto& padding = owner.props.style.padding) {
        made->lead = padding->left;
        made->tail = padding->right;
    }
    made->keys.reserve(columns.size());
    made->starts.reserve(columns.size() + 1);
    made->starts.push_back(0);
    for (const auto& column : columns) {
        made->keys.push_back(column.key);
        made->starts.push_back(made->starts.back() + column.width.value);
    }
    return made;
}

void detail::Lowerer::realize_columns(const ElementData& owner, const std::vector<TableColumn>& columns,
                                      TableTracks& tracks) {
    const auto& control = *owner.virtual_items;
    if (!control.table) return;
    tracks.columns.clear();
    tracks.widths.clear();
    std::size_t next = 0;
    for (const auto column : control.realized_columns) {
        const auto before = static_cast<float>(control.table->starts[column] - control.table->starts[next]);
        tracks.columns.push_back({column, before});
        tracks.widths.push_back(GridTrack::points(before + columns[column].width.value));
        next = column + 1;
    }
}

std::shared_ptr<detail::ElementData> detail::Lowerer::table_cell(std::string id, StyleDeclarations style,
                                                                 const std::optional<SourceLocation>& source,
                                                                 float before) {
    auto cell = std::make_shared<ElementData>();
    if (before > 0) {
        if (!style.margin) style.margin = Edges{};
        style.margin->left += before;
    }
    if (!style.padding) style.padding = Edges{4, 8, 4, 8};
    if (!style.min_height) style.min_height = 30.f;
    if (!style.justify) style.justify = Justify::center;
    if (!style.overflow) style.overflow = Overflow::clip;
    cell->props = {.id = std::move(id), .style = std::move(style), .source = source};
    return cell;
}

// One grid row on the shared column tracks, so every row aligns with the header.
std::shared_ptr<detail::ElementData> detail::Lowerer::table_row(std::string id, StyleDeclarations style,
                                                                const TableTracks& tracks,
                                                                const std::optional<SourceLocation>& source) {
    auto row = std::make_shared<ElementData>();
    // A row is as wide as its columns even where the table is narrower, so its fill and divider reach all of them.
    if (!style.min_width) style.min_width = tracks.width;
    if (style.display != Display::none) style.display = Display::grid;
    if (!style.shrink) style.shrink = 0.f;
    style.grid_columns = tracks.widths;
    style.grid_rows = std::vector<GridTrack>(1);
    row->props = {.id = std::move(id), .style = std::move(style), .source = source};
    return row;
}

// Makes the owner a scrollable column of its display-none title and the header row of column headers. The owner
// names its header row, column headers, header labels, rows and cells as parts.
void detail::Lowerer::table_frame(ElementData& owner, std::string label, std::string_view role,
                                  const std::vector<TableColumn>& columns, const TableTracks& tracks,
                                  StyleDeclarations header, const std::string& resize) {
    const auto prefix = owner.props.id.value_or("");
    const auto& source = owner.props.source;
    owner.owns_parts = true;
    if (owner.props.style.display != Display::none) owner.props.style.display = Display::flex;
    owner.props.style.direction = FlexDirection::column;
    owner.props.style.overflow = Overflow::scroll;
    owner.props.style.align = Align::stretch;
    owner.properties["collection_role"] = std::string(role);
    owner.properties["labelled_by"] = NodeReference{prefix + "-title"};
    owner.children.push_back(
        Text(std::move(label), {.id = prefix + "-title", .style = {.display = Display::none}, .source = source}));
    auto row = table_row(prefix + "-header", {}, tracks, source);
    if (tracks.count) row->properties["item_count"] = static_cast<double>(tracks.count);
    row->part = "header_row";
    row->look = table_header_row_look();
    row->properties["collection_role"] = std::string("table_row");
    for (const auto& [index, before] : tracks.columns) {
        const auto& column = columns[index];
        auto cell = table_cell(prefix + "-column-" + column.key, header, source, before);
        if (tracks.count) cell->properties["item_position"] = static_cast<double>(index + 1);
        cell->part = "header";
        cell->look = table_header_look();
        cell->properties["collection_role"] = std::string("column_header");
        // A label keeps to one line, clipped by its cell, instead of breaking a word in a narrow column.
        auto text = part(Text(column.label, {.source = source}), "header_label");
        std::const_pointer_cast<ElementData>(text.data_)->defaults.edit().width = Dimension::max_content();
        cell->children.push_back(std::move(text));
        if (!resize.empty()) cell->children.push_back(column_handle(prefix, column, resize, source));
        row->children.push_back(Element(std::move(cell)));
    }
    owner.children.push_back(Element(std::move(row)));
}

namespace {
// How much of a header, from its right border, takes a press that resizes its column: as wide as a SplitPane's handle.
constexpr float column_handle_width = 8;
// The widest a column gets, so that a table of a few stays within what layout holds exactly.
constexpr float max_column_width = 100000;
} // namespace

Element detail::Lowerer::column_handle(const std::string& prefix, const TableColumn& column, const std::string& resize,
                                       const std::optional<SourceLocation>& source) {
    const auto name = prefix + "-sizing-" + column.key;
    auto handle = std::make_shared<ElementData>();
    handle->props = {.id = prefix + "-resize-" + column.key,
                     .style = {.width = Dimension::points(column_handle_width),
                               .position = Position::absolute,
                               .top = 0.f,
                               .right = 0.f,
                               .bottom = 0.f},
                     .source = source};
    handle->part = "resize_handle";
    handle->look = column_handle_look();
    handle->properties[std::string(property_names::separator)] = true;
    handle->properties["labelled_by"] = NodeReference{name};
    handle->action = resize;
    handle->arguments = {{"key", CommandValue(column.key)}};
    handle->column = ColumnControl{prefix + "-column-" + column.key, column.min_width};
    auto label = "Resize " + column.label;
    if (column.width.kind == GridTrack::Kind::points)
        label += ": " + format_number(std::round(double(column.width.value) * 10) / 10) + " logical units";
    handle->children.push_back(
        Text(std::move(label), {.id = name, .style = {.display = Display::none}, .source = source}));
    return Element(std::move(handle));
}

detail::Lowerer::SizedColumns detail::Lowerer::sized(std::vector<TableColumn> columns,
                                                     const std::optional<Binding<ColumnWidths>>& widths,
                                                     const ReactiveRuntime& runtime, std::vector<Diagnostic>& errors) {
    SizedColumns made{std::move(columns), {}, {}};
    if (!widths) return made;
    const auto given = read(*widths, runtime, errors);
    if (!given) return made;
    for (auto& column : made.columns) {
        const auto kind = column.width.kind;
        // table_tracks reports what is not a width.
        if (!std::isfinite(column.min_width) || column.min_width < 0 || kind == GridTrack::Kind::automatic) continue;
        // A column declared narrower than the least width starts from there.
        if (kind == GridTrack::Kind::points) column.min_width = std::min(column.min_width, column.width.value);
        const auto found = given->points.find(column.key);
        // What the state holds may be from a file, so it is brought into range rather than reported.
        if (found != given->points.end() && std::isfinite(found->second)) {
            const float most = std::max(max_column_width, column.min_width);
            column.width = GridTrack::points(std::clamp(found->second, column.min_width, most));
        }
    }
    made.resize = action(*widths);
    made.bindings = {{made.resize, BoundCommand{.state = state(*widths)}}};
    return made;
}

// A body cell addressed by its row and column, named by its column header and carrying the host's value.
// The caller adds its content.
std::shared_ptr<detail::ElementData> detail::Lowerer::value_cell(const std::string& prefix, const std::string& row,
                                                                 const TableColumn& column, const DataGridCell& value,
                                                                 StyleDeclarations style, float before,
                                                                 std::string_view role,
                                                                 const std::optional<SourceLocation>& source) {
    if (value.color) style.color = value.color;
    if (value.weight) style.text.weight = value.weight;
    auto cell = table_cell(table_cell_id(prefix, row, column.key), std::move(style), source, before);
    cell->part = "cell";
    cell->properties["collection_role"] = std::string(role);
    cell->properties["labelled_by"] = NodeReference{prefix + "-column-" + column.key};
    cell->properties["edit_value"] = value.text;
    if (!value.activate.empty()) cell->action = value.activate;
    return cell;
}

Element detail::Lowerer::cell_text(const TableColumn& column, const std::string& text, Props props) {
    if (column.wrap) return Text(text, std::move(props));
    std::string line;
    line.reserve(text.size());
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '\r' && i + 1 < text.size() && text[i + 1] == '\n') continue;
        line += text[i] == '\n' || text[i] == '\r' ? ' ' : text[i];
    }
    auto shown = Text(std::move(line), std::move(props));
    auto& defaults = std::const_pointer_cast<ElementData>(shown.data_)->defaults.edit();
    defaults.width = Dimension::max_content();
    defaults.shrink = 0.f;
    return shown;
}

Element detail::Lowerer::table(std::string label, const std::vector<TableColumn>& columns,
                               const std::shared_ptr<const RowIndex>& index, const ReadRow<DataGridRow>& read,
                               TableProps props, bool editable, const std::string& resize) {
    auto owner = std::make_shared<ElementData>();
    owner->props = std::move(props.node);
    const auto prefix = owner->props.id.value_or("");
    const auto& source = owner->props.source;
    // Large tables report each problem once rather than once per offending row.
    const auto error = [&](const char* code, const char* message) {
        if (std::ranges::find(owner->diagnostics, code, &Diagnostic::code) == owner->diagnostics.end())
            owner->diagnostics.push_back({code, Severity::error, {}, message});
    };
    auto tracks =
        table_tracks(*owner, label, columns, props.virtual_rows.has_value(), props.virtual_columns, !resize.empty());
    if (!owner->diagnostics.empty()) return Element(std::move(owner));
    // Count the owner, title and every row with its cell Boxes and Text nodes. The document
    // limit also covers the surrounding tree and any extra descendants supplied as editors.
    if (!props.virtual_rows && index->size() >= (max_document_nodes - 2) / (1 + 2 * columns.size())) {
        error("table_limit", "Keep the table within document node limits.");
        return Element(std::move(owner));
    }
    if (index->bad_keys) error("table_row_key", "Give each table row a unique nonempty key.");
    if (!index->cells_match(columns.size()))
        error("table_cell_count", "Supply one cell for every table column, in column order.");
    if (index->edited_action) error("table_cell_action", "Put an edited cell's actions on its editor.");
    if (!owner->diagnostics.empty()) return Element(std::move(owner));

    std::vector<RealizedRow> realized;
    if (props.virtual_rows) {
        realized = realize_rows(*owner, std::move(*props.virtual_rows), index, prefix + "-header", prefix + "-row-",
                                !editable, props.virtual_columns ? virtual_columns(*owner, columns, false) : nullptr);
        if (!owner->diagnostics.empty()) return Element(std::move(owner));
        realize_columns(*owner, columns, tracks);
    }
    table_frame(*owner, std::move(label), editable ? "data_grid" : "table", columns, tracks, std::move(props.header),
                resize);
    const auto lower = [&](std::size_t at) {
        DataGridRow made;
        const auto& record = read(index->row(at).item, made);
        auto row = table_row(prefix + "-row-" + record.key, {}, tracks, source);
        row->part = "row";
        row->look = row_look(false, true, props.striped && at % 2 == 1);
        row->properties["collection_role"] = std::string("table_row");
        for (const auto& [i, before] : tracks.columns) {
            const auto& value = record.cells[i];
            auto cell = value_cell(prefix, record.key, columns[i], value, props.cell, before,
                                   editable ? "grid_cell" : "cell", source);
            cell->children.push_back(value.editor ? *value.editor
                                                  : cell_text(columns[i], value.text, {.source = source}));
            row->children.push_back(Element(std::move(cell)));
        }
        return row;
    };
    if (!props.virtual_rows)
        for (std::size_t at = 0; at < index->size(); ++at) owner->children.push_back(Element(lower(at)));
    else
        for (const auto& place : realized) {
            auto row = lower(place.row);
            place_row(*row, place);
            owner->children.push_back(Element(std::move(row)));
        }
    return Element(std::move(owner));
}

Element Table(std::string label, std::vector<TableColumn> columns, std::vector<TableRow> rows, TableProps props) {
    return Table(std::move(label), std::move(columns), share_rows(std::move(rows)), std::move(props));
}

Element Table(std::string label, std::vector<TableColumn> columns, SharedRows<TableRow> rows, TableProps props) {
    using L = detail::Lowerer;
    const auto again = detail::again(props, [=](TableProps p) { return Table(label, columns, rows, std::move(p)); });
    const auto read = [](const void* item, DataGridRow& made) -> const DataGridRow& {
        const auto& row = *static_cast<const TableRow*>(item);
        made.key = row.key;
        for (const auto& text : row.cells) made.cells.push_back({text});
        return made;
    };
    if (props.widths)
        return L::resizable(std::move(props), std::move(columns),
                            [=](const std::vector<TableColumn>& shown, TableProps p, const std::string& resize) {
                                return L::table(label, shown, L::index(rows), read, std::move(p), false, resize);
                            });
    return L::attach(again, L::table(std::move(label), columns, L::index(rows), read, std::move(props), false));
}

Element Table(std::string label, Binding<std::string> selected, std::vector<TableColumn> columns,
              std::vector<TableRow> rows, TableProps props) {
    return Table(std::move(label), std::move(selected), std::move(columns), share_rows(std::move(rows)),
                 std::move(props));
}

Element Table(std::string label, Binding<std::string> selected, std::vector<TableColumn> columns,
              SharedRows<TableRow> rows, TableProps props) {
    using L = detail::Lowerer;
    return L::deferred(std::move(props),
                       [label, selected, columns, rows](const ReactiveRuntime& runtime, TableProps p) {
                           std::vector<Diagnostic> errors;
                           const auto key = L::read(selected, runtime, errors);
                           auto widths = L::sized(columns, p.widths, runtime, errors);
                           if (!errors.empty()) return L::rejected(std::move(errors), p.node);
                           const auto action = L::action(selected);
                           const auto index = L::index(rows);
                           // The rows are the host's and may leave with their key still in the state.
                           std::optional<std::string> chosen;
                           if (!key->empty() && index->find_row(*key)) chosen = *key;
                           const auto read = [&](const void* item, TreeTableRow& made) -> const TreeTableRow& {
                               const auto& row = *static_cast<const TableRow*>(item);
                               made.key = row.key;
                               for (const auto& text : row.cells) made.cells.push_back({text});
                               made.action = action;
                               made.arguments = {{"key", CommandValue(row.key)}};
                               return made;
                           };
                           TreeTableProps table{.node = std::move(p.node),
                                                .header = std::move(p.header),
                                                .cell = std::move(p.cell),
                                                .striped = p.striped,
                                                .virtual_rows = std::move(p.virtual_rows),
                                                .virtual_columns = p.virtual_columns};
                           widths.bindings.push_back({action, BoundCommand{.state = L::state(selected)}});
                           return L::bound_to(L::tree_table(label, std::move(chosen), widths.columns, index, read,
                                                            std::move(table), true, {}, widths.resize),
                                              std::move(widths.bindings));
                       });
}

Element DataGrid(std::string label, std::vector<TableColumn> columns, std::vector<DataGridRow> rows, TableProps props) {
    return DataGrid(std::move(label), std::move(columns), share_rows(std::move(rows)), std::move(props));
}

Element DataGrid(std::string label, std::vector<TableColumn> columns, SharedRows<DataGridRow> rows, TableProps props) {
    using L = detail::Lowerer;
    if (props.widths)
        return L::resizable(std::move(props), std::move(columns),
                            [=](const std::vector<TableColumn>& shown, TableProps p, const std::string& resize) {
                                return L::table(label, shown, L::index(rows), L::read_row<DataGridRow>, std::move(p),
                                                true, resize);
                            });
    const auto again = detail::again(props, [=](TableProps p) { return DataGrid(label, columns, rows, std::move(p)); });
    return L::attach(
        again, L::table(std::move(label), columns, L::index(rows), L::read_row<DataGridRow>, std::move(props), true));
}

Element detail::Lowerer::tree_table(std::string label, ChosenKeys chosen, const std::vector<TableColumn>& columns,
                                    const std::shared_ptr<const RowIndex>& index, const ReadRow<TreeTableRow>& read,
                                    TreeTableProps props, bool flat, const std::string& bound,
                                    const std::string& resize) {
    auto owner = std::make_shared<ElementData>();
    owner->props = std::move(props.node);
    const auto prefix = owner->props.id.value_or("");
    const auto source = owner->props.source;
    // Large trees report each problem once rather than once per offending row.
    const auto error = [&](const char* code, const char* message) {
        if (std::none_of(owner->diagnostics.begin(), owner->diagnostics.end(),
                         [&](const Diagnostic& diagnostic) { return diagnostic.code == code; }))
            owner->diagnostics.push_back({code, Severity::error, {}, message});
    };
    auto tracks =
        table_tracks(*owner, label, columns, props.virtual_rows.has_value(), props.virtual_columns, !resize.empty());
    if (!std::isfinite(props.indent) || props.indent < 0)
        error("tree_table_indent", "Use a finite nonnegative indent per level.");
    if (!owner->diagnostics.empty()) return Element(std::move(owner));
    // Count every row, collapsed ones included, before building any. A row holds its name line, the
    // disclosure Box with its icon and display-none name, and a Box and Text per cell; the limit also covers
    // the owner, title and header, and the document limit covers the surrounding tree and any editors.
    const std::size_t limit = (max_document_nodes - 3 - 2 * columns.size()) / (5 + 2 * columns.size());
    if (index->too_deep) error("collection_limit", tree_depth_message(*index).c_str());
    if (index->size() > limit && !props.virtual_rows)
        error("table_limit", "Keep the tree table within document node limits.");
    if (!owner->diagnostics.empty()) return Element(std::move(owner));

    owner->disabled = props.disabled;
    if (chosen.multiple) owner->properties["multiselectable"] = true;
    if (index->bad_keys) error("collection_keys", "Supply unique nonempty item keys across the collection.");
    if (index->missing_action && bound.empty() && !props.select)
        error("tree_table_action", "Give each tree table row a host action.");
    if (index->missing_toggle && !props.toggle) error("tree_toggle", "Give each tree branch a host toggle action.");
    if (props.toggle && !props.toggle->arguments().empty())
        error("tree_toggle_arguments", "Give TreeTableProps::toggle a command without arguments.");
    if (index->bad_leaf) error("tree_leaf", "Leaves cannot be expanded or declare a toggle action.");
    if (!index->cells_match(columns.size()))
        error("table_cell_count", "Supply one cell for every table column, in column order.");
    if (index->edited_action) error("table_cell_action", "Put an edited cell's actions on its editor.");
    const SelectionCheck selection(chosen, *index);
    if (const auto* problem = selection.problem()) error("collection_selection", problem);
    if (!owner->diagnostics.empty()) return Element(std::move(owner));
    std::vector<RealizedRow> realized;
    if (props.virtual_rows) {
        realized =
            realize_rows(*owner, std::move(*props.virtual_rows), index, prefix + "-header", prefix + "-item-",
                         props.disabled, props.virtual_columns ? virtual_columns(*owner, columns, true) : nullptr);
        if (!owner->diagnostics.empty()) return Element(std::move(owner));
        realize_columns(*owner, columns, tracks);
    }
    table_frame(*owner, std::move(label), "tree_table", columns, tracks, std::move(props.header), resize);
    const auto line_part = [&](StyleDeclarations style) {
        auto part = std::make_shared<ElementData>();
        part->props = {.style = std::move(style), .source = source};
        return part;
    };
    // `position` counts the rows expansion shows, for striping.
    const auto lower = [&](std::size_t at, std::size_t position) {
        const auto [key, item, depth, shown, disabled, branch] = index->row(at);
        TreeTableRow made;
        const auto& value = read(item, made);
        const bool selected = selection.selected(value.key);
        const auto id = prefix + "-item-" + value.key;
        auto style = selected ? props.selected : StyleDeclarations{};
        style.display = shown ? Display::grid : Display::none;
        auto row = table_row(id, std::move(style), tracks, source);
        row->part = "row";
        row->look = row_look(true, true, props.striped && shown && position % 2 == 1);
        row->properties["collection_role"] = std::string("tree_item");
        row->properties["selected"] = selected;
        row->properties["labelled_by"] = NodeReference{prefix + "-label-" + value.key};
        if (const auto parent = index->parent(at); parent != no_row)
            row->properties["tree_parent"] = NodeReference{prefix + "-item-" + *index->row(parent).key};
        if (!value.action.empty()) {
            row->action = value.action;
            row->arguments = value.arguments;
        } else if (!bound.empty()) {
            row->action = bound;
            row->arguments = {{"key", CommandValue(value.key)}};
        } else if (props.select) {
            row->action = props.select->id();
            row->arguments = props.select->arguments();
        }
        row->disabled = disabled;
        const auto& toggle = value.toggle_action.empty() && props.toggle ? props.toggle->id() : value.toggle_action;
        if (branch) {
            row->properties["expanded"] = value.expanded;
            row->events["expand"] = toggle;
            row->events["collapse"] = toggle;
        }
        if (value.cells.size() == columns.size())
            for (const auto& [i, before] : tracks.columns) {
                const auto& cell_value = value.cells[i];
                auto cell =
                    value_cell(prefix, value.key, columns[i], cell_value, props.cell, before, "grid_cell", source);
                if (i > 0) {
                    if (cell_value.editor)
                        cell->children.push_back(*cell_value.editor);
                    else
                        cell->children.push_back(cell_text(columns[i], cell_value.text, {.source = source}));
                    row->children.push_back(Element(std::move(cell)));
                    continue;
                }
                // The first cell indents its line by level and leads it with the disclosure, or a
                // spacer as wide on leaves, so names at one level line up.
                auto line = line_part({.direction = FlexDirection::row,
                                       .align = Align::center,
                                       .padding = Edges{0, 0, 0, static_cast<float>(depth - 1) * props.indent},
                                       .gap = 4.f});
                const StyleDeclarations marker{
                    .justify = Justify::center, .align = Align::center, .width = Dimension::points(16), .shrink = 0.f};
                if (branch) {
                    line->children.push_back(
                        Element(disclosure_toggle(prefix, value.key, value.expanded, toggle, source)));
                } else if (!flat) {
                    line->children.push_back(Element(line_part(marker)));
                }
                Props name{.id = prefix + "-label-" + value.key, .source = source};
                if (cell_value.editor) {
                    // The display-none name keeps naming the row while the editor shows a draft.
                    auto editor = std::make_shared<ElementData>(*cell_value.editor->data_);
                    if (!editor->props.style.grow) editor->props.style.grow = 1.f;
                    line->children.push_back(Element(std::move(editor)));
                    name.style.display = Display::none;
                }
                line->children.push_back(cell_text(columns[i], cell_value.text, std::move(name)));
                cell->children.push_back(Element(std::move(line)));
                row->children.push_back(Element(std::move(cell)));
            }
        return row;
    };
    if (!props.virtual_rows) {
        std::size_t position = 0;
        for (std::size_t at = 0; at < index->size(); ++at)
            owner->children.push_back(Element(lower(at, index->row(at).shown ? position++ : 0)));
    } else {
        for (const auto& place : realized) {
            auto row = lower(place.row, place.position ? place.position - 1 : 0);
            place_row(*row, place);
            owner->children.push_back(Element(std::move(row)));
        }
    }
    return Element(std::move(owner));
}

namespace {
template<class Selection>
Element tree_table(std::string label, Selection selected, std::vector<TableColumn> columns,
                   SharedRows<TreeTableRow> rows, TreeTableProps props) {
    using L = detail::Lowerer;
    if (props.widths)
        return L::resizable(std::move(props), std::move(columns),
                            [=](const std::vector<TableColumn>& shown, TreeTableProps p, const std::string& resize) {
                                return L::tree_table(label, selected, shown, L::index(rows), L::read_row<TreeTableRow>,
                                                     std::move(p), false, {}, resize);
                            });
    const auto again = detail::again(
        props, [=](TreeTableProps p) { return tree_table(label, selected, columns, rows, std::move(p)); });
    return L::attach(again, L::tree_table(std::move(label), std::move(selected), columns, L::index(rows),
                                          L::read_row<TreeTableRow>, std::move(props)));
}
} // namespace

Element TreeTable(std::string label, std::optional<std::string> selected, std::vector<TableColumn> columns,
                  std::vector<TreeTableRow> rows, TreeTableProps props) {
    return tree_table(std::move(label), std::move(selected), std::move(columns), share_rows(std::move(rows)),
                      std::move(props));
}

Element TreeTable(std::string label, std::optional<std::string> selected, std::vector<TableColumn> columns,
                  SharedRows<TreeTableRow> rows, TreeTableProps props) {
    return tree_table(std::move(label), std::move(selected), std::move(columns), std::move(rows), std::move(props));
}

Element TreeTable(std::string label, MultipleSelection selected, std::vector<TableColumn> columns,
                  std::vector<TreeTableRow> rows, TreeTableProps props) {
    return tree_table(std::move(label), std::move(selected), std::move(columns), share_rows(std::move(rows)),
                      std::move(props));
}

Element TreeTable(std::string label, MultipleSelection selected, std::vector<TableColumn> columns,
                  SharedRows<TreeTableRow> rows, TreeTableProps props) {
    return tree_table(std::move(label), std::move(selected), std::move(columns), std::move(rows), std::move(props));
}

Element TreeTable(std::string label, Binding<std::string> selected, std::vector<TableColumn> columns,
                  std::vector<TreeTableRow> rows, TreeTableProps props) {
    return TreeTable(std::move(label), std::move(selected), std::move(columns), share_rows(std::move(rows)),
                     std::move(props));
}

Element TreeTable(std::string label, Binding<std::string> selected, std::vector<TableColumn> columns,
                  SharedRows<TreeTableRow> rows, TreeTableProps props) {
    using L = detail::Lowerer;
    return L::deferred(
        std::move(props), [label, selected, columns, rows](const ReactiveRuntime& runtime, TreeTableProps p) {
            std::vector<Diagnostic> errors;
            const auto key = L::read(selected, runtime, errors);
            auto widths = L::sized(columns, p.widths, runtime, errors);
            if (!errors.empty()) return L::rejected(std::move(errors), p.node);
            const auto action = L::action(selected);
            const auto index = L::index(rows);
            // The rows are the host's and may leave with their key still in the state.
            std::optional<std::string> chosen;
            if (!key->empty() && index->find_row(*key)) chosen = *key;
            widths.bindings.push_back({action, BoundCommand{.state = L::state(selected)}});
            return L::bound_to(L::tree_table(label, std::move(chosen), widths.columns, index, L::read_row<TreeTableRow>,
                                             std::move(p), false, action, widths.resize),
                               std::move(widths.bindings));
        });
}

std::vector<std::string> selectable_keys(const std::vector<TreeTableRow>& rows) {
    std::vector<std::string> keys;
    std::function<void(const std::vector<TreeTableRow>&, std::size_t)> walk = [&](const auto& level,
                                                                                  std::size_t depth) {
        for (const auto& row : level) {
            if (row.disabled) continue;
            keys.push_back(row.key);
            if (row.expanded && depth < max_tree_depth) walk(row.children, depth + 1);
        }
    };
    walk(rows, 1);
    return keys;
}

Element PropertyGrid(std::vector<InspectorRow> rows, PropertyGridProps props) {
    const auto again = detail::again(props, [=](PropertyGridProps p) { return PropertyGrid(rows, std::move(p)); });
    auto data = std::make_shared<detail::ElementData>();
    if (rows.empty())
        data->diagnostics.push_back(
            {"property_grid_rows", Severity::error, {}, "Supply at least one InspectorRow to the PropertyGrid."});
    for (auto& row : rows) {
        if (row.wide_) {
            // A copy of the shared description gains the span; other occurrences keep their own.
            auto wide = std::move(row.control_);
            if (wide.data_ && !wide.data_->props.style.grid_column_span) {
                auto spanning = std::make_shared<detail::ElementData>(*wide.data_);
                spanning->props.style.grid_column_span = std::uint16_t{2};
                wide = Element(std::move(spanning));
            }
            data->children.push_back(std::move(wide));
            continue;
        }
        if (row.caption_) {
            data->children.push_back(std::move(*row.caption_));
        } else {
            auto caption = std::move(row.caption_props_);
            if (!caption.id && !row.target_.empty()) caption.id = row.target_ + "-caption";
            caption.classes.insert(caption.classes.end(), props.caption_classes.begin(), props.caption_classes.end());
            data->children.push_back(Label(std::move(*row.text_), std::move(row.target_), std::move(caption)));
        }
        data->children.push_back(std::move(row.control_));
    }
    auto& style = props.node.style;
    if (style.display != Display::none) style.display = Display::grid;
    style.grid_columns = std::vector<GridTrack>{props.caption_column, props.control_column};
    style.grid_rows = std::vector<GridTrack>{};
    style.grid_auto_rows = std::optional<GridTrack>{GridTrack{}};
    if (!style.column_gap) style.column_gap = 8.f;
    if (!style.row_gap) style.row_gap = 8.f;
    data->props = std::move(props.node);
    return detail::Lowerer::attach(again, Element(std::move(data)));
}

Element Dropdown(std::string label, std::string selected, std::vector<DropdownOption> options,
                 std::string toggle_action, DropdownProps props) {
    const auto again = detail::again(
        props, [=](DropdownProps p) { return Dropdown(label, selected, options, toggle_action, std::move(p)); });
    std::vector<Diagnostic> errors;
    std::set<std::string> keys;
    const DropdownOption* chosen = nullptr;
    for (const auto& option : options) {
        if (option.key.empty() || !keys.insert(option.key).second)
            errors.push_back({"dropdown_options", Severity::error, {}, "Supply unique nonempty Dropdown option keys."});
        if (option.key == selected) chosen = &option;
    }
    if (!chosen)
        errors.push_back({"dropdown_selection", Severity::error, {}, "Select an existing Dropdown option key."});
    auto control = [&](const std::string& suffix) {
        Props node;
        if (props.node.id) node.id = *props.node.id + suffix;
        node.source = props.node.source;
        return node;
    };
    std::vector<Element> children;
    // The trigger shows its label, the chosen option's label and a chevron, down while closed and up while open, as
    // parts of their own; the label and value name it and `expanded` says whether the options show.
    auto trigger = std::make_shared<detail::ElementData>();
    trigger->props = control("-trigger");
    trigger->props.style.direction = FlexDirection::row;
    trigger->props.style.align = Align::center;
    trigger->props.style.gap = 4.f;
    trigger->disabled = props.disabled;
    trigger->action = std::move(toggle_action);
    trigger->part = "trigger";
    const auto shown = [&](std::string text, const char* name) {
        return detail::Lowerer::part(Text(std::move(text), {.source = props.node.source}), name);
    };
    trigger->children.push_back(shown(label + ":", "label"));
    trigger->children.push_back(shown(chosen ? chosen->label : selected, "value"));
    trigger->properties["expanded"] = props.expanded;
    trigger->children.push_back(
        detail::Lowerer::part(detail::Lowerer::chevron(props.expanded ? detail::Chevron::up : detail::Chevron::down,
                                                       std::nullopt, props.node.source),
                              "marker"));
    children.push_back(Element(std::move(trigger)));
    // Each option starts with a check column, which marks the chosen one.
    if (props.expanded) {
        for (auto& option : options) {
            auto node = control("-option-" + option.key);
            node.style.direction = FlexDirection::row;
            node.style.align = Align::center;
            node.style.gap = 6.f;
            auto button = detail::Lowerer::button(
                option.label, std::move(option.action), {},
                {.node = std::move(node), .disabled = props.disabled || option.disabled}, false);
            auto data = std::const_pointer_cast<detail::ElementData>(button.data_);
            data->children.insert(data->children.begin(),
                                  detail::Lowerer::choice_check(option.key == selected, props.node.source));
            children.push_back(std::move(button));
        }
    }
    auto data = std::make_shared<detail::ElementData>();
    props.node.style.direction = FlexDirection::column;
    if (!props.node.style.gap) props.node.style.gap = 8.f;
    data->props = std::move(props.node);
    data->children = std::move(children);
    data->diagnostics = std::move(errors);
    data->owns_parts = true;
    return detail::Lowerer::attach(again, Element(std::move(data)));
}

std::string detail::Lowerer::choice(const std::string& selected, const std::string& key, const std::string& own,
                                    const std::string& kind, std::vector<Diagnostic>& errors) {
    const bool segment =
        !key.empty() && key.front() >= 'a' && key.front() <= 'z' && std::all_of(key.begin(), key.end(), [](char c) {
            return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
        });
    auto action = selected + "." + key;
    if (!own.empty())
        errors.push_back({"binding_action",
                          Severity::error,
                          {},
                          "Leave bound " + kind + " '" + key + "' without an action; it requests " + action + "."});
    if (!segment || action.size() > 128)
        errors.push_back({"binding_key",
                          Severity::error,
                          {},
                          "Key bound " + kind + " '" + key +
                              "' with a lower-case letter followed by lower-case letters, digits or underscores, "
                              "within the 128-byte command ID " +
                              selected + ".<key>."});
    return action;
}

Element Dropdown(std::string label, Binding<std::string> selected, std::vector<DropdownOption> options,
                 Binding<bool> expanded, DropdownProps props) {
    using L = detail::Lowerer;
    return L::deferred(std::move(props), [label, selected, options, expanded](const ReactiveRuntime& runtime,
                                                                              DropdownProps p) {
        std::vector<Diagnostic> errors;
        const auto key = L::read(selected, runtime, errors);
        const auto open = L::read(expanded, runtime, errors);
        const auto fail = [&](const char* code, std::string message) {
            errors.push_back({code, Severity::error, {}, std::move(message)});
        };
        if (p.expanded)
            fail("binding_expanded", "Leave DropdownProps::expanded unset; the bound open state decides it.");
        const auto node = p.node;
        auto shown = options;
        std::vector<std::pair<std::string, BoundCommand>> bindings;
        if (key && open) {
            const auto trigger = node.id ? *node.id + "-trigger" : std::string{};
            bindings.push_back({L::action(expanded), BoundCommand{.state = L::state(expanded), .focus = trigger}});
            for (auto& option : shown) {
                option.action = L::choice(L::action(selected), option.key, option.action, "Dropdown option", errors);
                bindings.push_back({option.action, BoundCommand{.state = L::state(selected),
                                                                .key = option.key,
                                                                .closes = L::state(expanded),
                                                                .focus = trigger}});
            }
        }
        if (!errors.empty()) return L::rejected(std::move(errors), node);
        p.expanded = *open;
        return L::bound_to(Dropdown(label, *key, std::move(shown), L::action(expanded), std::move(p)),
                           std::move(bindings));
    });
}

ComboBoxParts ComboBox(std::string label, std::string selected, std::vector<ComboBoxOption> options,
                       std::string toggle_action, ComboBoxProps props) {
    auto field = std::make_shared<detail::ElementData>();
    const auto prefix = props.node.id.value_or("");
    const auto source = props.node.source;
    auto error = [&](const char* code, const char* message) {
        field->diagnostics.push_back({code, Severity::error, {}, message});
    };
    if (prefix.empty()) error("combobox_id", "Give the ComboBox a stable nonempty author ID.");
    if (label.empty()) error("combobox_label", "Give the ComboBox a nonempty label.");
    if (options.empty()) error("combobox_empty", "Supply at least one ComboBox option.");
    if (options.size() > max_document_nodes) error("combobox_limit", "Keep ComboBox options within document limits.");
    auto part = [&](std::string id) { return Props{.id = std::move(id), .source = source}; };
    // The list is composed apart from the field, so its parts name the field's classes explicitly.
    const auto owners = props.node.classes;
    auto list = std::make_shared<detail::ElementData>();
    if (props.list.id)
        list->diagnostics.push_back(
            {"combobox_list_id", Severity::error, {}, "Leave the ComboBox list ID unset; it is always <id>-list."});
    std::set<std::string> keys;
    const ComboBoxOption* chosen = nullptr;
    auto list_title = part(prefix + "-list-title");
    list_title.style.display = Display::none;
    list->children.push_back(Text(label, std::move(list_title)));
    for (std::size_t i = 0; i < options.size() && i < max_document_nodes; ++i) {
        auto& option = options[i];
        if (option.key.empty() || !keys.insert(option.key).second)
            error("combobox_keys", "Supply unique nonempty ComboBox option keys.");
        if (option.label.empty()) error("combobox_option_label", "Give each ComboBox option a nonempty label.");
        const bool checked = option.key == selected;
        if (checked) chosen = &option;
        auto entry = std::make_shared<detail::ElementData>();
        entry->props = part(prefix + "-option-" + option.key);
        entry->props.style.direction = FlexDirection::row;
        entry->defaults = StyleDeclarations{.align = Align::center, .padding = Edges{2, 4, 2, 4}, .gap = 4.f};
        // An option fills like a menu item under the pointer, while focused and while pressed.
        entry->look = detail::menu_item_look();
        entry->part = "option";
        entry->action = option.action;
        entry->arguments = option.arguments;
        entry->disabled = props.disabled || option.disabled;
        entry->properties["collection_role"] = std::string("option");
        entry->properties["selected"] = checked;
        entry->properties["labelled_by"] = NodeReference{prefix + "-label-" + option.key};
        entry->children.push_back(detail::Lowerer::part(detail::Lowerer::choice_check(checked, source), "check"));
        entry->children.push_back(
            detail::Lowerer::part(Text(option.label, part(prefix + "-label-" + option.key)), "label"));
        list->children.push_back(Element(std::move(entry)));
    }
    if (!chosen && !options.empty()) error("combobox_selection", "Select an existing ComboBox option key.");
    const auto shown = chosen ? chosen->label : std::string{};

    auto title = part(prefix + "-title");
    title.style.display = Display::none;
    field->children.push_back(Text(std::move(label), std::move(title)));
    auto value = part(prefix + "-value");
    value.style.grow = 1.f;
    field->children.push_back(detail::Lowerer::part(Text(shown, std::move(value)), "value"));
    field->children.push_back(detail::Lowerer::part(
        detail::Lowerer::chevron(props.open ? detail::Chevron::up : detail::Chevron::down, prefix + "-arrow", source),
        "marker"));
    field->owns_parts = true;
    field->props = std::move(props.node);
    // The field looks like a text field: a surface inside a border, which hover strengthens and focus colors.
    field->look = own_field_look();
    field->props.style.direction = FlexDirection::row;
    if (!field->props.style.align) field->props.style.align = Align::center;
    if (!field->props.style.gap) field->props.style.gap = 8.f;
    field->action = std::move(toggle_action);
    field->disabled = props.disabled;
    field->combobox = true;
    field->properties["collection_role"] = std::string("combobox");
    field->properties["expanded"] = props.open;
    field->properties["edit_value"] = shown;
    field->properties["labelled_by"] = NodeReference{prefix + "-title"};

    auto list_props = std::move(props.list);
    list_props.id = prefix + "-list";
    for (const auto& name : owners) list_props.classes.push_back(name + "::list");
    if (!list_props.source) list_props.source = source;
    if (!list_props.style.overflow) list_props.style.overflow = Overflow::scroll;
    auto popup = Popup(prefix, list->children,
                       {.node = std::move(list_props), .open = props.open, .side = props.side, .gap = props.gap});
    auto data = std::make_shared<detail::ElementData>(*popup.data_);
    data->disabled = props.disabled;
    data->properties["collection_role"] = std::string("listbox");
    data->properties["labelled_by"] = NodeReference{prefix + "-list-title"};
    data->properties["popup_match_width"] = true;
    data->part_classes = owners;
    data->diagnostics = std::move(list->diagnostics);
    return {Element(std::move(field)), Element(std::move(data))};
}

ComboBoxParts ComboBox(std::string label, Binding<std::string> selected, std::vector<ComboBoxOption> options,
                       Binding<bool> open, ComboBoxProps props) {
    using L = detail::Lowerer;
    // Each part composes the controlled ComboBox from the states and keeps its own half: the field records the
    // toggle and reports why a binding is rejected, the list records the options.
    const auto compose = [label, selected, options, open, props](const ReactiveRuntime& runtime, bool field) {
        std::vector<Diagnostic> errors;
        const auto key = L::read(selected, runtime, errors);
        const auto shown = L::read(open, runtime, errors);
        if (props.open)
            errors.push_back({"binding_expanded",
                              Severity::error,
                              {},
                              "Leave ComboBoxProps::open unset; the bound open state decides it."});
        const auto trigger = props.node.id.value_or("");
        auto choices = options;
        std::vector<std::pair<std::string, BoundCommand>> bindings;
        if (key && shown) {
            if (field) bindings.push_back({L::action(open), BoundCommand{.state = L::state(open), .focus = trigger}});
            for (auto& option : choices) {
                option.action = L::choice(L::action(selected), option.key, option.action, "ComboBox option", errors);
                if (!field)
                    bindings.push_back({option.action, BoundCommand{.state = L::state(selected),
                                                                    .key = option.key,
                                                                    .closes = L::state(open),
                                                                    .focus = trigger}});
            }
        }
        if (!errors.empty()) return field ? L::rejected(std::move(errors), props.node) : L::rejected({}, props.list);
        auto p = props;
        p.open = *shown;
        auto parts = ComboBox(label, *key, std::move(choices), L::action(open), std::move(p));
        return L::bound_to(field ? parts.field : parts.list, std::move(bindings));
    };
    return {
        L::deferred_part(props.node, [compose](const ReactiveRuntime& runtime) { return compose(runtime, true); }),
        L::deferred_part(props.list, [compose](const ReactiveRuntime& runtime) { return compose(runtime, false); })};
}

ComboBoxParts ComboBox(std::string label, std::string selected, std::vector<ComboBoxOption> options,
                       const CommandHandle& select, ComboBoxProps props) {
    using L = detail::Lowerer;
    for (auto& option : options)
        if (option.action.empty()) {
            option.action = select.id();
            option.arguments = select.arguments();
        }
    const auto compose = [label, selected, options, props](const detail::Presenting& presenting, bool field) {
        std::vector<Diagnostic> errors;
        const auto fail = [&](const char* code, const char* message) {
            errors.push_back({code, Severity::error, {}, message});
        };
        if (props.open) fail("binding_expanded", "Leave ComboBoxProps::open unset; the runtime keeps the open list.");
        if (!presenting.open_list)
            fail("combobox_runtime", "Give the ComboBox a toggle action and an open state; only the runtime facade "
                                     "keeps a list open.");
        if (!errors.empty()) return field ? L::rejected(std::move(errors), props.node) : L::rejected({}, props.list);
        const std::string action = "runtime.open_list";
        auto p = props;
        const auto trigger = p.node.id.value_or("");
        p.open = !trigger.empty() && presenting.runtime.snapshot(*presenting.open_list) == trigger;
        auto parts = ComboBox(label, selected, options, action, std::move(p));
        if (!field) return parts.list;
        auto data = std::make_shared<detail::ElementData>(*parts.field.data_);
        data->arguments = {{"key", CommandValue(trigger)}};
        return L::bound_to(Element(std::move(data)),
                           {{action, BoundCommand{.state = *presenting.open_list, .toggles = true}}});
    };
    return {L::deferred_part(props.node, [compose](const detail::Presenting& shown) { return compose(shown, true); }),
            L::deferred_part(props.list, [compose](const detail::Presenting& shown) { return compose(shown, false); })};
}

ColorPickerParts ColorPicker(std::string label, Binding<HsvColor> value, Binding<bool> open, ColorPickerProps props) {
    using L = detail::Lowerer;
    // Each part composes the controlled ColorPicker from the states and keeps its own half: the field records the
    // toggle and reports why a binding is rejected, the panel records the color its controls set.
    const auto compose = [label, value, open, props](const ReactiveRuntime& runtime, bool field) {
        std::vector<Diagnostic> errors;
        const auto color = L::read(value, runtime, errors);
        const auto shown = L::read(open, runtime, errors);
        if (props.open)
            errors.push_back({"binding_expanded",
                              Severity::error,
                              {},
                              "Leave ColorPickerProps::open unset; the bound open state decides it."});
        if (!errors.empty()) return field ? L::rejected(std::move(errors), props.node) : L::rejected({}, props.panel);
        auto p = props;
        p.open = *shown;
        const auto& set = L::action(value);
        auto parts = ColorPicker(label, *color, {.toggle = L::action(open), .area = set, .hue = set}, std::move(p));
        if (field) return L::bound_to(parts.field, {{L::action(open), BoundCommand{.state = L::state(open)}}});
        return L::bound_to(parts.panel, {{set, BoundCommand{.state = L::state(value)}}});
    };
    return {
        L::deferred_part(props.node, [compose](const ReactiveRuntime& runtime) { return compose(runtime, true); }),
        L::deferred_part(props.panel, [compose](const ReactiveRuntime& runtime) { return compose(runtime, false); })};
}

SearchableComboBoxParts SearchableComboBox(std::string label, Value<TextEditState> query,
                                           std::optional<std::string> chosen, std::vector<ComboBoxOption> options,
                                           SearchableComboBoxActions actions, SearchableComboBoxProps props) {
    auto placeholder = std::move(props.placeholder);
    const auto toggle = actions.toggle;
    auto field =
        edit_owner("combobox", "SearchableComboBox", query, std::move(actions.query), props.node, props.disabled);
    // edit_owner reports a missing ID as combobox_id; this widget keeps its own code.
    field->diagnostics.clear();
    const auto prefix = props.node.id.value_or("");
    const auto source = props.node.source;
    auto error = [&](const char* code, const char* message) {
        field->diagnostics.push_back({code, Severity::error, {}, message});
    };
    if (prefix.empty()) error("searchable_combobox_id", "Give the SearchableComboBox a stable nonempty author ID.");
    if (label.empty()) error("searchable_combobox_label", "Give the SearchableComboBox a nonempty label.");
    if (toggle.empty()) error("searchable_combobox_toggle", "Give the SearchableComboBox a toggle action.");
    if (options.size() > max_document_nodes)
        error("searchable_combobox_limit", "Keep SearchableComboBox options within document limits.");
    auto part = [&](std::string id) { return Props{.id = std::move(id), .source = source}; };

    field->look = own_field_look();
    auto& style = field->props.style;
    style.direction = FlexDirection::row;
    if (!style.align) style.align = Align::center;
    if (!style.gap) style.gap = 4.f;
    field->properties["expanded"] = props.open;
    field->events["expand"] = toggle;
    field->events["collapse"] = toggle;
    field->searchable = std::move(actions.active);
    auto title = part(prefix + "-label");
    title.style.display = Display::none;
    field->children.push_back(Text(label, std::move(title)));
    std::vector<Element> text{
        Element(edit_part_text(query, detail::ElementData::EditPart::value, prefix + "-value", source))};
    if (!placeholder.empty()) {
        auto hint = std::make_shared<detail::ElementData>();
        hint->kind = NodeKind::text;
        hint->props = {.id = prefix + "-placeholder", .source = source};
        hint->look = placeholder_look();
        hint->text = Value<std::string>(std::move(placeholder));
        text.push_back(detail::Lowerer::presence_part(std::move(hint), query, true));
    }
    field->children.push_back(
        Row(std::move(text), {.id = prefix + "-field",
                              .style = {.align = Align::center, .overflow = Overflow::clip, .grow = 1.f, .shrink = 1.f},
                              .source = source}));
    field->children.push_back(Column(
        {detail::Lowerer::chevron(props.open ? detail::Chevron::up : detail::Chevron::down, std::nullopt, source)},
        {.id = prefix + "-arrow",
         .style = {.justify = Justify::center, .align = Align::center, .width = Dimension::points(20), .shrink = 0.f},
         .source = source}));

    std::vector<Diagnostic> list_errors;
    if (props.list.id)
        list_errors.push_back({"searchable_combobox_list_id",
                               Severity::error,
                               {},
                               "Leave the SearchableComboBox list ID unset; it is always <id>-list."});
    std::vector<Element> rows;
    auto list_title = part(prefix + "-list-title");
    list_title.style.display = Display::none;
    rows.push_back(Text(label, std::move(list_title)));
    std::set<std::string> keys;
    bool active_found = !props.active;
    for (std::size_t i = 0; i < options.size() && i < max_document_nodes; ++i) {
        auto& option = options[i];
        if (option.key.empty() || !keys.insert(option.key).second)
            error("searchable_combobox_keys", "Supply unique nonempty SearchableComboBox option keys.");
        if (option.label.empty())
            error("searchable_combobox_option_label", "Give each SearchableComboBox option a nonempty label.");
        const bool active = props.active == option.key;
        if (active) active_found = !option.disabled && !props.disabled;
        auto entry = std::make_shared<detail::ElementData>();
        entry->props = part(prefix + "-option-" + option.key);
        StyleDeclarations generated{.direction = FlexDirection::row, .padding = Edges{2, 4, 2, 4}, .gap = 4.f};
        if (active) {
            auto highlighted = props.active_style;
            if (!highlighted.direction) highlighted.direction = generated.direction;
            if (!highlighted.padding) highlighted.padding = generated.padding;
            if (!highlighted.gap) highlighted.gap = generated.gap;
            generated = std::move(highlighted);
        }
        entry->props.style = std::move(generated);
        entry->action = option.action;
        entry->disabled = props.disabled || option.disabled;
        // Focus stays in the field; the active option is the listbox's selected option.
        entry->properties["focusable"] = false;
        entry->properties["collection_role"] = std::string("option");
        entry->properties["selected"] = active;
        entry->look = detail::selectable_row_look();
        entry->properties["labelled_by"] = NodeReference{prefix + "-label-" + option.key};
        entry->children.push_back(detail::Lowerer::choice_check(chosen == option.key, source));
        entry->children.push_back(Text(option.label, part(prefix + "-label-" + option.key)));
        rows.push_back(Element(std::move(entry)));
    }
    if (!active_found)
        error("searchable_combobox_active", "Make an enabled shown option active, or pass nullopt for none.");
    if (options.empty()) {
        rows.push_back(detail::Lowerer::looked(Text(std::move(props.empty), part(prefix + "-empty")), muted_look()));
    }

    auto list_props = std::move(props.list);
    list_props.id = prefix + "-list";
    if (!list_props.source) list_props.source = source;
    if (!list_props.style.overflow) list_props.style.overflow = Overflow::scroll;
    if (!list_props.style.max_height) list_props.style.max_height = props.list_height;
    auto popup = Popup(prefix, std::move(rows),
                       {.node = std::move(list_props), .open = props.open, .side = props.side, .gap = props.gap});
    auto data = std::make_shared<detail::ElementData>(*popup.data_);
    data->disabled = props.disabled;
    data->properties["collection_role"] = std::string("listbox");
    data->properties["labelled_by"] = NodeReference{prefix + "-list-title"};
    data->properties["popup_match_width"] = true;
    data->diagnostics = std::move(list_errors);
    return {Element(std::move(field)), Element(std::move(data))};
}

std::vector<ComboBoxOption> search_options(std::vector<ComboBoxOption> options, std::string_view query,
                                           std::optional<std::string_view> chosen) {
    if (chosen) {
        const auto found = std::find_if(options.begin(), options.end(),
                                        [&](const ComboBoxOption& option) { return option.key == *chosen; });
        if (found != options.end() && found->label == query) return options;
    }
    return filter_items(std::move(options), query);
}

std::optional<std::string> active_option(const std::vector<ComboBoxOption>& shown,
                                         std::optional<std::string_view> preferred) {
    if (preferred)
        for (const auto& option : shown)
            if (option.key == *preferred && !option.disabled) return option.key;
    for (const auto& option : shown)
        if (!option.disabled) return option.key;
    return std::nullopt;
}

namespace {
// sRGB transfer function decoding one encoded component to linear light.
float linear_component(double encoded) { return static_cast<float>(srgb_to_linear(encoded)); }
// Gradients interpolate in linear light, so dense sRGB samples keep the hue ramp near the sRGB model.
constexpr int color_picker_hue_stops = 49;
// Overlay alpha samples; between them alpha interpolates linearly.
constexpr int color_picker_area_stops = 17;
std::string percent(double fraction) { return std::to_string(std::lround(fraction * 100)) + "%"; }
} // namespace

namespace {
// The ColorPicker panel: the popup surface with 8 units of padding, which hold the thumbs.
std::shared_ptr<const WidgetLook> color_panel_look() {
    static const auto look = [] {
        auto result = *popup_surface_look();
        result.declarations.padding = Edges{8, 8, 8, 8};
        return std::make_shared<const WidgetLook>(std::move(result));
    }();
    return look;
}
// A ColorPicker swatch's edge, which sets it apart from the field in either palette.
std::shared_ptr<const WidgetLook> swatch_look() {
    static const auto look = std::make_shared<const WidgetLook>(
        WidgetLook{.variables = {token_binding("border_color", WidgetToken::border_strong)}});
    return look;
}
} // namespace

ColorPickerParts ColorPicker(std::string label, HsvColor value, ColorPickerActions actions, ColorPickerProps props) {
    auto field = std::make_shared<detail::ElementData>();
    const auto prefix = props.node.id.value_or("");
    const auto source = props.node.source;
    auto error = [&](const char* code, const char* message) {
        field->diagnostics.push_back({code, Severity::error, {}, message});
    };
    if (prefix.empty()) error("color_picker_id", "Give the ColorPicker a stable nonempty author ID.");
    if (label.empty()) error("color_picker_label", "Give the ColorPicker a nonempty label.");
    if (!valid(value))
        error("color_picker_value",
              "Supply a finite hue in [0, 360] and saturation and value in [0, 1] for the ColorPicker.");
    const auto size = props.area;
    const bool sized = std::isfinite(size.width) && std::isfinite(size.height) && size.width > 0 && size.height > 0;
    if (!sized) error("color_picker_area", "Supply a finite positive ColorPicker area size.");
    std::vector<Diagnostic> panel_errors;
    if (props.panel.id)
        panel_errors.push_back({"color_picker_panel_id",
                                Severity::error,
                                {},
                                "Leave the ColorPicker panel ID unset; it is always <id>-panel."});
    const auto shown = valid(value) ? value : HsvColor{};
    const auto color = to_color(shown);
    const auto hex = format_hex_color(color);
    const float width = sized ? size.width : 1, height = sized ? size.height : 1;
    auto part = [&](const std::string& suffix) { return Props{.id = prefix + suffix, .source = source}; };
    auto hidden = [&](std::string text, const std::string& suffix) {
        auto node = part(suffix);
        node.style.display = Display::none;
        return Text(std::move(text), std::move(node));
    };
    // Absolute, input-transparent decoration inside a panel control's padding box.
    auto decoration = [&](const std::string& suffix, StyleDeclarations style) {
        auto data = std::make_shared<detail::ElementData>();
        data->props = part(suffix);
        data->props.style = std::move(style);
        data->props.style.position = Position::absolute;
        data->properties["pointer_events"] = false;
        return Element(std::move(data));
    };
    // A focusable panel control named by its display-none label.
    auto control = [&](const std::string& suffix, std::string action, std::string name, StyleDeclarations style) {
        auto data = std::make_shared<detail::ElementData>();
        data->props = part(suffix);
        data->props.style = std::move(style);
        data->action = std::move(action);
        data->disabled = props.disabled;
        data->properties["labelled_by"] = NodeReference{prefix + suffix + "-label"};
        data->children.push_back(hidden(std::move(name), suffix + "-label"));
        return data;
    };

    field->children.push_back(hidden(label, "-title"));
    auto swatch = part("-swatch");
    swatch.style = {.width = Dimension::points(16),
                    .height = Dimension::points(16),
                    .border = Edges{1, 1, 1, 1},
                    .shrink = 0.f,
                    .background = color,
                    .corner_radius = 3.f};
    field->children.push_back(
        detail::Lowerer::looked(detail::Lowerer::part(Column({}, std::move(swatch)), "swatch"), swatch_look()));
    auto value_text = part("-value");
    value_text.style.grow = 1.f;
    field->children.push_back(detail::Lowerer::part(Text(hex, std::move(value_text)), "value"));
    field->look = own_field_look();
    field->owns_parts = true;
    field->props = std::move(props.node);
    field->props.style.direction = FlexDirection::row;
    if (!field->props.style.align) field->props.style.align = Align::center;
    if (!field->props.style.gap) field->props.style.gap = 8.f;
    field->action = std::move(actions.toggle);
    field->color_picker = shown;
    field->disabled = props.disabled;
    field->properties["collection_role"] = std::string("color_picker");
    field->properties["expanded"] = props.open;
    field->properties["edit_value"] = hex;
    field->properties["labelled_by"] = NodeReference{prefix + "-title"};

    // The pure hue, then white desaturating toward the left and black darkening toward the bottom.
    // Overlay alpha follows the decoded sRGB ramps, which keeps the largest and smallest components
    // close to the sRGB model; the middle component of intermediate hues deviates most.
    std::vector<GradientStop> whiten, darken;
    for (int i = 0; i < color_picker_area_stops; ++i) {
        const double t = static_cast<double>(i) / (color_picker_area_stops - 1);
        whiten.push_back({static_cast<float>(t), Color{1, 1, 1, linear_component(1 - t)}});
        darken.push_back({static_cast<float>(t), Color{0, 0, 0, 1 - linear_component(1 - t)}});
    }
    auto area = control("-area", std::move(actions.area),
                        "Saturation " + percent(shown.saturation) + ", value " + percent(shown.value),
                        {.width = Dimension::points(width),
                         .height = Dimension::points(height),
                         .shrink = 0.f,
                         .background = to_color({shown.hue, 1, 1})});
    const auto cover = [&](std::vector<GradientStop> stops, Point end) {
        return StyleDeclarations{.width = Dimension::points(width),
                                 .height = Dimension::points(height),
                                 .left = std::optional<float>{0.f},
                                 .top = std::optional<float>{0.f},
                                 .background_gradient =
                                     Gradient{LinearGradient{{0, 0}, end, {}, {}, std::move(stops)}}};
    };
    area->children.push_back(decoration("-area-white", cover(std::move(whiten), {1, 0})));
    area->children.push_back(decoration("-area-black", cover(std::move(darken), {0, 1})));
    area->children.push_back(
        decoration("-area-thumb", {.width = Dimension::points(12),
                                   .height = Dimension::points(12),
                                   .border = Edges{2, 2, 2, 2},
                                   .border_color = Color{1, 1, 1, 1},
                                   .corner_radius = 6.f,
                                   .left = std::optional<float>{static_cast<float>(shown.saturation * width) - 6},
                                   .top = std::optional<float>{static_cast<float>((1 - shown.value) * height) - 6},
                                   .outline = Outline{1, 0, {0, 0, 0, 0.45f}}}));

    std::vector<GradientStop> hues;
    for (int i = 0; i < color_picker_hue_stops; ++i) {
        const double t = static_cast<double>(i) / (color_picker_hue_stops - 1);
        hues.push_back({static_cast<float>(t), to_color({t * 360, 1, 1})});
    }
    auto hue = control("-hue", std::move(actions.hue), "Hue " + std::to_string(std::lround(shown.hue)) + " degrees",
                       {.width = Dimension::points(width),
                        .height = Dimension::points(12),
                        .shrink = 0.f,
                        .corner_radius = 2.f,
                        .background_gradient = Gradient{LinearGradient{{0, 0}, {1, 0}, {}, {}, std::move(hues)}}});
    hue->children.push_back(
        decoration("-hue-thumb", {.width = Dimension::points(6),
                                  .height = Dimension::points(16),
                                  .border = Edges{1, 1, 1, 1},
                                  .background = Color{1, 1, 1, 1},
                                  .border_color = Color{.1f, .12f, .18f, .85f},
                                  .corner_radius = 2.f,
                                  .left = std::optional<float>{static_cast<float>(shown.hue / 360 * width) - 3},
                                  .top = std::optional<float>{-2.f}}));

    auto panel_props = std::move(props.panel);
    panel_props.id = prefix + "-panel";
    if (!panel_props.source) panel_props.source = source;
    if (!panel_props.style.gap) panel_props.style.gap = 8.f;
    auto popup =
        Popup(prefix, {hidden(std::move(label), "-panel-title"), Element(std::move(area)), Element(std::move(hue))},
              {.node = std::move(panel_props), .open = props.open, .side = props.side, .gap = props.gap});
    auto data = std::make_shared<detail::ElementData>(*popup.data_);
    data->look = color_panel_look();
    data->disabled = props.disabled;
    data->properties["collection_role"] = std::string("group");
    data->properties["labelled_by"] = NodeReference{prefix + "-panel-title"};
    data->diagnostics = std::move(panel_errors);
    return {Element(std::move(field)), Element(std::move(data))};
}

namespace {
std::vector<Diagnostic> slider_range_errors(SliderRange range) {
    const auto span = std::int64_t{range.maximum} - range.minimum;
    if (span <= 0 || range.step <= 0 || span % range.step != 0)
        return {{"slider_range",
                 Severity::error,
                 {},
                 "Set minimum < maximum and a positive step that divides maximum - minimum exactly."}};
    return {};
}
}

Result<int> slider_value_at(SliderRange range, double position) {
    auto errors = slider_range_errors(range);
    if (!errors.empty()) return {std::nullopt, std::move(errors)};
    if (!std::isfinite(position))
        return {std::nullopt,
                {{"slider_position", Severity::error, {}, "Supply a finite normalized Slider position."}}};
    const auto stops = (std::int64_t{range.maximum} - range.minimum) / range.step;
    const auto stop = static_cast<std::int64_t>(std::floor(std::clamp(position, 0., 1.) * stops + 0.5));
    return {static_cast<int>(std::int64_t{range.minimum} + stop * range.step), {}};
}

Element Slider(std::string label, int value, SliderRange range, std::string action, SliderProps props) {
    const auto again =
        detail::again(props, [=](SliderProps p) { return Slider(label, value, range, action, std::move(p)); });
    return detail::Lowerer::attach(again, detail::Lowerer::slider(std::move(label), std::to_string(value),
                                                                  {range, value}, std::move(action), std::move(props)));
}

namespace {
// The looks a Slider's parts share: the track is the thumb's height and stacks a 6-unit control_pressed rail with
// 3-unit corners holding the accent fill under a 16-unit round thumb, a knob disc inside a 1-unit border edge with a
// soft shadow, which shows the focus ring while the Slider has focus; disabled mutes the fill and the thumb's edge.
// The caption has the small gap, as has the space between the caption and the track.
struct SliderLooks {
    std::shared_ptr<const WidgetLook> root, caption, track, fill, rail, thumb;
};
const SliderLooks& slider_looks() {
    const auto shared = [](WidgetLook look) { return std::make_shared<const WidgetLook>(std::move(look)); };
    const auto muted = [](const char* property) {
        return WidgetStateLook{{.disabled = true}, {}, {token_binding(property, WidgetToken::text_disabled)}};
    };
    static const SliderLooks looks{
        .root = shared({.variables = {token_binding("gap", WidgetToken::gap_small)}}),
        .caption = shared({.variables = {token_binding("gap", WidgetToken::gap_small)}}),
        .track = shared({}),
        .fill = shared({.declarations = {.corner_radius = 3.f},
                        .variables = {token_binding("background", WidgetToken::accent)},
                        .states = {muted("background")}}),
        .rail = shared({.declarations = {.corner_radius = 3.f},
                        .variables = {token_binding("background", WidgetToken::control_pressed)}}),
        .thumb = shared({.declarations = {.border = Edges{1, 1, 1, 1}, .corner_radius = 8.f},
                         .variables = {token_binding("background", WidgetToken::knob),
                                       token_binding("box_shadow", WidgetToken::elevation_raised),
                                       token_binding("border_color", WidgetToken::border)},
                         .states = {focus_ring(2, StateSubject::owner), muted("border_color")}})};
    return looks;
}
} // namespace

Element detail::Lowerer::slider(std::string label, std::string shown, SliderControl control, std::string action,
                                SliderProps props) {
    const auto again =
        detail::again(props, [=](SliderProps p) { return slider(label, shown, control, action, std::move(p)); });
    const auto [range, value, length, between] = control;
    auto data = std::make_shared<detail::ElementData>();
    data->diagnostics = slider_range_errors(range);
    if (data->diagnostics.empty() &&
        (value < range.minimum || value > range.maximum || (std::int64_t{value} - range.minimum) % range.step != 0))
        data->diagnostics.push_back({"slider_value",
                                     Severity::error,
                                     {},
                                     "Supply a Slider value within [minimum, maximum] at a minimum + n * step stop."});
    if (props.continuous && !length)
        data->diagnostics.push_back({"slider_continuous",
                                     Severity::error,
                                     {},
                                     "Bind a continuous Slider to a float state; an integer Slider shows only stops."});
    auto fraction = 0.;
    if (data->diagnostics.empty())
        fraction = between                            ? std::clamp(*between / *length, 0., 1.)
                   : length && value != range.maximum ? value / *length
                                                      : (static_cast<double>(value) - range.minimum) /
                                                            (static_cast<double>(range.maximum) - range.minimum);
    // A generated part: its ID, if any, its size and its shared look as widget defaults, which theme and sheet
    // rules replace, and the instance style the value decides.
    const auto& looks = slider_looks();
    const auto generated = [&](const char* suffix, const char* name, Element element, StyleDeclarations size,
                               std::shared_ptr<const WidgetLook> look) {
        auto made = Lowerer::part(std::move(element), name);
        auto node = std::const_pointer_cast<ElementData>(made.data_);
        if (props.node.id && suffix) node->props.id = *props.node.id + suffix;
        node->props.source = props.node.source;
        node->defaults = std::move(size);
        node->look = std::move(look);
        return made;
    };
    // The caption shows the label and the value as parts of their own, named by the two together.
    std::vector<Element> caption;
    if (!label.empty()) caption.push_back(Lowerer::part(Text(label + ":", {.source = props.node.source}), "label"));
    if (props.accessible_name) data->properties[std::string(property_names::edit_value)] = shown;
    caption.push_back(Lowerer::part(Text(std::move(shown), {.source = props.node.source}), "value"));
    data->children.push_back(generated(nullptr, "caption", Row(std::move(caption)), {}, looks.caption));
    // The track stacks the rail under the thumb's row, each centered on the track, which is as tall as the taller.
    // The fill and the space after it divide the rail as the value divides the room beside the thumb, the fill
    // reaching the thumb's center, and the space before and after the thumb divide the thumb's row alike, so a
    // track or thumb of any size keeps the thumb at the value.
    const auto grown = [&](Element element, double share) {
        std::const_pointer_cast<ElementData>(element.data_)->props.style.grow = static_cast<float>(share);
        return element;
    };
    const auto space = [&](double share) { return grown(Column({}, {.source = props.node.source}), share); };
    const StyleDeclarations rail_end{.width = Dimension::points(8), .shrink = 0.f};
    auto rail_space = space(1 - fraction);
    std::const_pointer_cast<ElementData>(rail_space.data_)->props.style.width = Dimension::points(8);
    std::const_pointer_cast<ElementData>(rail_space.data_)->props.style.shrink = 0.f;
    auto rail = generated(
        "-rail", "rail",
        Row({grown(generated("-fill", "fill", Column({}), rail_end, looks.fill), fraction), std::move(rail_space)}),
        {.height = Dimension::points(6), .gap = 0.f, .stack_vertical = Align::center}, looks.rail);
    // The thumb's row is not a part, so it hands the owner's classes to the thumb itself.
    auto thumb_row =
        Row({space(fraction),
             generated("-thumb", "thumb", Column({}),
                       {.width = Dimension::points(16), .height = Dimension::points(16), .shrink = 0.f}, looks.thumb),
             space(1 - fraction)},
            {.style = {.gap = 0.f, .stack_vertical = Align::center}, .source = props.node.source});
    std::const_pointer_cast<ElementData>(thumb_row.data_)->part_classes = props.node.classes;
    data->children.push_back(generated("-track", "track", Column({std::move(rail), std::move(thumb_row)}),
                                       {.display = Display::stack, .width = Dimension::points(200)}, looks.track));
    data->props = std::move(props.node);
    data->props.style.direction = FlexDirection::column;
    data->look = looks.root;
    data->disabled = props.disabled;
    data->action = std::move(action);
    data->slider = control;
    data->owns_parts = true;
    name_control(*data, label, std::move(props.accessible_name));
    return detail::Lowerer::attach(again, Element(std::move(data)));
}

Element Slider(std::string label, Binding<int> value, SliderRange range, SliderProps props) {
    using L = detail::Lowerer;
    return L::deferred(std::move(props), [label, value, range](const ReactiveRuntime& runtime, SliderProps p) {
        std::vector<Diagnostic> errors;
        const auto current = L::read(value, runtime, errors);
        const auto node = p.node;
        if (!current) return L::rejected(std::move(errors), node);
        return L::bound_to(Slider(label, *current, range, L::action(value), std::move(p)),
                           {{L::action(value), BoundCommand{.state = L::state(value), .range = range}}});
    });
}

namespace {
constexpr std::int64_t max_decimal_stops = 10000;
constexpr std::int64_t max_continuous_stops = 1000000;
// The last stop index of a decimal Slider's range, or why it cannot be one.
Result<int> decimal_stops(NumberRange range) {
    const auto span = (range.maximum - range.minimum) / range.step;
    const auto stops = std::isfinite(span) ? std::llround(span) : 0;
    if (!std::isfinite(range.minimum) || !std::isfinite(range.maximum) || !std::isfinite(range.step) ||
        !(range.minimum < range.maximum) || !(range.step > 0) || stops < 1 || stops > max_decimal_stops ||
        std::abs(span - static_cast<double>(stops)) > 1e-6 * static_cast<double>(stops))
        return {std::nullopt,
                {{"slider_range",
                  Severity::error,
                  {},
                  "Set finite minimum < maximum and a positive step that divides maximum - minimum into at most " +
                      std::to_string(max_decimal_stops) + " stops."}}};
    return {static_cast<int>(stops), {}};
}
// The last stop index of a continuous Slider's range, whose last step may be shorter, or why it cannot be one.
Result<int> continuous_stops(NumberRange range) {
    const auto span = (range.maximum - range.minimum) / range.step;
    if (!std::isfinite(range.minimum) || !std::isfinite(range.maximum) || !std::isfinite(range.step) ||
        !(range.minimum < range.maximum) || !(range.step > 0) || !(span <= max_continuous_stops))
        return {std::nullopt,
                {{"slider_range",
                  Severity::error,
                  {},
                  "Set finite minimum < maximum and a positive step that gives a continuous Slider at most " +
                      std::to_string(max_continuous_stops) + " stops."}}};
    const auto whole = std::round(span);
    const bool exact = whole >= 1 && std::abs(span - whole) <= 1e-6 * whole;
    return {static_cast<int>(exact ? whole : std::ceil(span)), {}};
}
// The decimal value of a stop index, with the decimal places of the minimum and step.
double decimal_value(NumberRange range, int stop) {
    auto value = step_number(range, range.minimum, stop);
    return value ? *value.value : range.minimum + stop * range.step;
}
} // namespace

namespace {
// The state is a float or a double, which keeps its own precision.
template<class T> Element decimal_slider(std::string label, Binding<T> value, NumberRange range, SliderProps props) {
    using L = detail::Lowerer;
    return L::deferred(std::move(props), [label, value, range](const ReactiveRuntime& runtime, SliderProps p) {
        std::vector<Diagnostic> errors;
        const auto current = L::read(value, runtime, errors);
        auto stops = p.continuous ? continuous_stops(range) : decimal_stops(range);
        if (!stops) errors.insert(errors.end(), stops.diagnostics.begin(), stops.diagnostics.end());
        const auto node = p.node;
        if (!errors.empty()) return L::rejected(std::move(errors), node);
        const SliderRange stops_range{0, *stops.value, 1};
        const auto bound = [&](std::string shown, SliderControl control) {
            return L::bound_to(
                L::slider(label, std::move(shown), control, L::action(value), std::move(p)),
                {{L::action(value), BoundCommand{.state = L::state(value), .range = stops_range, .decimal = range}}});
        };
        if (p.continuous) {
            const auto slack = detail::stop_slack(range, *current);
            if (!std::isfinite(*current) || *current < range.minimum - slack || *current > range.maximum + slack)
                return L::rejected({{"slider_value",
                                     Severity::error,
                                     {},
                                     "Supply a continuous Slider value within [minimum, maximum]."}},
                                   node);
            const auto position = detail::stop_position(range, *stops.value, *current);
            SliderControl control{stops_range, position.stop, (range.maximum - range.minimum) / range.step, {}};
            if (!position.on) control.between = position.units;
            return bound(
                format_number(position.on ? decimal_value(range, position.stop) : detail::shortest_decimal(*current)),
                control);
        }
        // The stop nearest the state, which must hold that stop's value up to float precision.
        const auto nearest = std::llround((static_cast<double>(*current) - range.minimum) / range.step);
        const auto stop = static_cast<int>(std::clamp<long long>(nearest, 0, *stops.value));
        const auto shown = decimal_value(range, stop);
        if (!std::isfinite(*current) || nearest != stop ||
            std::abs(static_cast<double>(*current) - shown) > range.step * 1e-3)
            return L::rejected({{"slider_value",
                                 Severity::error,
                                 {},
                                 "Supply a Slider value within [minimum, maximum] at a minimum + n * step stop."}},
                               node);
        return bound(format_number(shown), {stops_range, stop});
    });
}
} // namespace

Element Slider(std::string label, Binding<float> value, NumberRange range, SliderProps props) {
    return decimal_slider(std::move(label), std::move(value), range, std::move(props));
}
Element Slider(std::string label, Binding<double> value, NumberRange range, SliderProps props) {
    return decimal_slider(std::move(label), std::move(value), range, std::move(props));
}

namespace {
// The looks a ProgressBar's parts share: a 6-unit control_pressed track with 3-unit corners holding an accent fill,
// which is a rounded segment while the amount is unknown, under a header whose ends are a group gap apart.
struct ProgressLooks {
    std::shared_ptr<const WidgetLook> root, header, track, fill, segment;
};
const ProgressLooks& progress_looks() {
    const auto shared = [](WidgetLook look) { return std::make_shared<const WidgetLook>(std::move(look)); };
    static const ProgressLooks looks{
        .root = shared({.variables = {token_binding("gap", WidgetToken::gap_small)}}),
        .header = shared({.variables = {token_binding("gap", WidgetToken::gap)}}),
        .track = shared({.declarations = {.height = Dimension::points(6), .corner_radius = 3.f},
                         .variables = {token_binding("background", WidgetToken::control_pressed)}}),
        .fill = shared({.variables = {token_binding("background", WidgetToken::accent)}}),
        .segment = shared(
            {.declarations = {.corner_radius = 3.f}, .variables = {token_binding("background", WidgetToken::accent)}})};
    return looks;
}
} // namespace

Element ProgressBar(std::string label, std::optional<double> progress, ProgressBarProps props) {
    const auto again =
        detail::again(props, [=](ProgressBarProps p) { return ProgressBar(label, progress, std::move(p)); });
    auto data = std::make_shared<detail::ElementData>();
    const auto prefix = props.node.id.value_or("");
    if (prefix.empty())
        data->diagnostics.push_back(
            {"progress_bar_id", Severity::error, {}, "Give the ProgressBar a stable nonempty author ID."});
    if (label.empty())
        data->diagnostics.push_back(
            {"progress_bar_label", Severity::error, {}, "Give the ProgressBar a nonempty label."});
    if (progress && (!std::isfinite(*progress) || *progress < 0 || *progress > 1)) {
        data->diagnostics.push_back({"progress_value",
                                     Severity::error,
                                     {},
                                     "Supply a finite completed fraction in [0, 1], or no progress while the amount "
                                     "is unknown."});
        progress = 0.;
    }
    const auto& looks = progress_looks();
    auto part = [&](const char* suffix, StyleDeclarations style = {}) {
        return Props{.id = prefix + suffix,
                     .style = std::move(style),
                     .source = props.node.source,
                     .pointer_through = props.node.pointer_through};
    };
    // Names the generated element a part of the bar, with the look it shares, if any.
    const auto named = [](Element element, const char* name, std::shared_ptr<const WidgetLook> look = {}) {
        if (look) element = detail::Lowerer::looked(std::move(element), std::move(look));
        return detail::Lowerer::part(std::move(element), name);
    };
    // Each share takes its percentage of the track, so the shares divide the track at any width.
    auto share = [&](const char* suffix, double weight) {
        return Column({}, part(suffix, {.width = Dimension::percent(static_cast<float>(weight * 100))}));
    };
    std::vector<Element> header;
    // The label wraps before it pushes the percentage out of a narrow bar.
    header.push_back(named(Text(label, part("-label", {.min_width = 0.f, .shrink = 1.f})), "label"));
    if (progress && props.show_value)
        header.push_back(named(Text(progress_percent_text(*progress), part("-value")), "value"));
    std::vector<Element> shares;
    if (progress) {
        shares.push_back(named(share("-fill", *progress), "fill", looks.fill));
        shares.push_back(share("-rest", 1 - *progress));
    } else {
        shares.push_back(share("-lead", .3));
        shares.push_back(named(share("-fill", .4), "fill", looks.segment));
        shares.push_back(share("-rest", .3));
    }
    data->children.push_back(
        named(Row(std::move(header), part("-header", {.justify = Justify::space_between})), "header", looks.header));
    data->children.push_back(
        named(Row(std::move(shares),
                  // The track clips its shares to its rounded ends, so even a sliver of progress follows the curve.
                  part("-track", {.overflow = Overflow::clip, .clip_shape = ClipShape::background})),
              "track", looks.track));
    data->props = std::move(props.node);
    data->props.style.direction = FlexDirection::column;
    data->look = looks.root;
    data->owns_parts = true;
    data->properties[std::string(property_names::progress_bar)] = true;
    if (progress) data->properties[std::string(property_names::progress_value)] = *progress;
    data->properties[std::string(property_names::labelled_by)] = NodeReference{prefix + "-label"};
    return detail::Lowerer::attach(again, Element(std::move(data)));
}

std::uint32_t spinner_step(double elapsed) {
    if (!std::isfinite(elapsed) || elapsed < 0) return 0;
    // The tolerance keeps a frame at exactly n steps, such as 0.3 seconds, on step n.
    return static_cast<std::uint32_t>(std::fmod(std::floor(elapsed / spinner_step_seconds + 1e-9), spinner_dots));
}

namespace {
// The looks a Spinner shares: accent dots, whose trail the step fades by opacity, and the group gap between the ring
// and the label.
std::shared_ptr<const WidgetLook> spinner_look() {
    static const auto look =
        std::make_shared<const WidgetLook>(WidgetLook{.variables = {token_binding("gap", WidgetToken::gap)}});
    return look;
}
std::shared_ptr<const WidgetLook> spinner_dot_look() {
    static const auto look =
        std::make_shared<const WidgetLook>(WidgetLook{.declarations = {.background_shape = FillShape::ellipse},
                                                      .variables = {token_binding("background", WidgetToken::accent)}});
    return look;
}
} // namespace

Element Spinner(std::string label, std::uint32_t step, SpinnerProps props) {
    const auto again = detail::again(props, [=](SpinnerProps p) { return Spinner(label, step, std::move(p)); });
    auto data = std::make_shared<detail::ElementData>();
    const auto prefix = props.node.id.value_or("");
    if (prefix.empty())
        data->diagnostics.push_back(
            {"spinner_id", Severity::error, {}, "Give the Spinner a stable nonempty author ID."});
    if (label.empty())
        data->diagnostics.push_back({"spinner_label", Severity::error, {}, "Give the Spinner a nonempty label."});
    constexpr float ring = 16, dot = 4, radius = 6;
    constexpr double turn = 6.283185307179586;
    auto part = [&](std::string suffix, StyleDeclarations style = {}) {
        return Props{.id = prefix + suffix,
                     .style = std::move(style),
                     .source = props.node.source,
                     .pointer_through = props.node.pointer_through};
    };
    const auto head = step % spinner_dots;
    std::vector<Element> dots;
    for (std::uint32_t i = 0; i < spinner_dots; ++i) {
        // Clockwise from the top; the dots behind the head fade to a faint trail.
        const double angle = turn * i / spinner_dots;
        const auto behind = (head + spinner_dots - i) % spinner_dots;
        const float alpha = std::max(.2f, 1 - .15f * static_cast<float>(behind));
        // The dot's place on the ring and its fade are what the step decides, so they stay instance declarations.
        dots.push_back(detail::Lowerer::part(
            detail::Lowerer::looked(
                Column({}, part("-dot-" + std::to_string(i), {.width = Dimension::points(dot),
                                                              .height = Dimension::points(dot),
                                                              .opacity = alpha,
                                                              .position = Position::absolute,
                                                              .left = std::optional<float>{static_cast<float>(
                                                                  ring / 2 + radius * std::sin(angle) - dot / 2)},
                                                              .top = std::optional<float>{static_cast<float>(
                                                                  ring / 2 - radius * std::cos(angle) - dot / 2)}})),
                spinner_dot_look()),
            "dot"));
    }
    data->children.push_back(
        detail::Lowerer::part(Column(std::move(dots), part("-ring", {.width = Dimension::points(ring),
                                                                     .height = Dimension::points(ring),
                                                                     .min_width = ring,
                                                                     .min_height = ring,
                                                                     .shrink = 0.f})),
                              "ring"));
    // The label wraps before it pushes the ring out of a narrow row.
    data->children.push_back(
        detail::Lowerer::part(Text(std::move(label), part("-label", {.min_width = 0.f, .shrink = 1.f})), "label"));
    data->props = std::move(props.node);
    data->props.style.direction = FlexDirection::row;
    if (!data->props.style.align) data->props.style.align = Align::center;
    data->look = spinner_look();
    data->owns_parts = true;
    data->properties[std::string(property_names::progress_bar)] = true;
    data->properties[std::string(property_names::labelled_by)] = NodeReference{prefix + "-label"};
    return detail::Lowerer::attach(again, Element(std::move(data)));
}

namespace {

bool plot_key(std::string_view key) {
    return !key.empty() && std::all_of(key.begin(), key.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_';
    });
}

std::optional<double> plot_value(const std::optional<double>& value) {
    if (value && std::isfinite(*value)) return value;
    return std::nullopt;
}

// The smallest of 1, 2, 2.5 and 5 times a power of ten at or above a positive span.
double nice_span(double span) {
    const double magnitude = std::pow(10.0, std::floor(std::log10(span)));
    for (const double step : {1.0, 2.0, 2.5, 5.0, 10.0})
        if (step * magnitude >= span * (1 - 1e-12)) return step * magnitude;
    return 10 * magnitude;
}

// Up to two decimals without trailing zeros, such as "16.67", "3.2" or "20".
std::string plot_number(double value) {
    std::array<char, 320> buffer{}; // The longest fixed double, 309 digits, with its sign and decimals.
    const auto [end, error] =
        std::to_chars(buffer.data(), buffer.data() + buffer.size(), value, std::chars_format::fixed, 2);
    if (error != std::errc{}) return {};
    std::string text(buffer.data(), end);
    while (text.back() == '0') text.pop_back();
    if (text.back() == '.') text.pop_back();
    if (text == "-0") text = "0";
    return text;
}

std::string plot_coordinate(float value) {
    std::array<char, 32> buffer{};
    const auto [end, error] =
        std::to_chars(buffer.data(), buffer.data() + buffer.size(), double(value), std::chars_format::fixed, 2);
    return error == std::errc{} ? std::string(buffer.data(), end) : std::string("0");
}

std::string plot_path_data(const VectorPath& path) {
    std::string data;
    std::size_t point = 0;
    for (const auto verb : path.verbs) {
        const auto& p = path.points[point++];
        data += verb == PathVerb::move ? (data.empty() ? "M" : " M") : " L";
        data += plot_coordinate(p.x) + " " + plot_coordinate(p.y);
    }
    return data;
}

} // namespace

namespace {
std::string plot_code(bool stacked, const char* name) {
    return (stacked ? "stacked_bar_plot_" : "line_plot_") + std::string(name);
}
std::size_t plot_samples(std::span<const PlotSeries> series, const LinePlotProps& props) {
    return series.empty() ? props.keys.size() : series.front().values.size();
}
// The sum of the values a sample has, or nothing when it has none.
std::optional<double> plot_total(std::span<const PlotSeries> series, std::size_t sample) {
    std::optional<double> total;
    for (const auto& part : series)
        if (sample < part.values.size())
            if (const auto v = plot_value(part.values[sample])) total = total.value_or(0) + *v;
    return total;
}
// Checks a plot's series and props and resolves its range.
Result<PlotRange> plot_range(std::span<const PlotSeries> series, const LinePlotProps& props, bool stacked) {
    const std::string plot = stacked ? "StackedBarPlot" : "LinePlot";
    std::vector<Diagnostic> diagnostics;
    auto error = [&](const char* code, std::string message) {
        diagnostics.push_back({plot_code(stacked, code), Severity::error, {}, std::move(message)});
    };
    if (!std::isfinite(props.width) || !std::isfinite(props.height) || props.width < 1 || props.height < 1)
        error("size", "Give the " + plot + " area a finite width and height of at least 1.");
    const auto most = stacked ? max_stacked_bar_plot_series : max_line_plot_series;
    if (series.size() > most) error("series", "Give the " + plot + " at most " + std::to_string(most) + " series.");
    const std::size_t samples = plot_samples(series, props);
    std::set<std::string_view> keys;
    for (const auto& line : series) {
        if (!plot_key(line.key) || !keys.insert(line.key).second)
            error("series", "Give each " + plot + " series a unique nonempty key of letters, digits, '-' and '_'.");
        if (line.values.size() != samples) error("series", "Give every " + plot + " series the same number of values.");
        if (stacked && std::any_of(line.values.begin(), line.values.end(), [](const std::optional<double>& value) {
                return plot_value(value).value_or(0) < 0;
            }))
            error("value", "Give every StackedBarPlot value of at least 0; a stack has no place for a negative one.");
    }
    if (samples > max_line_plot_samples) error("series", "Give the " + plot + " at most 16384 samples.");
    if (!props.keys.empty() && props.keys.size() != samples)
        error("keys", "Give the " + plot + " one key per sample, or none.");
    const std::size_t capacity = props.capacity ? props.capacity : samples;
    if (capacity < samples || capacity > max_line_plot_samples)
        error("capacity", "Give the " + plot + " a capacity of at least its samples and at most 16384.");
    if (props.range && (!std::isfinite(props.range->minimum) || !std::isfinite(props.range->maximum) ||
                        props.range->maximum <= props.range->minimum))
        error("range", "Give the " + plot + " a finite range whose maximum exceeds its minimum.");
    for (const auto& reference : props.references)
        if (reference.label.empty() || !std::isfinite(reference.value))
            error("reference", "Give each " + plot + " reference a nonempty label and a finite value.");
    if (!diagnostics.empty()) return {std::nullopt, std::move(diagnostics)};

    if (props.range) return {*props.range, {}};
    double low = 0, high = 0;
    if (stacked)
        for (std::size_t i = 0; i < samples; ++i) high = std::max(high, plot_total(series, i).value_or(0));
    else
        for (const auto& line : series)
            for (const auto& value : line.values)
                if (const auto v = plot_value(value)) low = std::min(low, *v), high = std::max(high, *v);
    for (const auto& reference : props.references)
        low = std::min(low, reference.value), high = std::max(high, reference.value);
    return {PlotRange{low, high > low ? low + nice_span(high - low) : low + 1}, {}};
}
// Where the references and the selected position lie, given the x of a position.
template<class X>
void place_plot_marks(LinePlotGeometry& geometry, const LinePlotProps& props, std::size_t samples, X x_of) {
    const auto [low, high] = geometry.range;
    for (const auto& reference : props.references)
        geometry.references.push_back(
            reference.value >= low && reference.value <= high
                ? std::optional<float>(static_cast<float>(props.height * (1 - (reference.value - low) / (high - low))))
                : std::nullopt);
    if (!props.selected) return;
    for (std::size_t i = 0; i < samples; ++i)
        if ((props.keys.empty() ? i + 1 : props.keys[i]) == *props.selected) {
            geometry.selected = x_of(i);
            return;
        }
}
} // namespace

Result<LinePlotGeometry> line_plot_geometry(std::span<const PlotSeries> series, const LinePlotProps& props) {
    auto range = plot_range(series, props, false);
    if (!range) return {std::nullopt, std::move(range.diagnostics)};
    LinePlotGeometry geometry{.range = *range.value};
    const std::size_t samples = plot_samples(series, props);
    const std::size_t capacity = props.capacity ? props.capacity : samples;
    const double low = geometry.range.minimum, span = geometry.range.maximum - geometry.range.minimum;
    const auto y_of = [&](double value) {
        const double t = std::clamp((value - low) / span, 0.0, 1.0);
        return static_cast<float>(props.height * (1 - t));
    };
    const auto x_of = [&](std::size_t sample) {
        if (capacity <= 1) return props.width;
        const auto position = capacity - samples + sample;
        return static_cast<float>(double(props.width) * double(position) / double(capacity - 1));
    };
    for (const auto& line : series) {
        VectorPath path;
        std::size_t run = 0; // Points the current run has emitted.
        Point last{};
        const auto emit = [&](std::size_t sample) {
            last = {x_of(sample), y_of(*plot_value(line.values[sample]))};
            if (run++ == 0)
                path.move_to(last);
            else
                path.line_to(last);
        };
        // The current column's lowest and highest samples of the run, by index.
        std::optional<std::size_t> lowest, highest;
        float column = -1;
        const auto flush = [&] {
            if (!lowest) return;
            const auto first = std::min(*lowest, *highest), second = std::max(*lowest, *highest);
            emit(first);
            if (second != first) emit(second);
            lowest.reset();
            highest.reset();
        };
        const auto end_run = [&] {
            flush();
            if (run == 1) path.line_to(last); // A zero-length subpath: a dot under a round cap.
            run = 0;
        };
        for (std::size_t i = 0; i < samples; ++i) {
            const auto value = plot_value(line.values[i]);
            if (!value) {
                end_run();
                continue;
            }
            const float at = std::floor(x_of(i));
            if (lowest && at != column) flush();
            column = at;
            if (!lowest || *value < *plot_value(line.values[*lowest])) lowest = i;
            if (!highest || *value > *plot_value(line.values[*highest])) highest = i;
        }
        end_run();
        geometry.series.push_back(std::move(path));
    }
    place_plot_marks(geometry, props, samples, x_of);
    return {std::move(geometry), {}};
}

Result<LinePlotGeometry> stacked_bar_plot_geometry(std::span<const PlotSeries> series, const LinePlotProps& props) {
    auto range = plot_range(series, props, true);
    if (!range) return {std::nullopt, std::move(range.diagnostics)};
    LinePlotGeometry geometry{.range = *range.value, .series = std::vector<VectorPath>(series.size())};
    const std::size_t samples = plot_samples(series, props);
    const std::size_t capacity = props.capacity ? props.capacity : samples;
    const double low = geometry.range.minimum, span = geometry.range.maximum - low;
    const auto y_of = [&](double value) {
        return static_cast<float>(props.height * (1 - std::clamp((value - low) / span, 0.0, 1.0)));
    };
    const double slot = capacity ? double(props.width) / double(capacity) : 0;
    const auto left_of = [&](std::size_t sample) { return double(capacity - samples + sample) * slot; };
    const auto bar = [&](std::size_t sample, double left, double right) {
        double below = 0;
        for (std::size_t s = 0; s < series.size(); ++s) {
            const auto value = plot_value(series[s].values[sample]);
            if (!value) continue;
            const float bottom = y_of(below), top = y_of(below += *value);
            if (bottom <= top) continue;
            auto& path = geometry.series[s];
            path.move_to({float(left), bottom});
            path.line_to({float(left), top});
            path.line_to({float(right), top});
            path.line_to({float(right), bottom});
        }
    };
    if (slot >= 1) {
        const double inset = slot >= 3 ? 0.5 : 0; // Half the space between two bars wide enough to spare it.
        for (std::size_t i = 0; i < samples; ++i) bar(i, left_of(i) + inset, left_of(i) + slot - inset);
    } else {
        for (std::size_t i = 0; i < samples;) {
            const double column = std::floor(left_of(i));
            std::optional<std::size_t> highest;
            for (; i < samples && std::floor(left_of(i)) == column; ++i)
                if (const auto total = plot_total(series, i);
                    total && (!highest || *total > *plot_total(series, *highest)))
                    highest = i;
            if (highest) bar(*highest, column, std::min(column + 1, double(props.width)));
        }
    }
    place_plot_marks(geometry, props, samples,
                     [&](std::size_t sample) { return static_cast<float>(left_of(sample) + slot / 2); });
    return {std::move(geometry), {}};
}

std::string format_plot_value(double value) { return plot_number(value); }

namespace {
// The looks a LinePlot's parts share. The area is the canvas color, a well inside the surface the plot sits on, and
// its text color, which the selection marker paints as currentColor, is muted like the axis values.
struct LinePlotLooks {
    std::shared_ptr<const WidgetLook> root, body, axis, area, legend, entry;
};
const LinePlotLooks& line_plot_looks() {
    const auto shared = [](WidgetLook look) { return std::make_shared<const WidgetLook>(std::move(look)); };
    static const LinePlotLooks looks{.root = shared({.variables = {token_binding("gap", WidgetToken::gap_small)}}),
                                     .body = shared({.variables = {token_binding("gap", WidgetToken::control_gap)}}),
                                     .axis = shared({.variables = {token_binding("color", WidgetToken::text_muted)}}),
                                     .area = shared({.variables = {token_binding("background", WidgetToken::canvas),
                                                                   token_binding("color", WidgetToken::text_muted)}}),
                                     .legend = shared({.declarations = {.gap = 12.f}}),
                                     .entry = shared({.variables = {token_binding("gap", WidgetToken::gap_small)}})};
    return looks;
}
} // namespace

Element LinePlot(std::string label, std::vector<PlotSeries> series, LinePlotProps props) {
    return detail::Lowerer::plot(std::move(label), std::move(series), std::move(props), false);
}
Element StackedBarPlot(std::string label, std::vector<PlotSeries> series, LinePlotProps props) {
    return detail::Lowerer::plot(std::move(label), std::move(series), std::move(props), true);
}

Element detail::Lowerer::plot(std::string label, std::vector<PlotSeries> series, LinePlotProps props, bool stacked) {
    const auto again =
        detail::again(props, [=](LinePlotProps p) { return plot(label, series, std::move(p), stacked); });
    const std::string widget = stacked ? "StackedBarPlot" : "LinePlot";
    auto data = std::make_shared<detail::ElementData>();
    const auto prefix = props.node.id.value_or("");
    if (prefix.empty())
        data->diagnostics.push_back(
            {plot_code(stacked, "id"), Severity::error, {}, "Give the " + widget + " a stable nonempty author ID."});
    if (label.empty())
        data->diagnostics.push_back(
            {plot_code(stacked, "label"), Severity::error, {}, "Give the " + widget + " a nonempty label."});
    auto geometry = stacked ? stacked_bar_plot_geometry(series, props) : line_plot_geometry(series, props);
    for (auto& diagnostic : geometry.diagnostics) data->diagnostics.push_back(std::move(diagnostic));
    auto part = [&](std::string suffix, StyleDeclarations style = {}) {
        return Props{.id = prefix + suffix,
                     .style = std::move(style),
                     .source = props.node.source,
                     .pointer_through = props.node.pointer_through};
    };
    const auto& looks = line_plot_looks();
    // Names the generated element a part of the plot, with the look it shares, if any.
    const auto named = [](Element element, const char* name, std::shared_ptr<const WidgetLook> look = {}) {
        if (look) element = detail::Lowerer::looked(std::move(element), std::move(look));
        return detail::Lowerer::part(std::move(element), name);
    };
    const auto unit = props.unit.empty() ? std::string() : " " + props.unit;
    const auto present = [&](double value) { return plot_number(value) + unit; };
    const std::size_t samples = series.empty() ? props.keys.size() : series.front().values.size();
    const auto key_at = [&](std::size_t i) { return props.keys.empty() ? std::uint64_t(i + 1) : props.keys[i]; };

    std::vector<Element> axis;
    std::string svg;
    if (geometry) {
        const auto& g = *geometry.value;
        axis.push_back(named(Text(present(g.range.maximum), part("-maximum")), "maximum"));
        axis.push_back(named(Text(present(g.range.minimum), part("-minimum")), "minimum"));
        const auto width = plot_coordinate(props.width), height = plot_coordinate(props.height);
        std::string shapes;
        const auto line = [&](const std::string& d, const std::string& stroke, const char* stroke_width,
                              const char* extra = "") {
            shapes += "<path d=\"" + d + "\" fill=\"none\" stroke=\"" + stroke + "\" stroke-width=\"" + stroke_width +
                      "\"" + extra + "/>";
        };
        // Lines cross over the marks, but bars would hide them.
        if (stacked)
            for (std::size_t i = 0; i < g.series.size(); ++i)
                if (!g.series[i].verbs.empty())
                    shapes += "<path d=\"" + plot_path_data(g.series[i]) + "\" fill=\"" +
                              format_hex_color(series[i].color) + "\"/>";
        for (std::size_t i = 0; i < g.references.size(); ++i)
            if (g.references[i]) {
                const auto y = plot_coordinate(*g.references[i]);
                line("M0 " + y + " L" + width + " " + y, format_hex_color(props.references[i].color), "1");
            }
        if (g.selected) {
            const auto x = plot_coordinate(*g.selected);
            // The marker paints the area's text color, which the area look mutes.
            line("M" + x + " 0 L" + x + " " + height, "currentColor", "1");
        }
        for (std::size_t i = 0; i < g.series.size(); ++i)
            if (!stacked && !g.series[i].verbs.empty())
                line(plot_path_data(g.series[i]), format_hex_color(series[i].color), "1.5",
                     " stroke-linecap=\"round\" stroke-linejoin=\"round\"");
        if (!shapes.empty())
            svg = "<svg viewBox=\"0 0 " + width + " " + height + "\" preserveAspectRatio=\"none\">" + shapes + "</svg>";
    }
    const float width = std::isfinite(props.width) ? std::max(props.width, 1.f) : 1.f;
    const float height = std::isfinite(props.height) ? std::max(props.height, 1.f) : 1.f;
    std::vector<Element> body;
    body.push_back(named(Column(std::move(axis), part("-axis", {.justify = Justify::space_between,
                                                                .align = Align::end,
                                                                .height = Dimension::points(height),
                                                                .shrink = 0.f})),
                         "axis", looks.axis));
    {
        auto area = std::make_shared<detail::ElementData>();
        area->props =
            part("-area", {.width = Dimension::points(width), .height = Dimension::points(height), .shrink = 0.f});
        area->look = looks.area;
        area->part = "area";
        if (!svg.empty()) area->properties[std::string(property_names::vector_image)] = std::move(svg);
        body.push_back(Element(std::move(area)));
    }

    std::vector<Element> legend;
    const auto entry = [&](std::string id, const Color& color, std::string text) {
        // The mark's color is the line's, which the host's data decides, so it stays the mark's own.
        legend.push_back(named(Row({named(Column({}, part(id + "-mark", {.width = Dimension::points(12),
                                                                         .height = Dimension::points(3),
                                                                         .shrink = 0.f,
                                                                         .background = color})),
                                          "mark"),
                                    named(Text(std::move(text), part(id + "-label")), "entry_label")},
                                   part(id, {.align = Align::center})),
                               "entry", looks.entry));
    };
    for (const auto& line : series) entry("-series-" + line.key, line.color, line.label);
    for (std::size_t i = 0; i < props.references.size(); ++i)
        entry("-reference-" + std::to_string(i), props.references[i].color,
              props.references[i].label + " " +
                  (std::isfinite(props.references[i].value) ? present(props.references[i].value) : std::string()));

    std::string summary;
    if (stacked && !series.empty()) {
        std::size_t missing = 0;
        std::optional<double> latest, highest;
        for (std::size_t i = 0; i < samples; ++i) {
            latest = plot_total(series, i);
            if (latest) highest = std::max(highest.value_or(*latest), *latest);
            for (const auto& bar : series) missing += i < bar.values.size() && !plot_value(bar.values[i]);
        }
        summary = samples ? std::to_string(samples) + " samples, latest total " +
                                (latest ? present(*latest) : std::string("missing"))
                          : std::string("No samples");
        if (highest) summary += ", highest total " + present(*highest);
        if (samples) summary += ", " + std::to_string(missing) + " missing values";
    }
    for (const auto& line : series) {
        if (stacked) break;
        if (!summary.empty()) summary += "; ";
        summary += line.label + ": ";
        if (line.values.empty()) {
            summary += "no samples";
            continue;
        }
        std::size_t missing = 0;
        std::optional<double> highest;
        for (const auto& value : line.values)
            if (const auto v = plot_value(value))
                highest = std::max(highest.value_or(*v), *v);
            else
                ++missing;
        const auto latest = plot_value(line.values.back());
        summary += std::to_string(line.values.size()) + " samples, latest " +
                   (latest ? present(*latest) : std::string("missing"));
        if (highest) summary += ", highest " + present(*highest);
        summary += ", " + std::to_string(missing) + " missing";
    }
    if (series.empty()) summary = "No series";
    if (props.selected && geometry && geometry.value->selected)
        for (std::size_t i = 0; i < samples; ++i)
            if (key_at(i) == *props.selected) {
                summary += ". Selected " + std::to_string(*props.selected) + ":";
                for (std::size_t s = 0; s < series.size(); ++s) {
                    const auto value = i < series[s].values.size() ? plot_value(series[s].values[i]) : std::nullopt;
                    summary += std::string(s ? ", " : " ") + series[s].label + " " +
                               (value ? present(*value) : std::string("missing"));
                }
                if (const auto total = plot_total(series, i); stacked && total) summary += ", total " + present(*total);
                break;
            }

    data->children.push_back(named(Text(label, part("-label")), "label"));
    data->children.push_back(named(Row(std::move(body), part("-body")), "body", looks.body));
    data->children.push_back(
        named(Row(std::move(legend), part("-legend", {.flex_wrap = FlexWrap::wrap})), "legend", looks.legend));
    data->children.push_back(
        named(Text(std::move(summary), part("-summary", {.min_width = 0.f, .shrink = 1.f})), "summary"));
    data->props = std::move(props.node);
    data->props.style.direction = FlexDirection::column;
    data->look = looks.root;
    data->owns_parts = true;
    data->properties["collection_role"] = std::string("group");
    data->properties[std::string(property_names::labelled_by)] = NodeReference{prefix + "-label"};
    return detail::Lowerer::attach(again, Element(std::move(data)));
}

std::optional<double> toast_duration(ToastSeverity severity) {
    if (severity == ToastSeverity::info || severity == ToastSeverity::success) return toast_seconds;
    return std::nullopt;
}

namespace {
// The look every toast card shares: a surface card inside a 1-unit border with the surface radius, body text and a
// soft shadow.
std::shared_ptr<const WidgetLook> toast_look() {
    static const auto look = std::make_shared<const WidgetLook>(
        WidgetLook{.declarations = {.border = Edges{1, 1, 1, 1}},
                   .variables = {token_binding("background", WidgetToken::surface),
                                 token_binding("box_shadow", WidgetToken::elevation_floating),
                                 token_binding("border_color", WidgetToken::border),
                                 token_binding("corner_radius", WidgetToken::surface_radius),
                                 token_binding("color", WidgetToken::text)}});
    return look;
}
// The look a toast's action and Dismiss buttons share, with `text` as the label color: a borderless fill that the
// pointer reveals, and a 2-unit focus-colored outline, which takes no layout space, so focus moves nothing.
WidgetLook toast_button_look(WidgetToken text) {
    return WidgetLook{
        .declarations = {.padding = Edges{2, 8, 2, 8}, .background = Color{0, 0, 0, 0}, .corner_radius = 4.f},
        .variables = {token_binding("color", text)},
        .states = {{hovered(), {}, {token_binding("background", WidgetToken::control_hover)}},
                   {{.active = true}, {}, {token_binding("background", WidgetToken::control_pressed)}},
                   {{.focus = true},
                    {.outline = std::optional<Outline>{Outline{.width = 2}}},
                    {token_binding("outline/color", WidgetToken::focus)}},
                   {{.disabled = true}, {}, {token_binding("color", WidgetToken::text_disabled)}}}};
}
std::shared_ptr<const WidgetLook> toast_action_look() {
    static const auto look = std::make_shared<const WidgetLook>(toast_button_look(WidgetToken::accent));
    return look;
}
std::shared_ptr<const WidgetLook> toast_dismiss_look() {
    static const auto look = std::make_shared<const WidgetLook>(toast_button_look(WidgetToken::text_secondary));
    return look;
}
// The look a ToastStack shares: the group gap between its toasts.
std::shared_ptr<const WidgetLook> toast_stack_look() {
    static const auto look =
        std::make_shared<const WidgetLook>(WidgetLook{.variables = {token_binding("gap", WidgetToken::gap)}});
    return look;
}
// The look a toast's body shares: the group gap between the message and the buttons.
std::shared_ptr<const WidgetLook> toast_body_look() {
    static const auto look = std::make_shared<const WidgetLook>(WidgetLook{
        .declarations = {.padding = Edges{8, 8, 8, 12}}, .variables = {token_binding("gap", WidgetToken::gap)}});
    return look;
}
} // namespace

// The card a ToastStack repeats and a Notice is, on `card` with the ID `id`: a row with the mark and the body, its role
// and its name. Reports on `owner` what the toast must not be; a key is the stack's to check.
void detail::Lowerer::toast_card(ElementData& card_data, ElementData& owner, const std::string& id, Toast toast,
                                 const Props& buttons, const std::optional<SourceLocation>& source) {
    // Mark colors by severity: blue, green, amber and red.
    constexpr std::array<Color, 4> marks{Color{.25f, .5f, .85f, 1}, Color{.2f, .6f, .35f, 1}, Color{.85f, .6f, .1f, 1},
                                         Color{.8f, .25f, .25f, 1}};
    const auto error = [&](const char* code, const char* message) {
        owner.diagnostics.push_back({code, Severity::error, {}, message});
    };
    if (toast.message.empty()) error("toast_message", "Give each toast a nonempty message.");
    if (toast.action_label.empty() != toast.action.empty())
        error("toast_action", "Give a toast action both its button text and its command, or neither.");
    const auto severity = static_cast<std::size_t>(toast.severity);
    if (severity >= marks.size()) error("toast_severity", "Choose info, success, warning or error.");
    auto part = [&](const std::string& suffix, StyleDeclarations style = {}) {
        // What a notice only shows lets the pointer through with its card; the buttons below keep theirs.
        return Props{.id = id + suffix,
                     .style = std::move(style),
                     .source = source,
                     .pointer_through = card_data.props.pointer_through};
    };
    auto button = [&](const std::string& suffix, std::string name, std::shared_ptr<const WidgetLook> look) {
        auto result = std::make_shared<detail::ElementData>();
        result->props = buttons;
        result->props.id = id + suffix;
        if (!result->props.source) result->props.source = source;
        auto& style = result->props.style;
        if (!style.direction) style.direction = FlexDirection::row;
        if (!style.justify) style.justify = Justify::center;
        if (!style.align) style.align = Align::center;
        if (!style.shrink) style.shrink = 0.f;
        result->part = std::move(name);
        result->look = std::move(look);
        return result;
    };
    std::vector<Element> body;
    // The message wraps before it pushes the buttons out of the toast.
    body.push_back(detail::Lowerer::part(
        Text(toast.message, part("-message", {.min_width = 0.f, .grow = 1.f, .shrink = 1.f})), "message"));
    if (!toast.action.empty()) {
        auto action = button("-action", "action", toast_action_look());
        action->action = std::move(toast.action);
        action->arguments = std::move(toast.action_arguments);
        action->children.push_back(Text(std::move(toast.action_label), {.source = action->props.source}));
        body.push_back(Element(std::move(action)));
    }
    if (!toast.dismiss_action.empty()) {
        // The button shows a multiplication sign and is named by its hidden Dismiss Text.
        auto dismiss = button("-dismiss", "dismiss", toast_dismiss_look());
        dismiss->action = std::move(toast.dismiss_action);
        dismiss->arguments = std::move(toast.dismiss_arguments);
        dismiss->children.push_back(Text("\xc3\x97", {.source = dismiss->props.source})); // U+00D7
        dismiss->children.push_back(
            Text("Dismiss",
                 {.id = id + "-dismiss-label", .style = {.display = Display::none}, .source = dismiss->props.source}));
        dismiss->properties[std::string(property_names::labelled_by)] = NodeReference{id + "-dismiss-label"};
        body.push_back(Element(std::move(dismiss)));
    }
    std::vector<Element> card;
    // The mark's severity color is its widget default, so a rule on the mark part replaces it.
    auto mark = std::make_shared<detail::ElementData>();
    mark->props = part("-mark", {.width = Dimension::points(4), .shrink = 0.f});
    mark->defaults.edit().background = marks[std::min(severity, marks.size() - 1)];
    mark->part = "mark";
    card.push_back(Element(std::move(mark)));
    card.push_back(detail::Lowerer::part(
        detail::Lowerer::looked(
            Row(std::move(body), part("-body", {.align = Align::center, .min_width = 0.f, .grow = 1.f, .shrink = 1.f})),
            toast_body_look()),
        "body"));
    auto& style = card_data.props.style;
    style.direction = FlexDirection::row;
    style.align = Align::stretch;
    style.overflow = Overflow::clip;
    card_data.look = toast_look();
    card_data.children = std::move(card);
    const bool alert = toast.severity == ToastSeverity::warning || toast.severity == ToastSeverity::error;
    card_data.properties[std::string(property_names::live_region)] = std::string(alert ? "alert" : "status");
    card_data.properties[std::string(property_names::labelled_by)] = NodeReference{id + "-message"};
}

Element ToastStack(std::vector<Toast> toasts, ToastStackProps props) {
    const auto again = detail::again(props, [=](ToastStackProps p) { return ToastStack(toasts, std::move(p)); });
    auto data = std::make_shared<detail::ElementData>();
    const auto prefix = props.node.id.value_or("");
    const auto source = props.node.source;
    auto error = [&](const char* code, const char* message) {
        data->diagnostics.push_back({code, Severity::error, {}, message});
    };
    if (prefix.empty()) error("toast_stack_id", "Give the ToastStack a stable nonempty author ID.");
    if (!std::isfinite(props.width) || props.width <= 0 || !std::isfinite(props.inset) || props.inset < 0)
        error("toast_stack_geometry", "Supply a finite positive toast width and a finite nonnegative inset.");
    if (props.button.id) error("toast_button_id", "Leave the button ID unset; it is always generated.");
    if (toasts.size() > max_document_nodes) error("toast_limit", "Keep the toasts within document limits.");
    std::set<std::string> keys;
    for (std::size_t i = 0; i < toasts.size() && i < max_document_nodes; ++i) {
        auto& toast = toasts[i];
        if (toast.key.empty() || !keys.insert(toast.key).second)
            error("toast_keys", "Supply unique nonempty toast keys.");
        auto element = std::make_shared<detail::ElementData>();
        const auto id = prefix + "-" + toast.key;
        element->props = {.id = id, .source = source};
        element->part = "toast";
        detail::Lowerer::toast_card(*element, *data, id, std::move(toast), props.button, source);
        data->children.push_back(Element(std::move(element)));
    }
    data->props = std::move(props.node);
    auto& style = data->props.style;
    style.direction = FlexDirection::column;
    style.position = Position::absolute;
    if (!style.right) style.right = std::optional<float>{props.inset};
    if (!style.bottom) style.bottom = std::optional<float>{props.inset};
    if (!style.width) style.width = Dimension::points(props.width);
    data->look = toast_stack_look();
    data->owns_parts = true;
    return detail::Lowerer::attach(again, Element(std::move(data)));
}

Element Notice(std::string message, NoticeProps props) {
    const auto again = detail::again(props, [=](NoticeProps p) { return Notice(message, std::move(p)); });
    auto data = std::make_shared<detail::ElementData>();
    const auto id = props.node.id.value_or("");
    const auto error = [&](const char* code, const char* text) {
        data->diagnostics.push_back({code, Severity::error, {}, text});
    };
    if (id.empty()) error("notice_id", "Give the Notice a stable nonempty author ID.");
    if (props.button.id) error("toast_button_id", "Leave the button ID unset; it is always generated.");
    const auto source = props.node.source;
    data->props = std::move(props.node);
    data->owns_parts = true;
    detail::Lowerer::toast_card(*data, *data, id,
                                {.message = std::move(message),
                                 .severity = props.severity,
                                 .action_label = std::move(props.action_label),
                                 .action = std::move(props.action),
                                 .dismiss_action = std::move(props.dismiss_action),
                                 .action_arguments = std::move(props.action_arguments),
                                 .dismiss_arguments = std::move(props.dismiss_arguments)},
                                props.button, source);
    return detail::Lowerer::attach(again, Element(std::move(data)));
}

namespace {
// The look every StatusBar shares: a 24-unit strip with a top border, 8 units of padding at each side and 16-unit
// line height, filled with the surface token under the border token, with secondary text in the caption role's size
// and weight and the large gap between its item groups.
std::shared_ptr<const WidgetLook> status_bar_look() {
    static const auto look = std::make_shared<const WidgetLook>(
        WidgetLook{.declarations = {.height = Dimension::points(24),
                                    .border = Edges{1, 0, 0, 0},
                                    .padding = Edges{0, 8, 0, 8},
                                    .text = {.line_height = std::optional<float>{16.f}}},
                   .variables = {token_binding("background", WidgetToken::surface),
                                 token_binding("border_color", WidgetToken::border),
                                 token_binding("color", WidgetToken::text_secondary),
                                 token_binding("gap", WidgetToken::gap_large),
                                 {"text/size", font_role_size_reference(FontRole::caption)},
                                 {"text/weight", font_role_weight_reference(FontRole::caption)}}});
    return look;
}
// The look a StatusBar's leading and trailing groups share: the large gap between their items.
std::shared_ptr<const WidgetLook> status_group_look() {
    static const auto look =
        std::make_shared<const WidgetLook>(WidgetLook{.variables = {token_binding("gap", WidgetToken::gap_large)}});
    return look;
}
} // namespace

Element StatusBar(std::string label, std::vector<StatusItem> items, StatusBarProps props) {
    const auto again = detail::again(props, [=](StatusBarProps p) { return StatusBar(label, items, std::move(p)); });
    auto data = std::make_shared<detail::ElementData>();
    const auto prefix = props.node.id.value_or("");
    const auto source = props.node.source;
    auto error = [&](const char* code, const char* message) {
        data->diagnostics.push_back({code, Severity::error, {}, message});
    };
    if (prefix.empty()) error("status_bar_id", "Give the StatusBar a stable nonempty author ID.");
    if (label.empty()) error("status_bar_label", "Give the StatusBar a nonempty label.");
    if (props.item.id) error("status_item_id", "Leave the item ID unset; it is always generated.");
    if (items.size() > max_document_nodes) error("status_bar_limit", "Keep the status items within document limits.");
    // The generated parts' suffixes are reserved, so no item ID can repeat one of them.
    std::set<std::string, std::less<>> keys{"title", "leading", "trailing"};
    std::vector<Element> leading, trailing;
    for (std::size_t i = 0; i < items.size() && i < max_document_nodes; ++i) {
        auto& item = items[i];
        if (item.key.empty() || !keys.insert(item.key).second)
            error("status_item_keys", "Supply unique nonempty item keys other than title, leading and trailing.");
        if (item.text.empty()) error("status_item_text", "Give each status item nonempty text.");
        if (item.placement != StatusPlacement::leading && item.placement != StatusPlacement::trailing)
            error("status_item_placement", "Place each status item at the leading or trailing end.");
        auto text = props.item;
        text.id = prefix + "-" + item.key;
        if (!text.source) text.source = source;
        // Items keep their width and never wrap; the leading Row clips them instead.
        if (!text.style.shrink) text.style.shrink = 0.f;
        (item.placement == StatusPlacement::trailing ? trailing : leading)
            .push_back(detail::Lowerer::part(Text(std::move(item.text), std::move(text)), "item"));
    }
    auto part = [&](const char* suffix, StyleDeclarations style) {
        return Props{.id = prefix + suffix, .style = std::move(style), .source = source};
    };
    // The leading and trailing groups are parts that share the group look; what keeps the leading items clipped
    // and the trailing ones at full width stays their own.
    auto group = [&](std::vector<Element> children, const char* suffix, const char* name, StyleDeclarations style) {
        return detail::Lowerer::part(
            detail::Lowerer::looked(Row(std::move(children), part(suffix, std::move(style))), status_group_look()),
            name);
    };
    Props title = part("-title", {.display = Display::none});
    data->children.push_back(Text(std::move(label), std::move(title)));
    data->children.push_back(
        group(std::move(leading), "-leading", "leading",
              {.align = Align::center, .overflow = Overflow::clip, .min_width = 0.f, .grow = 1.f, .shrink = 1.f}));
    data->children.push_back(
        group(std::move(trailing), "-trailing", "trailing", {.align = Align::center, .shrink = 0.f}));
    data->props = std::move(props.node);
    data->look = status_bar_look();
    data->owns_parts = true;
    auto& style = data->props.style;
    style.direction = FlexDirection::row;
    if (!style.align) style.align = Align::center;
    if (!style.overflow) style.overflow = Overflow::clip;
    if (!style.shrink) style.shrink = 0.f;
    data->properties[std::string(property_names::collection_role)] = std::string("status_bar");
    data->properties[std::string(property_names::labelled_by)] = NodeReference{prefix + "-title"};
    return detail::Lowerer::attach(again, Element(std::move(data)));
}

namespace {
// A link: accent text with the focus ring, text_disabled while disabled.
std::shared_ptr<const WidgetLook> link_look() {
    static const auto look = std::make_shared<const WidgetLook>(WidgetLook{
        .variables = {token_binding("color", WidgetToken::accent)},
        .states = {focus_ring(), {{.disabled = true}, {}, {token_binding("color", WidgetToken::text_disabled)}}}});
    return look;
}
// A RichText link's underline, in the link's accent or text_disabled.
std::shared_ptr<const WidgetLook> link_underline_look() {
    static const auto look = std::make_shared<const WidgetLook>(
        WidgetLook{.variables = {token_binding("background", WidgetToken::accent)},
                   .states = {{{.disabled = true}, {}, {token_binding("background", WidgetToken::text_disabled)}}}});
    return look;
}
// A Breadcrumb ancestor step or its overflow button: accent text in 4-unit corners that fill with control_hover
// under the pointer and control_pressed while pressed, the focus ring, and text_disabled while disabled.
std::shared_ptr<const WidgetLook> breadcrumb_step_look() {
    static const auto look = std::make_shared<const WidgetLook>(
        WidgetLook{.declarations = {.corner_radius = 4.f},
                   .variables = {token_binding("color", WidgetToken::accent)},
                   .states = {{hovered(), {}, {token_binding("background", WidgetToken::control_hover)}},
                              {{.active = true}, {}, {token_binding("background", WidgetToken::control_pressed)}},
                              focus_ring(),
                              {{.disabled = true}, {}, {token_binding("color", WidgetToken::text_disabled)}}}});
    return look;
}
// A Breadcrumb separator, in text_muted.
std::shared_ptr<const WidgetLook> breadcrumb_separator_look() {
    static const auto look =
        std::make_shared<const WidgetLook>(WidgetLook{.variables = {token_binding("color", WidgetToken::text_muted)}});
    return look;
}
} // namespace

Element Breadcrumb(std::string label, std::vector<BreadcrumbItem> items, BreadcrumbProps props) {
    const auto again = detail::again(props, [=](BreadcrumbProps p) { return Breadcrumb(label, items, std::move(p)); });
    auto data = std::make_shared<detail::ElementData>();
    const auto prefix = props.node.id.value_or("");
    const auto source = props.node.source;
    auto error = [&](const char* code, const char* message) {
        data->diagnostics.push_back({code, Severity::error, {}, message});
    };
    if (prefix.empty()) error("breadcrumb_id", "Give the Breadcrumb a stable nonempty author ID.");
    if (label.empty()) error("breadcrumb_label", "Give the Breadcrumb a nonempty label.");
    if (items.empty()) error("breadcrumb_items", "Give the Breadcrumb at least its current location.");
    if (props.item.id) error("breadcrumb_item_id", "Leave the step ID unset; it is always generated.");
    if (items.size() > max_document_nodes) error("breadcrumb_limit", "Keep the steps within document limits.");
    if (props.max_items == 1) error("breadcrumb_overflow", "Show at least 2 steps: the first and the current one.");
    if (props.max_items != 0 && props.overflow_action.empty())
        error("breadcrumb_overflow", "Give max_items an overflow_action that reaches the hidden steps.");
    const auto count = std::min(items.size(), max_document_nodes);
    // The generated parts' suffixes are reserved, so no step ID can repeat one of them.
    std::set<std::string, std::less<>> keys{"title", "overflow", "overflow-label"};
    for (std::size_t i = 0; i < count; ++i) {
        const auto& item = items[i];
        if (item.key.empty() || !keys.insert(item.key).second)
            error("breadcrumb_item_keys", "Supply unique nonempty step keys other than title, overflow and "
                                          "overflow-label.");
        if (item.text.empty()) error("breadcrumb_item_text", "Give each step nonempty text.");
        if (item.action.empty() == (i + 1 < count))
            error("breadcrumb_item_action",
                  "Give every step but the last an action; the last is the current location and has none.");
    }
    auto step_props = [&](std::string id) {
        auto result = props.item;
        result.id = std::move(id);
        if (!result.source) result.source = source;
        auto& style = result.style;
        if (!style.padding) style.padding = Edges{2, 4, 2, 4};
        // Steps keep their width and never wrap; the Row clips its end instead.
        if (!style.shrink) style.shrink = 0.f;
        return result;
    };
    auto button = [&](std::string id, std::string action) {
        auto result = std::make_shared<detail::ElementData>();
        result->props = step_props(std::move(id));
        auto& style = result->props.style;
        if (!style.direction) style.direction = FlexDirection::row;
        if (!style.align) style.align = Align::center;
        result->look = breadcrumb_step_look();
        result->action = std::move(action);
        return result;
    };
    const auto separator_text = props.separator.empty() ? std::string("\xe2\x80\xba") : props.separator; // U+203A
    auto separator = [&]() {
        // A static separator: it divides the steps, takes no input and is named by its own text.
        auto result = std::make_shared<detail::ElementData>();
        result->props = {.style = {.shrink = 0.f}, .source = source};
        result->look = breadcrumb_separator_look();
        result->properties[std::string(property_names::separator)] = true;
        result->properties[std::string(property_names::pointer_events)] = false;
        result->children.push_back(Text(separator_text, {.source = source}));
        return Element(std::move(result));
    };
    data->children.push_back(
        Text(std::move(label), {.id = prefix + "-title", .style = {.display = Display::none}, .source = source}));
    // A long path keeps its first step and its last max_items - 1 steps; the overflow button stands for the rest.
    const bool collapse = props.max_items >= 2 && count > props.max_items;
    const auto hidden = collapse ? count - props.max_items : 0;
    for (std::size_t i = 0; i < count; ++i) {
        auto& item = items[i];
        if (i >= 1 && i < 1 + hidden) {
            if (i > 1) continue;
            auto overflow = button(prefix + "-overflow", props.overflow_action);
            const auto name = std::to_string(hidden) + (hidden == 1 ? " hidden step" : " hidden steps");
            overflow->children.push_back(Text("\xe2\x80\xa6", {.source = overflow->props.source})); // U+2026
            overflow->children.push_back(Text(name, {.id = prefix + "-overflow-label",
                                                     .style = {.display = Display::none},
                                                     .source = overflow->props.source}));
            overflow->properties[std::string(property_names::labelled_by)] = NodeReference{prefix + "-overflow-label"};
            data->children.push_back(separator());
            data->children.push_back(Element(std::move(overflow)));
            continue;
        }
        if (i > 0) data->children.push_back(separator());
        const auto id = prefix + "-" + item.key;
        if (i + 1 == count) {
            auto current = step_props(id);
            // The current step alone narrows when its text can end with an ellipsis, so the ones before it stay whole.
            if (!props.item.style.shrink && current.style.text_overflow == TextOverflow::ellipsis)
                current.style.shrink = 1.f;
            data->children.push_back(Text(std::move(item.text), std::move(current)));
            continue;
        }
        auto step = button(id, std::move(item.action));
        step->children.push_back(Text(std::move(item.text), {.source = step->props.source}));
        data->children.push_back(Element(std::move(step)));
    }
    data->props = std::move(props.node);
    auto& style = data->props.style;
    style.direction = FlexDirection::row;
    if (!style.align) style.align = Align::center;
    if (!style.overflow) style.overflow = Overflow::clip;
    if (!style.min_width) style.min_width = 0.f;
    if (!style.shrink) style.shrink = 0.f;
    if (!style.gap) style.gap = 2.f;
    data->properties[std::string(property_names::collection_role)] = std::string("breadcrumb");
    data->properties[std::string(property_names::labelled_by)] = NodeReference{prefix + "-title"};
    return detail::Lowerer::attach(again, Element(std::move(data)));
}

namespace {
// One scalar of a span, a whole link or an inline element, in paragraph order.
struct RichAtom {
    std::size_t piece = 0;
    std::size_t begin = 0, end = 0; // Byte range within a span's text.
    std::size_t at = 0;             // Where it begins in the text of its line.
};
// One hard line, with the text that decides where it may break. An inline element stands in it as an ideograph.
struct RichLine {
    std::vector<RichAtom> atoms;
    std::string text;
};
constexpr std::string_view rich_element_text = "\xe4\xb8\x80"; // U+4E00
} // namespace

RichSpan Strong(std::string text) {
    return {.text = std::move(text), .style = {.text = {.weight = std::uint16_t{700}}}};
}

Element RichText(std::vector<RichContent> content, RichTextProps props) {
    const auto again = detail::again(props, [=](RichTextProps p) { return RichText(content, std::move(p)); });
    auto data = std::make_shared<detail::ElementData>();
    const auto prefix = props.node.id.value_or("");
    const auto source = props.node.source;
    auto error = [&](const char* code, const char* message) {
        data->diagnostics.push_back({code, Severity::error, {}, message});
    };
    if (prefix.empty()) error("rich_text_id", "Give the RichText a stable nonempty author ID.");
    if (content.empty()) error("rich_text_content", "Give the RichText at least one span, link or element.");
    if (props.link.id) error("rich_text_link_id", "Leave the link ID unset; it is always generated.");
    // A link color the host gives also colors the underlines; otherwise both read the link looks.
    const auto link_color = props.link.style.color;

    // Split the content into hard lines of atoms.
    std::vector<RichLine> lines(1);
    std::size_t atoms = 0;
    std::set<std::string, std::less<>> keys;
    for (std::size_t p = 0; p < content.size() && atoms <= max_document_nodes; ++p) {
        const auto add = [&](std::string_view text, std::size_t begin, std::size_t end) {
            lines.back().atoms.push_back({p, begin, end, lines.back().text.size()});
            lines.back().text += text;
            ++atoms;
        };
        if (const auto* span = std::get_if<RichSpan>(&content[p])) {
            for (std::size_t at = 0; at < span->text.size() && atoms <= max_document_nodes;) {
                const auto begin = at;
                if (kumihimo::detail::decode_scalar(span->text, at) == U'\n')
                    lines.emplace_back();
                else
                    add(std::string_view(span->text).substr(begin, at - begin), begin, at);
            }
        } else if (const auto* link = std::get_if<RichLink>(&content[p])) {
            if (link->key.empty() || !keys.insert(link->key).second)
                error("rich_link_keys", "Supply unique nonempty link keys.");
            if (link->text.empty() || link->text.find('\n') != std::string::npos)
                error("rich_link_text", "Give each link nonempty text on one line.");
            if (link->action.empty()) error("rich_link_action", "Give each link the command it requests.");
            add(link->text, 0, link->text.size());
        } else {
            add(rich_element_text, 0, 0);
        }
    }
    if (atoms > max_document_nodes) {
        error("rich_text_limit", "Keep the RichText within document limits.");
        lines.assign(1, {});
    }

    auto link_element = [&](RichLink& link) {
        auto result = std::make_shared<detail::ElementData>();
        const auto id = prefix + "-link-" + link.key;
        result->props = props.link;
        result->props.id = id;
        if (!result->props.source) result->props.source = source;
        auto& style = result->props.style;
        if (!style.direction) style.direction = FlexDirection::row;
        if (!style.shrink) style.shrink = 0.f;
        result->look = link_look();
        result->action = std::move(link.action);
        result->disabled = link.disabled;
        result->properties[std::string(property_names::collection_role)] = std::string("link");
        result->children.push_back(Text(std::move(link.text), {.source = result->props.source}));
        // The underline sits just above the bottom of the line box, below descenders, and takes no input.
        auto underline = std::make_shared<detail::ElementData>();
        underline->props = {.id = id + "-underline",
                            .style = {.height = Dimension::points(1),
                                      .background = link_color,
                                      .position = Position::absolute,
                                      .left = std::optional<float>{0.f},
                                      .right = std::optional<float>{0.f},
                                      .bottom = std::optional<float>{2.f}},
                            .source = result->props.source};
        if (!link_color) underline->look = link_underline_look();
        underline->properties[std::string(property_names::pointer_events)] = false;
        result->children.push_back(Element(std::move(underline)));
        return Element(std::move(result));
    };
    // A unit is the run of atoms between two permitted breaks and never wraps inside. Adjacent scalars of one
    // span form one Text, so a unit is one Text, link or element, or a Row holding several of them.
    auto unit = [&](std::span<const RichAtom> run) {
        std::vector<Element> parts;
        for (std::size_t i = 0; i < run.size();) {
            auto& piece = content[run[i].piece];
            if (const auto* span = std::get_if<RichSpan>(&piece)) {
                auto end = i + 1;
                while (end < run.size() && run[end].piece == run[i].piece) ++end;
                parts.push_back(Text(span->text.substr(run[i].begin, run[end - 1].end - run[i].begin),
                                     {.classes = span->classes, .style = span->style, .source = source}));
                i = end;
                continue;
            }
            if (auto* link = std::get_if<RichLink>(&piece))
                parts.push_back(link_element(*link));
            else
                parts.push_back(detail::Lowerer::in_text(std::move(std::get<Element>(piece))));
            ++i;
        }
        if (parts.size() == 1) return std::move(parts.front());
        return Row(std::move(parts), {.style = {.align = Align::baseline, .shrink = 0.f}, .source = source});
    };
    for (std::size_t n = 0; n < lines.size(); ++n) {
        const auto& line = lines[n].atoms;
        const auto breaks = text_line_breaks(lines[n].text);
        std::vector<Element> units;
        std::size_t start = 0;
        for (std::size_t i = 1; i <= line.size(); ++i) {
            if (i < line.size() && breaks[line[i].at] != TextBreak::allowed) continue;
            units.push_back(unit(std::span(line).subspan(start, i - start)));
            start = i;
        }
        // An empty line keeps one line of height.
        if (units.empty()) units.push_back(Text(std::string(), {.source = source}));
        data->children.push_back(
            Row(std::move(units), {.id = prefix + "-line-" + std::to_string(n + 1),
                                   .style = {.flex_wrap = FlexWrap::wrap, .align = Align::baseline},
                                   .source = source}));
    }
    data->props = std::move(props.node);
    data->props.style.direction = FlexDirection::column;
    data->properties[std::string(property_names::collection_role)] = std::string("paragraph");
    return detail::Lowerer::attach(again, Element(std::move(data)));
}

namespace {
std::vector<Diagnostic> split_limits_errors(SplitPaneLimits limits) {
    if (!std::isfinite(limits.minimum_first) || limits.minimum_first < 0 || !std::isfinite(limits.minimum_second) ||
        limits.minimum_second < 0 || !std::isfinite(limits.handle_size) || limits.handle_size <= 0)
        return {{"split_pane_limits",
                 Severity::error,
                 {},
                 "Supply finite nonnegative pane minima and a finite positive logical handle size."}};
    return {};
}
}

// One generated track for either axis; only the main-axis metrics and styles differ.
namespace {
// The look a scrollbar's thumb shares, from `rest`: a rounded border_strong thumb that darkens under the pointer and
// while dragged, turns to the focus color when focused and fades when disabled. A host that tracks hover or focus
// itself passes them as props, which start the thumb at text_muted or focus.
WidgetLook scrollbar_thumb_look(WidgetToken rest) {
    return WidgetLook{.declarations = {.corner_radius = 3.f},
                      .variables = {token_binding("background", rest)},
                      .states = {{hovered(), {}, {token_binding("background", WidgetToken::text_muted)}},
                                 {{.active = true}, {}, {token_binding("background", WidgetToken::text_secondary)}},
                                 {{.focus = true}, {}, {token_binding("background", WidgetToken::focus)}},
                                 {{.disabled = true}, {}, {token_binding("background", WidgetToken::border)}}}};
}
std::shared_ptr<const WidgetLook> scrollbar_thumb(const ScrollbarProps& props) {
    static const auto rest = std::make_shared<const WidgetLook>(scrollbar_thumb_look(WidgetToken::border_strong));
    static const auto hover = std::make_shared<const WidgetLook>(scrollbar_thumb_look(WidgetToken::text_muted));
    static const auto focus = std::make_shared<const WidgetLook>(scrollbar_thumb_look(WidgetToken::focus));
    return props.focused ? focus : props.hovered ? hover : rest;
}
// The look a scrollbar's track shares: the control fill.
std::shared_ptr<const WidgetLook> scrollbar_track_look() {
    static const auto look = std::make_shared<const WidgetLook>(
        WidgetLook{.variables = {token_binding("background", WidgetToken::control)}});
    return look;
}
} // namespace

Element detail::Lowerer::scrollbar(bool horizontal, std::string label, float viewport, ScrollGeometry scroll,
                                   std::string action, ScrollbarProps props, CommandArguments arguments) {
    auto data = std::make_shared<detail::ElementData>();
    const char* name = horizontal ? "HorizontalScrollbar" : "VerticalScrollbar";
    const float extent = horizontal ? scroll.extent.width : scroll.extent.height;
    const float offset = horizontal ? scroll.offset.x : scroll.offset.y;
    if (!props.node.id || props.node.id->empty())
        data->diagnostics.push_back(
            {"scrollbar_id", Severity::error, {}, std::string("Give ") + name + " a stable author ID."});
    if (!std::isfinite(viewport) || viewport < 0 || !std::isfinite(extent) || extent < viewport ||
        !std::isfinite(offset) || offset < 0 || offset > extent - viewport)
        data->diagnostics.push_back({"scrollbar_geometry",
                                     Severity::error,
                                     {},
                                     horizontal ? "Supply the accepted scroll viewport width, content extent and "
                                                  "clamped horizontal offset."
                                                : "Supply the accepted scroll viewport height, content extent and "
                                                  "clamped vertical offset."});
    if (!std::isfinite(props.minimum_thumb) || props.minimum_thumb <= 0)
        data->diagnostics.push_back(
            {"scrollbar_minimum_thumb", Severity::error, {}, "Supply a finite positive minimum thumb size."});
    const bool valid = data->diagnostics.empty();
    const float length = valid ? viewport : 0;
    const float maximum = valid ? extent - viewport : 0;
    const float thumb_size =
        valid && maximum > 0
            ? std::min(length, std::max(props.minimum_thumb, static_cast<float>(double(length) * length / extent)))
            : 0;
    const float travel = length - thumb_size;
    const float before = maximum > 0 ? static_cast<float>(double(travel) * offset / maximum) : 0;
    const float minimum = valid ? std::min(length, props.minimum_thumb) : 0;
    const std::string id = props.node.id.value_or("");
    auto spacer = std::make_shared<detail::ElementData>();
    spacer->props = {.id = id + "-before", .source = props.node.source};
    (horizontal ? spacer->props.style.width : spacer->props.style.height) = Dimension::points(before);
    spacer->properties["pointer_events"] = false;
    auto thumb = std::make_shared<detail::ElementData>();
    thumb->props = {.id = id + "-thumb",
                    .style = {.display = maximum > 0 && length > 0 ? Display::flex : Display::none},
                    .source = props.node.source};
    thumb->look = scrollbar_thumb(props);
    thumb->part = "thumb";
    if (horizontal) {
        thumb->props.style.width = Dimension::points(thumb_size);
        thumb->props.style.min_width = minimum;
    } else {
        thumb->props.style.height = Dimension::points(thumb_size);
        thumb->props.style.min_height = minimum;
    }
    thumb->properties["scrollbar"] = true;
    thumb->properties["labelled_by"] = NodeReference{id + "-label"};
    thumb->disabled = props.disabled || maximum <= 0 || travel <= 0;
    thumb->action = std::move(action);
    thumb->arguments = std::move(arguments);
    thumb->children.push_back(
        Text(std::move(label) + ": " + std::to_string(valid ? offset : 0) + " / " + std::to_string(maximum),
             {.id = id + "-label", .style = {.display = Display::none}, .source = props.node.source}));
    data->children = {Element(std::move(spacer)), Element(std::move(thumb))};
    data->owns_parts = true;
    data->look = scrollbar_track_look();
    data->scrollbar = ScrollbarControl{std::move(props.target), horizontal, viewport, scroll};
    data->props = std::move(props.node);
    auto& style = data->props.style;
    style.direction = horizontal ? FlexDirection::row : FlexDirection::column;
    style.justify = Justify::start;
    style.align = Align::stretch;
    style.overflow = Overflow::clip;
    if (horizontal) {
        style.width = Dimension::points(length);
        if (!style.height) style.height = Dimension::points(12);
    } else {
        if (!style.width) style.width = Dimension::points(12);
        style.height = Dimension::points(length);
    }
    style.border = Edges{};
    style.padding = Edges{};
    style.gap = 0.f;
    style.grow = 0.f;
    style.shrink = 0.f;
    return Element(std::move(data));
}

Element VerticalScrollbar(std::string label, float viewport, ScrollGeometry scroll, std::string action,
                          ScrollbarProps props) {
    const auto again = detail::again(
        props, [=](ScrollbarProps p) { return VerticalScrollbar(label, viewport, scroll, action, std::move(p)); });
    return detail::Lowerer::attach(again, detail::Lowerer::scrollbar(false, std::move(label), viewport, scroll,
                                                                     std::move(action), std::move(props)));
}
Element HorizontalScrollbar(std::string label, float viewport, ScrollGeometry scroll, std::string action,
                            ScrollbarProps props) {
    const auto again = detail::again(
        props, [=](ScrollbarProps p) { return HorizontalScrollbar(label, viewport, scroll, action, std::move(p)); });
    return detail::Lowerer::attach(again, detail::Lowerer::scrollbar(true, std::move(label), viewport, scroll,
                                                                     std::move(action), std::move(props)));
}

Element VerticalScrollbar(std::string label, float viewport, ScrollGeometry scroll, const CommandHandle& command,
                          ScrollbarProps props) {
    const auto again = detail::again(
        props, [=](ScrollbarProps p) { return VerticalScrollbar(label, viewport, scroll, command, std::move(p)); });
    return detail::Lowerer::attach(again,
                                   detail::Lowerer::scrollbar(false, std::move(label), viewport, scroll, command.id(),
                                                              std::move(props), command.arguments()));
}
Element HorizontalScrollbar(std::string label, float viewport, ScrollGeometry scroll, const CommandHandle& command,
                            ScrollbarProps props) {
    const auto again = detail::again(
        props, [=](ScrollbarProps p) { return HorizontalScrollbar(label, viewport, scroll, command, std::move(p)); });
    return detail::Lowerer::attach(again,
                                   detail::Lowerer::scrollbar(true, std::move(label), viewport, scroll, command.id(),
                                                              std::move(props), command.arguments()));
}

Result<float> split_pane_size_at(SplitPaneLimits limits, float available, float requested) {
    auto errors = split_limits_errors(limits);
    if (!errors.empty()) return {std::nullopt, std::move(errors)};
    if (!std::isfinite(available) || available < 0 || !std::isfinite(requested))
        return {std::nullopt,
                {{"split_pane_size",
                  Severity::error,
                  {},
                  "Supply a finite nonnegative parent content size and a finite requested pane size."}}};
    const auto maximum = std::max(limits.minimum_first, available - limits.handle_size - limits.minimum_second);
    return {std::clamp(requested, limits.minimum_first, maximum), {}};
}

namespace {
// The look every SplitPane handle shares: a subtle border-colored divider that strengthens under the pointer, turns
// to the focus color when focused and to the accent while dragged.
std::shared_ptr<const WidgetLook> split_handle_look() {
    static const auto look = std::make_shared<const WidgetLook>(
        WidgetLook{.variables = {token_binding("background", WidgetToken::border)},
                   .states = {{hovered(), {}, {token_binding("background", WidgetToken::border_strong)}},
                              {{.focus = true}, {}, {token_binding("background", WidgetToken::focus)}},
                              {{.active = true}, {}, {token_binding("background", WidgetToken::accent)}}}});
    return look;
}
} // namespace

Element detail::Lowerer::split_pane(Element first, Element second, float size, std::string action, SplitPaneProps props,
                                    FlexDirection direction) {
    auto data = std::make_shared<detail::ElementData>();
    data->diagnostics = split_limits_errors(props.limits);
    if (!std::isfinite(size) || size < 0)
        data->diagnostics.push_back(
            {"split_pane_size", Severity::error, {}, "Supply a finite nonnegative first-pane logical size."});
    if (!props.node.id || props.node.id->empty())
        data->diagnostics.push_back({"split_pane_id",
                                     Severity::error,
                                     {},
                                     "Give SplitPane a stable author ID for its handle and retained host state."});
    const std::string id = props.node.id.value_or("");
    const bool horizontal = direction == FlexDirection::row;
    auto pane = [&](Element child, const char* suffix, bool leading) {
        auto content =
            child.data_ ? std::make_shared<detail::ElementData>(*child.data_) : std::shared_ptr<detail::ElementData>{};
        if (content) {
            content->props.style.grow = 1.f;
            content->props.style.shrink = 1.f;
            child = Element(std::move(content));
        }
        // The boxes of the panes only place their contents, as the SplitPane does.
        Props node{.id = id + suffix, .source = props.node.source, .pointer_through = props.node.pointer_through};
        auto& style = node.style;
        style.direction = direction;
        style.overflow = Overflow::clip;
        style.grow = leading ? 0.f : 1.f;
        style.shrink = leading ? 1.f : 0.f;
        if (horizontal) {
            style.width = Dimension::points(leading ? size : 0);
            style.min_width = leading ? props.limits.minimum_first : props.limits.minimum_second;
        } else {
            style.height = Dimension::points(leading ? size : 0);
            style.min_height = leading ? props.limits.minimum_first : props.limits.minimum_second;
        }
        return part(horizontal ? Row({std::move(child)}, std::move(node)) : Column({std::move(child)}, std::move(node)),
                    leading ? "first" : "second");
    };
    auto handle = std::make_shared<detail::ElementData>();
    handle->props.id = id + "-handle";
    handle->props.source = props.node.source;
    // The handle's main size is the limits', which the input reads, so it stays an instance declaration.
    handle->look = split_handle_look();
    handle->part = "handle";
    if (horizontal)
        handle->props.style.width = Dimension::points(props.limits.handle_size);
    else
        handle->props.style.height = Dimension::points(props.limits.handle_size);
    handle->properties[std::string(property_names::separator)] = true;
    handle->properties["labelled_by"] = NodeReference{id + "-handle-label"};
    handle->disabled = props.disabled;
    handle->action = std::move(action);
    handle->children.push_back(
        Text(props.label + ": " + std::to_string(size) + " logical units",
             {.id = id + "-handle-label", .style = {.display = Display::none}, .source = props.node.source}));
    data->children = {pane(std::move(first), "-first", true), Element(std::move(handle)),
                      pane(std::move(second), "-second", false)};
    data->split = true;
    data->owns_parts = true;
    data->props = std::move(props.node);
    data->props.style.direction = direction;
    data->props.style.justify = Justify::start;
    data->props.style.align = Align::stretch;
    data->props.style.gap = 0.f;
    data->props.style.overflow = Overflow::clip;
    return Element(std::move(data));
}
Element HorizontalSplitPane(Element first, Element second, float size, std::string action, SplitPaneProps props) {
    const auto again = detail::again(
        props, [=](SplitPaneProps p) { return HorizontalSplitPane(first, second, size, action, std::move(p)); });
    return detail::Lowerer::attach(again, detail::Lowerer::split_pane(std::move(first), std::move(second), size,
                                                                      std::move(action), std::move(props),
                                                                      FlexDirection::row));
}
namespace {
Element bound_split(Element first, Element second, Binding<float> size, SplitPaneProps props, bool horizontal) {
    using L = detail::Lowerer;
    return L::deferred(
        std::move(props), [first, second, size, horizontal](const ReactiveRuntime& runtime, SplitPaneProps p) {
            std::vector<Diagnostic> errors;
            const auto current = L::read(size, runtime, errors);
            const auto node = p.node;
            if (!current) return L::rejected(std::move(errors), node);
            auto split = horizontal ? HorizontalSplitPane(first, second, *current, L::action(size), std::move(p))
                                    : VerticalSplitPane(first, second, *current, L::action(size), std::move(p));
            return L::bound_to(split, {{L::action(size), BoundCommand{.state = L::state(size)}}});
        });
}
} // namespace
Element HorizontalSplitPane(Element first, Element second, Binding<float> size, SplitPaneProps props) {
    return bound_split(std::move(first), std::move(second), std::move(size), std::move(props), true);
}
Element VerticalSplitPane(Element first, Element second, Binding<float> size, SplitPaneProps props) {
    return bound_split(std::move(first), std::move(second), std::move(size), std::move(props), false);
}

Element VerticalSplitPane(Element first, Element second, float size, std::string action, SplitPaneProps props) {
    const auto again = detail::again(
        props, [=](SplitPaneProps p) { return VerticalSplitPane(first, second, size, action, std::move(p)); });
    return detail::Lowerer::attach(again, detail::Lowerer::split_pane(std::move(first), std::move(second), size,
                                                                      std::move(action), std::move(props),
                                                                      FlexDirection::column));
}

Element detail::Lowerer::dock_node(const std::string& id, const std::string& label, const DockNode& node,
                                   std::map<std::string, DockPanel, std::less<>>& panels, const DockSpaceProps& props) {
    // A pane whose panels are all closed leaves its space to the other one. The caller checked that one is displayed.
    if (node.split() && !(node.panes[0].displayed() && node.panes[1].displayed()))
        return dock_node(id, label, node.panes[node.panes[0].displayed() ? 0 : 1], panels, props);
    if (node.split()) {
        auto first = dock_node(id, label, node.panes[0], panels, props);
        auto second = dock_node(id, label, node.panes[1], panels, props);
        SplitPaneProps split{.node = {.id = id + "-split-" + node.key, .source = props.node.source},
                             .limits = node.axis == DockAxis::vertical && props.vertical_limits ? *props.vertical_limits
                                                                                                : props.limits,
                             .label = "Resize " + label};
        return split_pane(std::move(first), std::move(second), node.size, props.resize_action, std::move(split),
                          node.axis == DockAxis::horizontal ? FlexDirection::row : FlexDirection::column);
    }
    std::vector<TabOption> options;
    std::vector<Element> content;
    std::string names;
    for (const auto& key : node.open_panels()) {
        auto& panel = panels.at(key);
        names += (names.empty() ? "" : ", ") + panel.title;
        options.push_back({key, panel.title, panel.action});
        if (key == node.active) content = std::move(panel.content);
    }
    CollectionProps stack{.node = {.id = id + "-stack-" + node.key, .source = props.node.source}};
    stack.node.style.gap = 6.f;
    const auto prefix = *stack.node.id;
    const auto source = stack.node.source;
    auto composed = std::make_shared<ElementData>(
        *tabs(std::move(names), node.active, std::move(options), std::move(content), std::move(stack), true).data_);
    auto list = std::make_shared<ElementData>(*composed->children.front().data_);
    for (auto& child : list->children)
        for (const auto& key : node.open_panels())
            if (const auto& close = panels.at(key).close;
                !close.empty() && child.data_->props.id == prefix + "-tab-" + key) {
                auto tab = std::make_shared<ElementData>(*child.data_);
                tab->dock_close = close;
                child = Element(std::move(tab));
            }
    const auto& shown = panels.at(node.active);
    if (shown.close.empty()) {
        composed->children.front() = Element(std::move(list));
        return Element(std::move(composed));
    }
    // A tab list holds tabs only, so the button that closes the shown panel stands beside it.
    list->props.style.grow = 1.f;
    list->props.style.shrink = 1.f;
    list->props.style.min_width = 0.f;
    const auto part = [&](const char* suffix, StyleDeclarations style) {
        return Props{.id = prefix + suffix, .style = std::move(style), .source = source};
    };
    auto close = std::make_shared<ElementData>();
    close->props = part(
        "-close", {.direction = FlexDirection::row, .justify = Justify::center, .align = Align::center, .shrink = 0.f});
    close->part = "close";
    close->look = toast_dismiss_look();
    close->action = shown.close;
    close->children.push_back(Text("\xc3\x97", {.source = source})); // U+00D7
    close->children.push_back(Text("Close " + shown.title, part("-close-label", {.display = Display::none})));
    close->properties[std::string(property_names::labelled_by)] = NodeReference{prefix + "-close-label"};
    composed->children.front() = Row({Element(std::move(list)), Element(std::move(close))},
                                     part("-bar", {.align = Align::center, .gap = 4.f, .shrink = 0.f}));
    return Element(std::move(composed));
}

Element DockSpace(std::string label, const DockLayout& layout, std::vector<DockPanel> panels, DockSpaceProps props) {
    const auto again =
        detail::again(props, [=](DockSpaceProps p) { return DockSpace(label, layout, panels, std::move(p)); });
    auto data = std::make_shared<detail::ElementData>();
    data->diagnostics = validate(layout);
    auto error = [&](const char* code, std::string message) {
        data->diagnostics.push_back({code, Severity::error, {}, std::move(message)});
    };
    const auto id = props.node.id.value_or("");
    if (id.empty()) error("dock_space_id", "Give the DockSpace a stable nonempty author ID.");
    if (label.empty()) error("dock_space_label", "Give the DockSpace a nonempty label.");
    std::map<std::string, DockPanel, std::less<>> by_key;
    for (auto& panel : panels) {
        if (panel.title.empty()) error("dock_space_panels", "Give every dock panel a nonempty title: " + panel.key);
        const auto key = panel.key;
        if (!by_key.emplace(key, std::move(panel)).second)
            error("dock_space_panels", "Supply each dock panel once: " + key);
    }
    const auto listed = dock_panels(layout);
    for (const auto& key : listed)
        if (!by_key.contains(key)) error("dock_space_panels", "Supply a DockPanel for the layout panel " + key + ".");
    for (const auto& [key, panel] : by_key)
        if (!dock_panel_stack(layout, key))
            error("dock_space_panels", "Place the dock panel " + key + " in the layout.");
    if (props.indicator) {
        const auto& box = *props.indicator;
        if (!std::isfinite(box.origin.x) || !std::isfinite(box.origin.y) || !std::isfinite(box.size.width) ||
            !std::isfinite(box.size.height) || box.size.width < 0 || box.size.height < 0)
            error("dock_space_indicator", "Supply a finite dock indicator with a nonnegative size.");
    }
    if (props.rearrange && props.rearrange->command.empty())
        error("dock_space_rearrange", "Name the typed command a tab drop requests in DockRearrange::command.");
    if (!data->diagnostics.empty()) return detail::Lowerer::attach(again, Element(std::move(data)));

    if (props.rearrange) data->dock = DockControl{*props.rearrange, layout, props.limits.handle_size};
    if (layout.root.displayed()) {
        auto tree = detail::Lowerer::dock_node(id, label, layout.root, by_key, props);
        auto filled = std::make_shared<detail::ElementData>(*tree.data_);
        filled->props.style.grow = 1.f;
        filled->props.style.shrink = 1.f;
        filled->props.style.min_height = 0.f;
        data->children.push_back(Element(std::move(filled)));
    }
    if (props.indicator) {
        const auto& box = *props.indicator;
        data->children.push_back(Spacer({.id = id + "-indicator",
                                         .style = {.width = Dimension::points(box.size.width),
                                                   .height = Dimension::points(box.size.height),
                                                   .border = Edges{2, 2, 2, 2},
                                                   .grow = 0.f,
                                                   .background = Color{.25f, .5f, .9f, .18f},
                                                   .border_color = Color{.25f, .5f, .9f, .9f},
                                                   .corner_radius = 6.f,
                                                   .position = Position::absolute,
                                                   .left = std::optional<float>{box.origin.x},
                                                   .top = std::optional<float>{box.origin.y},
                                                   .z_index = 1},
                                         .source = props.node.source}));
    }
    data->props = std::move(props.node);
    auto& style = data->props.style;
    style.direction = FlexDirection::column;
    style.align = Align::stretch;
    style.gap = 0.f;
    if (!style.overflow) style.overflow = Overflow::clip;
    return detail::Lowerer::attach(again, Element(std::move(data)));
}

Result<Presentation> Session::lower(const Element& element, const ValidationContext& context) {
    return lower(element, context, nullptr, nullptr);
}

Result<Presentation> Session::lower(const Element& element, const ValidationContext& context,
                                    const detail::Lowered* previous, detail::Lowered* lowered) {
    detail::Lowerer lowering;
    lowering.presenting.emplace(runtime_, open_list_ ? &*open_list_ : nullptr, places_ ? &*places_ : nullptr);
    if (previous) {
        lowering.reuse(*previous);
        lowering.match(element);
    }
    if (!lowering.describe(element, lowering.result.document.root, "/root", 1))
        return {std::nullopt, std::move(lowering.errors)};
    auto& result = lowering.result;
    // The runtime makes the source map from what `lowered` holds when something reads it.
    if (!lowered || !lowering.sources_valid) {
        result.sources = detail::Lowered::source_map(result.document, lowering.elements);
        if (auto sources = validate_sources(result.document, result.sources); !sources.empty())
            return {std::nullopt, std::move(sources)};
    }
    auto finish_errors = [&]() -> Result<Presentation> {
        // A diagnostic that already names its source, such as a .kumihimo view's composition error, keeps it when
        // the source map places it nowhere.
        std::vector<std::optional<DiagnosticSource>> own;
        for (const auto& error : lowering.errors) own.push_back(error.source);
        if (lowered) result.sources = detail::Lowered::source_map(result.document, lowering.elements);
        const auto location_errors = locate_diagnostics(result.document, result.sources, lowering.errors);
        if (!location_errors.empty()) return {std::nullopt, location_errors};
        for (std::size_t i = 0; i < own.size(); ++i)
            if (!lowering.errors[i].source) lowering.errors[i].source = std::move(own[i]);
        return {std::nullopt, std::move(lowering.errors)};
    };
    // Bound controls request generated actions that the caller's context need not name.
    auto actions = context;
    for (const auto& [action, command] : result.bindings) {
        (void)command;
        actions.actions.insert(action);
    }
    // Bound values never decide whether a document is valid, beyond the text values() checks, so what was taken from
    // the previous one is still valid while its actions are registered.
    const bool registered = previous && std::ranges::includes(actions.actions, previous->actions.actions);
    if (!lowering.repeated || !registered) {
        if (!registered) lowering.standing.clear();
        auto document_errors = kumihimo::detail::validate_document_parts(
            result.document.version, result.document.root, result.document.extensions, actions, lowering.standing);
        lowering.errors.insert(lowering.errors.end(), document_errors.begin(), document_errors.end());
    }
    if (!lowering.errors.empty()) return finish_errors();
    try {
        lowering.errors = runtime_.flush();
        if (!lowering.errors.empty()) return finish_errors();
        runtime_.check_settled();
        std::size_t next = 0;
        if (!lowering.values(runtime_, result.document.root, 0, next)) return finish_errors();
        lowering.settle();
    } catch (const ReactiveError& error) {
        return {std::nullopt, {error.diagnostic()}};
    }
    // Binding checked the bound text; the document was validated with every other property it now has.
    if (!lowering.errors.empty()) return finish_errors();
    if (!lowered) {
        result.styles.reserve(lowering.looks.size());
        result.defaults.reserve(lowering.looks.size());
        for (const auto& look : lowering.looks) {
            result.styles.push_back(*look.overrides);
            result.defaults.push_back({*look.defaults, *look.look, look.owner});
        }
    } else {
        lowered->looks = std::move(lowering.looks);
        lowered->elements = std::move(lowering.elements);
        lowered->authored = std::move(lowering.authored);
        lowered->independent = std::move(lowering.independent);
        lowered->late = std::move(lowering.late);
        lowered->binding = std::move(lowering.binding);
        lowered->registering = std::move(lowering.registering);
        lowered->ends = std::move(lowering.ends);
        lowered->depths = std::move(lowering.depths);
        lowered->actions = std::move(actions);
    }
    return {std::move(result), {}};
}
} // namespace kumihimo::authoring
