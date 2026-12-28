// Kumihimo procedural fill ABI, profiles fill-v1 and fill-texture-v1: one background fill, one pass and
// typed uniforms. A fill module includes this file, implements IProceduralFill with its `Parameters`
// struct (see parameters.slang) and expands KUMIHIMO_PROCEDURAL_FILL once to define the fragment entry
// point `proceduralMain`. A fill whose Parameters declare no ProceduralTexture field is fill-v1 and has
// no image, sampler or storage access; one to three ProceduralTexture fields make it fill-texture-v1,
// which samples those host-bound images and nothing else, with each image's own sampler or a ProceduralSampler.
//
// Coordinates: `position` is the pixel center in the fill box's local logical units, [0, size),
// before the current transform; ellipse/antialiased fills sample with the built-in 4x4 coverage.
// Colors: return linear-light RGB with straight alpha; results are clamped to [0, 1], then alpha is
// multiplied by coverage and ProceduralFill::opacity and blended source-over like solid fills. A shaped
// fill (shaped_fill.slang) takes its coverage from a custom shape instead.
#pragma once
#include "parameters.slang"

struct ProceduralInput {
    float2 position;
    float2 size;
    float deviceScale; // Physical pixels per logical unit.
    float time;        // Host-supplied seconds from ProceduralFill::time; no clock is read.
};

interface IProceduralFill {
    associatedtype Parameters; // Fields of ProceduralNumber, ProceduralPoint, ProceduralColor or ProceduralTexture.
    static float4 shade(ProceduralInput input, Parameters parameters);
};

// fill-texture-v1: the k-th texture parameter is bound at set 0, 2 or 3 (set 1 holds fill data). The
// renderer binds every set, repeating the first texture for absent ones, because sample() reaches all
// three. fill-v1 artifacts never call sample(), so the compiler removes these declarations.
[[vk::binding(0, 0)]] Texture2D<float4> kumihimoTexture0;
[[vk::binding(1, 0)]] SamplerState kumihimoSampler0;
[[vk::binding(0, 2)]] Texture2D<float4> kumihimoTexture1;
[[vk::binding(1, 2)]] SamplerState kumihimoSampler1;
[[vk::binding(0, 3)]] Texture2D<float4> kumihimoTexture2;
[[vk::binding(1, 3)]] SamplerState kumihimoSampler2;
// The renderer's own samplers, one per ProceduralSampler in its order, beside the fill data.
[[vk::binding(1, 1)]] SamplerState kumihimoNearestClamp;
[[vk::binding(2, 1)]] SamplerState kumihimoNearestRepeat;
[[vk::binding(3, 1)]] SamplerState kumihimoLinearClamp;
[[vk::binding(4, 1)]] SamplerState kumihimoLinearRepeat;

// How sample(uv, ...) filters texels and what it reads outside [0, 1]: `clamp` continues the image's edge
// texels, `repeat` tiles the image. Both axes agree.
enum ProceduralSampler { nearestClamp, nearestRepeat, linearClamp, linearRepeat };

// One host image, requested by an ImageHandle parameter. Its slot holds the texture's binding number
// (0-2, in parameter order) and 1 when the image is bound with premultiplied alpha.
struct ProceduralTexture {
    float index;
    float premultiplied;
    float2 reserved; // Zero.
    // Level 0 of the image at normalized coordinates `uv`, filtered and addressed by the host's sampler:
    // RGB as the view decodes it (linear light for an sRGB view) with straight alpha. Premultiplied
    // images are filtered premultiplied, then divided by alpha; transparent texels read zero RGB.
    float4 sample(float2 uv) {
        uint i = uint(index);
        if (i == 0) return straight(kumihimoTexture0.SampleLevel(kumihimoSampler0, uv, 0));
        if (i == 1) return straight(kumihimoTexture1.SampleLevel(kumihimoSampler1, uv, 0));
        return straight(kumihimoTexture2.SampleLevel(kumihimoSampler2, uv, 0));
    }
    // The same with the sampler the fill names, whatever the host bound the image with.
    float4 sample(float2 uv, ProceduralSampler with) {
        if (with == ProceduralSampler.nearestClamp) return filtered(kumihimoNearestClamp, uv);
        if (with == ProceduralSampler.nearestRepeat) return filtered(kumihimoNearestRepeat, uv);
        if (with == ProceduralSampler.linearClamp) return filtered(kumihimoLinearClamp, uv);
        return filtered(kumihimoLinearRepeat, uv);
    }
    // Level-0 width and height in texels.
    float2 size() {
        uint i = uint(index), width, height;
        if (i == 0) kumihimoTexture0.GetDimensions(width, height);
        else if (i == 1) kumihimoTexture1.GetDimensions(width, height);
        else kumihimoTexture2.GetDimensions(width, height);
        return float2(width, height);
    }
    // Used by sample().
    float4 filtered(SamplerState with, float2 uv) {
        uint i = uint(index);
        if (i == 0) return straight(kumihimoTexture0.SampleLevel(with, uv, 0));
        if (i == 1) return straight(kumihimoTexture1.SampleLevel(with, uv, 0));
        return straight(kumihimoTexture2.SampleLevel(with, uv, 0));
    }
    float4 straight(float4 color) {
        if (premultiplied != 0) color.rgb = color.a > 0 ? color.rgb / color.a : float3(0);
        return color;
    }
};

// Fill F at the local pixel center `position`, its alpha scaled by `coverage` and the opacity. Slots
// widths.xy hold the parameter base and count, widths.z the time and widths.w the opacity.
float4 proceduralShade<F : IProceduralFill>(VertexOutput vertex, float2 position, float coverage) {
    ProceduralInput input;
    input.position = position;
    input.size = vertex.rect.zw;
    input.deviceScale = vertex.transform0.w;
    input.time = vertex.widths.z;
    let parameters = kumihimoLoadParameters<F.Parameters>(uint(vertex.widths.x), uint(vertex.widths.y));
    float4 color = saturate(F.shade(input, parameters));
    return float4(color.rgb, color.a * coverage * vertex.widths.w);
}

float4 proceduralFragment<F : IProceduralFill>(VertexOutput vertex) {
    float coverage = fillCoverage(vertex);
    return proceduralShade<F>(vertex, vertex.local, coverage);
}

// shaped_fill.slang defines this macro first, so that it names the fill type instead.
#ifndef KUMIHIMO_PROCEDURAL_FILL
#define KUMIHIMO_PROCEDURAL_FILL(FILL)                                                                  \
    KUMIHIMO_PARAMETER_DECLARATION(FILL.Parameters)                                                     \
    [shader("fragment")] float4 proceduralMain(VertexOutput input) : SV_Target {                       \
        return proceduralFragment<FILL>(input);                                                        \
    }
#endif
