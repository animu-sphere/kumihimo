#include "shape.slang"
#include "shared/wave.slang"
import "shared/falloff";

struct PetalShape : ICustomShape {
    struct Parameters {
        ProceduralNumber lobes;
    };
    static float signedDistance(ShapeInput input, Parameters parameters) {
        float2 offset = input.position - input.size * 0.5;
        float rim = sharedWave(parameters.lobes.value * atan2(offset.y, offset.x)) * sharedFalloff(input.time);
        return length(offset) - rim * min(input.size.x, input.size.y) * 0.5;
    }
};
KUMIHIMO_CUSTOM_SHAPE(PetalShape)
