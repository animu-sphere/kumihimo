#pragma once

#include <kumihimo/layout/layout_box.hpp>
#include <array>
#include <functional>
#include <memory>

namespace kumihimo::detail {

// Clip recorded for the children of `parent`: its own clip, narrowed by its padding box when it clips or
// scrolls.
inline std::optional<Rect> descendant_clip(const LayoutBox& parent, Overflow overflow) {
    if (overflow == Overflow::visible) return parent.clip;
    const auto own = parent.visual_padding_box();
    return parent.clip ? intersect(*parent.clip, own) : own;
}

// Shared layout-consumer validation. No renderer or input implementation dependency. A snapshot a
// ValidatedLayout holds passes without its checks being repeated.
std::vector<Diagnostic> validate_layout_snapshot(const UiTree*, std::span<const ResolvedStyle>, const LayoutResult*);

// Values derived from a snapshot's tree, styles and layout alone, each kind in its own slot.
// `facts` is the TreeFacts of its tree.
enum class SnapshotMemo : unsigned char { targeting, semantics, facts };
inline constexpr std::size_t snapshot_memo_count = 3;

// Holds one layout snapshot that passed validation, so that the consumers its owner passes it to do not check it
// again. The owner keeps the tree, styles and layout alive and unchanged while it holds them: replacing any of them,
// even by assignment, must be followed by hold() again or release(). A snapshot is known by the addresses of its
// tree, style elements and layout boxes, which no other live snapshot shares. Thread-safe; copies hold nothing.
class ValidatedLayout {
public:
    ValidatedLayout() = default;
    ValidatedLayout(const ValidatedLayout&) noexcept {}
    ValidatedLayout& operator=(const ValidatedLayout&) noexcept {
        release();
        return *this;
    }
    ~ValidatedLayout() { release(); }

    // Validates the snapshot and holds it when it passes; returns whether it does. Releases what it held before. `facts`
    // are the TreeFacts of the tree when the owner has them already.
    bool hold(const UiTree*, std::span<const ResolvedStyle>, const LayoutResult*,
              std::shared_ptr<const void> facts = nullptr);
    // Holds a layout that compute_layout has just made for this tree and styles, valid ones, without checking it again.
    void hold_computed(const UiTree*, std::span<const ResolvedStyle>, const LayoutResult*,
                       std::shared_ptr<const void> facts = nullptr);
    // Holds the snapshot `from` holds after its styles and layout were moved, unchanged, into these parts: without
    // validating or deriving values again when their elements are the ones `from` holds, otherwise as hold() does.
    // `from` keeps its own.
    bool take(const ValidatedLayout& from, const UiTree*, std::span<const ResolvedStyle>, const LayoutResult*);
    // Holds the snapshot `from` holds with other styles for the same tree and layout, valid ones that differ only in
    // fields layout does not read, without validating again. The derived values carry over: the semantics, and the
    // targeting too when `same_order` says no z_index differs. Holds as hold() does when `from` holds another snapshot.
    bool hold_repainted(const ValidatedLayout& from, const UiTree*, std::span<const ResolvedStyle>, const LayoutResult*,
                        bool same_order);
    void release() noexcept;

    // Derived values by SnapshotMemo; null where none is known.
    using Memos = std::array<std::shared_ptr<const void>, snapshot_memo_count>;
    // The identity of a snapshot: the addresses of its parts and of their elements.
    struct Key {
        const UiTree* tree = nullptr;
        const ResolvedStyle* styles = nullptr;
        std::size_t style_count = 0;
        const LayoutResult* layout = nullptr;
        const LayoutBox* boxes = nullptr;
        std::size_t box_count = 0;
        bool operator==(const Key&) const = default;
    };

private:
    void enter(const Key&, Memos = {});
    Memos memos() const;
    bool held_ = false;
    Key key_;
};

// The value `build` derives from this snapshot. While a ValidatedLayout holds the snapshot, the first call for a slot
// builds the value and later ones share it until the holder releases the snapshot; a snapshot none holds is built
// for every call. `build` runs without the registry locked, so it may validate other snapshots.
std::shared_ptr<const void> snapshot_memo(const UiTree*, std::span<const ResolvedStyle>, const LayoutResult*,
                                          SnapshotMemo, const std::function<std::shared_ptr<const void>()>& build);

} // namespace kumihimo::detail
