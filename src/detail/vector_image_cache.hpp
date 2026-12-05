#pragma once

#include <kumihimo/style/vector_image.hpp>
#include <cstddef>
#include <memory>
#include <string_view>

namespace kumihimo::detail {

// parse_svg_image through a process-wide cache keyed by the exact markup, so paint does not parse an unchanged
// icon again every frame. Results, including rejections, are shared and immutable. The cache keeps the most
// recently used entries within both limits below; markup longer than the byte limit is parsed without caching.
// Safe to call from several threads.
std::shared_ptr<const Result<VectorImage>> cached_svg_image(std::string_view svg);

inline constexpr std::size_t vector_image_cache_entries = 256;
inline constexpr std::size_t vector_image_cache_bytes = std::size_t(4) << 20; // Markup bytes held at once.

} // namespace kumihimo::detail
