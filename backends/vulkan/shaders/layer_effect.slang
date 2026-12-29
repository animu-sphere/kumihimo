// Kumihimo layer effect ABI, profile effect-v1: one pass that redraws a box with its descendants, painted as one
// layer. An effect module includes this file, implements ILayerEffect with its `Parameters` struct (see
// parameters.slang; no ProceduralTexture) and expands KUMIHIMO_LAYER_EFFECT once to define the fragment entry point
// `layerEffectMain`. Its inputs are the layer's pixels and its parameters; it binds no sampler or storage image.
//
// Coordinates: `position` is the pixel center in the box's local logical units, [0, size) inside its border box,
// before the box's transform and the ones around it. The effect draws the device pixels that the bounds of the box
// widened by `reach` touch, so positions also lie up to `reach` past the box, and further where it is turned.
// Colors: linear light with premultiplied alpha, in and out. The result's alpha is clamped to [0, 1] and its RGB to
// [0, alpha]. The element's color matrix, clip, mask and opacity then apply to it.
#pragma once
#include "parameters.slang"

struct EffectInput {
    float2 position;
    float2 size;
    float deviceScale; // Physical pixels per logical unit.
    float time;        // Host-supplied seconds from LayerEffect::time; no clock is read.
    float reach;       // LayerEffect::reach, in logical units.
};

// The renderer binds the layer's pixels here, on the target's pixel grid.
[[vk::binding(0, 0)]] Texture2D<float4> kumihimoLayer;

// What the box and its descendants painted, after the element's own blur.
struct LayerPixels {
    float2 position; // The pixel being drawn, in local units,
    float2 center;   // and in device pixels.
    uint base;       // Fill-data slots of the layer; see layerEffectFragment.

    // The color at a local position, linear light with premultiplied alpha, filtered between pixel centers. At
    // `input.position` it is that pixel's own color, unchanged. Past the clip around the layer the nearest pixel
    // inside it repeats; outside the effect's region the layer is transparent.
    float4 at(float2 local) {
        float4 forward = kumihimoFillData[base + 2], clip = kumihimoFillData[base + 3];
        float2 step = local - position;
        float2 p = center + float2(forward.x * step.x + forward.z * step.y, forward.y * step.x + forward.w * step.y);
        // Every pixel past the clip reads the same one, so positions stay small enough for whole numbers.
        p = clamp(p, clip.xy - 1, clip.zw + 1) - .5;
        float2 first = floor(p), share = p - first;
        int2 at = int2(first);
        return lerp(lerp(pixel(at), pixel(at + int2(1, 0)), share.x),
                    lerp(pixel(at + int2(0, 1)), pixel(at + int2(1, 1)), share.x), share.y);
    }
    // Used by at().
    float4 pixel(int2 p) {
        int4 clip = int4(kumihimoFillData[base + 3]), held = int4(kumihimoFillData[base + 4]);
        p = clamp(p, clip.xy, clip.zw - 1);
        return all(p >= held.xy) && all(p < held.zw) ? kumihimoLayer.Load(int3(p, 0)) : float4(0);
    }
};

interface ILayerEffect {
    associatedtype Parameters; // Fields of ProceduralNumber, ProceduralPoint or ProceduralColor.
    static float4 apply(EffectInput input, LayerPixels layer, Parameters parameters);
};

// params.x addresses the layer's slots: the device-pixel-to-local mapping (a, b, c, d), its translation and the box's
// size, the local-to-device-pixel directions (a, b, c, d), then the clip's and the held pixels' rectangles. Outside the
// latter the surface holds nothing of the layer. widths hold the parameter base and count, the time and the reach.
float4 layerEffectFragment<E : ILayerEffect>(VertexOutput vertex) {
    uint base = uint(vertex.params.x);
    float2 center = vertex.position.xy;
    float4 m = kumihimoFillData[base], t = kumihimoFillData[base + 1];
    EffectInput input;
    input.position = float2(dot(m.xz, center) + t.x, dot(m.yw, center) + t.y);
    input.size = t.zw;
    input.deviceScale = vertex.transform0.w;
    input.time = vertex.widths.z;
    input.reach = vertex.widths.w;
    LayerPixels layer;
    layer.position = input.position;
    layer.center = center;
    layer.base = base;
    let parameters = kumihimoLoadParameters<E.Parameters>(uint(vertex.widths.x), uint(vertex.widths.y));
    float4 color = saturate(E.apply(input, layer, parameters));
    return float4(min(color.rgb, color.a), color.a);
}

#define KUMIHIMO_LAYER_EFFECT(EFFECT)                                                                   \
    KUMIHIMO_PARAMETER_DECLARATION(EFFECT.Parameters)                                                   \
    [shader("fragment")] float4 layerEffectMain(VertexOutput input) : SV_Target {                      \
        return layerEffectFragment<EFFECT>(input);                                                     \
    }
