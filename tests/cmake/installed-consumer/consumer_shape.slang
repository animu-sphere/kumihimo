// Installed-consumer fixture: a circle compiled against the installed shader ABI.
#include "shape.slang"

struct ConsumerShape : ICustomShape {
    struct Parameters {
        ProceduralNumber inset;
    };
    static float signedDistance(ShapeInput input, Parameters parameters) {
        float radius = min(input.size.x, input.size.y) * 0.5 - parameters.inset.value;
        return length(input.position - input.size * 0.5) - radius;
    }
};
KUMIHIMO_CUSTOM_SHAPE(ConsumerShape)
