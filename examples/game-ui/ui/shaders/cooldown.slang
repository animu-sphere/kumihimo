// What is left of a skill's cooldown, profile fill-v1: `shade` covers the share `left` of a turn, from the top round
// clockwise, and a line of `hand`, two units wide, marks where it ends beside the skill's text. Edges are smooth over
// a pixel. The window's smoke evaluates the same areas independently; keep them in sync.
#include "procedural.slang"

struct CooldownFill : IProceduralFill {
    struct Parameters {
        ProceduralNumber left;
        ProceduralColor shade;
        ProceduralColor hand;
    };
    // The distance from `at` to the ray that leaves the center at `turn` turns, clockwise from up.
    static float toRay(float2 at, float turn) {
        float angle = turn * 6.283185307;
        float2 ray = float2(sin(angle), -cos(angle));
        return length(at - ray * max(dot(at, ray), 0));
    }
    static float4 shade(ProceduralInput input, Parameters parameters) {
        float left = parameters.left.value;
        if (left <= 0) return float4(0);
        float2 at = input.position - input.size * 0.5;
        float turn = frac(atan2(at.x, -at.y) / 6.283185307 + 1);
        float end = toRay(at, left);
        float edge = min(toRay(at, 0), end);
        float covered = saturate((turn < left ? edge : -edge) * input.deviceScale + 0.5);
        float4 shade = parameters.shade.value, hand = parameters.hand.value;
        float beside = length(at) - input.size.x * 0.36; // The text takes the middle.
        float over = saturate(min(1 - end, beside) * input.deviceScale + 0.5) * hand.a;
        float under = covered * shade.a * (1 - over);
        float alpha = over + under;
        return float4((hand.rgb * over + shade.rgb * under) / max(alpha, 1e-6), alpha);
    }
};
KUMIHIMO_PROCEDURAL_FILL(CooldownFill)
