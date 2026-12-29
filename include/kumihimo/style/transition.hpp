#pragma once

#include <cstdint>
#include <optional>

namespace kumihimo {

// Resolved fields a transition may interpolate.
struct TransitionProperties {
    bool opacity = false;
    bool background = false;
    bool border_color = false;
    bool color = false;
    bool corner_radius = false;
    bool box_shadow = false; // Also extra_shadows.
    bool outline = false;
    bool width = false;
    bool height = false;
    bool margin = false;
    bool padding = false;
    bool gap = false;
    bool left = false;
    bool top = false;
    bool right = false;
    bool bottom = false;
    bool transform = false;
    // The box's allocation: a LayoutTransitions host moves and resizes it between accepted layouts as a
    // presentation transform. StyleTransitions does not track it.
    bool layout = false;
    // The scroll offset: a ScrollTransitions host moves the box's content between accepted offsets. StyleTransitions
    // does not track it.
    bool scroll = false;
    bool color_matrix = false; // A paint field; an absent matrix changes nothing.
    bool blur = false;         // A paint field.
    constexpr bool geometry() const noexcept {
        return width || height || margin || padding || gap || left || top || right || bottom || transform;
    }
    bool any() const noexcept {
        return opacity || background || border_color || color || corner_radius || box_shadow || outline || geometry() ||
               layout || scroll || color_matrix || blur;
    }
    static constexpr TransitionProperties all() noexcept {
        return {true, true, true, true, true, true, true, true, true, true, true,
                true, true, true, true, true, true, true, true, true, true};
    }
    bool operator==(const TransitionProperties&) const = default;
};

// Fixed timing curves. The cubic presets use the CSS control points: ease (.25, .1, .25, 1),
// ease_in (.42, 0, 1, 1), ease_out (0, 0, .58, 1) and ease_in_out (.42, 0, .58, 1).
enum class Easing : std::uint8_t { linear, ease, ease_in, ease_out, ease_in_out };

// The control points of a cubic timing curve from (0, 0) to (1, 1), as CSS cubic-bezier() takes them. x1 and x2 are
// within [0, 1]; y1 and y2 are finite, and values outside [0, 1] pass the target or draw back before it.
struct CubicBezier {
    float x1 = 0;
    float y1 = 0;
    float x2 = 1;
    float y2 = 1;
    bool operator==(const CubicBezier&) const = default;
};

struct FadeTiming {
    float duration = 0; // Finite seconds >= 0; zero snaps.
    Easing easing = Easing::ease;
    float delay = 0;                       // Finite seconds >= 0 the start is presented before the fade begins.
    std::optional<CubicBezier> curve = {}; // Replaces `easing`.
    bool operator==(const FadeTiming&) const = default;
};

// Group-opacity fades for the named direct children of a stable, named parent.
struct ChildPresence {
    FadeTiming enter;
    FadeTiming exit;
    bool operator==(const ChildPresence&) const = default;
};

// The timing of one field: seconds of host time along an easing.
struct TransitionTiming {
    float duration = 0; // Finite seconds >= 0; zero presents the target immediately, or once the delay has passed.
    Easing easing = Easing::ease;
    float delay = 0;                       // Finite seconds >= 0 the start is presented before the field moves.
    std::optional<CubicBezier> curve = {}; // Replaces `easing`.
    bool operator==(const TransitionTiming&) const = default;
};
// Timing for individual fields, one entry per field of TransitionProperties; an entry replaces the transition's own
// duration, easing, delay and curve for its field, which `properties` must name.
struct TransitionTimings {
    std::optional<TransitionTiming> opacity;
    std::optional<TransitionTiming> background;
    std::optional<TransitionTiming> border_color;
    std::optional<TransitionTiming> color;
    std::optional<TransitionTiming> corner_radius;
    std::optional<TransitionTiming> box_shadow; // Also extra_shadows.
    std::optional<TransitionTiming> outline;
    std::optional<TransitionTiming> width;
    std::optional<TransitionTiming> height;
    std::optional<TransitionTiming> margin;
    std::optional<TransitionTiming> padding;
    std::optional<TransitionTiming> gap;
    std::optional<TransitionTiming> left;
    std::optional<TransitionTiming> top;
    std::optional<TransitionTiming> right;
    std::optional<TransitionTiming> bottom;
    std::optional<TransitionTiming> transform;
    std::optional<TransitionTiming> layout;
    std::optional<TransitionTiming> scroll;
    std::optional<TransitionTiming> color_matrix;
    std::optional<TransitionTiming> blur;
    bool any() const noexcept {
        return opacity || background || border_color || color || corner_radius || box_shadow || outline || width ||
               height || margin || padding || gap || left || top || right || bottom || transform || layout || scroll ||
               color_matrix || blur;
    }
    bool operator==(const TransitionTimings&) const = default;
};
// How a node's named fields move to a new target: over `duration` seconds of host time along
// `easing`, or a field's own timing, starting when the host accepts the generation that changed
// them. The target style's transition applies, so a rule can choose different timing for entering
// and leaving a state.
struct Transition {
    TransitionProperties properties;
    float duration = 0; // Finite seconds >= 0; zero presents the target immediately.
    Easing easing = Easing::ease;
    TransitionTimings timings; // Per-field timing that replaces the transition's own for the fields it gives.
    float delay = 0;           // Finite seconds >= 0 each field presents its start before it moves.
    std::optional<CubicBezier> curve = {}; // Replaces `easing`.
    // The timing of one field: its own entry, or the transition's.
    TransitionTiming timing(std::optional<TransitionTiming> TransitionTimings::* field) const noexcept {
        const auto& own = timings.*field;
        return own ? *own : TransitionTiming{duration, easing, delay, curve};
    }
    bool operator==(const Transition&) const = default;
};

// How much motion the person using the application wants, as the host reads it from the platform. Style resolution
// applies it to the timing a style declares, so only the way to a state changes, never the state.
// full:    every declared transition and fade.
// reduced: nothing moves or resizes: geometry, transform, layout and scroll present their targets at once. Paint fields and
//          enter and exit fades keep their easing, start without a delay and take at most reduced_motion_duration.
// none:    every target is presented at once.
enum class Motion : std::uint8_t { full, reduced, none };
// The longest transition or fade of a paint field under Motion::reduced, in seconds.
inline constexpr float reduced_motion_duration = .1f;

// Eased progress for linear progress `t`, clamped to [0, 1]; returns exactly 0 at 0 and 1 at 1.
// Deterministic: a fixed-iteration solve with no platform math beyond IEEE arithmetic.
double ease(Easing, double t) noexcept;
// The same along a custom curve; progress between the ends can leave [0, 1] when y1 or y2 does.
double ease(const CubicBezier&, double t) noexcept;

} // namespace kumihimo
