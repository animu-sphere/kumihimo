// Owner fixture, profile fill-texture-v1: samples `image`, or `other` with `second` nonzero, at the fill's
// normalized position times `scale` plus `offset`. `with` is a ProceduralSampler's value; -1 takes the
// sampler the host bound.
#include "procedural.slang"

struct SamplerFill : IProceduralFill {
    struct Parameters {
        ProceduralTexture image;
        ProceduralTexture other;
        ProceduralNumber second;
        ProceduralNumber with;
        ProceduralPoint scale;
        ProceduralPoint offset;
    };
    static float4 shade(ProceduralInput input, Parameters parameters) {
        float2 uv = input.position / input.size * parameters.scale.value + parameters.offset.value;
        ProceduralTexture texture = parameters.image;
        if (parameters.second.value != 0) texture = parameters.other;
        if (parameters.with.value == 0) return texture.sample(uv, ProceduralSampler.nearestClamp);
        if (parameters.with.value == 1) return texture.sample(uv, ProceduralSampler.nearestRepeat);
        if (parameters.with.value == 2) return texture.sample(uv, ProceduralSampler.linearClamp);
        if (parameters.with.value == 3) return texture.sample(uv, ProceduralSampler.linearRepeat);
        return texture.sample(uv);
    }
};
KUMIHIMO_PROCEDURAL_FILL(SamplerFill)
