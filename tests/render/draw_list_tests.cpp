#include <kumihimo/render/renderer.hpp>
#include "../check.hpp"
#include <cmath>
#include <iostream>
#include <limits>
#include <string>

using kumihimo::test::check;
using kumihimo::test::has;

namespace {

void valid_list() {
    kumihimo::PlaceholderTextShaper shaper;
    auto run = shaper.shape("Start", {});
    check(static_cast<bool>(run), "Shaping failed");
    const kumihimo::UiDrawList list{{
        kumihimo::DrawRect{{{0, 0}, {200, 100}}, {0.1f, 0.1f, 0.1f, 1}, 4},
        kumihimo::PushClip{{{8, 8}, {184, 84}}},
        kumihimo::PushTransform{{2, 0, 0, 2, 8, 8}},
        kumihimo::DrawBorder{{{0, 0}, {50, 20}}, {1, 1, 1, 1}, {1, 1, 1, 0.5f}, 0},
        kumihimo::DrawImage{{{0, 0}, {16, 16}}, {42}},
        kumihimo::DrawGlyphRun{{20, 0}, *run.value, {1, 1, 1, 1}},
        kumihimo::PopTransform{},
        kumihimo::PopClip{},
    }};
    check(kumihimo::validate(list).empty(), "Valid draw list rejected");
    check(kumihimo::validate(kumihimo::UiDrawList{}).empty(), "Empty draw list rejected");
    run.value->glyphs[3].position.y = std::numeric_limits<float>::quiet_NaN();
    const auto errors = kumihimo::validate(
        kumihimo::UiDrawList{{list.commands[0], kumihimo::DrawGlyphRun{{20, 0}, *run.value, {1, 1, 1, 1}}}});
    check(errors.size() == 1 && has(errors, "invalid_number", "/commands/1/run/glyphs/3/position/y"),
          "An invalid glyph must be located in its run");
}

void invalid_lists() {
    kumihimo::DrawRect shape{{{0, 0}, {10, 5}}, {1, 1, 1, 1}, 100, {}, kumihimo::FillShape::ellipse, true};
    check(kumihimo::validate(kumihimo::UiDrawList{{shape}}).empty(), "Valid ellipse fill rejected");
    shape.shape = static_cast<kumihimo::FillShape>(255);
    check(has(kumihimo::validate(kumihimo::UiDrawList{{shape}}), "unknown_value", "/commands/0/shape"),
          "Invalid shape must not silently become a rectangle");
    kumihimo::DrawRect bordered{{{0, 0}, {10, 5}}, {1, 1, 1, 1}, 2};
    kumihimo::DrawShadow inset{{{0, 0}, {10, 5}}, {1, 1, 1, 1}, 2, 1, true};
    bordered.border = inset.border = kumihimo::BorderOver{{1, 0, 2, 0}, .5f};
    check(kumihimo::validate(kumihimo::UiDrawList{{bordered, inset}}).empty(), "Valid border over a fill rejected");
    bordered.border = inset.border = kumihimo::BorderOver{{1, -1, 2, 0}, 1.5f};
    const auto border_errors = kumihimo::validate(kumihimo::UiDrawList{{bordered, inset}});
    for (const std::string at : {"/commands/0/border", "/commands/1/border"})
        check(has(border_errors, "out_of_range", at + "/widths/right") &&
                  has(border_errors, "out_of_range", at + "/alpha"),
              "The border over a fill or shadow must have nonnegative widths and an alpha in range");
    kumihimo::DrawRect procedural{{{0, 0}, {10, 5}}, {}, 0};
    procedural.procedural = kumihimo::ProceduralFill{"example.wave", {1.f, kumihimo::Point{0, 1}}, 3, 1};
    check(kumihimo::validate(kumihimo::UiDrawList{{procedural}}).empty(), "Valid procedural fill rejected");
    for (const auto& shader :
         {std::string(""), std::string("a b"), std::string(129, 'a'), std::string("caf\xc3\xa9")}) {
        procedural.procedural->shader = shader;
        check(has(kumihimo::validate(kumihimo::UiDrawList{{procedural}}), "invalid_identifier",
                  "/commands/0/procedural/shader"),
              "Procedural identity must be 1-128 printable ASCII bytes without spaces");
    }
    procedural.procedural->shader = "example.wave";
    procedural.procedural->parameters = {std::numeric_limits<float>::infinity(), kumihimo::Color{2, 0, 0, 1}};
    procedural.procedural->time = std::numeric_limits<float>::quiet_NaN();
    procedural.procedural->time_rate = std::numeric_limits<float>::infinity();
    procedural.procedural->opacity = -1;
    const auto procedural_errors = kumihimo::validate(kumihimo::UiDrawList{{procedural}});
    check(has(procedural_errors, "invalid_number", "/commands/0/procedural/parameters/0") &&
              has(procedural_errors, "out_of_range", "/commands/0/procedural/parameters/1/r") &&
              has(procedural_errors, "invalid_number", "/commands/0/procedural/time") &&
              has(procedural_errors, "invalid_number", "/commands/0/procedural/time_rate") &&
              has(procedural_errors, "out_of_range", "/commands/0/procedural/opacity"),
          "Procedural values must use located shared numeric validation");
    procedural.procedural =
        kumihimo::ProceduralFill{"example.wave", {kumihimo::ImageHandle{3}, 1.f, kumihimo::ImageHandle{}}, 3, 1};
    check(has(kumihimo::validate(kumihimo::UiDrawList{{procedural}}), "invalid_handle",
              "/commands/0/procedural/parameters/2") &&
              kumihimo::validate(kumihimo::UiDrawList{{procedural}}).size() == 1,
          "Texture parameters must name nonzero image handles");
    kumihimo::DrawRect textured_shape{{{0, 0}, {10, 5}}, {1, 1, 1, 1}};
    textured_shape.custom_shape = kumihimo::CustomShape{"example.blob", {1.f, kumihimo::ImageHandle{3}}};
    check(has(kumihimo::validate(kumihimo::UiDrawList{{textured_shape}}), "unsupported_combination",
              "/commands/0/custom_shape/parameters/1"),
          "Custom shapes take no texture parameters");
    procedural.procedural->named_parameters = kumihimo::NamedShaderParameters{
        {"bad/name~", 1.f}, {"_point2", kumihimo::Point{0, std::numeric_limits<float>::infinity()}}};
    const auto named_errors = kumihimo::validate(kumihimo::UiDrawList{{procedural}});
    check(has(named_errors, "conflicting_parameters", "/commands/0/procedural/parameters") &&
              has(named_errors, "invalid_identifier", "/commands/0/procedural/parameters/bad~1name~0") &&
              has(named_errors, "invalid_number", "/commands/0/procedural/parameters/_point2/y"),
          "Named parameters must use valid identifiers and report errors by name");
    textured_shape.custom_shape->parameters.clear();
    textured_shape.custom_shape->named_parameters = kumihimo::NamedShaderParameters{{"tex", kumihimo::ImageHandle{3}}};
    check(has(kumihimo::validate(kumihimo::UiDrawList{{textured_shape}}), "unsupported_combination",
              "/commands/0/custom_shape/parameters/tex"),
          "Named textures are invalid for custom shapes too");
    procedural.procedural = kumihimo::ProceduralFill{"example.wave", {}, 2};
    kumihimo::UiDrawList moving{{kumihimo::DrawRect{}, procedural}};
    check(!kumihimo::time_dependent(moving) && !kumihimo::time_dependent(kumihimo::UiDrawList{}),
          "Static procedural fills and plain lists must not request motion frames");
    std::get<kumihimo::DrawRect>(moving.commands[1]).procedural->time_rate = .25f;
    check(kumihimo::time_dependent(moving), "A nonzero time rate must request motion frames");
    procedural.procedural = kumihimo::ProceduralFill{"example.wave", std::vector<kumihimo::ProceduralValue>(17, 0.f)};
    check(has(kumihimo::validate(kumihimo::UiDrawList{{procedural}}), "procedural_parameter_limit",
              "/commands/0/procedural/parameters"),
          "Procedural parameters must be bounded");
    kumihimo::DrawRect shaped{{{0, 0}, {10, 5}}, {1, 0, 0, 1}, 2, {}, kumihimo::FillShape::ellipse, true};
    shaped.custom_shape = kumihimo::CustomShape{"example.blob", {1.f, kumihimo::Point{0, 1}}, 3};
    check(kumihimo::validate(kumihimo::UiDrawList{{shaped}}).empty(), "Valid custom shape rejected");
    shaped.custom_shape->shader = "bad id";
    shaped.custom_shape->parameters = {std::numeric_limits<float>::infinity(), kumihimo::Color{2, 0, 0, 1}};
    shaped.custom_shape->time = std::numeric_limits<float>::quiet_NaN();
    shaped.custom_shape->time_rate = std::numeric_limits<float>::infinity();
    shaped.custom_shape->stroke = kumihimo::SdfStroke{-1, {1, 1, 1, 2}};
    shaped.custom_shape->glow = kumihimo::SdfGlow{std::numeric_limits<float>::infinity(), {0, -1, 0, 1}};
    const auto shape_errors = kumihimo::validate(kumihimo::UiDrawList{{shaped}});
    check(has(shape_errors, "invalid_identifier", "/commands/0/custom_shape/shader") &&
              has(shape_errors, "invalid_number", "/commands/0/custom_shape/parameters/0") &&
              has(shape_errors, "out_of_range", "/commands/0/custom_shape/parameters/1/r") &&
              has(shape_errors, "invalid_number", "/commands/0/custom_shape/time") &&
              has(shape_errors, "invalid_number", "/commands/0/custom_shape/time_rate") &&
              has(shape_errors, "out_of_range", "/commands/0/custom_shape/stroke/width") &&
              has(shape_errors, "out_of_range", "/commands/0/custom_shape/stroke/color/a") &&
              has(shape_errors, "invalid_number", "/commands/0/custom_shape/glow/radius") &&
              has(shape_errors, "out_of_range", "/commands/0/custom_shape/glow/color/g"),
          "Custom shapes must use located shared shader-request validation");
    shaped.custom_shape = kumihimo::CustomShape{"example.blob", std::vector<kumihimo::ProceduralValue>(17, 0.f)};
    check(has(kumihimo::validate(kumihimo::UiDrawList{{shaped}}), "shape_parameter_limit",
              "/commands/0/custom_shape/parameters"),
          "Custom shape parameters must be bounded");
    shaped.custom_shape = kumihimo::CustomShape{"example.blob", {1.f}};
    shaped.procedural = kumihimo::ProceduralFill{"example.wave", {kumihimo::ImageHandle{3}}, 0, .5f};
    check(kumihimo::validate(kumihimo::UiDrawList{{shaped}}).empty(),
          "A procedural fill, including its textures, may paint inside a custom shape");
    shaped.procedural->parameters = {kumihimo::ImageHandle{}};
    shaped.custom_shape->parameters = {kumihimo::ImageHandle{3}};
    const auto shaped_errors = kumihimo::validate(kumihimo::UiDrawList{{shaped}});
    check(shaped_errors.size() == 2 && has(shaped_errors, "invalid_handle", "/commands/0/procedural/parameters/0") &&
              has(shaped_errors, "unsupported_combination", "/commands/0/custom_shape/parameters/0"),
          "Each request of a shaped fill keeps its own located validation");
    shaped.procedural->parameters.clear();
    shaped.procedural->time_rate = 1;
    shaped.custom_shape = kumihimo::CustomShape{"example.blob"};
    check(kumihimo::time_dependent(kumihimo::UiDrawList{{shaped}}), "A moving fill inside a static shape moves");
    shaped.procedural.reset();
    kumihimo::UiDrawList morphing{{shaped}};
    check(!kumihimo::time_dependent(morphing), "Static custom shapes must not request motion frames");
    std::get<kumihimo::DrawRect>(morphing.commands[0]).custom_shape->time_rate = -.5f;
    check(kumihimo::time_dependent(morphing), "A moving custom shape must request motion frames");
    {
        using namespace kumihimo;
        const Rect view{{0, 0}, {100, 80}};
        DrawRect wave{{{10, 10}, {20, 20}}, {1, 1, 1, 1}};
        wave.procedural = ProceduralFill{"example.wave", {}, 0, 1, 1};
        const auto at = [&](Point origin) {
            auto moved = wave;
            moved.rect.origin = origin;
            return moved;
        };
        check(time_dependent(UiDrawList{{wave}}, view) && !time_dependent(UiDrawList{{DrawRect{}}}, view) &&
                  !time_dependent(UiDrawList{{wave}}, Rect{{0, 0}, {0, 80}}),
              "Visible motion requests frames; static lists and empty views do not");
        check(!time_dependent(UiDrawList{{at({150, 10})}}, view) &&
                  !time_dependent(UiDrawList{{at({10, -40})}}, view) &&
                  time_dependent(UiDrawList{{at({100.5f, 10})}}, view),
              "Offscreen motion requests no frames; the antialiased fringe at an edge still does");
        // A scroll view's clip hides a moving row scrolled below it, but not one partly inside.
        const UiDrawList scrolled{{PushClip{{{0, 0}, {100, 40}}}, at({10, 60}), PopClip{}}};
        const UiDrawList partly{{PushClip{{{0, 0}, {100, 40}}}, at({10, 30}), PopClip{}}};
        check(!time_dependent(scrolled, view) && time_dependent(scrolled) && time_dependent(partly, view),
              "Motion clipped away requests no frames, motion partly inside its clip does");
        check(!time_dependent(UiDrawList{{PushClip{{{0, 0}, {100, 40}}}, PushClip{{{50, 0}, {50, 40}}}, wave, PopClip{},
                                          PopClip{}}},
                              view),
              "Nested clips intersect");
        check(time_dependent(UiDrawList{{PushClip{{{0, 0}, {100, 40}}}, PopClip{}, at({10, 60})}}, view),
              "A popped clip no longer hides later motion");
        check(time_dependent(UiDrawList{{PushTransform{{1, 0, 0, 1, -140, 0}}, at({150, 10}), PopTransform{}}}, view) &&
                  !time_dependent(UiDrawList{{PushTransform{{.5f, 0, 0, .5f, 0, 0}}, at({240, 10}), PopTransform{}}},
                                  view) &&
                  time_dependent(UiDrawList{{PushTransform{{.5f, 0, 0, .5f, 0, 0}}, at({180, 10}), PopTransform{}}},
                                 view),
              "Transforms place motion in root coordinates");
        // A clip pushed under a transform is compared in root coordinates.
        check(!time_dependent(UiDrawList{{PushTransform{{1, 0, 0, 1, 0, 50}}, PushClip{{{0, 0}, {100, 40}}},
                                          PushTransform{{1, 0, 0, 1, 0, -50}}, at({10, 10}), PopTransform{}, PopClip{},
                                          PopTransform{}}},
                              view),
              "A transformed clip limits later motion where it lies on screen");
        check(time_dependent(UiDrawList{{PushTransform{{0, 1, -1, 0, 95, 0}}, at({10, 10}), PopTransform{}}}, view),
              "Rotated motion uses the bounds of its transformed corners");
        check(!time_dependent(UiDrawList{{PushLayer{0}, wave, PopLayer{}}}, view) &&
                  !time_dependent(UiDrawList{{PushLayer{.5f}, PushLayer{0}, wave, PopLayer{}, PopLayer{}}}, view) &&
                  time_dependent(UiDrawList{{PushLayer{.5f}, wave, PopLayer{}}}, view) &&
                  time_dependent(UiDrawList{{PushLayer{0}, PopLayer{}, wave}}, view),
              "Motion inside a zero-opacity layer requests no frames");
        DrawRect badge{{{110, 10}, {20, 20}}, {1, 1, 1, 1}};
        badge.custom_shape = CustomShape{"example.blob", {}, 0, 1};
        check(!time_dependent(UiDrawList{{badge}}, view), "A moving shape outside the view requests no frames");
        badge.custom_shape->glow = SdfGlow{12, {1, 1, 1, 1}};
        check(time_dependent(UiDrawList{{badge}}, view), "A glow reaching into the view requests frames");
        badge.custom_shape->glow.reset();
        badge.custom_shape->stroke = SdfStroke{24, {1, 1, 1, 1}};
        check(time_dependent(UiDrawList{{badge}}, view), "A stroke reaching into the view requests frames");
        // A backdrop blur inside the view samples earlier pixels, including motion outside a narrower `visible`.
        const Rect top{{0, 0}, {100, 20}};
        PushLayer blur{1, LayerBackdropBlur{{{0, 0}, {100, 20}}, 8}};
        check(!time_dependent(UiDrawList{{at({10, 40})}}, top) &&
                  time_dependent(UiDrawList{{at({10, 40}), blur, PopLayer{}}}, top) &&
                  !time_dependent(UiDrawList{{blur, PopLayer{}, at({10, 40})}}, top),
              "Motion before a visible backdrop blur requests frames");
        blur.backdrop_blur->rect.origin.y = 30;
        check(!time_dependent(UiDrawList{{at({10, 40}), blur, PopLayer{}}}, top),
              "A backdrop blur outside the view adds no frames");
        check(!time_dependent(UiDrawList{{PushClip{{{0, 0}, {100, 40}}}, at({10, 60}), PopClip{},
                                          PushLayer{1, LayerBackdropBlur{{{0, 0}, {100, 20}}, 8}}, PopLayer{}}},
                              view),
              "Motion that its clip hides cannot reach a later blur");
        // A clipped layer shows nothing outside its clip's bounds, including under a presentation transform.
        const PushLayer masked{1, std::nullopt, LayerClip{{{0, 0}, {100, 20}}, 6}};
        check(!time_dependent(UiDrawList{{masked, at({10, 40}), PopLayer{}}}, view) &&
                  time_dependent(UiDrawList{{masked, at({10, 10}), PopLayer{}}}, view),
              "Motion outside a layer clip requests no frames");
        // A layer's own blur carries motion past its bounds, as far as the clip around the layer and its own clip.
        const auto softened = [](float radius, std::optional<LayerClip> clip = {}) {
            return PushLayer{1, std::nullopt, clip, std::nullopt, std::nullopt, radius};
        };
        const Rect near_top{{0, 0}, {100, 30}};
        check(!time_dependent(UiDrawList{{softened(4), at({10, 40}), PopLayer{}}}, near_top) &&
                  time_dependent(UiDrawList{{softened(12), at({10, 40}), PopLayer{}}}, near_top) &&
                  !time_dependent(UiDrawList{{softened(12), PopLayer{}, at({10, 40})}}, near_top),
              "Motion that a blur spreads into the view requests frames");
        check(!time_dependent(
                  UiDrawList{{PushClip{{{0, 32}, {100, 40}}}, softened(12), at({10, 40}), PopLayer{}, PopClip{}}},
                  near_top) &&
                  !time_dependent(UiDrawList{{softened(12, LayerClip{{{0, 34}, {100, 40}}}), at({10, 40}), PopLayer{}}},
                                  near_top) &&
                  time_dependent(UiDrawList{{softened(12, LayerClip{{{0, 0}, {100, 34}}}), at({10, 40}), PopLayer{}}},
                                 near_top),
              "A blur spreads motion only inside its clips");
        // An effect can move in time itself, and carries what moves in its layer anywhere in its region.
        const auto shaken = [](Rect rect, float reach, float rate = 0) {
            PushLayer layer;
            layer.effect = LayerEffectPass{{"test.shake", {}, 0, rate, reach}, rect, {}};
            return layer;
        };
        const DrawRect still{{{10, 40}, {8, 8}}, {1, 1, 1, 1}};
        check(time_dependent(UiDrawList{{shaken({{0, 0}, {40, 20}}, 0, 1), still, PopLayer{}}}, near_top) &&
                  !time_dependent(UiDrawList{{shaken({{0, 40}, {40, 20}}, 4, 1), still, PopLayer{}}}, near_top) &&
                  time_dependent(UiDrawList{{shaken({{0, 40}, {40, 20}}, 12, 1), still, PopLayer{}}}, near_top) &&
                  !time_dependent(UiDrawList{{shaken({{0, 0}, {40, 20}}, 0), still, PopLayer{}}}, near_top),
              "A moving effect requests frames where its region is visible");
        check(time_dependent(UiDrawList{{shaken({{0, 0}, {100, 60}}, 0), at({10, 40}), PopLayer{}}}, near_top) &&
                  !time_dependent(UiDrawList{{shaken({{0, 38}, {100, 30}}, 0), at({10, 40}), PopLayer{}}}, near_top) &&
                  !time_dependent(UiDrawList{{shaken({{0, 0}, {100, 60}}, 0), PopLayer{}, at({10, 40})}}, near_top),
              "Motion under an effect can show anywhere in its region");
        auto hidden = shaken({{0, 0}, {40, 20}}, 0, 1);
        hidden.opacity = 0;
        check(!time_dependent(UiDrawList{{hidden, still, PopLayer{}}}, near_top) &&
                  !time_dependent(UiDrawList{{PushClip{{{0, 40}, {100, 20}}}, shaken({{0, 0}, {100, 60}}, 0, 1), still,
                                              PopLayer{}, PopClip{}}},
                                  near_top),
              "An effect that shows nothing in the view requests no frames");
        auto moved = masked;
        moved.clip->transform.translation = {0, 30};
        check(time_dependent(UiDrawList{{moved, at({10, 40}), PopLayer{}}}, view),
              "A layer clip's own transform places its bounds");
    }
    const kumihimo::UiDrawList unbalanced{{
        kumihimo::PopClip{},
        kumihimo::PushClip{},
        kumihimo::PopTransform{},
    }};
    auto errors = kumihimo::validate(unbalanced);
    check(has(errors, "unbalanced_stack", "/commands/0"), "Pop without push accepted");
    check(has(errors, "unbalanced_stack", "/commands/2"), "Mismatched pop accepted");
    check(has(errors, "unbalanced_stack", "/commands"), "Unclosed push accepted");

    const kumihimo::UiDrawList invalid{{
        kumihimo::PushTransform{{0, 1, -1, 0, 0, 0}}, // 90-degree rotation.
        kumihimo::PushClip{{{0, 0}, {10, 10}}},
        kumihimo::PopClip{},
        kumihimo::PushTransform{{1, 2, 2, 4, 0, 0}},
        kumihimo::PopTransform{},
        kumihimo::PopTransform{},
        kumihimo::DrawImage{},
        kumihimo::DrawRect{{{0, 0}, {-1, 5}}, {2, 0, 0, 1}, 0},
    }};
    errors = kumihimo::validate(invalid);
    check(has(errors, "unsupported_clip", "/commands/1"), "Rotated clip accepted");
    check(has(errors, "singular_transform", "/commands/3/transform"), "Singular transform accepted");
    check(has(errors, "invalid_handle", "/commands/6/image"), "Null image handle accepted");
    check(has(errors, "out_of_range", "/commands/7/rect/size/width"), "Negative rectangle accepted");
    check(has(errors, "out_of_range", "/commands/7/color/r"), "Out-of-range color accepted");
    check(errors.size() == 5, "Unexpected draw-list diagnostics");

    kumihimo::UiDrawList deep;
    for (std::size_t i = 0; i < kumihimo::max_draw_stack_depth; ++i) deep.commands.push_back(kumihimo::PushClip{});
    for (std::size_t i = 0; i < kumihimo::max_draw_stack_depth; ++i) deep.commands.push_back(kumihimo::PopClip{});
    check(kumihimo::validate(deep).empty(), "Allowed stack depth rejected");
    deep.commands.insert(deep.commands.begin(), kumihimo::PushTransform{});
    deep.commands.push_back(kumihimo::PopTransform{});
    check(has(kumihimo::validate(deep), "stack_limit", "/commands/64"), "Excessive stack depth accepted");
}

void shadows() {
    kumihimo::DrawShadow shadow{{{4, 4}, {20, 10}}, {.2f, .3f, .4f, .5f}, 4, 8};
    check(kumihimo::validate(kumihimo::UiDrawList{{shadow}}).empty(), "Valid shadow rejected");
    shadow.softness = -1;
    shadow.corner_radius = NAN;
    shadow.color.a = 2;
    auto errors = kumihimo::validate(kumihimo::UiDrawList{{shadow}});
    check(errors.size() == 3 && has(errors, "out_of_range", "/commands/0/softness") &&
              has(errors, "invalid_number", "/commands/0/corner_radius") &&
              has(errors, "out_of_range", "/commands/0/color/a"),
          "Shadow commands must validate geometry and color with exact locations");
    shadow = {{{4, 4}, {20, 10}}, {}, 0, std::numeric_limits<float>::max()};
    check(has(kumihimo::validate(kumihimo::UiDrawList{{shadow}}), "geometry_overflow", "/commands/0/rect"),
          "Unrepresentable expanded shadow bounds must reject before backend execution");
    shadow.softness = std::numeric_limits<float>::infinity();
    errors = kumihimo::validate(kumihimo::UiDrawList{{shadow}});
    check(errors.size() == 1 && has(errors, "invalid_number", "/commands/0/softness"),
          "Nonfinite softness must report once");
    shadow.softness = 0;
    check(kumihimo::validate(kumihimo::UiDrawList{{shadow}}).empty(), "Hard shadows must be valid");
    shadow.inset = true;
    shadow.offset = {-2, 4};
    shadow.softness = std::numeric_limits<float>::max();
    check(kumihimo::validate(kumihimo::UiDrawList{{shadow}}).empty(),
          "Inset softness must not expand the clipping box");
    shadow.offset.x = NAN;
    check(has(kumihimo::validate(kumihimo::UiDrawList{{shadow}}), "invalid_number", "/commands/0/offset/x"),
          "Inset cutout offsets must reject nonfinite coordinates");
    shadow.offset = {1, 0};
    shadow.inset = false;
    shadow.softness = 1;
    check(has(kumihimo::validate(kumihimo::UiDrawList{{shadow}}), "out_of_range", "/commands/0/offset"),
          "Outer shadows must not silently ignore inset-only offsets");
    shadow = {{{4, 4}, {20, 10}}, {}, 4, 0};
    shadow.blur = 6;
    shadow.spread = -3;
    check(kumihimo::validate(kumihimo::UiDrawList{{shadow}}).empty(), "Gaussian shadow with spread rejected");
    shadow.softness = 2;
    check(has(kumihimo::validate(kumihimo::UiDrawList{{shadow}}), "unsupported_combination", "/commands/0/blur"),
          "Softness and blur must not combine");
    shadow.softness = 0;
    shadow.blur = -1;
    shadow.spread = INFINITY;
    errors = kumihimo::validate(kumihimo::UiDrawList{{shadow}});
    check(errors.size() == 2 && has(errors, "out_of_range", "/commands/0/blur") &&
              has(errors, "invalid_number", "/commands/0/spread"),
          "Blur and spread must reject with exact locations");
    shadow.blur = std::numeric_limits<float>::max();
    shadow.spread = 0;
    check(has(kumihimo::validate(kumihimo::UiDrawList{{shadow}}), "geometry_overflow", "/commands/0/rect"),
          "The Gaussian reach must stay representable");
    shadow.inset = true;
    shadow.offset = {1, 1};
    shadow.spread = std::numeric_limits<float>::max();
    check(kumihimo::validate(kumihimo::UiDrawList{{shadow}}).empty(), "Inset blur and spread must not expand bounds");
}

void strokes() {
    kumihimo::DrawStroke stroke{{{2, 2}, {20, 10}}, {1, 1, 1, 1}, 1, 4, 3, 2, -7};
    check(kumihimo::validate(kumihimo::UiDrawList{{stroke}}).empty(), "Valid rounded dashed stroke rejected");
    stroke.width = -1;
    stroke.corner_radius = NAN;
    stroke.dash_offset = INFINITY;
    stroke.dash_length = 0;
    const auto errors = kumihimo::validate(kumihimo::UiDrawList{{stroke}});
    check(errors.size() == 4 && has(errors, "out_of_range", "/commands/0/width") &&
              has(errors, "invalid_number", "/commands/0/corner_radius") &&
              has(errors, "invalid_number", "/commands/0/dash_offset") &&
              has(errors, "invalid_dash", "/commands/0/dash_length"),
          "Stroke geometry and degenerate dash patterns must reject with exact locations");
    kumihimo::DrawStroke outline{{{2, 2}, {20, 10}}, {1, 1, 1, 1}};
    outline.around = kumihimo::StrokeAround{{{4, 4}, {16, 6}}, 2, 1};
    check(kumihimo::validate(kumihimo::UiDrawList{{outline}}).empty(), "Valid outline of a box rejected");
    outline.around = kumihimo::StrokeAround{{{NAN, 4}, {16, 6}}, -1, INFINITY};
    const auto around = kumihimo::validate(kumihimo::UiDrawList{{outline}});
    check(around.size() == 3 && has(around, "invalid_number", "/commands/0/around/box/origin/x") &&
              has(around, "out_of_range", "/commands/0/around/corner_radius") &&
              has(around, "invalid_number", "/commands/0/around/offset"),
          "The box a stroke surrounds must reject with exact locations");
    outline.around.reset();
    outline.gradient = kumihimo::LinearGradient{{0, 0}, {0, 0}, {1, 0, 0, 1}, {0, 0, 1, 1}};
    check(has(kumihimo::validate(kumihimo::UiDrawList{{outline}}), "degenerate_gradient", "/commands/0/gradient/end"),
          "A stroke's invalid gradient must be reported where it is");
}

void frame_info() {
    check(kumihimo::validate(kumihimo::FrameInfo{1, {800, 600}, 1.5f}).empty(), "Valid frame rejected");
    const auto errors = kumihimo::validate(kumihimo::FrameInfo{});
    check(has(errors, "out_of_range", "/frame") && has(errors, "out_of_range", "/logical_size/width"),
          "Invalid frame accepted");
}

void gradients() {
    kumihimo::DrawRect rect{
        {{0, 0}, {20, 10}}, {}, 4, kumihimo::LinearGradient{{0, 0}, {1, 1}, {1, 0, 0, 0}, {0, 0, 1, 1}}};
    check(kumihimo::validate(kumihimo::UiDrawList{{rect}}).empty(), "Valid gradient rejected");
    auto& gradient = std::get<kumihimo::LinearGradient>(*rect.gradient);
    gradient.end = gradient.start;
    check(has(kumihimo::validate(kumihimo::UiDrawList{{rect}}), "degenerate_gradient", "/commands/0/gradient/end"),
          "Coincident gradient endpoints accepted");
    gradient.end = {2, 1};
    gradient.start_color.a = -1;
    auto errors = kumihimo::validate(kumihimo::UiDrawList{{rect}});
    check(has(errors, "out_of_range", "/commands/0/gradient/end/x") &&
              has(errors, "out_of_range", "/commands/0/gradient/start_color/a"),
          "Gradient coordinates and colors must be validated");
    rect.gradient = kumihimo::LinearGradient{
        {0, 0}, {1, 0}, {}, {}, {{.2f, {1, 0, 0, 1}}, {.5f, {}}, {.5f, {}}, {.8f, {0, 0, 1, 1}}}};
    check(kumihimo::validate(kumihimo::UiDrawList{{rect}}).empty(), "Interior and coincident stops must be valid");
    const auto valid = *rect.gradient;
    for (float offset : {-1.f, 2.f, std::numeric_limits<float>::infinity(), NAN}) {
        rect.gradient = valid;
        gradient.stops[1].offset = offset;
        const auto diagnostics = kumihimo::validate(kumihimo::UiDrawList{{rect}});
        check(has(diagnostics, std::isfinite(offset) ? "out_of_range" : "invalid_number",
                  "/commands/0/gradient/stops/1/offset"),
              "Stop offsets must validate with exact locations");
    }
    rect.gradient = valid;
    gradient.stops[2].offset = .3f;
    check(has(kumihimo::validate(kumihimo::UiDrawList{{rect}}), "invalid_gradient_stops",
              "/commands/0/gradient/stops/2/offset"),
          "Unsorted stops must reject instead of being silently reordered");
    rect.gradient = valid;
    gradient.stops[1].color.a = -1;
    check(has(kumihimo::validate(kumihimo::UiDrawList{{rect}}), "out_of_range", "/commands/0/gradient/stops/1/color/a"),
          "Stop colors must validate");
    gradient.stops.resize(1);
    check(has(kumihimo::validate(kumihimo::UiDrawList{{rect}}), "invalid_gradient_stops", "/commands/0/gradient/stops"),
          "A nonempty explicit stop list needs at least two stops");
    rect.gradient = kumihimo::RadialGradient{};
    check(kumihimo::validate(kumihimo::UiDrawList{{rect}}).empty(), "Default radial geometry must be valid");
    auto& radial = std::get<kumihimo::RadialGradient>(*rect.gradient);
    radial.radius = {2, 3};
    check(kumihimo::validate(kumihimo::UiDrawList{{rect}}).empty(), "Radii may extend beyond the box");
    radial.center = {-1, NAN};
    radial.radius = {0, -1};
    radial.stops = {{.8f, {}}, {.2f, {}}};
    errors = kumihimo::validate(kumihimo::UiDrawList{{rect}});
    check(errors.size() == 5 && has(errors, "out_of_range", "/commands/0/gradient/center/x") &&
              has(errors, "invalid_number", "/commands/0/gradient/center/y") &&
              has(errors, "out_of_range", "/commands/0/gradient/radius/width") &&
              has(errors, "out_of_range", "/commands/0/gradient/radius/height") &&
              has(errors, "invalid_gradient_stops", "/commands/0/gradient/stops/1/offset"),
          "Radial geometry and stops must use located validation");
    radial = {};
    radial.radius.width = std::numeric_limits<float>::infinity();
    check(has(kumihimo::validate(kumihimo::UiDrawList{{rect}}), "invalid_number", "/commands/0/gradient/radius/width"),
          "Nonfinite radial radii must reject");
    rect.gradient = kumihimo::ConicGradient{.start_angle = -720.5f};
    check(kumihimo::validate(kumihimo::UiDrawList{{rect}}).empty(), "Conic start angles may be any finite value");
    auto& conic = std::get<kumihimo::ConicGradient>(*rect.gradient);
    conic.center = {1.5f, NAN};
    conic.start_angle = std::numeric_limits<float>::infinity();
    conic.stops = {{.8f, {}}, {.2f, {}}};
    errors = kumihimo::validate(kumihimo::UiDrawList{{rect}});
    check(errors.size() == 4 && has(errors, "out_of_range", "/commands/0/gradient/center/x") &&
              has(errors, "invalid_number", "/commands/0/gradient/center/y") &&
              has(errors, "invalid_number", "/commands/0/gradient/start_angle") &&
              has(errors, "invalid_gradient_stops", "/commands/0/gradient/stops/1/offset"),
          "Conic geometry and stops must use located validation");
}

void layers() {
    using namespace kumihimo;
    const UiDrawList nested{{PushLayer{.5f}, PushClip{{{0, 0}, {4, 4}}}, PushLayer{},
                             PushTransform{{0, 1, -1, 0, 4, 0}}, DrawRect{{{0, 0}, {2, 2}}, {1, 0, 0, 1}},
                             PopTransform{}, PopLayer{}, PopClip{}, PopLayer{}}};
    check(validate(nested).empty(), "Layers nest with clips and rotated transforms");
    auto errors = validate(UiDrawList{{PushLayer{1.5f}, PopLayer{}, PushLayer{std::nanf("")}, PopLayer{}}});
    check(errors.size() == 2 && has(errors, "out_of_range", "/commands/0/opacity") &&
              has(errors, "invalid_number", "/commands/2/opacity"),
          "Layer opacity must be finite and within [0, 1]");
    const PushLayer blur{1, LayerBackdropBlur{{{0, 0}, {4, 4}}, 64}};
    check(validate(UiDrawList{{blur, PopLayer{}}}).empty(), "An otherwise empty layer can blur its backdrop");
    auto invalid_blur = blur;
    invalid_blur.backdrop_blur->radius = 65;
    invalid_blur.backdrop_blur->corner_radius = std::nanf("");
    invalid_blur.backdrop_blur->transform.scale.x = 0;
    errors = validate(UiDrawList{{invalid_blur, PopLayer{}}});
    check(errors.size() == 3 && has(errors, "out_of_range", "/commands/0/backdrop_blur/radius") &&
              has(errors, "invalid_number", "/commands/0/backdrop_blur/corner_radius") &&
              has(errors, "invalid_transform_scale", "/commands/0/backdrop_blur/transform/scale"),
          "Malformed backdrop geometry and radius must have located diagnostics");
    const PushLayer clipped{1, std::nullopt, LayerClip{{{0, 0}, {4, 4}}, 2, FillShape::ellipse}};
    check(validate(UiDrawList{{clipped, PopLayer{}}}).empty(), "A layer can carry a rounded or elliptical clip");
    auto invalid_clip = clipped;
    invalid_clip.clip->rect.size.width = -1;
    invalid_clip.clip->corner_radius = -1;
    invalid_clip.clip->shape = static_cast<FillShape>(2);
    invalid_clip.clip->transform.scale.y = std::numeric_limits<float>::infinity();
    invalid_clip.backdrop_blur = blur.backdrop_blur;
    errors = validate(UiDrawList{{invalid_clip, PopLayer{}}});
    check(errors.size() == 5 && has(errors, "out_of_range", "/commands/0/clip/rect/size/width") &&
              has(errors, "out_of_range", "/commands/0/clip/corner_radius") &&
              has(errors, "unknown_value", "/commands/0/clip/shape") &&
              has(errors, "invalid_transform_scale", "/commands/0/clip/transform/scale") &&
              has(errors, "unsupported_combination", "/commands/0/clip"),
          "Malformed layer clips have located diagnostics, and a layer cannot clip and blur at once");
    // A mask goes with a clip or a blur, and may turn.
    const LayerMask fade{{{0, 0}, {4, 4}}, LinearGradient{{0, 0}, {0, 1}, {0, 0, 0, 1}, {}}, {0, 1, -1, 0, 4, 0}};
    auto masked = clipped, frosted = blur;
    masked.mask = frosted.mask = fade;
    check(validate(UiDrawList{{masked, PopLayer{}, frosted, PopLayer{}}}).empty(),
          "A layer can carry a turned mask beside its clip or its blur");
    masked.mask->rect.size.height = -1;
    masked.mask->gradient = LinearGradient{{0, 0}, {0, 0}};
    masked.mask->transform = {1, 1, 1, 1, 0, 0};
    frosted.mask->transform.tx = std::nanf("");
    errors = validate(UiDrawList{{masked, PopLayer{}, frosted, PopLayer{}}});
    check(errors.size() == 4 && has(errors, "out_of_range", "/commands/0/mask/rect/size/height") &&
              has(errors, "degenerate_gradient", "/commands/0/mask/gradient/end") &&
              has(errors, "singular_transform", "/commands/0/mask/transform") &&
              has(errors, "invalid_number", "/commands/2/mask/transform/tx"),
          "Malformed masks have located diagnostics");
    // A color matrix goes with all of them.
    auto recolored = blur;
    recolored.mask = fade;
    recolored.color_matrix = ColorMatrix::saturation(0);
    check(validate(UiDrawList{{recolored, PopLayer{}}}).empty(), "A layer can recolor beside a mask and a blur");
    recolored.color_matrix->values[2] = -17;
    recolored.color_matrix->values[11] = std::nanf("");
    errors = validate(UiDrawList{{recolored, PopLayer{}}});
    check(errors.size() == 2 && has(errors, "out_of_range", "/commands/0/color_matrix/2") &&
              has(errors, "invalid_number", "/commands/0/color_matrix/11"),
          "Malformed color matrices have located diagnostics");
    auto soft = blur;
    soft.blur = 64;
    check(validate(UiDrawList{{soft, PopLayer{}}}).empty(), "A layer can blur itself and its backdrop");
    soft.blur = 65;
    check(has(validate(UiDrawList{{soft, PopLayer{}}}), "out_of_range", "/commands/0/blur"),
          "A layer's blur radius is checked");
    PushLayer shaken;
    shaken.effect = LayerEffectPass{{"test.shake", {1.f}, 0, 0, 256}, {{0, 0}, {4, 4}}, {}};
    check(validate(UiDrawList{{shaken, PopLayer{}}}).empty(), "An effect may reach 256 units");
    shaken.effect->request.reach = 257;
    shaken.effect->request.shader = "";
    shaken.effect->rect.size.width = -1;
    shaken.effect->transform.a = std::nanf("");
    errors = validate(UiDrawList{{shaken, PopLayer{}}});
    check(has(errors, "out_of_range", "/commands/0/effect/reach") &&
              has(errors, "invalid_identifier", "/commands/0/effect/shader"),
          "A layer's effect is checked at its own fields");
    check(std::ranges::any_of(errors,
                              [](const Diagnostic& d) { return d.path.starts_with("/commands/0/effect/rect"); }) &&
              std::ranges::any_of(
                  errors, [](const Diagnostic& d) { return d.path.starts_with("/commands/0/effect/transform"); }),
          "An effect's box and transform are checked");
    errors = validate(UiDrawList{{PopLayer{}, PushLayer{}, PopClip{}, PushClip{}, PopLayer{}}});
    check(has(errors, "unbalanced_stack", "/commands/0") && has(errors, "unbalanced_stack", "/commands/2") &&
              has(errors, "unbalanced_stack", "/commands/4") && has(errors, "unbalanced_stack", "/commands"),
          "PopLayer must close the innermost PushLayer, and clips may not cross layers");
    check(validate(UiDrawList{{PushClip{}, PushBorderBox{{{1, 1}, {4, 4}}, {1, 1, 1, 1}}, PopClip{}, PopBorderBox{}}})
              .empty(),
          "Border boxes may overlap clips");
    errors = validate(UiDrawList{{PopBorderBox{}, PushBorderBox{{{0, 0}, {-1, 1}}, {-1, 0, 0, 0}}, PushLayer{},
                                  PopBorderBox{}, PushBorderBox{}, PopLayer{}}});
    check(has(errors, "unbalanced_stack", "/commands/0") && has(errors, "unbalanced_stack", "/commands/3") &&
              has(errors, "unbalanced_stack", "/commands/5") && has(errors, "unbalanced_stack", "/commands") &&
              has(errors, "out_of_range", "/commands/1/rect/size/width") &&
              has(errors, "out_of_range", "/commands/1/widths/top"),
          "Border boxes must have valid geometry and balance within each layer");
    UiDrawList deep;
    for (std::size_t i = 0; i < max_draw_layer_depth; ++i) deep.commands.push_back(PushLayer{});
    for (std::size_t i = 0; i < max_draw_layer_depth; ++i) deep.commands.push_back(PopLayer{});
    check(validate(deep).empty(), "Eight nested layers are allowed");
    deep.commands.insert(deep.commands.begin() + 8, PushLayer{});
    deep.commands.push_back(PopLayer{});
    errors = validate(deep);
    check(errors.size() == 1 && has(errors, "layer_limit", "/commands/8"), "A ninth nested layer must reject");
    UiDrawList siblings;
    for (int i = 0; i < 20; ++i) siblings.commands.insert(siblings.commands.end(), {PushLayer{}, PopLayer{}});
    check(validate(siblings).empty(), "The layer limit counts nesting, not sequential layers");
}

} // namespace

int main() {
    try {
        valid_list();
        invalid_lists();
        frame_info();
        gradients();
        shadows();
        strokes();
        layers();
        std::cout << "Draw-list order/stack/resource-handle and frame checks passed.\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
