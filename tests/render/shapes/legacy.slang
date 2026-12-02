// A fill-only sdf-v1 artifact using the fragment entry point and header from before SDF effects.
#include "parameters.slang"

struct Parameters {};
KUMIHIMO_PARAMETER_DECLARATION(Parameters)

[shader("fragment")] float4 shapeMain(VertexOutput vertex) : SV_Target {
    uint base = uint(vertex.widths.z);
    float time = kumihimoFillData[base].x;
    float2 local = pixelLocal(vertex, float2(0));
    if (any(local < 0) || any(local >= vertex.rect.zw) || local.x > time) discard;
    return vertex.color;
}
