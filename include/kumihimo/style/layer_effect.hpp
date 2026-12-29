#pragma once

#include <kumihimo/style/procedural_fill.hpp>
#include <optional>
#include <string>
#include <vector>

namespace kumihimo {

inline constexpr float max_layer_effect_reach = 256;

// Requests a backend-registered shader (profile effect-v1) that redraws a box with its descendants, painted as one
// layer. `shader` is a logical identity with the same rules as ProceduralFill::shader; backends own compilation and
// pipelines. The shader's inputs are the layer's pixels and the typed parameters, which are ProceduralFill's other than
// textures. It reads and draws one region: the border box widened by `reach` on every side, in the box's logical units
// before its transform, as the device pixels its bounds touch inside the clip around the layer. What the layer painted
// outside that region is not drawn, so give room for shadows, outlines and overflowing descendants. A backend without
// the shader composes the layer as it was painted, as the declared fallback. `time` and `time_rate` follow
// ProceduralFill's host-time rules.
struct LayerEffect {
    std::string shader;
    std::vector<ProceduralValue> parameters;
    float time = 0;
    float time_rate = 0;
    float reach = 0; // In [0, 256].
    // When present, supplies all parameters by name and requires an empty positional vector.
    std::optional<NamedShaderParameters> named_parameters = std::nullopt;
    ShaderParameterAnimation parameter_animation{}; // Same host-time tracks as ProceduralFill.
    bool operator==(const LayerEffect&) const = default;
};

} // namespace kumihimo
