// Kumihimo custom shape ABI, profile sdf-v1: one signed-distance background shape, one pass, typed
// uniforms, no texture or storage-image access. A shape module includes this file, implements
// ICustomShape with its `Parameters` struct (see parameters.slang) and expands KUMIHIMO_CUSTOM_SHAPE
// once to define the fragment entry point `shapeEffectsMain`.
//
// Coordinates: `position` is a sample point in the fill box's local logical units, before the
// current transform. signedDistance returns a distance in the same units; zero or negative is
// inside, and NaN is outside. Hard fills test the pixel center, antialiased fills the fixed 4x4
// grid. Fill uses only the sign inside the half-open box [0, size). An optional stroke and outer glow
// sample magnitudes in the box expanded by the larger effect extent.
// Paint: the command's solid color or gradient at the pixel center, as for built-in fills; coverage
// scales alpha once before the ordinary source-over blend. A shaped fill (shaped_fill.slang) paints the
// same coverage with a procedural fill instead.
#pragma once
#include "parameters.slang"

struct ShapeInput {
    float2 position;
    float2 size;
    float deviceScale; // Physical pixels per logical unit.
    float time;        // Host-supplied seconds from CustomShape::time; no clock is read.
};

interface ICustomShape {
    associatedtype Parameters; // Fields of ProceduralNumber, ProceduralPoint or ProceduralColor.
    static float signedDistance(ShapeInput input, Parameters parameters);
};

struct ShapeSamples {
    float3 weights; // Fill coverage, stroke alpha, glow alpha, accounting for stroke occlusion.
    float3 strokeRgb;
    float3 glowRgb;

    float4 compose(float4 fill) {
        float fillAlpha = fill.a * weights.x;
        if (weights.y == 0 && weights.z == 0) return float4(fill.rgb, fillAlpha);
        float3 premultiplied = fill.rgb * fillAlpha + strokeRgb * weights.y + glowRgb * weights.z;
        float alpha = fillAlpha + weights.y + weights.z;
        return float4(premultiplied / alpha, alpha);
    }
};

float3 shapeSample<S : ICustomShape>(ShapeInput input, S.Parameters parameters, float2 local,
                                     float2 extents, float2 alphas) {
    float outset = max(extents.x, extents.y);
    bool inBox = all(local >= 0) && all(local < input.size);
    if (!inBox && (outset == 0 || any(local < -outset) || any(local > input.size + outset))) return float3(0);
    input.position = local;
    float distance = S.signedDistance(input, parameters);
    float stroke = extents.x > 0 && abs(distance) <= extents.x ? alphas.x : 0;
    float glow = distance > 0 && distance < extents.y ? alphas.y * (1 - distance / extents.y) : 0;
    return float3(inBox && distance <= 0 ? 1 - stroke : 0, stroke, glow * (1 - stroke));
}

// Slot `base` holds (time, parameter count, stroke half-width, glow radius). The parameters follow
// it, then two color slots when either effect extent is positive.
ShapeSamples shapeSamples<S : ICustomShape>(VertexOutput vertex, uint base) {
    float4 header = kumihimoFillData[base];
    ShapeInput input;
    input.position = float2(0);
    input.size = vertex.rect.zw;
    input.deviceScale = vertex.transform0.w;
    input.time = header.x;
    let parameters = kumihimoLoadParameters<S.Parameters>(base + 1, uint(header.y));
    float4 stroke = float4(0), glow = float4(0);
    if (any(header.zw > 0)) {
        uint effects = base + 1 + uint(header.y);
        stroke = kumihimoFillData[effects];
        glow = kumihimoFillData[effects + 1];
    }
    float2 alphas = float2(stroke.a, glow.a);
    float3 weights = float3(0);
    if ((uint(vertex.transform1.w) & 2u) != 0) {
        for (int y = 0; y < 4; ++y)
            for (int x = 0; x < 4; ++x)
                weights += shapeSample<S>(input, parameters, pixelLocal(vertex, (float2(x, y) + .5) / 4 - .5),
                                          header.zw, alphas);
        weights /= 16;
    } else {
        weights = shapeSample<S>(input, parameters, pixelLocal(vertex, float2(0, 0)), header.zw, alphas);
    }
    return ShapeSamples(weights, stroke.rgb, glow.rgb);
}

float4 shapeFragment<S : ICustomShape>(VertexOutput vertex) {
    ShapeSamples samples = shapeSamples<S>(vertex, uint(vertex.widths.z));
    if (all(samples.weights == 0)) discard;
    // params.x: 0 solid color, 1 linear, 2 radial or 3 conic gradient stops at widths.xy.
    float4 color = vertex.color;
    if (samples.weights.x > 0 && vertex.params.x != 0) {
        float4 premultiplied = gradientColor(pixelLocal(vertex, float2(0, 0)), vertex.rect.zw, vertex.source,
                                             uint(vertex.params.x), uint(vertex.widths.x), uint(vertex.widths.y),
                                             pixelSteps(vertex));
        color = float4(premultiplied.a > 0 ? premultiplied.rgb / premultiplied.a : float3(0, 0, 0), premultiplied.a);
    }
    return samples.compose(color);
}

// shaped_fill.slang defines this macro first, so that it names the shape type instead.
#ifndef KUMIHIMO_CUSTOM_SHAPE
#define KUMIHIMO_CUSTOM_SHAPE(SHAPE)                                                                    \
    KUMIHIMO_PARAMETER_DECLARATION(SHAPE.Parameters)                                                    \
    [shader("fragment")] float4 shapeEffectsMain(VertexOutput input) : SV_Target {                     \
        return shapeFragment<SHAPE>(input);                                                            \
    }
#endif
