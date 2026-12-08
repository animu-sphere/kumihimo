#pragma once

#include <kumihimo/semantics/semantics.hpp>
#include <memory>

namespace kumihimo::detail {

// The semantic tree of a snapshot without focus: no entry is focused and no warnings are reported. Shared while a
// ValidatedLayout holds the snapshot, so dispatchers that look up one entry do not project the tree again; fails as
// build_semantic_tree does on an invalid snapshot.
Result<std::shared_ptr<const SemanticTree>> shared_semantic_tree(const SemanticInput&);

} // namespace kumihimo::detail
