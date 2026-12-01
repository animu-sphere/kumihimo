// Kumihimo shaped fill ABI: one sdf-v1 custom shape (shape.slang) painted with one fill-v1 or
// fill-texture-v1 procedural fill (procedural.slang) in one pass. Neither source changes: the build step
// kumihimo_add_shaped_fill generates a module that includes this file, then the shape source, then the
// fill source, and expands KUMIHIMO_SHAPED_FILL once to define the fragment entry point
// `shapedFillMain`. The two sources therefore share one module, and their own top-level names must
// differ.
//
// Coverage is the shape's (hard pixel center or the fixed 4x4 grid, never outside [0, size)); color is
// the fill's at the reconstructed pixel center, clamped to [0, 1]; coverage and ProceduralFill::opacity
// scale alpha once before the ordinary source-over blend. Each source receives its own time and
// Parameters struct.
#pragma once

// The ABI macros name the two types instead of defining their entry points.
#define KUMIHIMO_CUSTOM_SHAPE(SHAPE) typealias KumihimoShapedFillShape = SHAPE;
#define KUMIHIMO_PROCEDURAL_FILL(FILL) typealias KumihimoShapedFillFill = FILL;
#include "shape.slang"
#include "procedural.slang"

float4 shapedFillFragment<S : ICustomShape, F : IProceduralFill>(VertexOutput vertex) {
    // params.x holds the shape's (time, parameter count) slot; widths holds the fill's parameter base and
    // count, time and opacity as for procedural fills.
    float coverage = shapeCoverage<S>(vertex, uint(vertex.params.x));
    if (coverage == 0) discard;
    return proceduralShade<F>(vertex, pixelLocal(vertex, float2(0, 0)), coverage);
}

// Reflection anchors for the two parameter manifests, removed from the artifact like
// KUMIHIMO_PARAMETER_DECLARATION's.
#define KUMIHIMO_SHAPED_FILL                                                                            \
    uniform KumihimoShapedFillShape.Parameters kumihimoShapeParameterDeclaration;                     \
    uniform KumihimoShapedFillFill.Parameters kumihimoFillParameterDeclaration;                       \
    [shader("fragment")] float4 shapedFillMain(VertexOutput input) : SV_Target {                       \
        return shapedFillFragment<KumihimoShapedFillShape, KumihimoShapedFillFill>(input);             \
    }
