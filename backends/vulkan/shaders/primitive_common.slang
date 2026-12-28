#pragma once
struct Primitive {
    float4 transform0; // a, c, tx, device scale
    float4 transform1; // b, d, ty, flags (1 ellipse, 2 smooth) plus four times one more than the fill-data record of the border drawn over a fill or inset shadow
    float4 rect;
    float4 color; // Linear RGB, straight alpha; or a border gradient's first stop record and stop count; or a stroke gradient's geometry record, which its stops follow, and stop count; or a path gradient's progress per pixel and at the tile's origin.
    float4 widths; // Border edges, bitmap rows, gradient color/stops, stroke width/dash/gap/phase, procedural parameter base/count/time/opacity, or path edge base/count/rule and gradient stop count.
    float4 source; // Image crop, bitmap rows, gradient, shadow parameters, stroke coverage fringe and gradient kind (0 none), or path tile origin and first gradient stop record.
    float4 params; // radius, custom-shape paint or shaped-fill shape slot, mode (0 fill, 1 border, 2 image, 3 placeholder, 4 premultiplied image, 5/6 linear, 7/8 radial, 9 outer/10 inset shadow, 11 stroke, 12 procedural, 13 custom shape, 14 shaped fill, 15 path tile, 16/17 conic, 18 linear, 19 radial, 20 conic border), framebuffer width, height
};
[[vk::push_constant]] ConstantBuffer<Primitive> primitive;
// Frame fill data: each gradient stop record is two slots (premultiplied linear-light color, then
// its offset in x; a path gradient's color is straight sRGB); procedural and custom-shape parameters occupy one slot per typed value (parameters.slang).
[[vk::binding(0, 1)]] StructuredBuffer<float4> kumihimoFillData;

struct VertexOutput {
    float4 position : SV_Position;
    float2 local : TEXCOORD0;
    nointerpolation float4 rect : TEXCOORD1;
    nointerpolation float4 color : TEXCOORD2;
    nointerpolation float4 widths : TEXCOORD3;
    nointerpolation float4 source : TEXCOORD4;
    nointerpolation float4 params : TEXCOORD5;
    nointerpolation float4 transform0 : TEXCOORD6;
    nointerpolation float4 transform1 : TEXCOORD7;
};
VertexOutput makeVertex(uint id, Primitive data) {
    const float2 corners[6] = {float2(0,0), float2(1,0), float2(0,1),
                               float2(0,1), float2(1,0), float2(1,1)};
    VertexOutput output;
    output.local = corners[id] * data.rect.zw;
    // An outer shadow reaches softness + spread + three Gaussian deviations (1.5 blur) past its caster.
    if (data.params.y == 9) {
        float reach = max(0, data.source.x + data.widths.y + 3 * data.widths.x);
        output.local = corners[id] * (data.rect.zw + 2 * reach) - reach;
    }
    if (data.params.y == 11)
        output.local = corners[id] * (data.rect.zw + 2 * data.source.xy) - data.source.xy;
    // Shape effects extend in local units; the pixel fringe is applied after that expansion.
    float outset = data.params.y == 13 ? data.widths.w : data.params.y == 14 ? data.source.x
                 : data.params.y == 9 ? max(0, data.widths.y) : 0; // Only a hard outer shadow is smooth.
    if ((uint(data.transform1.w) & 2u) != 0 || (outset > 0 && data.params.y != 9)) {
        float det = (data.transform0.x * data.transform1.y - data.transform0.y * data.transform1.x) * data.transform0.w;
        float2 fringe = float2(abs(data.transform1.y) + abs(data.transform0.y),
                               abs(data.transform1.x) + abs(data.transform0.x)) / abs(det) * .5;
        fringe += outset;
        output.local = corners[id] * (data.rect.zw + 2 * fringe) - fringe;
    }
    float2 p = output.local + data.rect.xy;
    float2 logical = float2(dot(data.transform0.xy, p) + data.transform0.z,
                            dot(data.transform1.xy, p) + data.transform1.z);
    output.position = float4(logical * data.transform0.w / data.params.zw * 2 - 1, 0, 1);
    output.rect = data.rect; output.color = data.color; output.widths = data.widths;
    output.source = data.source; output.params = data.params;
    output.transform0 = data.transform0; output.transform1 = data.transform1;
    return output;
}
bool roundedContains(float2 p, float2 size, float radius) {
    float r = min(radius, min(size.x, size.y) * 0.5);
    float2 q = abs(p - size * 0.5) - (size * 0.5 - r);
    float2 positive = max(q, 0);
    float m = max(positive.x, positive.y);
    float distance = m > 0 ? m * length(positive / m) : 0;
    return distance + min(max(q.x, q.y), 0) <= r;
}
bool fillContains(float2 p, float2 size, float radius, bool ellipse) {
    if (any(size == 0)) return false;
    return ellipse ? length(2 * (p / size) - 1) <= 1 : roundedContains(p, size, radius);
}
float2 pixelLocal(VertexOutput input, float2 offset) {
    float4 t0 = input.transform0, t1 = input.transform1;
    float det = t0.x * t1.y - t0.y * t1.x;
    float2 p = (input.position.xy + offset) / t0.w - float2(t0.z, t1.z);
    return float2(t1.y * p.x - t0.y * p.y, -t1.x * p.x + t0.x * p.y) / det - input.rect.xy;
}
// Gradient parameter at box-local position `local` in a box of `size`, for `kind` 1 linear, 2 radial or 3 conic:
// linear projection of the normalized position (source.xy, offset source.z), clamped to [0, 1]; radial
// distance (center fractions source.xy, inverse radii source.zw), clamped to [0, 1]; or clockwise turns
// from up around the center (fractions source.xy) less the start turn source.z, wrapped into [0, 1].
float gradientParameter(float2 local, float2 size, float4 source, uint kind) {
    float2 uv = local / size;
    if (kind == 3) {
        float2 d = local - source.xy * size;
        if (all(d == 0)) return 0;
        // SPIR-V leaves atan2(0, 0) undefined, hence the center case above.
        return frac(atan2(d.x, -d.y) * (0.5 / 3.14159265358979) - source.z);
    }
    // Clamping each distance component first preserves saturated length without overflow.
    return kind == 2 ? saturate(length(clamp((uv - source.xy) * source.zw, -1.0, 1.0)))
                     : saturate(dot(uv, source.xy) + source.z);
}
// The first of `count` stop records from `first` whose offset is past `t`, or the record after them.
uint stopAfter(uint first, uint count, float t) {
    uint low = first, high = first + count;
    while (low < high) {
        uint middle = low + (high - low) / 2;
        if (kumihimoFillData[2 * middle + 1].x <= t) low = middle + 1;
        else high = middle;
    }
    return low;
}
// Premultiplied color of those records at `t`, clamped at both ends; `low` is their stopAfter.
float4 stopColor(uint first, uint count, uint low, float t) {
    uint end = first + count;
    if (low == first) return kumihimoFillData[2 * first];
    if (low == end) return kumihimoFillData[2 * (end - 1)];
    float a = kumihimoFillData[2 * (low - 1) + 1].x, b = kumihimoFillData[2 * low + 1].x;
    return lerp(kumihimoFillData[2 * (low - 1)], kumihimoFillData[2 * low], (t - a) / (b - a));
}
float4 gradientStops(uint first, uint count, float t) {
    return stopColor(first, count, stopAfter(first, count, t), t);
}
// Whether the smooth fill's sample at this pixel offset lies inside the half-open box and its shape.
bool fillSample(VertexOutput input, float2 offset, bool ellipse) {
    float2 local = pixelLocal(input, offset);
    return all(local >= 0) && all(local < input.rect.zw) &&
           fillContains(local, input.rect.zw, input.params.x, ellipse);
}
// Whether a point of the box lies in the hole its border (top, right, bottom, left) leaves, or, with `reach`, whether
// every point that near does. A border that fills the box leaves none.
bool borderClears(float2 p, float2 size, float radius, float4 widths, float reach) {
    float2 inner = size - widths.wx - widths.yz;
    p -= widths.wx + reach;
    float r = max(0, radius - max(max(widths.x, widths.y), max(widths.z, widths.w)));
    if (reach > 0) r = max(0, min(r, min(inner.x, inner.y) * .5) - reach);
    inner -= 2 * reach;
    return all(inner > 0) && all(p >= 0) && all(p < inner) && roundedContains(p, inner, r);
}
// Whether the pixel lies wholly in the hole of its border: most of a border's box is that hole.
bool borderMisses(VertexOutput input, float4 widths) {
    float4 t0 = input.transform0, t1 = input.transform1;
    float reach = .501 * max(length(float2(t1.y - t0.y, t0.x - t1.x)), length(float2(t1.y + t0.y, t0.x + t1.x))) /
                  (abs(t0.x * t1.y - t0.y * t1.x) * t0.w);
    return borderClears(pixelLocal(input, float2(0,0)), input.rect.zw, input.params.x, widths, reach);
}
// How a local x (`x`) and a local y (`y`) change with one device pixel to the right and down.
struct PixelSteps { float2 x, y; };
PixelSteps pixelSteps(VertexOutput input) {
    float4 t0 = input.transform0, t1 = input.transform1;
    float k = 1 / ((t0.x * t1.y - t0.y * t1.x) * t0.w);
    PixelSteps steps;
    steps.x = float2(t1.y, -t0.y) * k;
    steps.y = float2(-t1.x, t0.x) * k;
    return steps;
}
// The shares of a pixel that edges and boxes cover, without samples: detail::edge_share and detail::box_share, which
// the CPU reference uses, say what each is exact for.
float edgeShare(float distance, float2 change) {
    float2 m = abs(change);
    float a = max(m.x, m.y), b = min(m.x, m.y), away = abs(distance), beyond = 0;
    if (away <= (a - b) * .5) beyond = .5 - away / a;
    else {
        float corner = (a + b) * .5 - away;
        // Dividing before multiplying keeps small steps out of the subnormal range.
        if (corner > 0) beyond = b > 0 ? saturate(corner / a * (corner / b) * .5) : 0;
    }
    return distance < 0 ? 1 - beyond : beyond;
}
// The share of the pixel beyond a ray at `turn` from a gradient's center, `d` from it: detail::ray_share.
float rayShare(float2 d, float turn, PixelSteps steps) {
    float angle = (turn - floor(turn + .5)) * (2 * 3.14159265358979);
    float2 u = float2(sin(angle), -cos(angle));
    return edgeShare(abs(d.y * u.x - d.x * u.y), u.x * steps.y - u.y * steps.x) *
           edgeShare(-dot(d, u), u.x * steps.x + u.y * steps.y);
}
// How far from the pixel's center, `d` from a gradient's, a ray can lie and still divide the pixel, at most: none does
// at the gradient's center itself, which has progress 0 and lies on no side of a ray.
float rayReach(float2 d, PixelSteps steps) {
    return all(d == 0) ? 0 : .5 * (length(float2(steps.x.x, steps.y.x)) + length(float2(steps.x.y, steps.y.y)));
}
// A sweep's premultiplied color at `local`, whose pixel takes the share of each side where the color jumps, at
// coincident stops and at the start: the CPU reference's smooth_rays says how.
float4 sweepColor(float2 local, float2 size, float4 source, uint first, uint count, PixelSteps steps) {
    float t = gradientParameter(local, size, source, 3);
    uint after = stopAfter(first, count, t), low = after - first;
    float4 color = stopColor(first, count, after, t);
    float2 d = local - source.xy * size;
    float reach = rayReach(d, steps), distance = length(d);
    for (int side = 0; side < 2; ++side) {
        bool ahead = side == 0;
        uint from = ahead ? min(low, count - 1) : max(low, 1u) - 1;
        float wrap = 0, share = .5;
        for (uint i = 0; i < count; ++i) {
            uint to = ahead ? (from + 1 == count ? 0 : from + 1) : (from == 0 ? count - 1 : from - 1);
            bool start = ahead ? to == 0 : from == 0;
            float offset = start ? (ahead ? 1 : 0) : kumihimoFillData[2 * (first + from) + 1].x;
            float away = ahead ? offset + wrap - t : t + wrap - offset;
            if ((ahead ? away > .5 : away >= .5) || distance * min(1, 4 * away) >= reach) break;
            if (start || kumihimoFillData[2 * (first + to) + 1].x == offset) {
                float4 jump = kumihimoFillData[2 * (first + to)] - kumihimoFillData[2 * (first + from)];
                if (any(jump != 0)) {
                    share = min(share, rayShare(d, offset + source.z, steps));
                    color += jump * share;
                }
            }
            if (start) wrap = 1;
            from = to;
        }
    }
    return color;
}
// The premultiplied color of a gradient of `kind` with `count` stop records from `first`, for the pixel centered at `local`.
float4 gradientColor(float2 local, float2 size, float4 source, uint kind, uint first, uint count, PixelSteps steps) {
    if (kind == 3) return sweepColor(local, size, source, first, count, steps);
    return gradientStops(first, count, gradientParameter(local, size, source, kind));
}
float boxShare(float2 p, float2 size, float radius, PixelSteps steps) {
    if (any(size <= 0)) return 0;
    float share = max(0, edgeShare(-p.x, steps.x) + edgeShare(p.x - size.x, steps.x) - 1) *
                  max(0, edgeShare(-p.y, steps.y) + edgeShare(p.y - size.y, steps.y) - 1);
    float r = min(radius, min(size.x, size.y) * .5);
    float2 center = p - size * .5, q = abs(center) - (size * .5 - r);
    if (share == 0 || r == 0 || any(q <= 0)) return share;
    float distance = length(q);
    float2 normal = q / distance * select(center < 0, -1, 1);
    float2 change = normal.x * steps.x + normal.y * steps.y;
    return lerp(share, min(share, edgeShare(distance - r, change)), saturate(r / length(change)));
}
// The share of the pixel inside the box and outside the hole its border leaves.
float borderCoverage(VertexOutput input, float4 widths) {
    float2 p = pixelLocal(input, float2(0,0)), size = input.rect.zw;
    PixelSteps steps = pixelSteps(input);
    float box = boxShare(p, size, input.params.x, steps);
    if (box == 0) return 0;
    float inner = max(0, input.params.x - max(max(widths.x, widths.y), max(widths.z, widths.w)));
    return max(0, box - boxShare(p - widths.wx, size - widths.wx - widths.yz, inner, steps));
}
// Background fill coverage shared by built-in and procedural fills: hard membership at the pixel center, a rounded
// box's share of the pixel, or an ellipse's 4x4 samples. Discards uncovered pixels and leaves input.local at the pixel center.
float fillCoverage(inout VertexOutput input) {
    float coverage = 1;
    bool ellipse = (uint(input.transform1.w) & 1u) != 0;
    if (ellipse) input.local = pixelLocal(input, float2(0,0));
    if ((uint(input.transform1.w) & 2u) != 0) {
        if (!ellipse) {
            input.local = pixelLocal(input, float2(0,0));
            coverage = boxShare(input.local, input.rect.zw, input.params.x, pixelSteps(input));
            // A border drawn over this command later takes its share of the edge first, so that source-over leaves
            // what lies behind the box its uncovered share; see detail::coverage_beneath.
            uint border = uint(input.transform1.w) >> 2;
            if (border != 0 && coverage > 0 && coverage < 1) {
                // Its alpha; or the kind, first stop and stop count of its gradient, whose geometry is in the next record.
                float4 paint = kumihimoFillData[2 * (border - 1) + 1];
                if (paint.y != 0)
                    paint.x = gradientColor(input.local, input.rect.zw, kumihimoFillData[2 * border], uint(paint.y),
                                            uint(paint.z), uint(paint.w), pixelSteps(input)).a;
                float ring = borderCoverage(input, kumihimoFillData[2 * (border - 1)]) * paint.x;
                coverage = max(0, (coverage - ring) / (1 - ring));
            }
            if (coverage == 0) discard;
            return coverage;
        }
        // An ellipse is convex, so the four outer samples decide a whole pixel.
        if (!(fillSample(input, float2(-.375, -.375), ellipse) && fillSample(input, float2(.375, -.375), ellipse) &&
              fillSample(input, float2(-.375, .375), ellipse) && fillSample(input, float2(.375, .375), ellipse))) {
            coverage = 0;
            for (int y = 0; y < 4; ++y)
                for (int x = 0; x < 4; ++x)
                    coverage += fillSample(input, (float2(x,y) + .5) / 4 - .5, ellipse) ? 1 : 0;
            coverage /= 16;
            if (coverage == 0) discard;
        }
        input.local = pixelLocal(input, float2(0,0));
    } else if (!fillContains(input.local, input.rect.zw, input.params.x, ellipse)) discard;
    return coverage;
}
