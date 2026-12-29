// A failing readout, profile effect-v1: bands of `band` units shift sideways by up to `amount`, each at its own moment.
// The window's smoke evaluates the same shifts independently; keep them in sync.
#include "layer_effect.slang"

struct InterferenceEffect : ILayerEffect {
    struct Parameters {
        ProceduralNumber amount;
        ProceduralNumber band;
    };
    static float4 apply(EffectInput input, LayerPixels layer, Parameters parameters) {
        float row = floor(input.position.y / parameters.band.value);
        float shift = parameters.amount.value * sin(row * 2.4 + input.time * 9);
        return layer.at(input.position + float2(shift, 0));
    }
};
KUMIHIMO_LAYER_EFFECT(InterferenceEffect)
