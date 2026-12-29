// Owner fixture: encodes the ABI inputs, opaque unless a parameter says otherwise. `what` selects the position over 64
// logical units from 16 before the box and the fraction of the time; the size over 64 units and the scale over 4;
// the reach over 64 units and `point`; or `color`, which is straight here, as a result the renderer must clamp.
#include "layer_effect.slang"

struct ProbeEffect : ILayerEffect {
    struct Parameters {
        ProceduralNumber what;
        ProceduralPoint point;
        ProceduralColor color;
    };
    static float4 apply(EffectInput input, LayerPixels layer, Parameters parameters) {
        float what = parameters.what.value;
        if (what == 0) return float4((input.position + 16) / 64, frac(input.time), 1);
        if (what == 1) return float4(input.size / 64, input.deviceScale / 4, 1);
        if (what == 2) return float4(input.reach / 64, parameters.point.value, 1);
        return parameters.color.value;
    }
};
KUMIHIMO_LAYER_EFFECT(ProbeEffect)
