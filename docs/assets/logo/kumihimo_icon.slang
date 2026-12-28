// The kumihimo mark: three equal round-ended loops, 60 degrees apart, woven
// as Borromean rings: no two are linked, yet the three cannot come apart. Units: the mark spans [-1, 1] horizontally.

struct Params
{
    uint size;       // output width and height in pixels
    uint tile;       // 0: transparent background, 1: dark rounded tile
    float extent;    // half-width of the image in mark units (margin)
    float halfWidth; // half the cord thickness
    float gap;       // clearance cut around a cord that passes over
};

ConstantBuffer<Params> params;
RWStructuredBuffer<uint> pixels; // RGBA8, straight alpha, sRGB

static const float PI = 3.14159265;
static const float OUTER = 1.0;     // outer end of each cord loop
static const float MINOR = 0.36;   // half the loop's centre-line width

float2 rotate(float2 p, float a)
{
    float s = sin(a), c = cos(a);
    return float2(c * p.x + s * p.y, c * p.y - s * p.x);
}

// Distance to the centre line of a loop: two straight sides, two half circles.
float loopDistance(float2 p)
{
    p.x = max(abs(p.x) - (OUTER - params.halfWidth - MINOR), 0.0);
    return abs(length(p) - MINOR);
}

float markDistance(float2 p)
{
    float d[3];
    for (int i = 0; i < 3; ++i)
        d[i] = loopDistance(rotate(p, float(i) * PI / 3.0)) - params.halfWidth;

    // Loop i lies over loop i+1 everywhere, cyclically: Borromean rings. Followed
    // along any loop, this makes the crossings alternate strictly over and under.
    float mark = 1e6;
    for (int i = 0; i < 3; ++i)
        mark = min(mark, max(d[i], params.gap - d[(i + 2) % 3]));
    return mark;
}

float roundedBox(float2 p, float halfSize, float radius)
{
    float2 q = abs(p) - halfSize + radius;
    return length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - radius;
}

uint pack(float4 c)
{
    uint4 v = uint4(saturate(c) * 255.0 + 0.5);
    return v.x | (v.y << 8) | (v.z << 16) | (v.w << 24);
}

[shader("compute")]
[numthreads(8, 8, 1)]
void renderIcon(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= params.size || id.y >= params.size)
        return;
    float pixel = 2.0 * params.extent / float(params.size);
    float2 p = (float2(id.xy) + 0.5) * pixel - params.extent;

    float coverage = saturate(0.5 - markDistance(p) / pixel);
    float t = saturate(0.5 + 0.36 * p.x + 0.42 * p.y);
    float3 color = lerp(float3(0.698, 0.624, 1.0), float3(0.451, 0.400, 0.941), t);

    float4 result = float4(color, coverage);
    if (params.tile != 0)
    {
        float edge = roundedBox(p, params.extent, params.extent * 0.44);
        float3 back = lerp(float3(0.133, 0.137, 0.192), float3(0.067, 0.075, 0.106),
                           saturate(0.5 + 0.5 * p.y / params.extent));
        result = float4(lerp(back, color, coverage), saturate(0.5 - edge / pixel));
    }
    pixels[id.y * params.size + id.x] = pack(result);
}
