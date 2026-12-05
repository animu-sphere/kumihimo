// Hot reload smoke variant of the aurora backdrop: one flat tint. Its manifest declares a parameter the menu
// supplies no value for, so the reloaded request takes the tint's editor default.
#include "procedural.slang"

struct FlatAurora : IProceduralFill {
    struct Parameters {
        ProceduralColor tint;
    };
    static float4 shade(ProceduralInput input, Parameters parameters) {
        return float4(parameters.tint.value.rgb, 1);
    }
};
KUMIHIMO_PROCEDURAL_FILL(FlatAurora)
