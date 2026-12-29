#include "primitive_common.slang"

[[vk::binding(0, 0)]] Texture2D<float4> image;
[[vk::binding(1, 0)]] SamplerState imageSampler;

[shader("vertex")]
VertexOutput vertexMain(uint id : SV_VulkanVertexID) { return makeVertex(id, primitive); }
struct InstanceInput {
    [[vk::location(0)]] float4 transform0 : TEXCOORD0;
    [[vk::location(1)]] float4 transform1 : TEXCOORD1;
    [[vk::location(2)]] float4 rect : TEXCOORD2;
    [[vk::location(3)]] float4 color : TEXCOORD3;
    [[vk::location(4)]] float4 widths : TEXCOORD4;
    [[vk::location(5)]] float4 source : TEXCOORD5;
    [[vk::location(6)]] float4 params : TEXCOORD6;
};
[shader("vertex")]
VertexOutput batchMain(uint id : SV_VulkanVertexID, InstanceInput input) {
    Primitive data;
    data.transform0 = input.transform0; data.transform1 = input.transform1;
    data.rect = input.rect; data.color = input.color; data.widths = input.widths;
    data.source = input.source; data.params = input.params;
    return makeVertex(id, data);
}
bool strokeContains(float2 p, float2 size, float radius, float4 stroke) {
    if (stroke.x == 0 || any(size == 0) || any(p < 0) || any(p >= size)) return false;
    float r = min(radius, min(size.x, size.y) * .5);
    if (!roundedContains(p, size, r)) return false;
    float width = min(stroke.x, min(size.x, size.y) * .5);
    float2 inner = size - 2 * width;
    if (all(inner > 0) && all(p >= width) && all(p < size - width) &&
        roundedContains(p - width, inner, max(0, r - width))) return false;
    if (stroke.z == 0) return true;
    p -= width * .5;
    size -= width;
    float cr = max(0, r - width * .5), a = size.x - 2 * cr, b = size.y - 2 * cr;
    float arc = cr * 1.5707963267948966, perimeter = 2 * a + 2 * b + 4 * arc;
    float position;
    if (p.x < cr && p.y < cr)
        position = perimeter - arc + cr * atan2(cr - p.y, cr - p.x);
    else if (p.x > size.x - cr && p.y < cr)
        position = a + cr * atan2(p.x - (size.x - cr), cr - p.y);
    else if (p.x > size.x - cr && p.y > size.y - cr)
        position = a + arc + b + cr * atan2(p.y - (size.y - cr), p.x - (size.x - cr));
    else if (p.x < cr && p.y > size.y - cr)
        position = 2 * a + 2 * arc + b + cr * atan2(cr - p.x, p.y - (size.y - cr));
    else {
        float4 distances = abs(float4(p.y, size.x - p.x, size.y - p.y, p.x));
        // The CPU reference's margin keeps the tie order for samples on a corner's diagonal.
        float nearest = min(min(distances.x, distances.y), min(distances.z, distances.w)) + width / 1024;
        if (distances.x <= nearest) position = clamp(p.x - cr, 0, a);
        else if (distances.y <= nearest) position = a + arc + clamp(p.y - cr, 0, b);
        else if (distances.z <= nearest) position = a + 2 * arc + b + clamp(size.x - cr - p.x, 0, a);
        else position = perimeter - arc - clamp(p.y - cr, 0, b); // Exactly the start at the closing seam.
    }
    float period = stroke.y + stroke.z;
    // A device's fmod(x, x) can return x, so the closing seam goes back to the start by comparison.
    position = position < perimeter ? position : 0;
    float at = fmod(fmod(position, period) + stroke.w, period);
    return at < stroke.y;
}
// The share of a pixel inside a hard shadow's caster, or an inset one's cutout, grown by `spread`.
float casterShare(float2 p, float2 size, float radius, float spread, PixelSteps steps) {
    if (spread != 0) radius = max(0, min(radius, min(size.x, size.y) * .5) + spread);
    return boxShare(p + spread, size + 2 * spread, radius, steps);
}
// Vector path tile: widths.x addresses widths.y edge slots (x0, y0, x1, y1) relative to the tile's top left pixel
// source.xy, and widths.z selects even-odd over nonzero. A sample is inside when the crossings at or left of it on
// its sample row give a winding the rule accepts, decided without division as detail::tile_coverage does.
float pathCoverage(VertexOutput input) {
    float2 pixel = floor(input.position.xy) - input.source.xy;
    float4 rows = pixel.y + float4(.125, .375, .625, .875);
    float4 columns = pixel.x + float4(.125, .375, .625, .875);
    int4 w0 = 0, w1 = 0, w2 = 0, w3 = 0;
    uint first = uint(input.widths.x), count = uint(input.widths.y);
    for (uint e = first; e < first + count; ++e) {
        float4 edge = kumihimoFillData[e];
        bool down = edge.w > edge.y;
        float2 top = down ? edge.xy : edge.zw, bottom = down ? edge.zw : edge.xy;
        int direction = down ? 1 : -1;
        bool4 active = rows >= top.y && rows < bottom.y;
        // (sx - tx) * (by - ty) >= (bx - tx) * (sy - ty): the crossing is at or left of the sample. Each product
        // rounds on its own; contraction into a fused operation would decide some samples differently.
        precise float4 right = (columns - top.x) * (bottom.y - top.y);
        precise float4 along = (bottom.x - top.x) * (rows - top.y);
        if (active.x) w0 += select(right >= along.x, int4(direction), int4(0));
        if (active.y) w1 += select(right >= along.y, int4(direction), int4(0));
        if (active.z) w2 += select(right >= along.z, int4(direction), int4(0));
        if (active.w) w3 += select(right >= along.w, int4(direction), int4(0));
    }
    int4 inside = input.widths.z != 0 ? (w0 & 1) + (w1 & 1) + (w2 & 1) + (w3 & 1)
                                      : int4(w0 != 0) + int4(w1 != 0) + int4(w2 != 0) + int4(w3 != 0);
    return float(inside.x + inside.y + inside.z + inside.w) / 16;
}
float srgbToLinear(float v) { return v <= .04045 ? v / 12.92 : pow((v + .055) / 1.055, 2.4); }
// A path's gradient at the pixel center: color holds how its progress changes with a pixel to the right and down, and
// the progress at the tile's top left corner. widths.w stop records from record source.z hold straight sRGB colors,
// which interpolate as they are, as in SVG.
float4 pathGradient(VertexOutput input) {
    float progress = dot(input.position.xy - input.source.xy, input.color.xy) + input.color.z;
    float4 color = gradientStops(uint(input.source.z), uint(input.widths.w), progress);
    return float4(srgbToLinear(color.r), srgbToLinear(color.g), srgbToLinear(color.b), color.a);
}
// Abramowitz and Stegun 7.1.26, the polynomial the CPU reference uses.
float erfApprox(float x) {
    float a = abs(x), t = 1 / (1 + .3275911 * a);
    float poly = t * (.254829592 + t * (-.284496736 + t * (1.421413741 + t * (-1.453152027 + t * 1.061405429))));
    float result = 1 - poly * exp(-a * a);
    return x < 0 ? -result : result;
}
// The rounded box [0, size) convolved with a Gaussian of standard deviation sigma at p: exact along x through erf,
// the midpoint rule over 16 rows within three deviations along y, renormalized by the retained mass erf(3 / sqrt 2),
// as on the CPU.
float gaussianCoverage(float2 p, float2 size, float radius, float sigma) {
    float r = min(radius, min(size.x, size.y) * 0.5);
    float low = max(0, p.y - 3 * sigma), high = min(size.y, p.y + 3 * sigma);
    if (!(low < high)) return 0;
    float step = (high - low) / 16, scale = 1 / (sigma * 1.41421356);
    float sum = 0;
    for (int k = 0; k < 16; ++k) {
        float row = low + (k + .5) * step;
        float corner = row < r ? r - row : (row > size.y - r ? row - (size.y - r) : 0);
        float inset = r - sqrt(max(0, r * r - corner * corner));
        float span = .5 * (erfApprox((p.x - inset) * scale) - erfApprox((p.x - (size.x - inset)) * scale));
        float d = (p.y - row) / sigma;
        sum += exp(-.5 * d * d) * span;
    }
    return saturate(sum * step / (sigma * 2.50662827 * .99730020));
}
// A stroke's color, or its gradient's at the pixel's center, over its share of the pixel.
float4 strokeColor(VertexOutput input, float share) {
    float4 color = input.color;
    uint kind = uint(input.source.z);
    if (kind != 0) {
        uint record = uint(input.color.x);
        color = gradientColor(pixelLocal(input, float2(0,0)), input.rect.zw, kumihimoFillData[2 * record], kind,
                              record + 1, uint(input.color.y), pixelSteps(input));
        color.rgb = color.a > 0 ? color.rgb / color.a : float3(0,0,0);
    }
    return float4(color.rgb, color.a * share);
}
[shader("fragment")]
float4 fragmentMain(VertexOutput input) : SV_Target {
    if (input.params.y == 15) {
        float covered = pathCoverage(input);
        if (covered == 0) discard;
        float4 color = input.widths.w == 0 ? input.color : pathGradient(input);
        return float4(color.rgb, color.a * covered);
    }
    if (input.params.y == 11) {
        if (borderMisses(input, input.widths.xxxx)) discard; // Dashed or not, nothing lies inside the stroke.
        if (input.widths.z == 0) {
            float smaller = min(input.rect.z, input.rect.w) * .5;
            input.params.x = min(input.params.x, smaller);
            float share = input.widths.x > 0 ? borderCoverage(input, min(input.widths.x, smaller).xxxx) : 0;
            if (share == 0) discard;
            return strokeColor(input, share);
        }
        // Reconstruct from pixel centers, not raster-quantized quad interpolation.
        float covered = 0;
        for (int y = 0; y < 4; ++y)
            for (int x = 0; x < 4; ++x) {
                float2 local = pixelLocal(input, (float2(x,y) + .5) / 4 - .5);
                covered += strokeContains(local, input.rect.zw, input.params.x, input.widths) ? 1 : 0;
            }
        if (covered == 0) discard;
        return strokeColor(input, covered / 16);
    }
    if (input.params.y == 9 || input.params.y == 10) {
        bool inset = input.params.y == 10, smooth = (uint(input.transform1.w) & 2u) != 0;
        // What the shadow takes of the pixel in the box that bounds an inset one, less a border's share.
        float share = inset ? fillCoverage(input) : 1;
        if (smooth && input.widths.x == 0 && input.source.x == 0) {
            PixelSteps steps = pixelSteps(input);
            float2 p = pixelLocal(input, float2(0,0));
            float covered = casterShare(p - input.source.zw, input.rect.zw, input.params.x,
                                        inset ? -input.widths.y : input.widths.y, steps);
            if (inset) {
                float box = boxShare(p, input.rect.zw, input.params.x, steps);
                covered = box > 0 ? max(0, box - covered) / box : 0;
            }
            if (covered == 0) discard;
            return float4(input.color.rgb, input.color.a * share * covered);
        }
        float2 local = input.local - input.source.zw;
        // widths: Gaussian standard deviation, spread. Spread grows the caster or shrinks the cutout.
        float2 size = input.rect.zw;
        float r = min(input.params.x, min(size.x, size.y) * 0.5);
        if (input.widths.y != 0) {
            float s = inset ? -input.widths.y : input.widths.y;
            local += s;
            size += 2 * s;
            r = max(0, r + s);
            if (any(size <= 0)) {
                if (!inset) discard;
                return float4(input.color.rgb, input.color.a * share);
            }
        }
        if (input.widths.x > 0) {
            float covered = gaussianCoverage(local, size, r, input.widths.x);
            float coverage = inset ? 1 - covered : covered;
            if (coverage <= 0) discard;
            return float4(input.color.rgb, input.color.a * share * coverage);
        }
        if (input.source.x == 0) {
            if (roundedContains(local, size, r) == inset) discard;
            return input.color;
        }
        r = min(r, min(size.x, size.y) * 0.5);
        float2 q = abs(local - size * 0.5) - (size * 0.5 - r);
        float2 positive = max(q, 0);
        float m = max(positive.x, positive.y);
        float distance = (m > 0 ? m * length(positive / m) : 0) + min(max(q.x, q.y), 0) - r;
        float t = saturate((inset ? -distance : distance) * input.source.y);
        float coverage = 1 - t * t * (3 - 2 * t);
        return float4(input.color.rgb, input.color.a * share * coverage);
    }
    if (input.params.y == 3) {
        uint2 cell = min(uint2(input.local / input.rect.zw * float2(5,7)), uint2(4,6));
        uint row = cell.y < 4 ? uint(input.widths[cell.y]) : uint(input.source[cell.y - 4]);
        if ((row & (1u << (4u - cell.x))) == 0) discard;
        return input.color;
    }
    bool border = input.params.y == 1 || input.params.y >= 18;
    float coverage;
    if (border && (uint(input.transform1.w) & 2u) != 0) {
        if (borderMisses(input, input.widths)) discard;
        coverage = borderCoverage(input, input.widths);
        if (coverage == 0) discard;
        input.local = pixelLocal(input, float2(0,0));
    } else {
        coverage = fillCoverage(input);
        if (border && borderClears(input.local, input.rect.zw, input.params.x, input.widths, 0)) discard;
    }
    float4 color = input.color;
    if (input.params.y >= 5) {
        // The kind of the gradient, and its stop records: a border's are in color, as widths holds its edges.
        uint kind = border ? uint(input.params.y) - 17 : input.params.y >= 16 ? 3 : input.params.y >= 7 ? 2 : 1;
        if (input.params.y == 5 || input.params.y == 7 || input.params.y == 16) {
            float t = gradientParameter(input.local, input.rect.zw, input.source, kind);
            color = lerp(input.color, input.widths, t);
            // Two colors jump only at the start of a sweep; sweepColor does this for stop records.
            if (kind == 3) {
                PixelSteps steps = pixelSteps(input);
                float2 d = input.local - input.source.xy * input.rect.zw;
                if (length(d) * min(1, 4 * min(t, 1 - t)) < rayReach(d, steps)) {
                    float4 jump = t < .5 ? input.widths - input.color : input.color - input.widths;
                    color += jump * min(.5, rayShare(d, input.source.z, steps));
                }
            }
        } else {
            float2 stops = border ? input.color.xy : input.widths.xy;
            color = gradientColor(input.local, input.rect.zw, input.source, kind, uint(stops.x), uint(stops.y),
                                  pixelSteps(input));
        }
        color.rgb = color.a > 0 ? color.rgb / color.a : float3(0,0,0);
    }
    return float4(color.rgb, color.a * coverage);
}
// Backdrop blur: set 0 holds the layer's foreground, set 2 the horizontally filtered backdrop and set 3 the copied
// backdrop, all premultiplied linear surfaces on the target's pixel grid. params.x addresses six fill-data slots:
// the device-pixel-to-mask mapping (a, b, c, d), its translation and the mask size, then the corner radius, group
// opacity, device radius and mask as in layerMaskAlpha, the parent surface's pixel rectangle that clamps samples, the copied rectangle outside
// which the backdrop is transparent, and the foreground's rectangle. params.y selects the horizontal pass (0) or
// the composition (1), which also composes the foreground outside the mask and
// recolors it by the matrix widths.x names as in layerRecolored.
[[vk::binding(0, 2)]] Texture2D<float4> backdropFiltered;
[[vk::binding(0, 3)]] Texture2D<float4> backdropSource;
bool backdropInside(int2 p, float4 rect) { return all(p >= int2(rect.xy)) && all(p < int2(rect.zw)); }
float maskShare(float2 center, uint base, float radius) {
    float4 m = kumihimoFillData[base], t = kumihimoFillData[base + 1];
    PixelSteps steps;
    steps.x = m.xz;
    steps.y = m.yw;
    return boxShare(float2(dot(m.xz, center) + t.x, dot(m.yw, center) + t.y), t.zw, radius, steps);
}
// The alpha of a layer's mask at the pixel. `mask` is one past the fill-data record of its device-pixel-to-mask mapping,
// translation and size, whose next record holds the gradient's geometry, kind, first stop record and stop count; 0 for
// no mask.
float layerMaskAlpha(float2 center, float mask) {
    if (mask == 0) return 1;
    uint base = 2 * (uint(mask) - 1);
    float4 m = kumihimoFillData[base], t = kumihimoFillData[base + 1], paint = kumihimoFillData[base + 3];
    PixelSteps steps;
    steps.x = m.xz;
    steps.y = m.yw;
    float2 local = float2(dot(m.xz, center) + t.x, dot(m.yw, center) + t.y);
    return gradientColor(local, t.zw, kumihimoFillData[base + 2], uint(paint.x), uint(paint.y), uint(paint.z), steps).a;
}
// What a layer painted, premultiplied, through its color matrix: offsets scale with the alpha, and no channel passes it.
// `matrix` is one past the first of the two fill-data records that hold its three rows; 0 for none.
float4 layerRecolored(float4 color, float matrix) {
    if (matrix == 0) return color;
    uint base = 2 * (uint(matrix) - 1);
    float3 made = float3(dot(kumihimoFillData[base], color), dot(kumihimoFillData[base + 1], color),
                         dot(kumihimoFillData[base + 2], color));
    return float4(clamp(made, 0, color.a), color.a);
}
// One axis of a layer's own blur. The fill data holds the whole radius, the share of the pixels just outside
// it and the weight of one pixel, then the pixels samples clamp to and those that hold
// content for the horizontal and for the vertical pass.
float4 layerBlurred(int2 p, bool vertical, uint base) {
    float4 filter = kumihimoFillData[base], region = kumihimoFillData[base + 1];
    float4 held = kumihimoFillData[base + (vertical ? 3 : 2)];
    int2 step = vertical ? int2(0, 1) : int2(1, 0);
    int radius = int(filter.x);
    int reach = filter.y > 0 ? radius + 1 : radius;
    float4 sum = 0;
    for (int i = -reach; i <= reach; ++i) {
        int2 at = clamp(p + i * step, int2(region.xy), int2(region.zw) - 1);
        if (backdropInside(at, held)) sum += backdropSource.Load(int3(at, 0)) * (abs(i) > radius ? filter.y : 1);
    }
    return sum * filter.z;
}
// Modes (params.y): 0 a backdrop's horizontal pass, 1 its composition, 2 and 3 a layer's own horizontal and vertical pass.
[shader("fragment")]
float4 backdropMain(VertexOutput input) : SV_Target {
    uint base = uint(input.params.x);
    if (input.params.y >= 2)
        return layerBlurred(int2(input.position.xy), input.params.y == 3, base);
    float4 settings = kumihimoFillData[base + 2], region = kumihimoFillData[base + 3];
    float4 copied = kumihimoFillData[base + 4];
    int radius = int(settings.z);
    float weight = 1.0 / float(2 * radius + 1);
    int2 p = int2(input.position.xy);
    if (input.params.y == 0) {
        float4 sum = 0;
        for (int i = -radius; i <= radius; ++i) {
            int2 at = int2(clamp(p.x + i, int(region.x), int(region.z) - 1), p.y);
            if (backdropInside(at, copied)) sum += backdropSource.Load(int3(at, 0));
        }
        return sum * weight;
    }
    float4 foreground = backdropInside(p, kumihimoFillData[base + 5]) ? image.Load(int3(p, 0)) : float4(0, 0, 0, 0);
    foreground = layerRecolored(foreground, input.widths.x);
    float coverage = maskShare(input.position.xy, base, settings.x);
    if (coverage == 0 && all(foreground == 0)) discard;
    float4 original = backdropInside(p, copied) ? backdropSource.Load(int3(p, 0)) : float4(0, 0, 0, 0);
    // Covered pixels lie inside the horizontal pass's columns; elsewhere only the foreground composes.
    float4 filtered = original;
    if (coverage > 0) {
        filtered = 0;
        for (int j = -radius; j <= radius; ++j)
            filtered += backdropFiltered.Load(int3(p.x, clamp(p.y + j, int(region.y), int(region.w) - 1), 0));
        filtered *= weight;
    }
    float4 composed = foreground + lerp(original, filtered, coverage) * (1 - foreground.a);
    return lerp(original, composed, settings.y * layerMaskAlpha(input.position.xy, settings.w));
}
// A clipped, masked or recolored layer's composition (params.y 5): widths.x is the matrix as in layerRecolored; params.x addresses four fill-data slots, the device-pixel-to-clip
// mapping (a, b, c, d), its translation and the clip size, then the corner radius, the ellipse flag, whether there is a
// clip, and the mask as in layerMaskAlpha.
float layerClipCoverage(float2 center, uint base) {
    float4 m = kumihimoFillData[base], t = kumihimoFillData[base + 1], shape = kumihimoFillData[base + 2];
    if (shape.z == 0) return 1;
    if (shape.y == 0) return maskShare(center, base, shape.x);
    float covered = 0;
    for (int y = 0; y < 4; ++y)
        for (int x = 0; x < 4; ++x) {
            float2 p = center + (float2(x, y) + .5) / 4 - .5;
            float2 local = float2(m.x * p.x + m.z * p.y + t.x, m.y * p.x + m.w * p.y + t.y);
            if (all(local >= 0) && all(local < t.zw)) covered += fillContains(local, t.zw, 0, true) ? 1 : 0;
        }
    return covered / 16;
}
[shader("fragment")]
float4 imageMain(VertexOutput input) : SV_Target {
    float2 uv = input.source.xy + input.local / input.rect.zw * input.source.zw;
    float4 color = input.color * image.Sample(imageSampler, uv);
    // Premultiplied samples blend with source factor one, so the straight tint's alpha scales RGB here.
    if (input.params.y >= 4) color.rgb *= input.color.a;
    if (input.params.y == 5) {
        uint base = uint(input.params.x);
        float coverage = layerClipCoverage(input.position.xy, base);
        if (coverage > 0) coverage *= layerMaskAlpha(input.position.xy, kumihimoFillData[base + 2].w);
        if (coverage == 0) discard;
        color = layerRecolored(color, input.widths.x) * coverage;
    }
    return color;
}
