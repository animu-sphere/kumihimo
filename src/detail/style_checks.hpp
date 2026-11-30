#pragma once

#include "checks.hpp"
#include <kumihimo/style/resolved_style.hpp>
#include <kumihimo/text/text.hpp>
#include <vector>

namespace kumihimo::detail {

// The checks behind validate(const ResolvedStyle&) and validate(const TextStyle&),
// appending to `out` under a lazily spelled `path`.
void check_resolved_style(const ResolvedStyle&, const Path& path, std::vector<Diagnostic>& out);
void check_text_style(const TextStyle&, const Path& path, std::vector<Diagnostic>& out);

} // namespace kumihimo::detail
