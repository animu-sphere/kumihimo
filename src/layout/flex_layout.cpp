#include <kumihimo/layout/layout_box.hpp>
#include <kumihimo/ui/property_metadata.hpp>
#include "../detail/box_transform.hpp"
#include "../detail/grid_placement.hpp"
#include "../detail/layout_inputs.hpp"
#include "../detail/layout_pass.hpp"
#include "../detail/layout_snapshot.hpp"
#include "../detail/modal.hpp"
#include "../detail/sticky.hpp"
#include "../detail/tree_match.hpp"
#include "../detail/width_layout.hpp"
#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <limits>
#include <string>
#include <span>
#include <unordered_set>
#include <utility>
#include <variant>

namespace kumihimo {
namespace {

// Axis helpers: `horizontal` selects width/left/right, otherwise height/top/bottom.
float along(const Size& size, bool horizontal) { return horizontal ? size.width : size.height; }
float& along(Size& size, bool horizontal) { return horizontal ? size.width : size.height; }
float along(const Point& point, bool horizontal) { return horizontal ? point.x : point.y; }
float& along(Point& point, bool horizontal) { return horizontal ? point.x : point.y; }
float leading(const Edges& edges, bool horizontal) { return horizontal ? edges.left : edges.top; }
float trailing(const Edges& edges, bool horizontal) { return horizontal ? edges.right : edges.bottom; }
float total(const Edges& edges, bool horizontal) {
    return horizontal ? edges.left + edges.right : edges.top + edges.bottom;
}
const Dimension& dimension(const ResolvedStyle& style, bool horizontal) {
    return horizontal ? style.width : style.height;
}

// Border-box limits on one axis. A box never shrinks below its border plus padding.
struct Limits {
    float min = 0;
    float max = 0;
    float clamp(float value) const { return std::min(std::max(value, min), max); }
};
Limits style_limits(const ResolvedStyle& style, bool horizontal) {
    const float floor = total(style.border, horizontal) + total(style.padding, horizontal);
    const float min = std::max(horizontal ? style.min_width : style.min_height, floor);
    return {min, std::max(horizontal ? style.max_width : style.max_height, min)};
}

std::string_view node_text(const UiNode& node) {
    const auto found = node.properties.find(property_names::text);
    const auto* text = found == node.properties.end() ? nullptr : std::get_if<std::string>(&found->second);
    return text ? std::string_view(*text) : std::string_view();
}

// The input styles, where a box with width layouts has a copy that is rearranged as it is measured and placed at
// different widths.
struct ArrangedStyles {
    struct Arranged {
        ResolvedStyle style;
        const WidthLayout* layout = nullptr; // Whose arrangement `style` has; none is the box's own.
    };
    explicit ArrangedStyles(StyleView styles) : declared(styles) {
        const auto varies = [](const ResolvedStyle& style) { return !style.width_layouts.empty(); };
        const auto count = std::ranges::count_if(styles, varies);
        if (!count) return;
        arranged.reserve(static_cast<std::size_t>(count));
        slots.assign(styles.size(), none);
        for (std::size_t i = 0; i < styles.size(); ++i)
            if (varies(styles[i])) {
                slots[i] = static_cast<std::uint32_t>(arranged.size());
                arranged.push_back({styles[i]});
            }
    }
    const ResolvedStyle& operator[](std::size_t index) const {
        return slots.empty() || slots[index] == none ? declared[index] : arranged[slots[index]].style;
    }
    // The node's copy, or nothing when it has no width layouts.
    Arranged* arranged_at(std::size_t index) {
        return slots.empty() || slots[index] == none ? nullptr : &arranged[slots[index]];
    }
    static constexpr std::uint32_t none = std::numeric_limits<std::uint32_t>::max();
    StyleView declared;
    std::vector<std::uint32_t> slots;
    std::vector<Arranged> arranged;
};

// A list per node, filled in node order.
class NodeLists {
public:
    void reserve(std::size_t count) {
        items_.reserve(count);
        starts_.reserve(count + 1);
        starts_.push_back(0);
    }
    void push(std::uint32_t item) { items_.push_back(item); }
    void close() { starts_.push_back(static_cast<std::uint32_t>(items_.size())); } // Ends the next node's list.
    std::span<const std::uint32_t> operator[](std::uint32_t index) const {
        return std::span(items_).subspan(starts_[index], starts_[index + 1] - starts_[index]);
    }

private:
    std::vector<std::uint32_t> items_, starts_;
};

// Values added to nodes in any order, without a container for each node.
template<class T> class NodeEntries {
public:
    explicit NodeEntries(std::size_t nodes) : heads_(nodes, end) {}
    void add(std::uint32_t index, T value) {
        entries_.push_back({std::move(value), heads_[index]});
        heads_[index] = static_cast<std::uint32_t>(entries_.size() - 1);
    }
    void clear(std::uint32_t index) { heads_[index] = end; }
    template<class Matches> const T* find(std::uint32_t index, Matches matches) const {
        for (auto at = heads_[index]; at != end; at = entries_[at].next)
            if (matches(entries_[at].value)) return &entries_[at].value;
        return nullptr;
    }
    template<class Visit> void visit(std::uint32_t index, Visit visit) const {
        for (auto at = heads_[index]; at != end; at = entries_[at].next) visit(entries_[at].value);
    }

private:
    static constexpr std::uint32_t end = std::numeric_limits<std::uint32_t>::max();
    struct Entry {
        T value;
        std::uint32_t next;
    };
    std::vector<Entry> entries_;
    std::vector<std::uint32_t> heads_;
};

// Whether two nodes of one kind give layout the same properties, apart from a Text's string.
bool same_layout_properties(const UiNode& a, const UiNode& b) {
    if (a.properties == b.properties) return true;
    const auto covers = [](const UiNode& from, const UiNode& to) {
        for (const auto& [name, value] : from.properties) {
            if (name == property_names::text) continue;
            const auto* descriptor = find_property_descriptor(name);
            if (descriptor && !affects(descriptor->stages, PropertyStages::layout)) continue;
            const auto found = to.properties.find(name);
            if (found == to.properties.end() || found->second != value) return false;
        }
        return true;
    };
    return covers(a, b) && covers(b, a);
}

class Engine {
public:
    explicit Engine(const LayoutInput& input, const detail::PriorLayout* prior = nullptr)
        : tree_(*input.tree), styles_(input.styles), offsets_(input.scroll_offsets), text_(*input.text),
          viewport_(input.viewport), bases_(tree_.size()), baselines_(tree_.size()), measured_(tree_.size()),
          clean_(tree_.size()), prior_(prior && prior->pass->stands_for(*input.text) ? prior : nullptr),
          explain_(input.explain), measures_(tree_.size()) {
        if (prior_ && !explain_) compare();
    }

    // Whether the prior layout, of a tree with the same shape, is the one run() would give.
    bool stands() const {
        return unchanged_ && viewport_ == prior_->pass->viewport && std::ranges::equal(offsets_, prior_->pass->offsets);
    }

    Result<LayoutResult> run() {
        const auto viewport = viewport_;
        reference_.assign(tree_.size(), indefinite);
        layer_.resize(tree_.size());
        nodes_.resize(tree_.size());
        list_children();
        inherit();
        result_.boxes.reserve(tree_.size());
        const auto& style = styles_[0];
        if (style.display == Display::none) return {std::move(result_), {}};
        Rect box{{style.margin.left, style.margin.top}, {}};
        reference_[0] = viewport;
        measure_intrinsic();
        if (!errors_.empty()) return {std::nullopt, std::move(errors_)};
        for (bool horizontal : {true, false}) {
            const auto fixed = declared(0, horizontal);
            const float available = along(viewport, horizontal) - total(style.margin, horizontal);
            along(box.size, horizontal) =
                limits(0, horizontal)
                    .clamp(fixed.kind == Dimension::Kind::points ? fixed.value
                           : stretchable(0, horizontal)          ? available
                                                                 : box.size.width / style.aspect_ratio);
        }
        place(0, no_layout_parent, box);
        if (result_.boxes.empty()) return {std::nullopt, std::move(errors_)};
        place_popups(viewport);
        if (!errors_.empty()) return {std::nullopt, std::move(errors_)};
        const auto finite = [](const Rect& r) {
            return std::isfinite(r.origin.x) && std::isfinite(r.origin.y) && std::isfinite(r.size.width) &&
                   std::isfinite(r.size.height);
        };
        const auto finite_scroll = [&](const ScrollGeometry& scroll) { return finite({scroll.offset, scroll.extent}); };
        for (const auto& placed : result_.boxes) {
            if (!finite(placed.border_box) || (placed.clip && !finite(*placed.clip)) ||
                (placed.scroll && !finite_scroll(*placed.scroll))) {
                errors_.push_back({"non_finite_geometry",
                                   Severity::error,
                                   node_path(placed.node.index),
                                   "Layout overflowed float range; reduce sizes, margins, or gaps.",
                                   {}});
            }
        }
        if (explain_) explain();
        if (!errors_.empty()) return {std::nullopt, std::move(errors_)};
        return {std::move(result_), std::move(warnings_)};
    }

    // What a successful run() read.
    detail::LayoutPass pass() const {
        detail::LayoutPass pass;
        pass.viewport = viewport_;
        pass.offsets.assign(offsets_.begin(), offsets_.end());
        auto memo = std::make_shared<detail::LayoutMemo>();
        const auto count = static_cast<std::uint32_t>(tree_.size());
        const auto collect = [&](auto& list, auto& starts, const auto& added, const auto& earlier, const auto& before) {
            starts.reserve(count + 1);
            list.reserve(earlier.size() + count);
            for (std::uint32_t index = 0; index < count; ++index) {
                starts.push_back(static_cast<std::uint32_t>(list.size()));
                if (clean_[index]) {
                    const auto at = counterpart(index);
                    list.insert(list.end(), earlier.begin() + before[at], earlier.begin() + before[at + 1]);
                }
                added.visit(index, [&](const auto& value) { list.push_back(value); });
            }
            starts.push_back(static_cast<std::uint32_t>(list.size()));
        };
        const detail::LayoutPass none;
        const detail::LayoutMemo nothing;
        const auto& earlier = prior_ ? *prior_->pass : none;
        const auto& kept = earlier.memo ? *earlier.memo : nothing;
        collect(pass.texts, pass.starts, measured_, earlier.texts, earlier.starts);
        // A clean node's texts have the index of its counterpart.
        for (std::uint32_t index = 0; index < count; ++index)
            for (auto at = pass.starts[index]; at < pass.starts[index + 1]; ++at) pass.texts[at].node = index;
        collect(memo->bases, memo->basis_starts, bases_, kept.bases, kept.basis_starts);
        collect(memo->baselines, memo->baseline_starts, baselines_, kept.baselines, kept.baseline_starts);
        memo->nodes = nodes_;
        pass.memo = std::move(memo);
        pass.measured_by(text_);
        return pass;
    }

private:
    static std::string node_path(std::uint32_t index) { return "/nodes/" + std::to_string(index); }
    NodeHandle handle(std::uint32_t index) const { return {tree_.root().tree, index}; }

    // Displayed children that the parent places itself: flow children and absolute children, in tree order.
    std::span<const std::uint32_t> placed_children(std::uint32_t index) const { return placed_[index]; }
    bool absolute(std::uint32_t index) const { return styles_[index].position == Position::absolute; }
    // Children taking part in Flex/Stack/Grid flow, intrinsic sizes and Grid cells.
    std::span<const std::uint32_t> displayed_children(std::uint32_t index) const { return displayed_[index]; }
    // Both child lists of every node, which the tree and styles fix for the pass.
    void list_children() {
        const auto count = static_cast<std::uint32_t>(tree_.size());
        const auto ends = detail::TreeShape(tree_).ends;
        placed_.reserve(count);
        displayed_.reserve(count);
        for (std::uint32_t index = 0; index < count; ++index)
            layer_[index] = detail::root_layer(*tree_.get(handle(index)));
        for (std::uint32_t index = 0; index < count; ++index) {
            for (auto child = index + 1; child < ends[index]; child = ends[child]) {
                if (styles_[child].display == Display::none || layer_[child]) continue;
                placed_.push(child);
                if (absolute(child)) continue;
                displayed_.push(child);
            }
            placed_.close();
            displayed_.close();
            nodes_[index].flow_children = static_cast<std::uint32_t>(displayed_[index].size());
        }
    }

    // The prior tree's node that stands where this one does.
    std::uint32_t counterpart(std::uint32_t index) const { return prior_->from.empty() ? index : prior_->from[index]; }
    const UiNode& prior_node(std::uint32_t at) const { return *prior_->tree->get({prior_->tree->root().tree, at}); }

    // Finds the nodes whose own layout inputs are those of their counterparts. A Text with another string is one when
    // it still has every size the prior pass measured it to.
    void compare() {
        const auto count = static_cast<std::uint32_t>(tree_.size());
        unchanged_ = count == prior_->tree->size();
        const bool same_tree = prior_->tree == &tree_;
        for (std::uint32_t index = 0; index < count; ++index) {
            const auto at = counterpart(index);
            unchanged_ = unchanged_ && at == index;
            if (at == detail::no_counterpart) continue;
            const auto &node = *tree_.get(handle(index)), &before = prior_node(at);
            clean_[index] = detail::same_layout_inputs(prior_->styles[at], styles_.declared[index]) &&
                            (same_tree || (same_layout_properties(before, node) && same_text(index, node, at, before)));
            // A popup names its anchor by ID.
            unchanged_ = unchanged_ && clean_[index] && (same_tree || before.id == node.id);
        }
    }
    bool same_text(std::uint32_t index, const UiNode& node, std::uint32_t at, const UiNode& before) {
        if (node.kind != NodeKind::text || node_text(node) == node_text(before)) return true;
        const auto& pass = *prior_->pass;
        for (auto i = pass.starts[at]; i < pass.starts[at + 1]; ++i) {
            const auto measured = measured_at(index, node, pass.texts[i].width);
            if (!measured) return false;
            if (*measured.value == pass.texts[i].metrics) continue;
            measured_.add(index, {index, pass.texts[i].width, *measured.value});
            return false;
        }
        return true;
    }

    // Leaves clean the nodes whose flow subtree is unchanged, whose sizes the prior pass worked out, and takes over what
    // it recorded of them. The others are measured afresh, so a value kept of any node was worked out from values kept
    // of its flow children. A clean child was in the flow before too, so as many clean ones are the same ones. That is
    // also why a node with too many of them is dropped with every ancestor.
    void inherit() {
        if (!prior_ || explain_ || !prior_->pass->memo) {
            std::ranges::fill(clean_, std::uint8_t{0});
            return;
        }
        const auto& pass = *prior_->pass;
        const auto& memo = *pass.memo;
        const auto many = [](const std::vector<std::uint32_t>& starts, std::uint32_t at) {
            return starts[at + 1] - starts[at] > detail::max_kept_sizes;
        };
        for (auto index = static_cast<std::uint32_t>(tree_.size()); index-- > 0;) {
            if (!clean_[index]) continue;
            const auto at = counterpart(index);
            const auto& before = memo.nodes[at];
            const auto flow = displayed_children(index);
            clean_[index] = flow.size() == before.flow_children && !many(memo.basis_starts, at) &&
                            !many(memo.baseline_starts, at) && !many(pass.starts, at) &&
                            std::ranges::all_of(flow, [&](std::uint32_t child) { return clean_[child] != 0; });
            if (clean_[index]) nodes_[index] = before;
        }
    }

    // Places every displayed layer after the ordinary content, in tree preorder, as a child of the root box: its
    // presentation escapes the clips, transforms and opacity around its declaration. A layer inside a layer that
    // is not presented is not presented either.
    void place_popups(Size viewport) {
        if (std::ranges::none_of(layer_, [](std::uint8_t layer) { return layer != 0; })) return;
        const auto boundary = intersect({{}, viewport}, result_.boxes.front().content_box());
        const auto layers = detail::displayed_layers(tree_, styles_.declared);
        std::vector<bool> presented(layers.size(), false);
        for (std::size_t at = 0; at < layers.size(); ++at) {
            const auto enclosing = layers[at].enclosing;
            if (enclosing != detail::no_enclosing_layer && !presented[enclosing]) continue;
            const auto before = result_.boxes.size();
            place_layer(layers[at].node, boundary);
            presented[at] = result_.boxes.size() != before;
        }
    }

    void place_layer(std::uint32_t index, const Rect& boundary) {
        const NodeHandle child = handle(index);
        const auto& node = *tree_.get(child);
        if (detail::modal(node)) {
            place(child.index, 0, boundary);
            return;
        }
        reference_[child.index] = boundary.size;
        if (detail::drag_preview(node)) {
            place_drag_preview(child.index, node, boundary);
            return;
        }
        if (!detail::popup_anchor(node)) {
            // A Portal sits against the boundary as an absolute child would against its containing box.
            if (detail::floating(node)) {
                place(child.index, 0, floating_box(child.index, node, boundary));
                return;
            }
            place(child.index, 0, absolute_box(child.index, boundary, boundary));
            return;
        }
        const auto* anchor_box = detail::popup_anchor_box(tree_, result_, node);
        if (!anchor_box) return;
        const auto anchor = anchor_box->visual_bounds();
        const auto& side = std::get<std::string>(*effective_property(node, property_names::popup_side));
        const bool horizontal = side == "left" || side == "right";
        // A matched bottom/top popup is at least as wide as its anchor's border box.
        const bool match = !horizontal && !node.properties.contains(property_names::popup_x) &&
                           std::get<bool>(*effective_property(node, property_names::popup_match_width));
        const float width =
            std::min(std::max(preferred(child.index, true), match ? anchor.size.width : 0.f), boundary.size.width);
        const Size size{
            limits(index, true).clamp(width),
            limits(index, false)
                .clamp(std::min(boundary.size.height, basis(index, limits(index, true).clamp(width)).height))};
        if (const auto* x = effective_property(node, property_names::popup_x)) {
            const double left = boundary.origin.x;
            const double top = boundary.origin.y;
            const Point origin{
                static_cast<float>(
                    std::clamp(std::get<double>(*x), left, std::max(left, left + boundary.size.width - size.width))),
                static_cast<float>(std::clamp(std::get<double>(*effective_property(node, property_names::popup_y)), top,
                                              std::max(top, top + boundary.size.height - size.height)))};
            place(child.index, 0, {origin, size});
            return;
        }
        bool after = side == "bottom" || side == "right";
        const double gap = std::get<double>(*effective_property(node, property_names::popup_gap));
        const double start = along(boundary.origin, horizontal);
        const double end = start + along(boundary.size, horizontal);
        const double anchor_start = along(anchor.origin, horizontal);
        const double anchor_end = anchor_start + along(anchor.size, horizontal);
        const double before_room = anchor_start - gap - start;
        const double after_room = end - anchor_end - gap;
        const double needed = along(size, horizontal);
        if ((after ? after_room : before_room) < needed &&
            (after ? before_room > after_room : after_room > before_room))
            after = !after;
        Point origin = anchor.origin;
        const double main = after ? anchor_end + gap : anchor_start - gap - needed;
        along(origin, horizontal) = static_cast<float>(std::clamp(main, start, std::max(start, end - needed)));
        const double cross_start = along(boundary.origin, !horizontal);
        along(origin, !horizontal) = static_cast<float>(std::clamp(
            static_cast<double>(along(origin, !horizontal)), cross_start,
            std::max(cross_start, cross_start + along(boundary.size, !horizontal) - along(size, !horizontal))));
        place(child.index, 0, {origin, size});
    }

    // A floating panel sits where a Portal would, or at floating_x and floating_y, no larger than the boundary allows
    // and moved inside it, so that a window made smaller still shows the panel.
    Rect floating_box(std::uint32_t index, const UiNode& node, const Rect& boundary) {
        auto box = absolute_box(index, boundary, boundary);
        const float width = limits(index, true).clamp(std::min(box.size.width, boundary.size.width));
        if (width != box.size.width && declared(index, false).kind == Dimension::Kind::automatic)
            box.size.height = basis(index, width).height;
        box.size = {width, limits(index, false).clamp(std::min(box.size.height, boundary.size.height))};
        for (const bool horizontal : {true, false}) {
            const auto found =
                node.properties.find(horizontal ? property_names::floating_x : property_names::floating_y);
            const double start = along(boundary.origin, horizontal);
            const double wanted =
                found != node.properties.end() ? std::get<double>(found->second) : along(box.origin, horizontal);
            along(box.origin, horizontal) = static_cast<float>(
                std::clamp(wanted, start,
                           std::max(start, start + along(boundary.size, horizontal) - along(box.size, horizontal))));
        }
        return box;
    }

    // A drag preview sits `drag_preview_offset` right of and below the pointer. On an axis where that
    // would overflow the boundary and the pointer's other side has more room, it flips to that side;
    // then it clamps inside the boundary.
    void place_drag_preview(std::uint32_t index, const UiNode& node, const Rect& boundary) {
        const float width = limits(index, true).clamp(std::min(preferred(index, true), boundary.size.width));
        const Size size{width, limits(index, false).clamp(std::min(boundary.size.height, basis(index, width).height))};
        const double offset = std::get<double>(*effective_property(node, property_names::drag_preview_offset));
        const auto axis = [&](std::string_view name, bool horizontal) {
            const double pointer = std::get<double>(*effective_property(node, name));
            const double start = along(boundary.origin, horizontal);
            const double end = start + along(boundary.size, horizontal);
            const double extent = along(size, horizontal);
            const double after = end - (pointer + offset);
            const double before = pointer - offset - start;
            const double origin = after < extent && before > after ? pointer - offset - extent : pointer + offset;
            return static_cast<float>(std::clamp(origin, start, std::max(start, end - extent)));
        };
        place(index, 0,
              {{axis(property_names::drag_preview_x, true), axis(property_names::drag_preview_y, false)}, size});
    }

    // Rearranges a box with width layouts for the border-box width it is measured or placed at; a box measured
    // without one keeps its own arrangement. Only the box's own children see the difference.
    void arrange(std::uint32_t index, std::optional<float> width) {
        auto* own = styles_.arranged_at(index);
        if (!own) return;
        const auto& declared = styles_.declared[index];
        const auto* layout = width ? detail::width_layout(declared, *width) : nullptr;
        if (layout == own->layout) return;
        own->layout = layout;
        detail::arrange(own->style, declared, layout);
    }
    // A width the box's own declaration fixes, clamped, else none.
    std::optional<float> fixed_width(std::uint32_t index) const {
        const auto fixed = declared(index, true);
        if (fixed.kind != Dimension::Kind::points) return std::nullopt;
        return limits(index, true).clamp(fixed.value);
    }

    static bool intrinsic(Dimension::Kind kind) {
        return kind == Dimension::Kind::min_content || kind == Dimension::Kind::max_content ||
               kind == Dimension::Kind::fit_content;
    }
    // A box's border-box limits on one axis; a fit_content width is also kept between its min-content and
    // max-content widths, which its own limits then clamp.
    Limits limits(std::uint32_t index, bool horizontal) const {
        const auto& style = styles_[index];
        auto bounds = style_limits(style, horizontal);
        if (!horizontal || style.width.kind != Dimension::Kind::fit_content) return bounds;
        const auto& range = nodes_[index].intrinsic;
        if (!range) return bounds;
        return {bounds.clamp(range->first), bounds.clamp(range->second)};
    }

    // The min-content and max-content border-box widths of every box whose width asks for them, children before
    // parents, measured with their own width automatic and percentages indefinite.
    void measure_intrinsic() {
        for (auto index = static_cast<std::uint32_t>(tree_.size()); index-- > 0;) {
            if (!intrinsic(styles_[index].width.kind) || styles_[index].display == Display::none) continue;
            if (clean_[index] && nodes_[index].intrinsic) continue;
            const float least = min_content(index);
            const float most = basis(index).width;
            bases_.clear(index);
            nodes_[index].intrinsic = std::pair{least, std::max(least, most)};
        }
    }
    // A box's min-content border-box width before its own limits: a Text's widest line wrapped at zero width; a
    // Flex row's children side by side, unless it wraps; a column's, wrapping row's or Stack's widest child; a
    // Grid's columns at their children's min-content widths. Each child contributes its clamped min-content width
    // (its fixed or max-content width when it declares one) plus margins.
    float min_content(std::uint32_t index) {
        arrange(index, std::nullopt);
        const auto& style = styles_[index];
        const UiNode& node = *tree_.get(handle(index));
        const float edges = total(style.border, true) + total(style.padding, true);
        if (node.kind == NodeKind::text) return measure(index, node, 0.f).width + edges;
        const auto children = displayed_children(index);
        const auto contribution = [&](std::uint32_t child) {
            const auto& width = styles_[child].width;
            const float own = width.kind == Dimension::Kind::points ? width.value
                              : width.kind == Dimension::Kind::max_content && nodes_[child].intrinsic
                                  ? nodes_[child].intrinsic->second
                                  : min_content(child);
            return limits(child, true).clamp(own) + total(styles_[child].margin, true);
        };
        float content = 0;
        if (style.display == Display::grid) {
            const auto shape = grid_shape(style, children, std::nullopt);
            std::vector<float> sizes(shape.columns.size(), 0);
            for (std::size_t column = 0; column < sizes.size(); ++column) {
                const auto& track = shape.columns[column];
                sizes[column] = track.kind == GridTrack::Kind::points ? track.value : track.minimum;
            }
            std::vector<std::size_t> spanning;
            for (std::size_t i = 0; i < children.size(); ++i) {
                const auto& cell = shape.cells[i];
                if (cell.column_span > 1) {
                    spanning.push_back(i);
                } else if (shape.columns[cell.column].kind != GridTrack::Kind::points) {
                    sizes[cell.column] = std::max(sizes[cell.column], contribution(children[i]));
                }
            }
            for (std::size_t column = 0; column < sizes.size(); ++column)
                sizes[column] = std::clamp(sizes[column], shape.columns[column].minimum, shape.columns[column].maximum);
            // A spanning child's excess grows the non-points columns it crosses in equal shares.
            for (const auto i : spanning) {
                const auto& cell = shape.cells[i];
                std::vector<std::size_t> growable;
                for (auto column = cell.column; column < cell.column + cell.column_span; ++column)
                    if (shape.columns[column].kind != GridTrack::Kind::points) growable.push_back(column);
                const float excess =
                    contribution(children[i]) - span_extent(sizes, cell.column, cell.column_span, style.column_gap);
                if (excess <= 0 || growable.empty()) continue;
                for (const auto column : growable) sizes[column] += excess / static_cast<float>(growable.size());
            }
            content = track_extent(sizes, style.column_gap);
        } else if (style.display == Display::flex && style.direction == FlexDirection::row &&
                   style.flex_wrap == FlexWrap::no_wrap) {
            for (const auto child : children) content += contribution(child);
            if (!children.empty()) content += style.gap * static_cast<float>(children.size() - 1);
        } else {
            for (const auto child : children) content = std::max(content, contribution(child));
        }
        return content + edges;
    }

    const Size* kept_basis(std::uint32_t index, std::optional<float> border_width) const {
        const auto same = [&](const detail::LayoutMemo::Basis& kept) { return kept.width == border_width; };
        if (const auto* kept = bases_.find(index, same)) return &kept->size;
        if (!clean_[index]) return nullptr;
        const auto& memo = *prior_->pass->memo;
        const auto at = counterpart(index);
        for (auto i = memo.basis_starts[at]; i < memo.basis_starts[at + 1]; ++i)
            if (same(memo.bases[i])) return &memo.bases[i].size;
        return nullptr;
    }

    // Unclamped border-box size before flexing: a fixed dimension, else content plus border and padding.
    // Kept for the pass, at each width assigned, because a box's parent and every ancestor ask again as they measure
    // and place it; without it the work grows with the depth.
    Size basis(std::uint32_t index, std::optional<float> border_width = std::nullopt) {
        arrange(index, border_width ? std::optional(limits(index, true).clamp(*border_width)) : fixed_width(index));
        if (const auto* kept = kept_basis(index, border_width)) return *kept;
        const auto& style = styles_[index];
        const UiNode& node = *tree_.get(handle(index));
        // The content size this box's own declarations make definite, for its children's percentages.
        Size own = indefinite;
        for (bool horizontal : {true, false}) {
            auto fixed = horizontal && border_width ? Dimension::points(*border_width) : declared(index, horizontal);
            if (!horizontal && border_width && follows_width(index))
                fixed = Dimension::points(limits(index, true).clamp(*border_width) / style.aspect_ratio);
            if (fixed.kind == Dimension::Kind::points)
                along(own, horizontal) =
                    content_extent(style, limits(index, horizontal).clamp(fixed.value), horizontal);
        }
        refer(displayed_children(index), style.display == Display::grid ? indefinite : own);
        Size content;
        if (node.kind == NodeKind::text) {
            content = measure(index, node);
        } else if (style.display == Display::grid) {
            const auto children = displayed_children(index);
            const auto shape = grid_shape(style, children, std::nullopt);
            const auto columns = grid_axis(style, children, shape, true, std::nullopt);
            content.width = track_extent(columns, style.column_gap);
            content.height =
                track_extent(grid_axis(style, children, shape, false, std::nullopt, columns), style.row_gap);
        } else if (wraps(index) && style.direction == FlexDirection::column) {
            // A wrapping column has a fixed height: its lines sit side by side, each as wide as its widest child.
            content.width = track_extent(
                line_sizes(style, flex_lines(style, displayed_children(index), own.height), std::nullopt), style.gap);
            content.height = own.height;
        } else {
            const bool row = style.direction == FlexDirection::row;
            const auto children = displayed_children(index);
            for (const auto child : children) {
                const auto& child_style = styles_[child];
                const float extent = preferred(child, row) + total(child_style.margin, row);
                along(content, row) = style.display == Display::stack ? std::max(along(content, row), extent)
                                                                      : along(content, row) + extent;
                along(content, !row) =
                    std::max(along(content, !row), preferred(child, !row) + total(child_style.margin, !row));
            }
            if (style.display != Display::stack && !children.empty())
                along(content, row) += style.gap * static_cast<float>(children.size() - 1);
        }
        Size size;
        for (bool horizontal : {true, false}) {
            const auto fixed = declared(index, horizontal);
            along(size, horizontal) =
                fixed.kind == Dimension::Kind::points
                    ? fixed.value
                    : along(content, horizontal) + total(style.border, horizontal) + total(style.padding, horizontal);
        }
        const float width = limits(index, true).clamp(border_width.value_or(size.width));
        const float content_width = inset(inset({{}, {width, 0}}, style.border), style.padding).size.width;
        if (style.display != Display::grid) refer(displayed_children(index), {content_width, own.height});
        if (follows_width(index)) {
            // The ratio gives the height from the width the box has here, assigned or its own.
            size.height = width / style.aspect_ratio;
        } else if (declared(index, false).kind == Dimension::Kind::automatic) {
            float height = 0;
            if (node.kind == NodeKind::text) {
                height = measure(index, node, content_width).height;
            } else if (style.display == Display::grid) {
                const auto children = displayed_children(index);
                const auto shape = grid_shape(style, children, content_width);
                const auto columns = grid_axis(style, children, shape, true, content_width);
                height = track_extent(grid_axis(style, children, shape, false, std::nullopt, columns), style.row_gap);
            } else if (wraps(index)) {
                const auto heights =
                    line_sizes(style, flex_lines(style, displayed_children(index), content_width), content_width);
                height = track_extent(heights, style.gap);
            } else {
                const auto children = displayed_children(index);
                const bool stack = style.display == Display::stack;
                const bool row = style.direction == FlexDirection::row;
                const auto widths =
                    row && !stack ? flex(style, children, content_width, content_width) : std::vector<float>{};
                for (std::size_t i = 0; i < children.size(); ++i) {
                    const auto child = children[i];
                    const float child_width = stack
                                                  ? aligned_width(styles_[child].stack_horizontal, child, content_width)
                                              : row ? widths[i]
                                                    : aligned_width(cross_align(style, child), child, content_width);
                    const float extent = limits(child, false).clamp(basis(child, child_width).height) +
                                         total(styles_[child].margin, false);
                    height = row || stack ? std::max(height, extent) : height + extent;
                }
                if (row && !stack) height = std::max(height, baseline_group(style, children, widths).extent);
                if (!row && !stack && !children.empty()) height += style.gap * static_cast<float>(children.size() - 1);
            }
            size.height = height + total(style.border, false) + total(style.padding, false);
        }
        // A percentage depends on where the box is measured, so only a box without one keeps its basis.
        // A failed measurement gives no size to keep.
        if (percentage(style) || !errors_.empty()) return size;
        bases_.add(index, {border_width, size});
        return size;
    }

    float preferred(std::uint32_t index, bool horizontal) {
        return limits(index, horizontal).clamp(along(basis(index), horizontal));
    }

    // A Flex child's cross-axis alignment: its own align_self, or the parent's align when automatic. Baselines
    // line up along a row; a column starts its baseline children.
    Align cross_align(const ResolvedStyle& parent, std::uint32_t child) const {
        auto align = parent.align;
        switch (styles_[child].align_self) {
            case AlignSelf::start:
                align = Align::start;
                break;
            case AlignSelf::center:
                align = Align::center;
                break;
            case AlignSelf::end:
                align = Align::end;
                break;
            case AlignSelf::stretch:
                align = Align::stretch;
                break;
            case AlignSelf::baseline:
                align = Align::baseline;
                break;
            case AlignSelf::automatic:
                break;
        }
        return align == Align::baseline && parent.direction == FlexDirection::column ? Align::start : align;
    }

    // The first baseline below the top of a box with this border-box size, or none when the box has no text to
    // give one. A Text takes its first line's; another box takes its first flow child's, where a Flex row prefers
    // its first baseline-aligned child in its first line, and a child without a baseline gives its bottom edge.
    std::optional<float> first_baseline(std::uint32_t index, const Size& border) {
        const auto same = [&](const detail::LayoutMemo::Baseline& kept) { return kept.border == border; };
        if (const auto* kept = baselines_.find(index, same)) return kept->baseline;
        if (clean_[index]) {
            const auto& memo = *prior_->pass->memo;
            const auto at = counterpart(index);
            for (auto i = memo.baseline_starts[at]; i < memo.baseline_starts[at + 1]; ++i)
                if (same(memo.baselines[i])) return memo.baselines[i].baseline;
        }
        const auto baseline = find_baseline(index, border);
        // As for a basis, a percentage depends on more than the size, and a failed measurement gives none to keep.
        if (!percentage(styles_[index]) && errors_.empty()) baselines_.add(index, {border, baseline});
        return baseline;
    }
    std::optional<float> find_baseline(std::uint32_t index, const Size& border) {
        arrange(index, border.width);
        const auto& style = styles_[index];
        const UiNode& node = *tree_.get(handle(index));
        const auto content = content_area(style, border);
        if (node.kind == NodeKind::text) return content.origin.y + metrics(index, node, content.size.width).baseline;
        const auto flow = displayed_children(index);
        if (flow.empty()) return std::nullopt;
        refer(flow, content.size);
        const auto boxes = flow_boxes(index, flow, content);
        std::size_t chosen = 0;
        if (style.display == Display::flex && style.direction == FlexDirection::row) {
            const auto first_line =
                wraps(index) ? flex_lines(style, flow, content.size.width).front().size() : flow.size();
            for (std::size_t i = 0; i < first_line; ++i)
                if (cross_align(style, flow[i]) == Align::baseline) {
                    chosen = i;
                    break;
                }
        }
        const auto& box = boxes[chosen];
        return box.origin.y + first_baseline(flow[chosen], box.size).value_or(box.size.height);
    }

    // A box's content box from the box's own top left corner.
    static Rect content_area(const ResolvedStyle& style, const Size& border) {
        return inset(inset({{}, border}, style.border), style.padding);
    }
    // The border boxes of a box's flow children within its content box, before scrolling and sticking.
    std::vector<Rect> flow_boxes(std::uint32_t index, std::span<const std::uint32_t> flow, const Rect& content) {
        const auto& style = styles_[index];
        return style.display == Display::grid    ? grid_boxes(style, flow, content)
               : style.display == Display::stack ? stack_boxes(index, flow, content)
                                                 : flex_boxes(index, flow, content);
    }
    // The baseline-aligned children of one row line share the largest ascent, the distance from a child's top
    // margin edge to its baseline; `extent` is the cross size they need together. Ascents are per child, zero for
    // the others.
    struct BaselineGroup {
        std::vector<float> ascents;
        float ascent = 0;
        float extent = 0;
    };
    BaselineGroup baseline_group(const ResolvedStyle& style, std::span<const std::uint32_t> children,
                                 std::span<const float> widths) {
        BaselineGroup group{std::vector<float>(children.size())};
        float descent = 0;
        for (std::size_t i = 0; i < children.size(); ++i) {
            if (cross_align(style, children[i]) != Align::baseline) continue;
            const auto& child = styles_[children[i]];
            const float cross = limits(children[i], false).clamp(basis(children[i], widths[i]).height);
            const float ascent = child.margin.top + first_baseline(children[i], {widths[i], cross}).value_or(cross);
            group.ascents[i] = ascent;
            group.ascent = std::max(group.ascent, ascent);
            descent = std::max(descent, cross + total(child.margin, false) - ascent);
        }
        group.extent = group.ascent + descent;
        return group;
    }

    // The node's declared size on one axis, a percentage resolved against its reference, or automatic while that
    // reference is indefinite.
    Dimension specified(std::uint32_t index, bool horizontal) const {
        const auto& value = dimension(styles_[index], horizontal);
        if (intrinsic(value.kind)) {
            // A min-content or max-content width is fixed once measured; heights and fit_content are automatic.
            if (!horizontal || value.kind == Dimension::Kind::fit_content || !nodes_[index].intrinsic) return {};
            return Dimension::points(value.kind == Dimension::Kind::min_content ? nodes_[index].intrinsic->first
                                                                                : nodes_[index].intrinsic->second);
        }
        if (value.kind != Dimension::Kind::percent) return value;
        const float of = along(reference_[index], horizontal);
        return std::isnan(of) ? Dimension{} : Dimension::points(value.value / 100 * of);
    }
    // The specified size, or on an automatic axis of a box with an aspect ratio whose other axis is fixed, that
    // axis's clamped size carried through the ratio.
    Dimension declared(std::uint32_t index, bool horizontal) const {
        const auto value = specified(index, horizontal);
        const auto& style = styles_[index];
        if (value.kind != Dimension::Kind::automatic || style.aspect_ratio == 0) return value;
        const auto other = specified(index, !horizontal);
        if (other.kind != Dimension::Kind::points) return value;
        const float from = limits(index, !horizontal).clamp(other.value);
        return Dimension::points(horizontal ? from * style.aspect_ratio : from / style.aspect_ratio);
    }
    // Whether a box's height comes from its width through its aspect ratio: it has one and no fixed height.
    bool follows_width(std::uint32_t index) const {
        return styles_[index].aspect_ratio > 0 && specified(index, false).kind != Dimension::Kind::points;
    }
    // Whether stretching or a pair of offsets may size this automatic axis; a height that follows the width does
    // not stretch.
    bool stretchable(std::uint32_t index, bool horizontal) const {
        return declared(index, horizontal).kind == Dimension::Kind::automatic && (horizontal || !follows_width(index));
    }
    static bool percentage(const ResolvedStyle& style) {
        return style.width.kind == Dimension::Kind::percent || style.height.kind == Dimension::Kind::percent;
    }
    void refer(std::span<const std::uint32_t> children, Size size) {
        for (const auto child : children) reference_[child] = size;
    }
    static float content_extent(const ResolvedStyle& style, float border_size, bool horizontal) {
        return std::max(0.f, border_size - total(style.border, horizontal) - total(style.padding, horizontal));
    }

    float aligned_width(Align align, std::uint32_t child, float available) {
        const float room = available - total(styles_[child].margin, true);
        return align == Align::stretch && stretchable(child, true) ? limits(child, true).clamp(room)
                                                                   : fitted_width(child, room);
    }
    // A width the parent places without stretching: its clamped basis, except that an automatic or fit_content
    // width wider than the room narrows to it, though not below its min-content width, so its content wraps there.
    float fitted_width(std::uint32_t child, float room) {
        const float natural = preferred(child, true);
        if (!(natural > room) || !stretchable(child, true)) return natural;
        return limits(child, true).clamp(std::min(basis(child).width, std::max(room, least_width(child))));
    }
    // A box's min-content width before its own limits, measured once per pass.
    float least_width(std::uint32_t index) {
        if (nodes_[index].intrinsic) return nodes_[index].intrinsic->first;
        if (!nodes_[index].least) nodes_[index].least = min_content(index);
        return *nodes_[index].least;
    }

    // Whether a Flex box breaks its children into lines: a wrapping row always, a wrapping column only against a
    // fixed or resolved-percentage height, since its width is measured from its lines.
    bool wraps(std::uint32_t index) const {
        const auto& style = styles_[index];
        if (style.display != Display::flex || style.flex_wrap == FlexWrap::no_wrap) return false;
        return style.direction == FlexDirection::row || declared(index, false).kind == Dimension::Kind::points;
    }

    // Breaks a wrapping box's children into lines in tree order. A child starts a new line when its clamped main
    // basis plus margins, after the gap, exceeds the main extent; every line holds at least one child. A column
    // measures its children's heights at their natural widths.
    std::vector<std::vector<std::uint32_t>> flex_lines(const ResolvedStyle& style,
                                                       std::span<const std::uint32_t> children, float available) {
        const bool row = style.direction == FlexDirection::row;
        std::vector<std::vector<std::uint32_t>> lines;
        float used = 0;
        for (const auto child : children) {
            const float outer = preferred(child, row) + total(styles_[child].margin, row);
            if (lines.empty() || exceeds(used + style.gap + outer, available)) {
                lines.emplace_back();
                used = outer;
            } else {
                used += style.gap + outer;
            }
            lines.back().push_back(child);
        }
        return lines;
    }

    // Each line's cross size. A row line takes its largest child margin-box height at the widths flexed within
    // the line (and its baseline group); a column line its largest natural margin-box width.
    std::vector<float> line_sizes(const ResolvedStyle& style, const std::vector<std::vector<std::uint32_t>>& lines,
                                  std::optional<float> content_width) {
        std::vector<float> sizes;
        sizes.reserve(lines.size());
        for (const auto& line : lines) {
            float size = 0;
            if (style.direction == FlexDirection::column) {
                for (const auto child : line)
                    size = std::max(size, preferred(child, true) + total(styles_[child].margin, true));
                sizes.push_back(size);
                continue;
            }
            const auto widths = flex(style, line, *content_width, *content_width);
            for (std::size_t i = 0; i < line.size(); ++i) {
                const auto& child = styles_[line[i]];
                size = std::max(size, limits(line[i], false).clamp(basis(line[i], widths[i]).height) +
                                          total(child.margin, false));
            }
            sizes.push_back(std::max(size, baseline_group(style, line, widths).extent));
        }
        return sizes;
    }

    static float track_extent(std::span<const float> sizes, float gap) {
        if (sizes.empty()) return 0;
        float result = gap * static_cast<float>(sizes.size() - 1);
        for (const float size : sizes) result += size;
        return result;
    }

    // Each child's cell area and the tracks they lie in: the explicit tracks, then implicit ones of grid_auto_columns
    // and grid_auto_rows. Fill columns repeat as many times as fit `width`, the content width, or once while it is
    // indefinite.
    struct GridShape {
        std::vector<detail::GridCell> cells;
        std::vector<GridTrack> columns;
        std::vector<GridTrack> rows;
    };
    GridShape grid_shape(const ResolvedStyle& style, std::span<const std::uint32_t> children,
                         std::optional<float> width) {
        std::vector<const ResolvedStyle*> items;
        items.reserve(children.size());
        for (const auto child : children) items.push_back(&styles_[child]);
        const auto& fill = style.grid_fill_columns;
        auto columns = fill ? std::vector<GridTrack>(detail::fill_count(*fill, style.column_gap, width), *fill)
                            : style.grid_columns;
        // Validation guarantees every item fits; one fill column needs the most rows.
        auto placement = detail::place_grid({columns.size(), style.grid_rows.size(),
                                             style.grid_auto_columns.has_value(), style.grid_auto_rows.has_value(),
                                             fill.has_value(), style.grid_auto_flow == GridAutoFlow::dense},
                                            items);
        columns.resize(placement.columns, style.grid_auto_columns.value_or(GridTrack{}));
        auto rows = style.grid_rows;
        rows.resize(placement.rows, style.grid_auto_rows.value_or(GridTrack{}));
        return {std::move(placement.cells), std::move(columns), std::move(rows)};
    }

    static float span_extent(std::span<const float> sizes, std::size_t first, std::size_t count, float gap) {
        float result = gap * static_cast<float>(count - 1);
        for (std::size_t i = first; i < first + count; ++i) result += sizes[i];
        return result;
    }

    std::vector<float> grid_axis(const ResolvedStyle& style, std::span<const std::uint32_t> children,
                                 const GridShape& shape, bool horizontal, std::optional<float> available,
                                 std::span<const float> columns = {}) {
        const auto& cells = shape.cells;
        const auto& tracks = horizontal ? shape.columns : shape.rows;
        if (tracks.empty()) return {};
        const float gap = horizontal ? style.column_gap : style.row_gap;
        const auto first = [&](const detail::GridCell& cell) { return horizontal ? cell.column : cell.row; };
        const auto span = [&](const detail::GridCell& cell) { return horizontal ? cell.column_span : cell.row_span; };
        // Automatic tracks, and fractional tracks without an assigned axis size, size to their items.
        const auto sized = [&](std::size_t track) {
            return tracks[track].kind == GridTrack::Kind::automatic ||
                   (!available && tracks[track].kind == GridTrack::Kind::fraction);
        };
        const auto contribution = [&](std::size_t i) {
            const auto child = children[i];
            const auto& cell = cells[i];
            const float size =
                horizontal ? preferred(child, true)
                           : limits(child, false)
                                 .clamp(basis(child, aligned_width(styles_[child].grid_horizontal, child,
                                                                   span_extent(columns, cell.column, cell.column_span,
                                                                               style.column_gap)))
                                            .height);
            return size + total(styles_[child].margin, horizontal);
        };
        std::vector<float> sizes(tracks.size(), 0);
        for (std::size_t i = 0; i < children.size(); ++i) {
            const auto track = first(cells[i]);
            if (span(cells[i]) == 1 && sized(track)) sizes[track] = std::max(sizes[track], contribution(i));
        }
        for (std::size_t i = 0; i < tracks.size(); ++i) {
            const auto& track = tracks[i];
            sizes[i] = std::clamp(track.kind == GridTrack::Kind::points ? track.value : sizes[i], track.minimum,
                                  track.maximum);
        }
        // Spanning items, fewest tracks first, add any excess over their spanned extent in equal shares to the
        // content-sized tracks they cross; capped tracks freeze and their unused share is redistributed. An item
        // crossing a fractional track on an assigned axis leaves the excess to that track.
        std::vector<std::size_t> spanning;
        for (std::size_t i = 0; i < children.size(); ++i)
            if (span(cells[i]) > 1) spanning.push_back(i);
        std::stable_sort(spanning.begin(), spanning.end(),
                         [&](std::size_t a, std::size_t b) { return span(cells[a]) < span(cells[b]); });
        for (const auto i : spanning) {
            const auto start = first(cells[i]);
            const auto count = span(cells[i]);
            std::vector<std::size_t> growable;
            bool flexible = false;
            for (std::size_t track = start; track < start + count; ++track) {
                if (available && tracks[track].kind == GridTrack::Kind::fraction) flexible = true;
                if (sized(track)) growable.push_back(track);
            }
            if (flexible || growable.empty()) continue;
            double excess = static_cast<double>(contribution(i)) - span_extent(sizes, start, count, gap);
            while (excess > 0 && !growable.empty()) {
                const double share = excess / static_cast<double>(growable.size());
                const auto capped = std::find_if(growable.begin(), growable.end(), [&](std::size_t track) {
                    return static_cast<double>(sizes[track]) + share >= tracks[track].maximum;
                });
                if (capped != growable.end()) {
                    excess -= static_cast<double>(tracks[*capped].maximum) - sizes[*capped];
                    sizes[*capped] = tracks[*capped].maximum;
                    growable.erase(capped);
                    continue;
                }
                for (const auto track : growable) sizes[track] = static_cast<float>(sizes[track] + share);
                break;
            }
        }
        std::vector<bool> flexible(tracks.size(), false);
        double free = available.value_or(0) - static_cast<double>(gap) * (tracks.size() - 1);
        for (std::size_t i = 0; i < tracks.size(); ++i) {
            flexible[i] = available && tracks[i].kind == GridTrack::Kind::fraction;
            free -= sizes[i];
        }
        // Fractional tracks share positive space above their minima; capped tracks
        // freeze and their unused share is redistributed. Minima may overflow.
        while (available && free > 0) {
            double weight = 0;
            for (std::size_t i = 0; i < tracks.size(); ++i)
                if (flexible[i]) weight += tracks[i].value;
            if (weight == 0) break;
            bool capped = false;
            for (std::size_t i = 0; i < tracks.size(); ++i) {
                if (!flexible[i]) continue;
                const double share = free * tracks[i].value / weight;
                if (static_cast<double>(sizes[i]) + share >= tracks[i].maximum) {
                    free -= static_cast<double>(tracks[i].maximum) - sizes[i];
                    sizes[i] = tracks[i].maximum;
                    flexible[i] = false;
                    capped = true;
                    break;
                }
            }
            if (capped) continue;
            for (std::size_t i = 0; i < tracks.size(); ++i)
                if (flexible[i]) sizes[i] = static_cast<float>(sizes[i] + free * tracks[i].value / weight);
            break;
        }
        return sizes;
    }

    Result<TextMetrics> measured_at(std::uint32_t index, const UiNode& node, std::optional<float> width) {
        return measure_text(text_, node_text(node), styles_[index].text, {width}, styles_[index].text_overflow);
    }
    // A Text node's metrics at one width constraint. Successful measurements are kept for the pass, so measuring,
    // aligning and placing a node at a width it was already measured at asks the shaper once.
    TextMetrics metrics(std::uint32_t index, const UiNode& node, std::optional<float> width = std::nullopt) {
        using Measured = detail::LayoutPass::Measured;
        if (const auto* kept = measured_.find(index, [&](const Measured& at) { return at.width == width; }))
            return kept->metrics;
        if (const auto* earlier = earlier_metrics(index, node, width)) {
            // A clean node keeps what it has.
            if (!clean_[index]) measured_.add(index, {index, width, *earlier});
            return *earlier;
        }
        ++measures_[index];
        auto measured = measured_at(index, node, width);
        if (measured) {
            measured_.add(index, {index, width, *measured.value});
            return *measured.value;
        }
        // Sizing asks for a text many times; one report of its failure is enough, and the pass is rejected already.
        if (!rejected_texts_.insert(index).second) return {};
        for (auto& diagnostic : measured.diagnostics) {
            diagnostic.path = node_path(index) + diagnostic.path;
            errors_.push_back(std::move(diagnostic));
        }
        return {};
    }
    // What the prior pass measured this text to at this width, when the shaper would give the same again.
    const TextMetrics* earlier_metrics(std::uint32_t index, const UiNode& node, std::optional<float> width) const {
        if (!prior_) return nullptr;
        const auto at = counterpart(index);
        if (at == detail::no_counterpart) return nullptr;
        const auto& pass = *prior_->pass;
        for (auto i = pass.starts[at]; i < pass.starts[at + 1]; ++i) {
            if (pass.texts[i].width != width) continue;
            const bool same =
                clean_[index] || (prior_->styles[at].text == styles_[index].text &&
                                  prior_->styles[at].text_overflow == styles_[index].text_overflow &&
                                  (prior_->tree == &tree_ || node_text(prior_node(at)) == node_text(node)));
            return same ? &pass.texts[i].metrics : nullptr;
        }
        return nullptr;
    }
    Size measure(std::uint32_t index, const UiNode& node, std::optional<float> width = std::nullopt) {
        return metrics(index, node, width).size;
    }

    void place(std::uint32_t index, std::uint32_t parent, const Rect& border_box, Point sticky_shift = {}) {
        arrange(index, border_box.size.width);
        const auto& style = styles_[index];
        const auto at = static_cast<std::uint32_t>(result_.boxes.size());
        auto clip =
            parent == no_layout_parent
                ? std::nullopt
                : detail::descendant_clip(result_.boxes[parent], styles_[result_.boxes[parent].node.index].overflow);
        // Popups, modals and drag previews are viewport-space layers, including when the root transforms.
        const auto inherited =
            parent == no_layout_parent || layer_[index] ? Affine2D{} : result_.boxes[parent].transform;
        const auto transform = detail::compose_box_transform(inherited, style.transform, border_box);
        const auto padding_box = inset(border_box, style.border);
        if (transform != Affine2D{} && (!detail::safe_box_transform(transform, border_box) ||
                                        !detail::safe_box_transform(transform, padding_box) ||
                                        !detail::safe_box_transform(transform, inset(padding_box, style.padding)))) {
            errors_.push_back({"transform_geometry",
                               Severity::error,
                               node_path(index) + "/transform",
                               "The composed transform and its bounds must fit finite logical coordinates.",
                               {}});
            return;
        }
        // Clips are upright rectangles, for layout, input and paint alike.
        if (style.overflow != Overflow::visible && !transform.upright()) {
            errors_.push_back({"transform_clip",
                               Severity::error,
                               node_path(index) + "/overflow",
                               "A box that clips or scrolls cannot be rotated or skewed, by itself or an ancestor. "
                               "Rotate a box around content that does not clip, or clip around the rotated box.",
                               {}});
            return;
        }
        result_.boxes.push_back({handle(index), parent, border_box, style.border, style.padding,
                                 style.visibility == Visibility::visible, std::move(clip), std::nullopt, transform,
                                 sticky_shift});
        if (explain_) offered_.push_back(reference_[index]);
        check_ratio(index, border_box.size);
        if (style.overflow == Overflow::scroll) result_.boxes[at].scroll = ScrollGeometry{};
        const auto content = result_.boxes[at].content_box();
        if (const auto& node = *tree_.get(handle(index)); node.kind == NodeKind::text)
            measure(index, node, content.size.width);
        const auto flow = displayed_children(index);
        const auto children = placed_children(index);
        refer(children, content.size);
        // Each absolute child's box per axis: its containing box where it declares an offset, else this padding box.
        const auto padding = result_.boxes[at].padding_box();
        std::vector<std::pair<Rect, Rect>> containers;
        if (flow.size() != children.size())
            for (const auto child : children) {
                if (!absolute(child)) continue;
                const auto container = containing_box(child, at);
                const auto& child_style = styles_[child];
                Rect horizontal = child_style.left || child_style.right ? container : padding;
                Rect vertical = child_style.top || child_style.bottom ? container : padding;
                reference_[child] = {horizontal.size.width, vertical.size.height};
                containers.emplace_back(horizontal, vertical);
            }
        // The flow children's positions from the box's own corner follow from its size and its flow subtree. A placed
        // box's percentages are always definite, so a reference it had before does not matter.
        if (!flow.empty() && nodes_[index].placed != border_box.size) {
            const auto boxes = flow_boxes(index, flow, content_area(style, border_box.size));
            for (std::size_t i = 0; i < flow.size(); ++i) nodes_[flow[i]].box = boxes[i];
            nodes_[index].placed = border_box.size;
        }
        const auto flow_box = [&](std::uint32_t child) {
            const auto& box = nodes_[child].box;
            return Rect{{border_box.origin.x + box.origin.x, border_box.origin.y + box.origin.y}, box.size};
        };
        // Most boxes neither scroll nor hold absolute children, and need no list of their children's boxes.
        if (containers.empty() && style.overflow != Overflow::scroll) {
            for (const auto child : children) {
                auto box = flow_box(child);
                const auto moved = styles_[child].position == Position::sticky ? stick(child, at, box) : Point{};
                place(child, at, box, moved);
            }
            return;
        }
        // Absolute children keep their tree position among the flow children they do not affect.
        std::vector<Rect> boxes;
        boxes.reserve(children.size());
        std::size_t positioned = 0;
        for (const auto child : children) {
            if (!absolute(child)) {
                boxes.push_back(flow_box(child));
                continue;
            }
            const auto& [horizontal, vertical] = containers[positioned++];
            boxes.push_back(absolute_box(child, horizontal, vertical));
        }
        if (style.overflow == Overflow::scroll) scroll(at, children, boxes);
        for (std::size_t i = 0; i < children.size(); ++i) {
            const auto moved =
                styles_[children[i]].position == Position::sticky ? stick(children[i], at, boxes[i]) : Point{};
            place(children[i], at, boxes[i], moved);
        }
    }

    // Moves a sticky child's border box, already placed in flow and scrolled, to keep each declared offset from the
    // matching padding-box edge of the nearest scroll ancestor (the viewport without one). A leading offset wins
    // over a trailing one. The move never takes the child's margin box past its parent's content box, which for a
    // scroll parent is its whole scrolled content, nor moves the child against its flow position's side. Returns the move.
    Point stick(std::uint32_t child, std::uint32_t parent, Rect& box) const {
        const auto& style = styles_[child];
        const auto& holder = result_.boxes[parent];
        Rect containing = holder.content_box();
        if (holder.scroll) {
            const auto& padding = styles_[holder.node.index].padding;
            containing = inset({{holder.padding_box().origin.x - holder.scroll->offset.x,
                                 holder.padding_box().origin.y - holder.scroll->offset.y},
                                holder.scroll->extent},
                               padding);
        }
        Rect port{{}, viewport_};
        for (auto at = parent; at != no_layout_parent; at = result_.boxes[at].parent)
            if (result_.boxes[at].scroll) {
                port = result_.boxes[at].padding_box();
                break;
            }
        Point moved;
        for (bool horizontal : {true, false}) {
            const float start = along(box.origin, horizontal);
            const float port_start = along(port.origin, horizontal);
            const float room_start = along(containing.origin, horizontal);
            along(moved, horizontal) = detail::sticky_shift(
                {.lead = horizontal ? style.left : style.top,
                 .trail = horizontal ? style.right : style.bottom,
                 .start = start,
                 .end = start + along(box.size, horizontal),
                 .port_start = port_start,
                 .port_end = port_start + along(port.size, horizontal),
                 .room_start = room_start + leading(style.margin, horizontal),
                 .room_end = room_start + along(containing.size, horizontal) - trailing(style.margin, horizontal)});
            along(box.origin, horizontal) += along(moved, horizontal);
        }
        return moved;
    }

    // Reports a box laid out off its aspect ratio, beyond float rounding.
    void check_ratio(std::uint32_t index, Size size) {
        const float ratio = styles_[index].aspect_ratio;
        if (ratio == 0) return;
        const float kept = size.height * ratio;
        if (std::abs(size.width - kept) <= 1e-4f * std::max({1.f, size.width, kept})) return;
        warnings_.push_back({"aspect_ratio_unkept",
                             Severity::warning,
                             node_path(index) + "/aspect_ratio",
                             "The border box is " + std::to_string(size.width) + " by " + std::to_string(size.height) +
                                 "; fixed sizes, limits, flexing or fitting won over the aspect ratio.",
                             {}});
    }

    // Grid children size tracks with indefinite percentages, then resolve them against their own cell areas.
    std::vector<Rect> grid_boxes(const ResolvedStyle& style, std::span<const std::uint32_t> children,
                                 const Rect& content) {
        refer(children, indefinite);
        const auto shape = grid_shape(style, children, content.size.width);
        const auto& cells = shape.cells;
        const auto columns = grid_axis(style, children, shape, true, content.size.width);
        const auto rows = grid_axis(style, children, shape, false, content.size.height, columns);
        const auto starts = [](std::span<const float> sizes, float origin, float gap) {
            std::vector<float> result;
            for (const float size : sizes) {
                result.push_back(origin);
                origin += size + gap;
            }
            return result;
        };
        const auto xs = starts(columns, content.origin.x, style.column_gap);
        const auto ys = starts(rows, content.origin.y, style.row_gap);
        std::vector<Rect> boxes;
        boxes.reserve(children.size());
        for (std::size_t i = 0; i < children.size(); ++i) {
            const auto child = children[i];
            const auto& child_style = styles_[child];
            const auto& cell = cells[i];
            const Size area{span_extent(columns, cell.column, cell.column_span, style.column_gap),
                            span_extent(rows, cell.row, cell.row_span, style.row_gap)};
            reference_[child] = area;
            Rect box{{xs[cell.column], ys[cell.row]},
                     {aligned_width(child_style.grid_horizontal, child, area.width), 0}};
            box.size.height = child_style.grid_vertical == Align::stretch && stretchable(child, false)
                                  ? limits(child, false).clamp(area.height - total(child_style.margin, false))
                                  : limits(child, false).clamp(basis(child, box.size.width).height);
            for (bool horizontal : {true, false}) {
                const auto align = horizontal ? child_style.grid_horizontal : child_style.grid_vertical;
                const float free = std::max(0.f, along(area, horizontal) - total(child_style.margin, horizontal) -
                                                     along(box.size, horizontal));
                along(box.origin, horizontal) +=
                    leading(child_style.margin, horizontal) + (align == Align::center ? free / 2
                                                               : align == Align::end  ? free
                                                                                      : 0);
            }
            boxes.push_back(box);
        }
        return boxes;
    }

    std::vector<Rect> stack_boxes(std::uint32_t index, std::span<const std::uint32_t> children, const Rect& content) {
        std::vector<Rect> boxes;
        boxes.reserve(children.size());
        const bool bounded = detail::modal(*tree_.get(handle(index)));
        for (const auto child : children) {
            const auto& child_style = styles_[child];
            Rect box{{}, {aligned_width(child_style.stack_horizontal, child, content.size.width), 0}};
            if (bounded && declared(child, true).kind == Dimension::Kind::automatic)
                box.size.width =
                    limits(child, true)
                        .clamp(std::min(box.size.width,
                                        std::max(0.f, content.size.width - total(child_style.margin, true))));
            const float room = content.size.height - total(child_style.margin, false);
            box.size.height = child_style.stack_vertical == Align::stretch && stretchable(child, false)
                                  ? limits(child, false).clamp(room)
                                  : limits(child, false).clamp(basis(child, box.size.width).height);
            if (bounded && declared(child, false).kind == Dimension::Kind::automatic)
                box.size.height = limits(child, false).clamp(std::min(box.size.height, std::max(0.f, room)));
            for (bool horizontal : {true, false}) {
                const auto align = horizontal ? child_style.stack_horizontal : child_style.stack_vertical;
                const float free =
                    std::max(0.0f, along(content.size, horizontal) - total(child_style.margin, horizontal) -
                                       along(box.size, horizontal));
                const float offset = align == Align::center ? free / 2 : align == Align::end ? free : 0;
                along(box.origin, horizontal) =
                    along(content.origin, horizontal) + leading(child_style.margin, horizontal) + offset;
            }
            boxes.push_back(box);
        }
        return boxes;
    }

    // A wrapping box stacks its lines across its cross axis, from the start, or from the end for wrap_reverse,
    // separated by the gap. align_content shares the positive cross space the lines and gaps leave; each line then
    // places its children like a single-line box within its band.
    std::vector<Rect> flex_boxes(std::uint32_t index, std::span<const std::uint32_t> children, const Rect& content) {
        const auto& style = styles_[index];
        if (!wraps(index)) return line_boxes(style, children, content);
        const bool row = style.direction == FlexDirection::row;
        const auto lines = flex_lines(style, children, along(content.size, row));
        const auto sizes = line_sizes(style, lines, content.size.width);
        const float cross = along(content.size, !row);
        const float free = std::max(0.0f, cross - track_extent(sizes, style.gap));
        const auto count = static_cast<float>(lines.size());
        float offset = 0, extra = 0, between = style.gap;
        switch (style.align_content) {
            case AlignContent::stretch:
                extra = free / count;
                break;
            case AlignContent::center:
                offset = free / 2;
                break;
            case AlignContent::end:
                offset = free;
                break;
            case AlignContent::space_between:
                if (lines.size() > 1) between += free / (count - 1);
                break;
            case AlignContent::start:
                break;
        }
        const bool reverse = style.flex_wrap == FlexWrap::wrap_reverse;
        std::vector<Rect> boxes;
        boxes.reserve(children.size());
        for (std::size_t i = 0; i < lines.size(); ++i) {
            const float size = sizes[i] + extra;
            Rect band = content;
            along(band.origin, !row) = along(content.origin, !row) + (reverse ? cross - offset - size : offset);
            along(band.size, !row) = size;
            for (const auto& box : line_boxes(style, lines[i], band)) boxes.push_back(box);
            offset += size + between;
        }
        return boxes;
    }

    // Places one line of children within `content`, its main extent and cross band.
    std::vector<Rect> line_boxes(const ResolvedStyle& style, std::span<const std::uint32_t> children,
                                 const Rect& content) {
        const bool row = style.direction == FlexDirection::row;
        const auto sizes = flex(style, children, along(content.size, row), content.size.width);
        // Space left after items, margins, and gaps; overflow is never redistributed backwards.
        float leftover = along(content.size, row) - style.gap * static_cast<float>(children.size() - 1);
        for (std::size_t i = 0; i < children.size(); ++i)
            leftover -= sizes[i] + total(styles_[children[i]].margin, row);
        leftover = std::max(0.0f, leftover);
        float cursor = along(content.origin, row);
        float spacing = style.gap;
        if (style.justify == Justify::center)
            cursor += leftover / 2;
        else if (style.justify == Justify::end)
            cursor += leftover;
        else if (style.justify == Justify::space_between && children.size() > 1)
            spacing += leftover / static_cast<float>(children.size() - 1);

        std::vector<Rect> boxes(children.size());
        const float cross_space = along(content.size, !row);
        const auto group = row ? baseline_group(style, children, sizes) : BaselineGroup{};
        for (std::size_t i = 0; i < children.size(); ++i) {
            const auto& child = styles_[children[i]];
            const auto align = cross_align(style, children[i]);
            cursor += leading(child.margin, row);
            along(boxes[i].origin, row) = cursor;
            along(boxes[i].size, row) = sizes[i];
            cursor += sizes[i] + total(child.margin, row) - leading(child.margin, row) + spacing;

            const float room = cross_space - total(child.margin, !row);
            const bool stretch = align == Align::stretch && stretchable(children[i], !row);
            const float natural_cross = row ? limits(children[i], false).clamp(basis(children[i], sizes[i]).height)
                                            : fitted_width(children[i], room);
            const float cross = stretch ? limits(children[i], !row).clamp(room) : natural_cross;
            const float free = std::max(0.0f, room - cross);
            float offset = 0;
            if (align == Align::center)
                offset = free / 2;
            else if (align == Align::end)
                offset = free;
            else if (align == Align::baseline)
                offset = group.ascent - group.ascents[i];
            along(boxes[i].origin, !row) = along(content.origin, !row) + leading(child.margin, !row) + offset;
            along(boxes[i].size, !row) = cross;
        }
        return boxes;
    }

    // The padding box an absolute child's declared offsets refer to: its parent's, or for a positioned child that of
    // the nearest ancestor that is positioned, clips, scrolls, transforms or is a root layer, or of the root. An
    // ancestor other than the parent that scrolls gives its padding box moved back by its offset, so the child
    // scrolls with the content.
    Rect containing_box(std::uint32_t child, std::uint32_t parent) const {
        auto at = parent;
        if (styles_[child].containing == Containing::positioned)
            for (;;) {
                const auto& box = result_.boxes[at];
                const auto& style = styles_[box.node.index];
                if (style.positioned || style.overflow != Overflow::visible || style.transform != BoxTransform{} ||
                    box.parent == no_layout_parent || layer_[box.node.index])
                    break;
                at = box.parent;
            }
        const auto& box = result_.boxes[at];
        auto rect = box.padding_box();
        if (at != parent && box.scroll) {
            rect.origin.x -= box.scroll->offset.x;
            rect.origin.y -= box.scroll->offset.y;
        }
        return rect;
    }

    // Places an absolute child against one box per axis: its containing box on an axis with an offset, else its
    // parent's padding box. An automatic axis with both offsets fills the space between them; otherwise width is
    // the natural width bounded by the remaining space, and height is measured at that width. A leading offset
    // wins over a trailing one; neither starts at the parent's leading edge.
    // Why each placed box has its size, from its declarations and the box the pass gave it. It runs after the
    // pass, so its own measurements are not counted and the bases it takes do not affect placement.
    void explain() {
        const auto counts = measures_;
        const auto boundary = intersect({{}, viewport_}, result_.boxes.front().content_box()).size;
        const auto same = [](float a, float b) {
            return a == b || std::fabs(a - b) <= 1e-3f * std::max({1.f, std::fabs(a), std::fabs(b)});
        };
        // Each box's flow children's margin boxes together, for its overflow.
        std::vector<std::optional<Rect>> spread(result_.boxes.size());
        for (const auto& child : result_.boxes) {
            const auto index = child.node.index;
            if (child.parent == no_layout_parent || layer_[index] || styles_[index].position != Position::flow)
                continue;
            const auto& margin = styles_[index].margin;
            const Rect outer{{child.border_box.origin.x - margin.left, child.border_box.origin.y - margin.top},
                             {child.border_box.size.width + margin.left + margin.right,
                              child.border_box.size.height + margin.top + margin.bottom}};
            auto& extent = spread[child.parent];
            if (!extent) {
                extent = outer;
                continue;
            }
            const float right = std::max(extent->origin.x + extent->size.width, outer.origin.x + outer.size.width);
            const float bottom = std::max(extent->origin.y + extent->size.height, outer.origin.y + outer.size.height);
            extent->origin = {std::min(extent->origin.x, outer.origin.x), std::min(extent->origin.y, outer.origin.y)};
            extent->size = {right - extent->origin.x, bottom - extent->origin.y};
        }
        result_.explanations.reserve(result_.boxes.size());
        for (std::size_t at = 0; at < result_.boxes.size(); ++at) {
            const auto& box = result_.boxes[at];
            const auto index = box.node.index;
            const auto& style = styles_[index];
            const bool root = box.parent == no_layout_parent;
            const bool layer = !root && layer_[index];
            // The reference the box was placed with; taking its ancestors' bases re-referred it.
            reference_[index] = layer ? boundary : offered_[at];
            if (!root) {
                const auto& holder = result_.boxes[box.parent];
                arrange(holder.node.index, holder.border_box.size.width);
            }
            const auto& parent = styles_[root ? index : result_.boxes[box.parent].node.index];
            LayoutExplanation explanation{.measures = counts[index]};
            const float natural_width = basis(index).width;
            for (bool horizontal : {true, false}) {
                auto& axis = horizontal ? explanation.width : explanation.height;
                const auto bounds = limits(index, horizontal);
                const auto kind = dimension(style, horizontal).kind;
                const auto fixed = declared(index, horizontal);
                const bool ratio = !horizontal && follows_width(index);
                axis.available = along(reference_[index], horizontal);
                axis.size = along(box.border_box.size, horizontal);
                axis.natural = horizontal ? natural_width : basis(index, box.border_box.size.width).height;
                axis.min = bounds.min;
                axis.max = bounds.max;
                axis.requested = ratio ? box.border_box.size.width / style.aspect_ratio
                                 : fixed.kind == Dimension::Kind::points ? fixed.value
                                                                         : axis.natural;
                const float hypothetical = bounds.clamp(axis.requested);
                axis.limited = !same(hypothetical, axis.requested);
                auto source = SizeSource::content;
                if (ratio) {
                    source = SizeSource::aspect_ratio;
                } else if (fixed.kind == Dimension::Kind::points) {
                    switch (kind) {
                        case Dimension::Kind::points:
                            source = SizeSource::fixed;
                            break;
                        case Dimension::Kind::percent:
                            source = SizeSource::percent;
                            break;
                        case Dimension::Kind::min_content:
                            source = SizeSource::min_content;
                            break;
                        case Dimension::Kind::max_content:
                            source = SizeSource::max_content;
                            break;
                        default:
                            source = SizeSource::aspect_ratio;
                            break;
                    }
                } else if (horizontal && kind == Dimension::Kind::fit_content) {
                    source = SizeSource::fit_content;
                }
                if (!same(axis.size, hypothetical) && source != SizeSource::fit_content) {
                    const bool main =
                        parent.display == Display::flex && horizontal == (parent.direction == FlexDirection::row);
                    // A width placed without stretching that is narrower than its basis was fitted to the room.
                    const auto across = parent.display == Display::grid    ? style.grid_horizontal
                                        : parent.display == Display::stack ? style.stack_horizontal
                                                                           : cross_align(parent, index);
                    const bool narrowed = horizontal && across != Align::stretch && axis.size < hypothetical;
                    source = root                               ? SizeSource::viewport
                             : layer                            ? SizeSource::layer
                             : absolute(index)                  ? SizeSource::offsets
                             : main && axis.size > hypothetical ? SizeSource::grown
                             : main                             ? SizeSource::shrunk
                             : narrowed                         ? SizeSource::narrowed
                                                                : SizeSource::stretched;
                }
                axis.source = source;
                const auto field = [&](std::string_view name) {
                    return node_path(index) + "/" + std::string(name) + (horizontal ? "_width" : "_height");
                };
                const auto size_path = node_path(index) + (horizontal ? "/width" : "/height");
                const char* across = horizontal ? "width" : "height";
                // A percentage of a Flex or Stack parent sized by its content resolves only once the parent is placed,
                // so the parent never made room for it.
                if (kind == Dimension::Kind::percent && !root && !layer && !absolute(index) &&
                    parent.display != Display::grid) {
                    const auto& holder = result_.explanations[box.parent];
                    if ((horizontal ? holder.width : holder.height).source == SizeSource::content)
                        issue(explanation, "percentage_indefinite", size_path,
                              std::string("The percentage refers to its parent's ") + across +
                                  ", which comes from the parent's content and did not make room for it; give the "
                                  "parent a definite " +
                                  across + ".");
                }
                // A box whose own declaration or minimum needs more than the space it was offered.
                const float needed = axis.size + total(style.margin, horizontal);
                const bool raised = axis.limited && same(axis.size, axis.min) && axis.min > axis.requested;
                const bool declared_size = source == SizeSource::fixed || source == SizeSource::percent ||
                                           source == SizeSource::min_content || source == SizeSource::max_content ||
                                           source == SizeSource::aspect_ratio;
                if (!layer && !absolute(index) && (root || parent.overflow != Overflow::scroll) &&
                    std::isfinite(axis.available) && needed > axis.available + overflow_tolerance &&
                    (raised || declared_size))
                    issue(explanation, "layout_constraint_unmet", raised ? field("min") : size_path,
                          (raised ? "Its minimum " : "Its declared size ") + units(raised ? axis.min : axis.size) +
                              " needs " + units(needed) + " units with margins, but " +
                              (root ? "the viewport" : "its parent") + " offers " + units(axis.available) +
                              "; lower it or make room.");
            }
            // Content past this box's content box, unless the box clips or scrolls it.
            const auto content = box.content_box();
            Size past;
            if (tree_.get(handle(index))->kind == NodeKind::text) {
                const auto text = measure(index, *tree_.get(handle(index)), content.size.width);
                past = {text.width - content.size.width, text.height - content.size.height};
            } else if (const auto& extent = spread[at]) {
                past = {std::max(content.origin.x - extent->origin.x,
                                 extent->origin.x + extent->size.width - content.origin.x - content.size.width),
                        std::max(content.origin.y - extent->origin.y,
                                 extent->origin.y + extent->size.height - content.origin.y - content.size.height)};
            }
            if (style.overflow == Overflow::visible)
                for (bool horizontal : {true, false})
                    if (along(past, horizontal) > overflow_tolerance)
                        issue(explanation, "layout_overflow", node_path(index) + (horizontal ? "/width" : "/height"),
                              "Content extends " + units(along(past, horizontal)) + " units past the content box " +
                                  (horizontal ? "horizontally" : "vertically") +
                                  "; give the box room, let the content wrap or shrink, or clip or scroll it.");
            result_.explanations.push_back(explanation);
        }
    }

    // Layout diagnostics ignore differences below half a unit.
    static constexpr float overflow_tolerance = .5f;
    static std::string units(float value) {
        std::array<char, 32> buffer{};
        const auto [end, error] = std::to_chars(buffer.data(), buffer.data() + buffer.size(), value);
        return error == std::errc{} ? std::string(buffer.data(), end) : std::string("?");
    }
    void issue(LayoutExplanation& explanation, std::string code, std::string path, std::string message) {
        Diagnostic diagnostic{std::move(code), Severity::warning, std::move(path), std::move(message), {}};
        warnings_.push_back(diagnostic);
        explanation.issues.push_back(std::move(diagnostic));
    }

    Rect absolute_box(std::uint32_t child, const Rect& across, const Rect& down) {
        const auto& style = styles_[child];
        Rect box;
        for (bool horizontal : {true, false}) {
            const auto& container = horizontal ? across : down;
            const auto& start = horizontal ? style.left : style.top;
            const auto& end = horizontal ? style.right : style.bottom;
            const auto bounds = limits(child, horizontal);
            const bool automatic = declared(child, horizontal).kind == Dimension::Kind::automatic;
            const float room = along(container.size, horizontal) - start.value_or(0) - end.value_or(0) -
                               total(style.margin, horizontal);
            float size = 0;
            if (stretchable(child, horizontal) && start && end)
                size = bounds.clamp(room);
            else if (horizontal)
                size = automatic ? bounds.clamp(std::min(preferred(child, true), std::max(0.f, room)))
                                 : preferred(child, true);
            else
                size = bounds.clamp(basis(child, box.size.width).height);
            along(box.size, horizontal) = size;
            const float origin = along(container.origin, horizontal);
            along(box.origin, horizontal) =
                start ? origin + *start + leading(style.margin, horizontal)
                : end ? origin + along(container.size, horizontal) - *end - trailing(style.margin, horizontal) - size
                      : origin + leading(style.margin, horizontal);
        }
        return box;
    }

    // Records a scroll box's extent (its padding box grown to cover each child's margin box plus the box's
    // trailing padding), clamps the requested offset into [0, extent - viewport], and moves the children's
    // border boxes back by the applied offset before they are placed.
    void scroll(std::uint32_t at, std::span<const std::uint32_t> children, std::span<Rect> boxes) {
        auto& box = result_.boxes[at];
        const auto viewport = box.padding_box();
        const auto& style = styles_[box.node.index];
        auto& geometry = *box.scroll;
        for (bool horizontal : {true, false}) {
            float extent = along(viewport.size, horizontal);
            for (std::size_t i = 0; i < children.size(); ++i) {
                const float end = along(boxes[i].origin, horizontal) + along(boxes[i].size, horizontal) +
                                  trailing(styles_[children[i]].margin, horizontal) +
                                  trailing(style.padding, horizontal);
                extent = std::max(extent, end - along(viewport.origin, horizontal));
            }
            along(geometry.extent, horizontal) = extent;
        }
        const auto limit = box.scroll_limit();
        const auto requested = offsets_.empty() ? Point{} : offsets_[box.node.index];
        for (bool horizontal : {true, false}) {
            const float offset = std::min(std::max(along(requested, horizontal), 0.0f), along(limit, horizontal));
            along(geometry.offset, horizontal) = offset;
            for (auto& rect : boxes) along(rect.origin, horizontal) -= offset;
        }
    }

    // Resolves main-axis border-box sizes for one flex line: grow distributes positive free
    // space by grow factor, shrink removes overflow by shrink factor times basis, and limit violations
    // freeze items and redistribute until every item satisfies its limits.
    std::vector<float> flex(const ResolvedStyle& style, std::span<const std::uint32_t> children, float available,
                            float content_width) {
        const bool row = style.direction == FlexDirection::row;
        struct Item {
            float basis, target, unclamped, factor;
            Limits limits;
            bool frozen;
        };
        std::vector<Item> items;
        float space = available - style.gap * static_cast<float>(children.size() - 1);
        float hypothetical = 0;
        for (const auto child : children) {
            const auto& child_style = styles_[child];
            const auto bounds = limits(child, row);
            const float base =
                along(basis(child,
                            row ? std::nullopt
                                : std::optional<float>{aligned_width(cross_align(style, child), child, content_width)}),
                      row);
            items.push_back({base, bounds.clamp(base), base, 0, bounds, false});
            space -= total(child_style.margin, row);
            hypothetical += items.back().target;
        }
        const bool growing = hypothetical < space;
        for (std::size_t i = 0; i < items.size(); ++i) {
            auto& item = items[i];
            const auto& child_style = styles_[children[i]];
            item.factor = growing ? child_style.grow : child_style.shrink * item.basis;
            item.frozen = item.factor == 0 || (growing ? item.basis > item.target : item.basis < item.target);
        }
        for (;;) {
            float free = space;
            float factors = 0;
            for (const auto& item : items) {
                free -= item.frozen ? item.target : item.basis;
                if (!item.frozen) factors += item.factor;
            }
            if (factors == 0) break; // Every item is frozen or has no remaining weight.
            float violation = 0;
            for (auto& item : items) {
                if (item.frozen) continue;
                item.unclamped = item.basis + free * item.factor / factors;
                item.target = item.limits.clamp(item.unclamped);
                violation += item.target - item.unclamped;
            }
            for (auto& item : items) {
                if (!item.frozen && (violation == 0 || (violation > 0 && item.target > item.unclamped) ||
                                     (violation < 0 && item.target < item.unclamped)))
                    item.frozen = true;
            }
        }
        std::vector<float> sizes;
        for (const auto& item : items) sizes.push_back(item.target);
        return sizes;
    }

    const UiTree& tree_;
    ArrangedStyles styles_;
    std::span<const Point> offsets_;
    TextShaper& text_;
    Size viewport_;
    // What this pass works out beside the values it keeps of clean nodes; a percentage's are not recorded.
    NodeEntries<detail::LayoutMemo::Basis> bases_;
    NodeEntries<detail::LayoutMemo::Baseline> baselines_;
    NodeEntries<detail::LayoutPass::Measured> measured_;
    // Per node, the parent content size a percentage resolves against; NaN on an axis while it is indefinite.
    // Whatever sizes a node's children sets theirs first.
    static constexpr float unknown = std::numeric_limits<float>::quiet_NaN();
    static constexpr Size indefinite{unknown, unknown};
    std::vector<Size> reference_;
    NodeLists placed_, displayed_;
    std::vector<std::uint8_t> layer_; // Per node, whether it is a root layer.
    std::vector<detail::LayoutMemo::Node> nodes_;
    // Per node, whether its own inputs are its counterpart's, and from inherit() on, its whole flow subtree's.
    std::vector<std::uint8_t> clean_;
    bool unchanged_ = false;                     // Whether that holds of every node of a tree with the same shape.
    const detail::PriorLayout* prior_ = nullptr; // Whose measurements stand, if any does.
    bool explain_ = false;
    // Per node, text shaper measurements; per box when explaining, the reference it was placed with.
    std::vector<std::uint32_t> measures_;
    std::unordered_set<std::uint32_t> rejected_texts_;
    std::vector<Size> offered_;
    std::vector<Diagnostic> errors_;
    // Successful-pass warnings: boxes whose aspect ratio other rules overrode.
    std::vector<Diagnostic> warnings_;
    LayoutResult result_;
};

} // namespace

Result<LayoutResult> compute_layout(const LayoutInput& input) {
    auto errors = validate(input);
    if (!errors.empty()) return {std::nullopt, std::move(errors)};
    return Engine(input).run();
}

namespace detail {

namespace {
// The prior result for a tree of the same shape.
LayoutResult moved_to(const UiTree& tree, const LayoutResult& prior) {
    auto layout = prior;
    if (!layout.boxes.empty() && layout.boxes.front().node.tree != tree.root().tree)
        for (auto& box : layout.boxes) box.node.tree = tree.root().tree;
    return layout;
}
} // namespace

Result<LayoutResult> compute_layout(const LayoutInput& input, LayoutPass& pass, const PriorLayout* prior,
                                    bool* repeated) {
    if (repeated) *repeated = false;
    // The styles a node is compared by are counted first; validation reports what is missing.
    const bool follows = prior && input.tree && input.text && input.styles.size() == input.tree->size();
    std::optional<Engine> engine;
    if (follows) {
        engine.emplace(input, prior);
        if (repeated && engine->stands()) {
            *repeated = true;
            pass = *prior->pass;
            return {moved_to(*input.tree, *prior->layout), {}};
        }
    }
    auto errors = validate_arrangement(input);
    if (!errors.empty()) return {std::nullopt, std::move(errors)};
    if (!engine) engine.emplace(input);
    auto result = engine->run();
    if (result) pass = engine->pass();
    return result;
}

std::optional<LayoutResult> repeat_layout(const PriorLayout& prior, const LayoutInput& input) {
    const auto count = input.tree->size();
    if (input.explain || input.viewport != prior.pass->viewport || count != prior.tree->size() ||
        input.styles.size() != count || prior.styles.size() != count ||
        !std::ranges::equal(input.scroll_offsets, prior.pass->offsets) ||
        !same_layout_inputs(input.styles, prior.styles))
        return std::nullopt;
    const auto node = [](const UiTree& tree, std::uint32_t index) -> const UiNode& {
        return *tree.get({tree.root().tree, index});
    };
    for (std::uint32_t i = 0; prior.tree != input.tree && i < count; ++i)
        if (const auto &a = node(*prior.tree, i), &b = node(*input.tree, i);
            a.id != b.id || !same_layout_properties(a, b))
            return std::nullopt;
    // The strings that differ are measured first, since they are the likeliest to have another size. The others stand
    // with the shaper's revision.
    for (const bool differing : {true, false}) {
        if (!differing && prior.pass->stands_for(*input.text)) break;
        for (const auto& [index, width, metrics] : prior.pass->texts) {
            const auto text = node_text(node(*input.tree, index));
            if ((text != node_text(node(*prior.tree, index))) != differing) continue;
            const auto measured =
                measure_text(*input.text, text, input.styles[index].text, {width}, input.styles[index].text_overflow);
            if (!measured || *measured.value != metrics) return std::nullopt;
        }
    }
    return moved_to(*input.tree, *prior.layout);
}

} // namespace detail
} // namespace kumihimo
