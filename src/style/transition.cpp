#include <kumihimo/style/style_transitions.hpp>
#include <kumihimo/style/transition.hpp>
#include <algorithm>
#include <cmath>
#include <limits>

#include "../detail/gradient.hpp"

namespace kumihimo {
namespace {

// x(s) and y(s) of a cubic Bezier from (0, 0) to (1, 1) through (x1, y1) and (x2, y2).
double bezier(double s, double p1, double p2) {
    const double u = 1 - s;
    return 3 * u * u * s * p1 + 3 * u * s * s * p2 + s * s * s;
}
double cubic(double t, double x1, double y1, double x2, double y2) {
    // x(s) is monotonic for control x in [0, 1]; a fixed bisection keeps results reproducible.
    double low = 0, high = 1;
    for (int i = 0; i < 48; ++i) {
        const double middle = (low + high) / 2;
        (bezier(middle, x1, x2) < t ? low : high) = middle;
    }
    return bezier((low + high) / 2, y1, y2);
}

// A curve can pass its target; a result past the largest float stays finite.
float mix(float a, float b, double t) {
    constexpr double most = std::numeric_limits<float>::max();
    return static_cast<float>(std::clamp(std::lerp(double(a), double(b), t), -most, most));
}
// A length, which stays at least zero where the curve draws back past it.
float length(float a, float b, double t) { return std::max(0.f, mix(a, b, t)); }
Point mix(Point a, Point b, double t) { return {mix(a.x, b.x, t), mix(a.y, b.y, t)}; }
Edges mix(Edges a, Edges b, double t) {
    return {length(a.top, b.top, t), length(a.right, b.right, t), length(a.bottom, b.bottom, t),
            length(a.left, b.left, t)};
}
Dimension mix(Dimension a, Dimension b, double t) { return Dimension::points(length(a.value, b.value, t)); }
std::optional<float> mix(std::optional<float> a, std::optional<float> b, double t) { return mix(*a, *b, t); }
// A scale stays positive where a curve draws back past zero: it keeps a tenth of its smaller end.
float scale(float a, float b, double t) { return std::max(mix(a, b, t), std::min(a, b) * .1f); }
BoxTransform mix(BoxTransform a, BoxTransform b, double t) {
    return {mix(a.translation, b.translation, t),
            {scale(a.scale.x, b.scale.x, t), scale(a.scale.y, b.scale.y, t)},
            mix(a.rotation, b.rotation, t),
            std::clamp(mix(a.skew, b.skew, t), -max_box_skew, max_box_skew),
            mix(a.origin, b.origin, t)};
}
template<class T> bool interpolates(const T&, const T&) { return true; }
bool interpolates(Dimension a, Dimension b) {
    return a.kind == Dimension::Kind::points && b.kind == Dimension::Kind::points;
}
bool interpolates(std::optional<float> a, std::optional<float> b) { return a && b; }
float unit(double value) { return static_cast<float>(std::clamp(value, 0.0, 1.0)); }
// Premultiplied interpolation of sRGB-encoded components, so a fade from transparent keeps the
// target hue instead of passing through the transparent color's black.
Color mix(const Color& a, const Color& b, double t) {
    const double alpha = a.a + (double(b.a) - a.a) * t;
    if (alpha <= 0) return {0, 0, 0, 0};
    const auto channel = [&](float from, float to) {
        return unit((double(from) * a.a + (double(to) * b.a - double(from) * a.a) * t) / alpha);
    };
    return {channel(a.r, b.r), channel(a.g, b.g), channel(a.b, b.b), unit(alpha)};
}
Color clear(Color c) { return {c.r, c.g, c.b, 0}; }

// An absent effect fades as the present one with a transparent color; shadows of different kinds (inset or outer,
// or softness against blur) cannot blend and switch to the target.
std::optional<BoxShadow> mix(const std::optional<BoxShadow>& a, const std::optional<BoxShadow>& b, double t) {
    if (!a && !b) return std::nullopt;
    auto from = a ? *a : BoxShadow{b->offset, b->softness, clear(b->color), b->inset, b->blur, b->spread};
    auto to = b ? *b : BoxShadow{a->offset, a->softness, clear(a->color), a->inset, a->blur, a->spread};
    if (from.inset != to.inset) return b;
    if (std::max(from.softness, to.softness) > 0 && std::max(from.blur, to.blur) > 0) return b;
    return BoxShadow{mix(from.offset, to.offset, t),
                     std::max(0.f, mix(from.softness, to.softness, t)),
                     mix(from.color, to.color, t),
                     to.inset,
                     std::max(0.f, mix(from.blur, to.blur, t)),
                     mix(from.spread, to.spread, t)};
}
// Shadow lists blend entry by entry; an entry only one list has fades in or out. An entry that cannot blend
// switches to the target's, and an entry fading out of a different kind disappears.
std::vector<BoxShadow> mix(const std::vector<BoxShadow>& a, const std::vector<BoxShadow>& b, double t) {
    std::vector<BoxShadow> result;
    for (std::size_t i = 0; i < std::max(a.size(), b.size()); ++i) {
        const auto from = i < a.size() ? std::optional{a[i]} : std::nullopt;
        const auto to = i < b.size() ? std::optional{b[i]} : std::nullopt;
        if (const auto shadow = mix(from, to, t)) result.push_back(*shadow);
    }
    return result;
}
std::optional<Outline> mix(const std::optional<Outline>& a, const std::optional<Outline>& b, double t) {
    if (!a && !b) return std::nullopt;
    auto from = a ? *a : *b, to = b ? *b : *a;
    if (!a) from.color = clear(from.color);
    if (!b) to.color = clear(to.color);
    const auto length = [&](float x, float y) { return std::max(0.f, mix(x, y, t)); };
    Outline result{length(from.width, to.width),           length(from.offset, to.offset),
                   mix(from.color, to.color, t),           length(from.dash_length, to.dash_length),
                   length(from.gap_length, to.gap_length), mix(from.dash_offset, to.dash_offset, t)};
    // A gradient does not blend with other paint: it switches to the target's, or fades with its outline.
    if (from.gradient && !to.gradient) result.color = to.color;
    if (to.gradient) result.gradient = detail::faded(*to.gradient, !a ? unit(t) : !b ? unit(1 - t) : 1);
    // Dash lengths interpolate; a gap without a dash would be invalid, so it collapses with the dash.
    if (result.dash_length <= 0) result.gap_length = 0;
    return result;
}

// An absent matrix changes no color. A curve that passes its target stays within the values a matrix takes.
std::optional<ColorMatrix> mix(const std::optional<ColorMatrix>& a, const std::optional<ColorMatrix>& b, double t) {
    if (!a && !b) return std::nullopt;
    const auto from = a.value_or(ColorMatrix{}), to = b.value_or(ColorMatrix{});
    ColorMatrix result;
    for (std::size_t i = 0; i < result.values.size(); ++i)
        result.values[i] =
            std::clamp(mix(from.values[i], to.values[i], t), -max_color_matrix_value, max_color_matrix_value);
    return result;
}

// Field accessors by track, paint fields first.
template<class F> void each_property(const TransitionProperties& p, F&& f) {
    f(0, p.opacity, &ResolvedStyle::opacity);
    f(1, p.background, &ResolvedStyle::background);
    f(2, p.border_color, &ResolvedStyle::border_color);
    f(3, p.color, &ResolvedStyle::color);
    f(4, p.corner_radius, &ResolvedStyle::corner_radius);
    f(5, p.box_shadow, &ResolvedStyle::box_shadow);
    f(6, p.outline, &ResolvedStyle::outline);
    f(7, p.box_shadow, &ResolvedStyle::extra_shadows);
    f(8, p.color_matrix, &ResolvedStyle::color_matrix);
    f(9, p.blur, &ResolvedStyle::blur);
    f(10, p.width, &ResolvedStyle::width);
    f(11, p.height, &ResolvedStyle::height);
    f(12, p.margin, &ResolvedStyle::margin);
    f(13, p.padding, &ResolvedStyle::padding);
    f(14, p.gap, &ResolvedStyle::gap);
    f(15, p.left, &ResolvedStyle::left);
    f(16, p.top, &ResolvedStyle::top);
    f(17, p.right, &ResolvedStyle::right);
    f(18, p.bottom, &ResolvedStyle::bottom);
    f(19, p.transform, &ResolvedStyle::transform);
}

// The timing entry of each field each_property visits, by its index.
using Timing = std::optional<TransitionTiming> TransitionTimings::*;
constexpr Timing timing_fields[] = {
    &TransitionTimings::opacity, &TransitionTimings::background,    &TransitionTimings::border_color,
    &TransitionTimings::color,   &TransitionTimings::corner_radius, &TransitionTimings::box_shadow,
    &TransitionTimings::outline, &TransitionTimings::box_shadow,    &TransitionTimings::color_matrix,
    &TransitionTimings::blur,    &TransitionTimings::width,         &TransitionTimings::height,
    &TransitionTimings::margin,  &TransitionTimings::padding,       &TransitionTimings::gap,
    &TransitionTimings::left,    &TransitionTimings::top,           &TransitionTimings::right,
    &TransitionTimings::bottom,  &TransitionTimings::transform};

} // namespace

double ease(Easing easing, double t) noexcept {
    if (!(t > 0)) return 0;
    if (t >= 1) return 1;
    switch (easing) {
        case Easing::linear:
            return t;
        case Easing::ease:
            return cubic(t, .25, .1, .25, 1);
        case Easing::ease_in:
            return cubic(t, .42, 0, 1, 1);
        case Easing::ease_out:
            return cubic(t, 0, 0, .58, 1);
        case Easing::ease_in_out:
            return cubic(t, .42, 0, .58, 1);
    }
    return t;
}

double ease(const CubicBezier& curve, double t) noexcept {
    if (!(t > 0)) return 0;
    if (t >= 1) return 1;
    return cubic(t, curve.x1, curve.y1, curve.x2, curve.y2);
}

std::vector<Diagnostic> StyleTransitions::update(const UiTree& tree, StyleView targets, double now) {
    std::vector<Diagnostic> errors;
    if (targets.size() != tree.size())
        errors.push_back({"transition_style_count",
                          Severity::error,
                          "/styles",
                          "Supply one resolved style per node of the accepted tree.",
                          {}});
    if (!std::isfinite(now) || (last_ && now < *last_))
        errors.push_back({"transition_time",
                          Severity::error,
                          "/now",
                          "Use a finite host time no earlier than the previous update.",
                          {}});
    // A style shared with the accepted generation passed then. It stands as far from the start as before, or from the end
    // when nodes were added or removed ahead of it.
    const auto accepted_at = [&](std::size_t at, std::size_t i) {
        return at < targets_.size() && targets_[at].get() == &targets[i];
    };
    for (std::size_t i = 0; i < targets.size(); ++i)
        if (!accepted_at(i, i) && !accepted_at(i + targets_.size() - targets.size(), i) &&
            !validate(targets[i]).empty())
            for (auto& d : validate(targets[i], "/styles/" + std::to_string(i))) errors.push_back(std::move(d));
    if (!errors.empty()) return errors;

    const auto presented = present_shared(now);
    std::vector<std::shared_ptr<const Node>> nodes(targets.size());
    std::unordered_map<std::string, std::size_t> ids;
    for (std::size_t i = 0; i < targets.size(); ++i) {
        const auto* node = tree.get({tree.root().tree, static_cast<std::uint32_t>(i)});
        if (!node || !node->id) continue;
        ids.emplace(*node->id, i);
        const auto previous = ids_.find(*node->id);
        if (previous == ids_.end()) continue;
        const auto& old_target = *targets_[previous->second];
        const auto& old_shown = *presented[previous->second];
        const auto& old_node = nodes_[previous->second];
        const auto& target = targets[i];
        const auto* transition = target.transition ? &*target.transition : nullptr;
        if (!transition) continue;
        Node next;
        next.from = target;
        bool tracked = false;
        each_property(transition->properties, [&](std::size_t p, bool named, auto field) {
            if (!named) return;
            const auto timing = transition->timing(timing_fields[p]);
            const double wait = timing.delay, takes = wait + timing.duration;
            if (takes <= 0) return;
            if (!(old_target.*field == target.*field)) {
                if (now + takes <= now || old_shown.*field == target.*field ||
                    !interpolates(old_shown.*field, target.*field))
                    return;
                next.from.*field = old_shown.*field;
                // A group keeps fading as a group while opacity eases away from its layer.
                if (p == 0) next.from.composition = old_shown.composition;
                next.tracks[p] = Track{now + wait, timing.duration, timing.easing, timing.curve};
                tracked = true;
            } else if (old_node && old_node->tracks[p] &&
                       now < old_node->tracks[p]->start + old_node->tracks[p]->duration) {
                // Unchanged target: the running transition continues toward it.
                next.from.*field = old_node->from.*field;
                if (p == 0) next.from.composition = old_node->from.composition;
                next.tracks[p] = old_node->tracks[p];
                tracked = true;
            }
        });
        if (tracked) nodes[i] = std::make_shared<const Node>(std::move(next));
    }
    SharedStyles accepted;
    accepted.reserve(targets.size());
    for (std::size_t i = 0; i < targets.size(); ++i) accepted.push_back(targets.share(i));
    targets_ = std::move(accepted);
    nodes_ = std::move(nodes);
    ids_ = std::move(ids);
    last_ = now;
    return {};
}

std::vector<ResolvedStyle> StyleTransitions::present(double now) const {
    const auto shared = present_shared(now);
    const StyleView shown(shared);
    return {shown.begin(), shown.end()};
}

SharedStyles StyleTransitions::present_shared(double now) const {
    auto result = targets_;
    if (!std::isfinite(now)) return result;
    for (std::size_t i = 0; i < nodes_.size(); ++i) {
        if (!nodes_[i]) continue;
        const auto& node = *nodes_[i];
        if (std::ranges::none_of(node.tracks,
                                 [&](const auto& track) { return track && now < track->start + track->duration; }))
            continue;
        auto eased = std::make_shared<ResolvedStyle>(*targets_[i]);
        auto& shown = *eased;
        each_property(TransitionProperties::all(), [&](std::size_t p, bool, auto field) {
            const auto& track = node.tracks[p];
            if (!track || now >= track->start + track->duration) return;
            const double linear = (now - track->start) / track->duration;
            const double progress = track->curve ? ease(*track->curve, linear) : ease(track->easing, linear);
            shown.*field = mix(node.from.*field, (*targets_[i]).*field, progress);
            if (p == 0) shown.opacity = std::clamp(shown.opacity, 0.f, 1.f);
            // Lengths without a type of their own; offsets such as `left` can be negative.
            if (p == 4) shown.corner_radius = std::max(0.f, shown.corner_radius);
            if (p == 9) shown.blur = std::clamp(shown.blur, 0.f, max_blur_radius);
            if (p == 14) shown.gap = std::max(0.f, shown.gap);
            if (p == 0 && node.from.composition == Composition::layer) shown.composition = Composition::layer;
        });
        result[i] = std::move(eased);
    }
    return result;
}

std::optional<double> StyleTransitions::settles_at() const {
    std::optional<double> end;
    for (const auto& node : nodes_)
        if (node)
            for (const auto& track : node->tracks)
                if (track) end = std::max(end.value_or(track->start + track->duration), track->start + track->duration);
    return end;
}

bool StyleTransitions::running(double now) const {
    const auto end = settles_at();
    return end && std::isfinite(now) && now < *end;
}

bool StyleTransitions::geometry_running(double now) const {
    if (!std::isfinite(now)) return false;
    for (const auto& node : nodes_)
        if (node)
            for (std::size_t i = paint_property_count; i < node->tracks.size(); ++i)
                if (const auto& track = node->tracks[i]; track && now < track->start + track->duration) return true;
    return false;
}

void StyleTransitions::settle() {
    for (auto& node : nodes_) node.reset();
}

void StyleTransitions::clear() {
    targets_.clear();
    nodes_.clear();
    ids_.clear();
    last_.reset();
}

} // namespace kumihimo
