#pragma once

#include <kumihimo/layout/geometry.hpp>
#include <kumihimo/style/color.hpp>
#include <kumihimo/style/color_matrix.hpp>
#include <kumihimo/style/fill_shape.hpp>
#include <kumihimo/style/gradient.hpp>
#include <kumihimo/style/outline.hpp>
#include <kumihimo/style/custom_shape.hpp>
#include <kumihimo/style/layer_effect.hpp>
#include <kumihimo/style/procedural_fill.hpp>
#include <kumihimo/style/shadow.hpp>
#include <kumihimo/style/transition.hpp>
#include <kumihimo/text/text.hpp>
#include <kumihimo/text/text_overflow.hpp>
#include <kumihimo/ui/document.hpp>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace kumihimo {

struct Dimension {
    // percent: a share of the parent's content box on the same axis when that size is definite; automatic otherwise.
    // min_content and max_content: a width as narrow as the content wraps to without overflow, or as wide as it is
    // unwrapped. fit_content: an automatic width kept between those two. On a height all three are automatic.
    enum class Kind : std::uint8_t { automatic, points, percent, min_content, max_content, fit_content };
    Kind kind = Kind::automatic;
    float value = 0; // Logical units for points, hundredths of the parent's size for percent; ignored otherwise.
    static constexpr Dimension points(float value) noexcept { return {Kind::points, value}; }
    static constexpr Dimension percent(float value) noexcept { return {Kind::percent, value}; }
    static constexpr Dimension min_content() noexcept { return {Kind::min_content}; }
    static constexpr Dimension max_content() noexcept { return {Kind::max_content}; }
    static constexpr Dimension fit_content() noexcept { return {Kind::fit_content}; }
    bool operator==(const Dimension&) const = default;
};

enum class Display : std::uint8_t { flex, none, stack, grid };
enum class Visibility : std::uint8_t { visible, hidden };
enum class FlexDirection : std::uint8_t { column, row };
// wrap: a Flex container breaks its children into lines, stacked from the cross-axis start; wrap_reverse stacks
// them from the end. A column wraps only against a fixed height.
enum class FlexWrap : std::uint8_t { no_wrap, wrap, wrap_reverse };
// How a wrapping Flex container shares cross-axis space its lines leave: stretch adds an equal share to each line.
enum class AlignContent : std::uint8_t { stretch, start, center, end, space_between };
// How a Grid auto-places children without both a column and a row: sparse keeps one cursor that never returns to
// earlier holes; dense searches each child's area from the Grid's first row, so later children backfill holes.
enum class GridAutoFlow : std::uint8_t { sparse, dense };
enum class Justify : std::uint8_t { start, center, end, space_between };
// baseline: a Flex row lines up its children's first baselines; a column starts them. Only align and align_self
// take it; Stack and Grid child placement rejects it.
enum class Align : std::uint8_t { start, center, end, stretch, baseline };
// A Flex child's own cross-axis alignment; automatic follows the parent's align. Other parents ignore it.
enum class AlignSelf : std::uint8_t { automatic, start, center, end, stretch, baseline };
enum class Overflow : std::uint8_t { visible, clip, scroll };
// absolute: removed from the parent's Flex/Stack/Grid flow and placed against its padding box. sticky: placed in
// flow, then moved, with its subtree, to keep its offsets from the nearest scroll ancestor's padding box while its
// parent's content box allows.
enum class Position : std::uint8_t { flow, absolute, sticky };
// Which box an absolute node's offsets refer to. parent: its parent's padding box. positioned: the padding box of its
// nearest ancestor that is positioned, clips, scrolls or transforms, or of the root.
enum class Containing : std::uint8_t { parent, positioned };
// How a node's subtree reaches the surface below it. direct: each command paints straight through, its alpha
// multiplied by the node's and its ancestors' opacity. layer: the node and its descendants paint into one isolated
// offscreen layer that composes once with that cumulative opacity, so overlapping descendants fade as a group.
enum class Composition : std::uint8_t { direct, layer };
// The shape a clipping box (overflow clip or scroll) clips its descendants to. box: its rectangular padding box.
// background: also the shape of its background inside the border, a rounded rectangle whose radius is
// corner_radius less the widest border, or with background_shape ellipse the ellipse of the padding box.
enum class ClipShape : std::uint8_t { box, background };
inline constexpr float max_backdrop_blur_radius = 64;
inline constexpr float max_blur_radius = 64;

struct GridTrack {
    enum class Kind : std::uint8_t { automatic, points, fraction };
    Kind kind = Kind::automatic;
    float value = 0;
    float minimum = 0;
    float maximum = std::numeric_limits<float>::infinity();
    static constexpr GridTrack points(float value) noexcept { return {Kind::points, value}; }
    static constexpr GridTrack fraction(float weight = 1, float minimum = 0,
                                        float maximum = std::numeric_limits<float>::infinity()) noexcept {
        return {Kind::fraction, weight, minimum, maximum};
    }
    bool operator==(const GridTrack&) const = default;
};
inline constexpr std::size_t max_grid_tracks = 256;
inline constexpr std::uint16_t max_grid_span = 256;

// How a box arranges its children while its own assigned border-box width lies in [at_least, below); see
// docs/architecture/layout.md#implemented-width-layouts. Declared fields replace the box's own; the fields that
// can switch never change the box's own width, so choosing by it cannot cycle.
struct WidthLayout {
    float at_least = 0;                                   // Inclusive.
    float below = std::numeric_limits<float>::infinity(); // Exclusive.
    std::optional<Display> display;                       // flex, stack or grid; never none.
    std::optional<FlexDirection> direction;
    std::optional<FlexWrap> flex_wrap;
    std::optional<AlignContent> align_content;
    std::optional<Justify> justify;
    std::optional<Align> align;
    std::optional<float> gap;
    std::optional<float> column_gap;
    std::optional<float> row_gap;
    std::optional<std::vector<GridTrack>> grid_columns;
    std::optional<std::optional<GridTrack>> grid_fill_columns; // An empty inner value uses grid_columns.
    bool operator==(const WidthLayout&) const = default;
};
inline constexpr std::size_t max_width_layouts = 16;

// Typed values after defaults, inheritance, rules, and local overrides have been applied.
// Default construction yields the primitive defaults.
struct ResolvedStyle {
    // Layout
    Display display = Display::flex;
    FlexDirection direction = FlexDirection::column;
    FlexWrap flex_wrap = FlexWrap::no_wrap;
    AlignContent align_content = AlignContent::stretch;
    Justify justify = Justify::start;
    Align align = Align::stretch;
    AlignSelf align_self = AlignSelf::automatic;
    // clip: descendants paint and hit only inside the padding box. scroll: clips the same way and moves
    // descendants by the box's layout scroll offset.
    Overflow overflow = Overflow::visible;
    Dimension width;
    Dimension height;
    float min_width = 0;
    float min_height = 0;
    float max_width = std::numeric_limits<float>::infinity();
    float max_height = std::numeric_limits<float>::infinity();
    // Border-box width divided by height; 0 keeps both axes independent. An automatic axis follows the fixed
    // one, or the height follows the width when both are automatic (see docs/architecture/layout.md).
    float aspect_ratio = 0;
    Edges margin;
    Edges border;
    Edges padding;
    float gap = 0;
    float grow = 0;
    float shrink = 0;
    // The first entry whose range holds the box's assigned border-box width rearranges its children; a box
    // measured without an assigned width keeps its own arrangement.
    std::vector<WidthLayout> width_layouts;

    // Paint and interaction eligibility
    Visibility visibility = Visibility::visible;
    float opacity = 1;
    Color background;
    Color border_color;
    float corner_radius = 0;

    // Text
    TextStyle text;
    TextOverflow text_overflow = TextOverflow::wrap; // Of this Text; not inherited.
    Color color{0, 0, 0, 1};

    // Placement within a Stack parent's content box; does not affect this node's children.
    Align stack_horizontal = Align::stretch;
    Align stack_vertical = Align::stretch;

    std::vector<GridTrack> grid_columns;
    std::vector<GridTrack> grid_rows;
    // Present: rows past grid_rows are added as children need them, each sized by this track, up to
    // max_grid_tracks rows in all, and grid_rows may be empty. Absent: children must fit the explicit rows.
    std::optional<GridTrack> grid_auto_rows;
    // Present: columns past grid_columns are added as children's explicit columns and column spans need them, each
    // sized by this track, up to max_grid_tracks columns in all, and grid_columns may be empty. Absent: children
    // must fit the explicit columns.
    std::optional<GridTrack> grid_auto_columns;
    GridAutoFlow grid_auto_flow = GridAutoFlow::sparse;
    // Present: instead of grid_columns, this column track repeats as many times as fit the definite content width
    // (one while that width is indefinite), each repeat at least its points size or fractional minimum.
    std::optional<GridTrack> grid_fill_columns;
    float column_gap = 0;
    float row_gap = 0;
    Align grid_horizontal = Align::stretch;
    Align grid_vertical = Align::stretch;
    // Consecutive tracks this node occupies within a Grid parent; does not affect its own children.
    std::uint16_t grid_column_span = 1;
    std::uint16_t grid_row_span = 1;
    // The first column and row, from 0, this node occupies within a Grid parent; empty places it automatically.
    std::optional<std::uint16_t> grid_column;
    std::optional<std::uint16_t> grid_row;

    // Absolute placement offsets from the parent's padding-box edges, or sticky distances from the nearest scroll
    // ancestor's padding-box edges; empty is automatic. Negative values extend past the edge. Ignored in flow.
    Position position = Position::flow;
    std::optional<float> left;
    std::optional<float> top;
    std::optional<float> right;
    std::optional<float> bottom;
    // Which box an absolute node's declared offsets refer to; ignored unless position is absolute.
    Containing containing = Containing::parent;
    // Whether this box is the containing box of absolute descendants that look past their parents.
    bool positioned = false;

    // Paint and hit order among siblings: a parent's displayed children paint in ascending z_index, ties in tree
    // order, each with its whole subtree. Root layers ignore it. Layout geometry, focus and semantics keep tree order.
    std::int32_t z_index = 0;

    // Paint only: layout, hit testing, focus and semantics are unchanged. Not inherited.
    Composition composition = Composition::direct;
    // Blur radius in logical units. A positive radius gives the visible box a backdrop layer.
    float backdrop_blur = 0;
    // Blur radius in logical units of this box and its descendants, painted as one layer.
    float blur = 0;
    // Redraws this box and its descendants, painted as one layer, through a registered shader. It follows the blur and
    // comes before the color matrix.
    std::optional<LayerEffect> effect;
    // With overflow clip or scroll, background also paints the descendants inside one layer masked by the
    // background's shape. Paint only: hit testing, scrolling and semantics keep the rectangular padding box.
    ClipShape clip_shape = ClipShape::box;
    // Multiplies the alpha of this box and its descendants, painted as one layer, by that of a gradient spanning the
    // border box; the colors of its stops count for nothing.
    std::optional<Gradient> mask;
    // Recolors this box and its descendants, painted as one layer, before the mask and the opacity.
    std::optional<ColorMatrix> color_matrix;

    // Replaces background when present; not inherited.
    std::optional<Gradient> background_gradient;
    // Replaces border_color when present, as fractions of the border box; not inherited.
    std::optional<Gradient> border_gradient;
    std::optional<BoxShadow> box_shadow;
    // Further shadows under box_shadow, in CSS list order: each paints beneath the one before it. Outer and
    // inset shadows may mix; each kind keeps its place in paint order.
    std::vector<BoxShadow> extra_shadows;
    std::optional<Outline> outline;
    FillShape background_shape = FillShape::rectangle;
    // Smooth coverage where the background's edge is curved or its box is turned; paint keeps a square corner of an
    // upright box hard, so straight edges stay crisp. false tests pixel centers everywhere. Also covers the border and shadows.
    bool background_antialias = true;
    // Requests a procedural fill inside the background shape; background/background_gradient
    // remain the fallback a backend draws when it lacks the shader. Not inherited.
    std::optional<ProceduralFill> background_procedural;
    // Requests a backend-registered signed-distance shape for the background; background_shape and
    // corner_radius remain the fallback a backend draws when it lacks the shader. With
    // background_procedural, the fill paints inside it. Borders, shadows, outlines, layout and input
    // stay rectangular. Not inherited.
    std::optional<CustomShape> background_custom_shape;
    // How a presentation eases this node's fields toward it. Not inherited.
    std::optional<Transition> transition;
    // Presentation mapping of this box and its descendants, without changing their allocation. Not inherited.
    BoxTransform transform;
    // Paint-only membership transitions, sampled by PresenceTransitions. Not inherited.
    std::optional<ChildPresence> child_presence;

    bool operator==(const ResolvedStyle&) const = default;
};

// Diagnostic paths are `path` followed by "/<field>".
std::vector<Diagnostic> validate(const ResolvedStyle&, std::string_view path = "");

// Resolved styles by NodeHandle::index that several presentations can hold at once. Each style never changes and is
// never null, so a presentation that follows another takes the styles that stand without copying them.
using SharedStyles = std::vector<std::shared_ptr<const ResolvedStyle>>;

// Borrows resolved styles, by NodeHandle::index, from a contiguous range such as a std::vector<ResolvedStyle> or from
// SharedStyles. The range must outlive the view and keep its size.
class StyleView {
public:
    class iterator {
    public:
        using iterator_concept = std::random_access_iterator_tag;
        using iterator_category = std::random_access_iterator_tag;
        using value_type = ResolvedStyle;
        using difference_type = std::ptrdiff_t;
        using pointer = const ResolvedStyle*;
        using reference = const ResolvedStyle&;

        iterator() = default;
        reference operator*() const { return shared_ ? **shared_ : *plain_; }
        pointer operator->() const { return &**this; }
        reference operator[](difference_type offset) const { return *(*this + offset); }
        iterator& operator+=(difference_type offset) {
            if (shared_)
                shared_ += offset;
            else
                plain_ += offset;
            return *this;
        }
        iterator& operator-=(difference_type offset) { return *this += -offset; }
        iterator& operator++() { return *this += 1; }
        iterator& operator--() { return *this -= 1; }
        iterator operator++(int) {
            auto before = *this;
            ++*this;
            return before;
        }
        iterator operator--(int) {
            auto before = *this;
            --*this;
            return before;
        }
        friend iterator operator+(iterator at, difference_type offset) { return at += offset; }
        friend iterator operator+(difference_type offset, iterator at) { return at += offset; }
        friend iterator operator-(iterator at, difference_type offset) { return at -= offset; }
        friend difference_type operator-(const iterator& a, const iterator& b) {
            return a.shared_ ? a.shared_ - b.shared_ : a.plain_ - b.plain_;
        }
        bool operator==(const iterator&) const = default;
        auto operator<=>(const iterator&) const = default;

    private:
        friend class StyleView;
        iterator(const ResolvedStyle* plain, const std::shared_ptr<const ResolvedStyle>* shared)
            : plain_(plain), shared_(shared) {}
        const ResolvedStyle* plain_ = nullptr;
        const std::shared_ptr<const ResolvedStyle>* shared_ = nullptr;
    };
    using value_type = ResolvedStyle;

    StyleView() = default;
    template<class Range>
        requires std::convertible_to<Range&&, std::span<const ResolvedStyle>>
    StyleView(Range&& styles) {
        const std::span<const ResolvedStyle> range = styles;
        plain_ = range.data();
        size_ = range.size();
    }
    StyleView(const SharedStyles& styles) : shared_(styles.data()), size_(styles.size()) {}

    std::size_t size() const noexcept { return size_; }
    bool empty() const noexcept { return size_ == 0; }
    const ResolvedStyle& operator[](std::size_t index) const { return shared_ ? *shared_[index] : plain_[index]; }
    const ResolvedStyle& front() const { return (*this)[0]; }
    const ResolvedStyle& back() const { return (*this)[size_ - 1]; }
    iterator begin() const { return {plain_, shared_}; }
    iterator end() const { return begin() + static_cast<std::ptrdiff_t>(size_); }
    StyleView first(std::size_t count) const {
        auto view = *this;
        view.size_ = count;
        return view;
    }
    // The style at `index` to hold beyond this view: the shared one, or a copy of one in a contiguous range.
    std::shared_ptr<const ResolvedStyle> share(std::size_t index) const {
        return shared_ ? shared_[index] : std::make_shared<const ResolvedStyle>(plain_[index]);
    }
    // Where the borrowed range is, which no other live one shares.
    const void* address() const noexcept { return shared_ ? static_cast<const void*>(shared_) : plain_; }
    // Whether both hold equal styles in the same order.
    friend bool operator==(const StyleView& a, const StyleView& b) {
        if (a.size_ != b.size_) return false;
        for (std::size_t i = 0; i < a.size_; ++i)
            if (&a[i] != &b[i] && !(a[i] == b[i])) return false;
        return true;
    }

private:
    const ResolvedStyle* plain_ = nullptr;
    const std::shared_ptr<const ResolvedStyle>* shared_ = nullptr;
    std::size_t size_ = 0;
};

} // namespace kumihimo
