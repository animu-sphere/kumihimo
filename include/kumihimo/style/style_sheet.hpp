#pragma once

#include <kumihimo/style/resolved_style.hpp>
#include <kumihimo/ui/tree.hpp>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace kumihimo {

// Text values a declaration sets; absent fields leave the value unchanged.
struct TextDeclarations {
    std::optional<FontId> font;
    std::optional<float> size;
    std::optional<std::optional<float>> line_height; // Set to an empty optional to select the shaper default.
    std::optional<std::uint16_t> weight;
    std::optional<float> letter_spacing;
    bool operator==(const TextDeclarations&) const = default;
};

// Values a rule or instance override sets, named like the ResolvedStyle fields they replace.
// Absent fields leave the value unchanged.
struct StyleDeclarations {
    std::optional<Display> display;
    std::optional<FlexDirection> direction;
    std::optional<FlexWrap> flex_wrap;
    std::optional<AlignContent> align_content;
    std::optional<Justify> justify;
    std::optional<Align> align;
    std::optional<AlignSelf> align_self;
    std::optional<Overflow> overflow;
    std::optional<Dimension> width;
    std::optional<Dimension> height;
    std::optional<float> min_width;
    std::optional<float> min_height;
    std::optional<float> max_width;
    std::optional<float> max_height;
    std::optional<float> aspect_ratio;
    std::optional<Edges> margin;
    std::optional<Edges> border;
    std::optional<Edges> padding;
    std::optional<float> gap;
    std::optional<float> grow;
    std::optional<float> shrink;
    std::optional<std::vector<WidthLayout>> width_layouts; // Replaces the whole list; empty clears it.
    std::optional<Visibility> visibility;
    std::optional<float> opacity;
    std::optional<Color> background;
    std::optional<Color> border_color;
    std::optional<float> corner_radius;
    TextDeclarations text;
    std::optional<TextOverflow> text_overflow;
    std::optional<Color> color;
    std::optional<Align> stack_horizontal;
    std::optional<Align> stack_vertical;
    std::optional<std::vector<GridTrack>> grid_columns;
    std::optional<std::vector<GridTrack>> grid_rows;
    std::optional<std::optional<GridTrack>> grid_auto_rows;    // Set to an empty optional to remove implicit rows.
    std::optional<std::optional<GridTrack>> grid_auto_columns; // Set to an empty optional to remove implicit columns.
    std::optional<GridAutoFlow> grid_auto_flow;
    std::optional<std::optional<GridTrack>> grid_fill_columns; // Set to an empty optional to use grid_columns.
    std::optional<float> column_gap;
    std::optional<float> row_gap;
    std::optional<Align> grid_horizontal;
    std::optional<Align> grid_vertical;
    std::optional<std::uint16_t> grid_column_span;
    std::optional<std::uint16_t> grid_row_span;
    std::optional<std::optional<std::uint16_t>> grid_column; // Set to an empty optional to place automatically.
    std::optional<std::optional<std::uint16_t>> grid_row;
    std::optional<Position> position;
    std::optional<std::optional<float>> left; // Set to an empty optional to select automatic placement.
    std::optional<std::optional<float>> top;
    std::optional<std::optional<float>> right;
    std::optional<std::optional<float>> bottom;
    std::optional<Containing> containing;
    std::optional<bool> positioned;
    std::optional<std::int32_t> z_index;
    std::optional<Composition> composition;
    std::optional<float> backdrop_blur;
    std::optional<float> blur;
    std::optional<std::optional<LayerEffect>> effect; // Set to an empty optional to clear it.
    std::optional<ClipShape> clip_shape;
    std::optional<std::optional<Gradient>> mask; // Set to an empty optional to clear it.
    std::optional<std::optional<ColorMatrix>> color_matrix;
    std::optional<std::optional<Gradient>> background_gradient;
    std::optional<std::optional<Gradient>> border_gradient;
    std::optional<std::optional<BoxShadow>> box_shadow;
    std::optional<std::vector<BoxShadow>> extra_shadows; // A declared empty list clears them.
    std::optional<std::optional<Outline>> outline;
    std::optional<FillShape> background_shape;
    std::optional<bool> background_antialias;
    std::optional<std::optional<ProceduralFill>> background_procedural;
    std::optional<std::optional<CustomShape>> background_custom_shape;
    std::optional<std::optional<Transition>> transition;
    std::optional<BoxTransform> transform;
    std::optional<std::optional<ChildPresence>> child_presence;
    bool operator==(const StyleDeclarations&) const = default;
};

// Copies every declared value into the style.
void apply(const StyleDeclarations&, ResolvedStyle&);
// Copies every declared value over the target's, leaving the target's other values unchanged.
void apply(const StyleDeclarations&, StyleDeclarations&);
// Each declared value is checked as validate(ResolvedStyle) checks it, at the same "path/<field>".
std::vector<Diagnostic> validate(const StyleDeclarations&, std::string_view path = "");

// Interaction states a selector requires; every set state must match.
struct StyleStates {
    bool hover = false;
    bool active = false;
    bool focus = false;
    bool disabled = false;
    bool drop_target = false; // Accepts the drag in progress: a droppable region.
    bool drop_over = false;   // The drop target under the dragging pointer, which a release would drop on.
    // A node whose `selected` property is true, such as a checked Checkbox or Switch, a selected Tab or row; a node
    // without the property takes its parent's, so the parts of a checked Switch are selected with it.
    bool selected = false;
    bool open = false; // A Tooltip the runtime facade shows.
    bool any() const noexcept {
        return hover || active || focus || disabled || drop_target || drop_over || selected || open;
    }
    bool operator==(const StyleStates&) const = default;
};

// One subject (node type, one class, or author ID) plus required states. No combinators.
struct StyleSelector {
    enum class Kind : std::uint8_t { type, class_name, id };
    Kind kind = Kind::class_name;
    NodeKind type = NodeKind::box; // Kind::type only.
    std::string name;              // Kind::class_name and Kind::id only.
    StyleStates states;

    static StyleSelector of_type(NodeKind type, StyleStates states = {}) { return {Kind::type, type, {}, states}; }
    static StyleSelector of_class(std::string name, StyleStates states = {}) {
        return {Kind::class_name, NodeKind::box, std::move(name), states};
    }
    static StyleSelector of_id(std::string id, StyleStates states = {}) {
        return {Kind::id, NodeKind::box, std::move(id), states};
    }
    bool operator==(const StyleSelector&) const = default;
};

// Exact style types; numeric conversions and string expressions are excluded.
using ThemeValue =
    std::variant<float, Color, Dimension, Edges, FontId, std::optional<float>, std::uint16_t, Display, FlexDirection,
                 Justify, Align, Overflow, Visibility, std::vector<GridTrack>, std::optional<Gradient>,
                 std::optional<BoxShadow>, std::optional<Outline>, FillShape, bool, Position, FlexWrap, std::int32_t,
                 std::optional<ProceduralFill>, std::optional<Transition>, std::optional<CustomShape>, BoxTransform,
                 std::optional<ChildPresence>, AlignSelf, std::optional<GridTrack>, std::optional<std::uint16_t>,
                 AlignContent, GridAutoFlow, Containing, std::vector<BoxShadow>>;
struct ThemeReference {
    std::string name;
    std::optional<ThemeValue> fallback; // Used only when this name is absent.
    bool operator==(const ThemeReference&) const = default;
};
struct ThemeBinding {
    // ResolvedStyle field; text fields use text/font, etc. Shader parameters use
    // background_procedural/parameters/<name>, background_custom_shape/parameters/<name> or effect/parameters/<name>.
    std::string property;
    ThemeReference variable;
    bool operator==(const ThemeBinding&) const = default;
};

struct StyleRule {
    StyleSelector selector;
    StyleDeclarations declarations;
    // Literal declarations apply first; each variable then replaces its field.
    std::vector<ThemeBinding> variables;
    // A rule of a `.kumihimo` file's own style: applied after every rule of the sheet that is not scoped.
    bool scoped = false;
    bool operator==(const StyleRule&) const = default;
};

// Rules in source order. Base rules (no states) apply first in source order, then state rules in
// source order; the scoped rules follow in the same two passes. Later rules replace earlier values.
// Class-list order on nodes has no effect.
struct StyleSheet {
    std::vector<StyleRule> rules;
    bool operator==(const StyleSheet&) const = default;
};

std::vector<Diagnostic> validate(const StyleSheet&);

inline constexpr std::size_t max_theme_variables = 256;
inline constexpr std::size_t max_theme_name_bytes = 128;
inline constexpr std::size_t max_theme_rules = 1024;
inline constexpr std::size_t max_theme_bindings = 4096; // Shared by theme and explicit sheet.
struct ThemeVariable {
    std::string name;
    std::variant<ThemeValue, ThemeReference> value;
    bool operator==(const ThemeVariable&) const = default;
};
// One host-owned scope for a resolution pass; aliases resolve within this table.
// Defaults are a lower rule layer, following inheritance and preceding the sheet.
struct Theme {
    std::vector<ThemeVariable> variables;
    StyleSheet defaults;
    bool operator==(const Theme&) const = default;
};
std::vector<Diagnostic> validate(const Theme&);

// Host-supplied interaction state, e.g. from PointerState::hovered/active and FocusDispatchResult.
// Hovered and active nodes match with their ancestors; focus matches the focused node only.
// Drop targets, e.g. from DragDropDispatchResult::targets, match drop_target on the node only; the
// drop_over node, from DragDropDispatchResult::target, matches drop_over and drop_target on the node only.
// No state matches a node that is disabled by itself or an ancestor, except that the open node, the Tooltip being
// shown, matches open whatever disables it.
struct InteractionState {
    std::vector<NodeHandle> hovered;
    std::vector<NodeHandle> active;
    std::optional<NodeHandle> focused;
    std::vector<NodeHandle> drop_targets;
    std::optional<NodeHandle> drop_over;
    std::optional<NodeHandle> open;
    bool operator==(const InteractionState&) const = default;
};

// The node whose states a WidgetStateLook matches: the node itself, its parent, or the widget that owns it as a part,
// which the node's WidgetDefault names. A part a widget generates, such as a TextInput's field, matches its owner's
// focus and hover this way, since the owner takes them; `owner` reaches an owner above unnamed layout nodes, such as a
// Slider's thumb below its track's thumb row.
enum class StateSubject : std::uint8_t { self, parent, owner };
// One state look of a WidgetLook: what the node shows while every required state matches its subject, such as a
// Button's pressed fill. Literal declarations apply first; each variable then replaces its field.
struct WidgetStateLook {
    StyleStates states;
    StyleDeclarations declarations;
    std::vector<ThemeBinding> variables;
    StateSubject subject = StateSubject::self;
    bool operator==(const WidgetStateLook&) const = default;
};
// The look a widget gives every node of one kind it generates, such as each Button, shared by those nodes. Its
// base declarations and variables apply first, then each state look whose states the node matches, in order. Its
// variables read the theme's variables, so a theme restyles the widget, and their fallbacks give the look where the
// theme has none of those names. The theme's and sheet's rules replace what it declares, as for any widget default.
struct WidgetLook {
    StyleDeclarations declarations;
    std::vector<ThemeBinding> variables;
    std::vector<WidgetStateLook> states;
    bool operator==(const WidgetLook&) const = default;
};
// One node's widget default: the node's own declarations, such as a Slider track's width, then its widget's shared
// look, when it has one, and the widget that owns the node as a part, by NodeHandle::index of an ancestor. A state
// look with StateSubject::owner matches that owner's states, or the node's parent when it names none.
struct WidgetDefault {
    WidgetDefault() = default;
    WidgetDefault(StyleDeclarations declarations) : declarations(std::move(declarations)) {}
    WidgetDefault(StyleDeclarations declarations, std::shared_ptr<const WidgetLook> look,
                  std::optional<std::uint32_t> owner = {})
        : declarations(std::move(declarations)), look(std::move(look)), owner(owner) {}
    StyleDeclarations declarations;
    std::shared_ptr<const WidgetLook> look;
    std::optional<std::uint32_t> owner;
    // Equal when the declarations and owners are equal and the looks are the same look or equal looks.
    bool operator==(const WidgetDefault& other) const {
        return declarations == other.declarations && owner == other.owner &&
               (look == other.look || (look && other.look && *look == *other.look));
    }
};

namespace detail {
// What one node declares, borrowed from whoever composed it: its instance override and its widget default. Null where
// it declares nothing.
struct NodeStyles {
    const StyleDeclarations* overrides = nullptr;
    const StyleDeclarations* defaults = nullptr;
    const std::shared_ptr<const WidgetLook>* look = nullptr;
    std::optional<std::uint32_t> owner;
    const WidgetLook* widget_look() const noexcept { return look ? look->get() : nullptr; }
};
} // namespace detail

// Borrowed for one resolution pass.
struct StyleInput {
    const UiTree* tree = nullptr;
    const StyleSheet* sheet = nullptr;
    InteractionState state;
    std::span<const StyleDeclarations> overrides; // Empty, or one instance override per node by NodeHandle::index.
    const Theme* theme = nullptr;                 // Optional borrowed theme; no implicit global theme.
    // Empty, or one widget default per node by NodeHandle::index: the look a widget gives a part it generates, such
    // as a Slider's track or a Button, which theme and sheet rules replace, unlike an instance override.
    std::span<const WidgetDefault> defaults;
    // The motion preference, which limits the resolved styles' `transition` and `child_presence` and nothing else.
    Motion motion = Motion::full;
};

std::vector<Diagnostic> validate(const StyleInput&);

// Full-tree resolution, one style per node by NodeHandle::index: primitive defaults, inherited
// text and color from the parent, the node's widget default (its declarations, then its look's base and matching
// state looks), theme rules, sheet rules, then the node's override. The motion preference limits the result.
// Fails with validate() diagnostics, or with resolved-value conflicts under /nodes/<index>.
Result<std::vector<ResolvedStyle>> resolve_styles(const StyleInput&);

} // namespace kumihimo
