// Owner fixture: moves the layer against `offset`, in logical units. Without an offset it is what the layer painted.
#include "layer_effect.slang"

struct ShiftEffect : ILayerEffect {
    struct Parameters {
        ProceduralPoint offset;
    };
    static float4 apply(EffectInput input, LayerPixels layer, Parameters parameters) {
        return layer.at(input.position + parameters.offset.value);
    }
};
KUMIHIMO_LAYER_EFFECT(ShiftEffect)
