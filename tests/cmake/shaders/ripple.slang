#include "procedural.slang"
#include "shared/wave.slang"
import "shared/falloff";

struct RippleFill : IProceduralFill {
    struct Parameters {
        ProceduralColor color;
    };
    static float4 shade(ProceduralInput input, Parameters parameters) {
        float distance = length(input.position / input.size - 0.5);
        return parameters.color.value * sharedWave(distance + input.time) * sharedFalloff(distance);
    }
};
KUMIHIMO_PROCEDURAL_FILL(RippleFill)
