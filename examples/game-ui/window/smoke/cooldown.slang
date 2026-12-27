// What the window's hot reload smoke replaces the cooldown with: the same parameters, painted as `hand` everywhere.
#include "procedural.slang"

struct FlatCooldown : IProceduralFill {
    struct Parameters {
        ProceduralNumber left;
        ProceduralColor shade;
        ProceduralColor hand;
    };
    static float4 shade(ProceduralInput input, Parameters parameters) {
        return parameters.hand.value;
    }
};
KUMIHIMO_PROCEDURAL_FILL(FlatCooldown)
