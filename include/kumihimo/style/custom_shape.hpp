#pragma once

#include <kumihimo/style/procedural_fill.hpp>
#include <cstddef>
#include <optional>
#include <string>
#include <vector>

namespace kumihimo {

inline constexpr std::size_t max_custom_shape_parameters = 16;

struct SdfStroke {
    float width = 0; // Full width, centered on the contour, in local logical units.
    Color color{};
    bool operator==(const SdfStroke&) const = default;
};

struct SdfGlow {
    float radius = 0; // Outer extent in local logical units, measured from the contour.
    Color color{};
    bool operator==(const SdfGlow&) const = default;
};

// Requests a backend-registered signed-distance shape (profile sdf-v1) in place of the built-in
// background shape. `shader` is a logical identity with the same rules as ProceduralFill::shader;
// backends own compilation and pipelines. The shader returns a signed distance in local logical
// units: zero or negative is inside. Coverage stays within the fill box and uses its hard or
// opt-in 4x4 sampling, painted with the fill's color or gradient, or with a ProceduralFill requested
// alongside it. A backend without the shader draws the built-in `shape` and `corner_radius` instead,
// as the declared fallback. Parameters use ProceduralFill's typed slots other than textures; `time`
// and `time_rate` follow ProceduralFill's host-time rules. Stroke and glow are optional and require
// useful signed-distance magnitudes around the contour, including outside the box. Backends without
// the shape omit its effects.
struct CustomShape {
    std::string shader;
    std::vector<ProceduralValue> parameters;
    float time = 0;
    float time_rate = 0;
    std::optional<SdfStroke> stroke = std::nullopt;
    std::optional<SdfGlow> glow = std::nullopt;
    // When present, supplies all parameters by name and requires an empty positional vector.
    std::optional<NamedShaderParameters> named_parameters = std::nullopt;
    ShaderParameterAnimation parameter_animation{}; // Same host-time tracks as ProceduralFill.
    bool operator==(const CustomShape&) const = default;
};

} // namespace kumihimo
