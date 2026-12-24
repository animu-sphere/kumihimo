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

// Host-owned presentation state that moves scroll boxes between accepted offsets; see
// docs/architecture/layout.md#implemented-scroll-transitions.
//
// A scroll box whose target style's transition names `scroll` and which has an author ID keeps the offset
// it last presented when a new layout scrolls it, then eases to its new offset. Lay the presented styles out
// at the offsets `present` returns and give that layout to paint, input, semantics and inspection together.
// Time is the host's clock in seconds, as for StyleTransitions.
class ScrollTransitions {
public:
    // Accepts the layout computed from `targets` for a new generation (one style per node by
    // NodeHandle::index) at `now`. A box whose offset changed starts a transition from the offset presented at
    // `now`, so an interrupted scroll retargets without a jump. Boxes named in `direct`, which the person moves
    // by hand with a wheel or a scrollbar, boxes without an ID, without a match, and entering present their
    // offset. Rejects without changing state for a style count other than the tree's node count
    // (`transition_style_count` at /styles), a box outside the tree (`transition_layout` at
    // /layout/boxes/<index>), or a non-finite time or one earlier than the previous accepted update
    // (`transition_time` at /now).
    std::vector<Diagnostic> update(const UiTree&, std::span<const ResolvedStyle> targets, const LayoutResult& layout,
                                   double now, std::span<const NodeHandle> direct = {});
    // `offsets` (by NodeHandle::index of the accepted tree, as LayoutInput takes them) with each moving box's
    // replaced by the one presented at `now`. A curve can pass either end; layout clamps the result. Offsets of
    // another count are returned unchanged, and non-finite times present the accepted offsets.
    std::vector<Point> present(std::span<const Point> offsets, double now) const;
    // Host time when the last transition ends; empty when the accepted boxes have none.
    std::optional<double> settles_at() const;
    // Whether a presentation at `now` moves any box, i.e. the host should lay out and schedule a frame.
    bool running(double now) const;
    // Ends every transition: later presentation shows the accepted offsets until the next scroll.
    void settle();
    // Forgets every box, so the next update presents its offsets immediately.
    void clear();

private:
    struct Track {
        Point from;       // Presented offset when the transition started.
        double start = 0; // After the delay.
        TransitionTiming timing;
    };
    struct Box {
        Point offset; // Accepted, as layout clamped it.
        std::size_t index = 0;
        std::optional<Track> track;
    };
    static Point presented(const Box&, double now);
    std::unordered_map<std::string, Box> boxes_; // By author ID.
    std::size_t count_ = 0;                      // Nodes of the accepted tree.
    std::optional<double> last_;
};

} // namespace kumihimo
