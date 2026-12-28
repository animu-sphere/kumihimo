#pragma once

#include <kumihimo/style/gradient.hpp>
#include <kumihimo/style/resolved_style.hpp>
#include <optional>
#include <variant>

namespace kumihimo::detail {

// The paint with every alpha times `opacity`.
inline Color faded(Color color, float opacity) {
    color.a *= opacity;
    return color;
}
inline Gradient faded(Gradient gradient, float opacity) {
    std::visit(
        [&](auto& g) {
            g.start_color = faded(g.start_color, opacity);
            g.end_color = faded(g.end_color, opacity);
            for (auto& stop : g.stops) stop.color = faded(stop.color, opacity);
        },
        gradient);
    return gradient;
}
inline bool visible(const Gradient& gradient) {
    return std::visit(
        [](const auto& g) {
            for (std::size_t i = 0; i < g.stop_count(); ++i)
                if (g.stop(i).color.a > 0) return true;
            return false;
        },
        gradient);
}
// The alpha that every stop has, or nothing when they differ.
inline std::optional<float> uniform_alpha(const Gradient& gradient) {
    return std::visit(
        [](const auto& g) -> std::optional<float> {
            const float alpha = g.stop(0).color.a;
            for (std::size_t i = 1; i < g.stop_count(); ++i)
                if (g.stop(i).color.a != alpha) return std::nullopt;
            return alpha;
        },
        gradient);
}
// Whether a border with a width shows.
inline bool shows_border_paint(const ResolvedStyle& style) {
    return style.border_gradient ? visible(*style.border_gradient) : style.border_color.a > 0;
}
inline bool shows_paint(const Outline& outline) {
    return outline.gradient ? visible(*outline.gradient) : outline.color.a > 0;
}

} // namespace kumihimo::detail
