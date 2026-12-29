#include "layer_effect.slang"
#include "shared/wave.slang"
import "shared/falloff";

struct SwayEffect : ILayerEffect {
    struct Parameters {
        ProceduralNumber sway;
    };
    static float4 apply(EffectInput input, LayerPixels layer, Parameters parameters) {
        float shift = sharedWave(input.position.y + input.time) * sharedFalloff(input.position.y / input.size.y);
        return layer.at(input.position + float2(shift * parameters.sway.value, 0));
    }
};
KUMIHIMO_LAYER_EFFECT(SwayEffect)
