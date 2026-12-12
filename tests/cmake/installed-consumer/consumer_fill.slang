// Installed-consumer fixture: a fill compiled against the installed shader ABI.
#include "procedural.slang"

struct ConsumerFill : IProceduralFill {
    struct Parameters {
        ProceduralNumber alpha;
    };
    static float4 shade(ProceduralInput input, Parameters parameters) { return float4(1, 1, 1, parameters.alpha.value); }
};
KUMIHIMO_PROCEDURAL_FILL(ConsumerFill)
