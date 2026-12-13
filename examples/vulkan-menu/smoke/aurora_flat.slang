// Hot reload smoke variant of the aurora backdrop: it declares the aurora's parameters, so the menu's view still
// gives it the same values, but paints the whole fill with `bottom`.
#include "procedural.slang"

struct FlatAurora : IProceduralFill {
    struct Parameters {
        ProceduralColor top;
        ProceduralColor bottom;
        ProceduralColor glow;
        ProceduralNumber cycles;
        ProceduralPoint band;
    };
    static float4 shade(ProceduralInput input, Parameters parameters) {
        return float4(parameters.bottom.value.rgb, 1);
    }
};
KUMIHIMO_PROCEDURAL_FILL(FlatAurora)
