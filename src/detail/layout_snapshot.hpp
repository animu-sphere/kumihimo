#pragma once

#include <kumihimo/layout/layout_box.hpp>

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

    // Validates the snapshot and holds it when it passes; returns whether it does. Releases what it held before.
    bool hold(const UiTree*, std::span<const ResolvedStyle>, const LayoutResult*);
    // Holds the snapshot `from` holds after its styles and layout were moved, unchanged, into these parts: without
    // validating again when their elements are the ones `from` holds, otherwise as hold() does. `from` keeps its own.
    bool take(const ValidatedLayout& from, const UiTree*, std::span<const ResolvedStyle>, const LayoutResult*);
    void release() noexcept;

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
    void enter(const Key&);
    bool held_ = false;
    Key key_;
};

} // namespace kumihimo::detail
