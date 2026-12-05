#pragma once

// Building blocks for a host that replaces a running document with an edited one. The host reads the source,
// loads a candidate, checks it through style, layout and paint, and publishes it only on success; these helpers
// report where a rejection points in the source and which retained nodes the candidate continues.

#include <kumihimo/ui/tree.hpp>
#include <cstddef>
#include <optional>
#include <string_view>
#include <vector>

namespace kumihimo {

// A 1-based line and column in UTF-8 source text. Lines end at LF; a column counts Unicode scalar values, so a
// multibyte character advances it by one. Bytes that are not valid UTF-8 count one column each.
struct TextPosition {
    std::size_t line = 1;
    std::size_t column = 1;
    bool operator==(const TextPosition&) const = default;
};

// The position of `byte_offset`, such as Diagnostic::byte_offset or a SourceSpan bound, in `source`. An offset at
// the end of the text is valid; one past it has no position. An offset inside a multibyte character names that
// character's column.
std::optional<TextPosition> text_position(std::string_view source, std::size_t byte_offset);

// For each node of `next` by NodeHandle::index, the node of `previous` with the same author ID and node kind, or no
// value for an unnamed, new or retyped node. Hosts use it to carry per-node state, such as requested scroll offsets,
// into a replacement tree; whether that state still applies is the owning subsystem's rule.
std::vector<std::optional<NodeHandle>> match_author_ids(const UiTree& previous, const UiTree& next);

} // namespace kumihimo
