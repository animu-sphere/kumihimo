#include "procedural.slang"

struct AloneFill : IProceduralFill {
    struct Parameters {};
    static float4 shade(ProceduralInput input, Parameters parameters) { return float4(1, 1, 1, 1); }
};
KUMIHIMO_PROCEDURAL_FILL(AloneFill)
