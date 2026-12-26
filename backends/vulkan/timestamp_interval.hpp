#pragma once

#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>

// Free of Vulkan, so the conversion is checked with synthetic query results.
namespace kumihimo::detail {

// Nanoseconds between two timestamps of one queue. Only the low `valid_bits` of a timestamp count, so a counter that
// wrapped once in between still gives its interval. Nothing for a queue without timestamps or an unusable period.
inline std::optional<std::uint64_t> timestamp_interval(std::uint64_t begin, std::uint64_t end, std::uint32_t valid_bits,
                                                       double nanoseconds_per_tick) {
    if (valid_bits == 0 || valid_bits > 64 || !(nanoseconds_per_tick > 0) || !std::isfinite(nanoseconds_per_tick))
        return std::nullopt;
    const auto mask =
        valid_bits == 64 ? std::numeric_limits<std::uint64_t>::max() : (std::uint64_t(1) << valid_bits) - 1;
    const double nanoseconds = double((end - begin) & mask) * nanoseconds_per_tick;
    if (nanoseconds >= 18446744073709551616.0) return std::nullopt; // 2^64
    return std::uint64_t(nanoseconds);
}

} // namespace kumihimo::detail
