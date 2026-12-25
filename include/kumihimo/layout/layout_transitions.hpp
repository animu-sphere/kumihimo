#pragma once

#include <kumihimo/layout/layout_box.hpp>
#include <kumihimo/style/resolved_style.hpp>
#include <kumihimo/ui/tree.hpp>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace kumihimo {

// Host-owned presentation state that moves boxes between accepted layouts; see
// docs/architecture/layout.md#implemented-layout-transitions.
//
// A box whose target style's transition names `layout` and which has an author ID keeps its last
// presented rectangle when a new layout moves or resizes it, then eases to its new allocation. The
// motion is a presentation transform: layout the styles `present` returns and give that layout to
// paint, input, semantics and inspection together. Allocations, siblings and scroll extents are
// those of the accepted layout. Time is the host's clock in seconds, as for StyleTransitions.
class LayoutTransitions {
public:
    // Accepts the layout computed from `targets` for a new generation (one style per node by
    // NodeHandle::index) at `now`. A box is measured against its frame: the nearest ancestor that
    // also transitions its layout, a root layer, or the root, with scroll offsets in between removed.
    // When that rectangle changed and the frame is the same named box, a transition starts from the
    // rectangle presented at `now`, so an interrupted move retargets without a jump. Boxes without an
    // ID, without a match, entering, sticky or under a sticky box below their frame present their
    // allocation. Rejects without changing state for a style count other than the tree's node count
    // (`transition_style_count` at /styles), a box outside the tree (`transition_layout` at
    // /layout/boxes/<index>), or a non-finite time or one earlier than the previous accepted update
    // (`transition_time` at /now).
    std::vector<Diagnostic> update(const UiTree&, StyleView targets, const LayoutResult& layout, double now);
    // `styles` (by NodeHandle::index of the accepted tree) with each moving box's transform preceded by
    // the mapping from its allocation to its presented rectangle. Styles of another count, and every
    // style once motion has ended, are returned unchanged. Times before a transition's start present its
    // start rectangle; non-finite times present the allocations.
    std::vector<ResolvedStyle> present(StyleView styles, double now) const;
    // The same styles, sharing the ones no move changes when `styles` views SharedStyles.
    SharedStyles present_shared(StyleView styles, double now) const;
    // Host time when the last transition ends; empty when the accepted boxes have none.
    std::optional<double> settles_at() const;
    // Whether a presentation at `now` moves any box, i.e. the host should lay out and schedule a frame.
    bool running(double now) const;
    // Ends every transition: later presentation shows the allocations until the next move.
    void settle();
    // Forgets every box, so the next update presents its allocations immediately.
    void clear();

private:
    struct Track {
        Rect from;        // Presented rectangle in the frame when the transition started.
        double start = 0; // After the delay.
        double duration = 0;
        Easing easing = Easing::linear;
        std::optional<CubicBezier> curve;
    };
    struct Box {
        Rect rect;         // Allocation in the frame.
        std::string frame; // Author ID of the frame box; empty for the root.
        std::optional<Track> track;
    };
    Rect presented(const Box&, double now) const;
    // By NodeHandle::index of the accepted tree; empty for boxes that are not measured.
    std::vector<std::optional<Box>> boxes_;
    std::unordered_map<std::string, std::size_t> ids_; // Author ID to index in the accepted tree.
    std::optional<double> last_;
};

} // namespace kumihimo
