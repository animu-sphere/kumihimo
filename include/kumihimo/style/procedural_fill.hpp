#pragma once

#include <kumihimo/layout/geometry.hpp>
#include <kumihimo/style/color.hpp>
#include <kumihimo/style/image_handle.hpp>
#include <kumihimo/style/transition.hpp>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <type_traits>
#include <variant>
#include <vector>

namespace kumihimo {

// One typed shader parameter. Each value occupies one four-component slot in declared order:
// numbers as (v, 0, 0, 0), points as (x, y, 0, 0), colors as linear-light straight alpha. A texture
// names a host-bound image that a fill-texture-v1 procedural fill samples; its slot identifies the
// backend's binding for it. Custom shapes take no textures.
using ProceduralValue = std::variant<float, Point, Color, ImageHandle>;
enum class ProceduralValueKind : std::uint8_t { number, point, color, texture };
// Kinds follow the variant alternative order.
static_assert(std::variant_size_v<ProceduralValue> == 4 &&
              std::is_same_v<std::variant_alternative_t<2, ProceduralValue>, Color> &&
              std::is_same_v<std::variant_alternative_t<3, ProceduralValue>, ImageHandle>);
inline ProceduralValueKind kind_of(const ProceduralValue& value) {
    return static_cast<ProceduralValueKind>(value.index());
}

inline constexpr std::size_t max_procedural_parameters = 16;
inline constexpr std::size_t max_procedural_shader_bytes = 128;

// Values keyed by the case-sensitive field names in the shader's declaration.
using NamedShaderParameters = std::map<std::string, ProceduralValue, std::less<>>;

inline constexpr std::size_t max_shader_parameter_keyframes = 64;

struct ShaderParameterKeyframe {
    float time = 0; // Host seconds from the same origin as PaintInput::host_time.
    ProceduralValue value;
    bool operator==(const ShaderParameterKeyframe&) const = default;
};

// Two to 64 keys starting at zero with strictly increasing times. Each key has the kind of its
// named parameter (number, point or color). Easing applies to each interval. A repeating track
// wraps at the last key's time; otherwise it holds the last value.
struct ShaderParameterTrack {
    std::vector<ShaderParameterKeyframe> keyframes;
    Easing easing = Easing::linear;
    bool repeat = false;
    bool operator==(const ShaderParameterTrack&) const = default;
};

using ShaderParameterAnimation = std::map<std::string, ShaderParameterTrack, std::less<>>;

// Requests a backend-registered procedural fill inside the existing background shape. `shader` is a
// logical identity (printable ASCII, no spaces); backends own compilation and pipelines. Time is in
// seconds and Kumihimo reads no clock. In a style, `time` is the phase at host time 0 and `time_rate`
// the shader seconds per host second (0 is static); paint evaluates `time + time_rate * host_time`
// into the draw command, whose `time` is what backends use and whose rate only marks it as moving.
// Opacity scales shader alpha. Texture parameters borrow host images exactly as DrawImage does: the
// host binds them before submission and keeps them alive until the frame retires.
struct ProceduralFill {
    std::string shader;
    std::vector<ProceduralValue> parameters;
    float time = 0;
    float opacity = 1;
    float time_rate = 0;
    // When present, supplies all parameters by name and requires an empty positional vector.
    std::optional<NamedShaderParameters> named_parameters = std::nullopt;
    // Paint evaluates these tracks into named_parameters. Draw commands carry only sampled values.
    ShaderParameterAnimation parameter_animation{};
    bool operator==(const ProceduralFill&) const = default;
};

} // namespace kumihimo
