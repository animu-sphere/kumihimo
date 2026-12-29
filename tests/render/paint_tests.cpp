#include <kumihimo/render/paint.hpp>
#include "../../src/detail/paint_pass.hpp"
#include "../../src/detail/tree_match.hpp"
#include "../check.hpp"
#include <kumihimo/style/vector_image.hpp>
#include <kumihimo/ui/property_metadata.hpp>
#include <algorithm>
#include <cmath>
#include <iostream>
#include <limits>
#include <memory>
#include <utility>

using kumihimo::test::check;
using kumihimo::test::has;
using kumihimo::Dimension;

namespace {

kumihimo::UiNode box(std::vector<kumihimo::UiNode> children = {}) {
    kumihimo::UiNode result;
    result.children = std::move(children);
    return result;
}
kumihimo::UiNode text(std::string content) {
    kumihimo::UiNode result;
    result.kind = kumihimo::NodeKind::text;
    result.properties["text"] = std::move(content);
    return result;
}

struct Fixture {
    std::unique_ptr<kumihimo::UiTree> tree;
    std::vector<kumihimo::ResolvedStyle> styles;
    kumihimo::PlaceholderTextShaper shaper;
    kumihimo::LayoutResult layout;

    explicit Fixture(kumihimo::UiNode root) {
        kumihimo::UiDocument document;
        document.root = std::move(root);
        auto created = kumihimo::UiTree::create(document);
        check(static_cast<bool>(created), "Fixture tree rejected");
        tree = std::move(*created.value);
        styles.resize(tree->size());
    }
    void compute(kumihimo::Size viewport = {100, 80}) {
        auto result = kumihimo::compute_layout({tree.get(), styles, viewport, &shaper});
        check(static_cast<bool>(result), "Fixture layout rejected");
        layout = std::move(*result.value);
    }
    kumihimo::PaintInput input() { return {tree.get(), styles, &layout, &shaper}; }
    kumihimo::UiDrawList paint() {
        const auto result = kumihimo::build_paint_list(input());
        for (const auto& d : result.diagnostics) std::cerr << d.code << ' ' << d.path << ' ' << d.message << '\n';
        check(result && result.diagnostics.empty(), "Valid paint rejected");
        const auto repeated = kumihimo::build_paint_list(input());
        check(repeated && *repeated.value == *result.value, "Repeated paint differs");
        check(kumihimo::validate(*result.value).empty(), "Paint produced an invalid draw list");
        return *result.value;
    }
};

void order_geometry_opacity_and_ownership() {
    Fixture f(box({text("A\nあ"), box()}));
    auto& root = f.styles[0];
    root.background = {1, 0, 0, 0.5f};
    root.border_color = {0, 1, 0, 1};
    root.border = {1, 2, 3, 4};
    root.padding = {5, 6, 7, 8};
    root.corner_radius = 6;
    root.opacity = 0.5f;
    auto& label = f.styles[1];
    label.background = {0, 0, 1, 1};
    label.border_color = {1, 1, 1, 1};
    label.border = {2, 2, 2, 2};
    label.padding = {3, 3, 3, 3};
    label.color = {0.25f, 0.5f, 1, 0.5f};
    label.opacity = 0.5f;
    label.text.font = {17};
    label.text.size = 20;
    // The last sibling overflows the root. Paint must preserve it without inserting a clip.
    f.styles[2].height = Dimension::points(100);
    f.styles[2].background = {1, 1, 0, 1};
    f.compute();
    auto list = f.paint();
    check(list.commands.size() == 6, "Expected parent background/border, text background/border/glyphs, sibling");
    check(std::get<kumihimo::DrawRect>(list.commands[0]) ==
              kumihimo::DrawRect{.rect = f.layout.boxes[0].border_box,
                                 .color = {1, 0, 0, 0.25f},
                                 .corner_radius = 6,
                                 .antialias = true,
                                 .border = kumihimo::BorderOver{root.border, .5f}},
          "Root paint differs");
    check(std::get<kumihimo::DrawBorder>(list.commands[1]) ==
              kumihimo::DrawBorder{f.layout.boxes[0].border_box, root.border, {0, 1, 0, 0.5f}, 6, true},
          "Border paint differs");
    check(std::get<kumihimo::DrawRect>(list.commands[2]).color == kumihimo::Color{0, 0, 1, 0.25f},
          "Ancestor opacity must multiply child alpha without changing RGB");
    check(std::holds_alternative<kumihimo::DrawBorder>(list.commands[3]), "Text border must precede glyphs");
    const auto& glyphs = std::get<kumihimo::DrawGlyphRun>(list.commands[4]);
    auto shaped = f.shaper.shape("A\nあ", label.text);
    check(shaped && glyphs.run == *shaped.value, "Paint must preserve the shaper's owned run and metrics");
    check(glyphs.origin == f.layout.boxes[1].content_box().origin, "Glyph origin must exclude border and padding");
    check(glyphs.color == kumihimo::Color{0.25f, 0.5f, 1, 0.125f}, "Glyph alpha differs");
    check(std::get<kumihimo::DrawRect>(list.commands[5]).rect == f.layout.boxes[2].border_box,
          "Overflowing sibling must paint last at layout coordinates");
    f.tree.reset();
    f.styles.clear();
    f.layout.boxes.clear();
    check(kumihimo::validate(list).empty() && std::get<kumihimo::DrawGlyphRun>(list.commands[4]).run.glyphs.size() == 2,
          "Returned draw list must outlive all borrowed inputs");
}

void fill_shapes() {
    Fixture f(box({box()}));
    auto& style = f.styles[0];
    style.width = Dimension::points(40);
    style.height = Dimension::points(20);
    style.background = {1, 0, 0, .8f};
    style.opacity = .5f;
    style.border = {1, 2, 3, 4};
    style.border_color = {0, 1, 0, 1};
    style.corner_radius = 7;
    f.compute();
    const auto original = f.layout.boxes[0].border_box;
    style.background_shape = kumihimo::FillShape::ellipse;
    style.background_antialias = true;
    f.compute();
    auto paint = f.paint();
    const auto fill = std::get<kumihimo::DrawRect>(paint.commands[0]);
    check(fill.rect == original && fill.shape == kumihimo::FillShape::ellipse && fill.antialias &&
              fill.color.a == .4f && f.layout.boxes[0].border_box == original,
          "Analytic fill must retain the layout box and inherited command opacity");
    check(std::get<kumihimo::DrawBorder>(paint.commands[1]).corner_radius == 7,
          "Background shape must not replace the independent rectangular border contract");
    style.background_gradient = kumihimo::LinearGradient{.start_color = {1, 1, 1, 1}, .end_color = {0, 0, 1, 1}};
    const auto gradient_paint = f.paint();
    const auto& gradient = std::get<kumihimo::DrawRect>(gradient_paint.commands[0]);
    check(gradient.shape == kumihimo::FillShape::ellipse && gradient.antialias && gradient.gradient &&
              std::get<kumihimo::LinearGradient>(*gradient.gradient).start_color.a == .5f,
          "Gradient and solid fills must carry the same shape and coverage");
    style.background_shape = kumihimo::FillShape::rectangle;
    style.background_antialias = false;
    check(fill.shape == kumihimo::FillShape::ellipse && fill.antialias &&
              std::get<kumihimo::DrawRect>(f.paint().commands[0]).shape == kumihimo::FillShape::rectangle,
          "Resolved paint must own its shape after style replacement");
}

// Fills are smooth without a declaration exactly where an edge is curved or turned.
void smooth_fill_defaults() {
    Fixture f(box({box()}));
    auto& style = f.styles[0];
    style.width = Dimension::points(40);
    style.height = Dimension::points(20);
    style.background = {1, 0, 0, 1};
    const auto smooth = [&] {
        f.compute();
        const auto paint = f.paint();
        for (const auto& command : paint.commands)
            if (const auto* fill = std::get_if<kumihimo::DrawRect>(&command)) return fill->antialias;
        return false;
    };
    check(!smooth(), "An upright square fill must stay hard, so its straight edges stay crisp");
    style.corner_radius = 4;
    check(smooth(), "A rounded fill must be smooth by default");
    style.background_antialias = false;
    check(!smooth(), "An explicit false must keep a rounded fill hard");
    style.background_antialias = true;
    style.corner_radius = 0;
    style.background_shape = kumihimo::FillShape::ellipse;
    check(smooth(), "An elliptical fill must be smooth by default");
    style.background_shape = kumihimo::FillShape::rectangle;
    style.background_custom_shape = kumihimo::CustomShape{"example.blob", {}, 0};
    check(smooth(), "A custom shape must be smooth by default");
    style.background_custom_shape.reset();
    style.transform.rotation = 10;
    check(smooth(), "A turned square fill must be smooth by default");

    // The border follows its box, and what lies beneath it knows of it only where they share an edge.
    const auto edges = [&] {
        f.compute();
        const auto paint = f.paint();
        const auto& fill = std::get<kumihimo::DrawRect>(paint.commands.at(0));
        const auto& border = std::get<kumihimo::DrawBorder>(paint.commands.at(1));
        return std::pair{border.antialias, fill.border};
    };
    style.transform.rotation = 0;
    style.border = {1, 2, 3, 4};
    style.border_color = {0, 1, 0, .5f};
    using Over = std::optional<kumihimo::BorderOver>;
    check(edges() == std::pair{false, Over{}}, "An upright square border must stay hard");
    style.corner_radius = 4;
    check(edges() == std::pair{true, Over{kumihimo::BorderOver{style.border, .5f}}},
          "A rounded border must be smooth and share its edge with the fill");
    style.background_shape = kumihimo::FillShape::ellipse;
    check(edges() == std::pair{true, Over{}}, "A fill of another shape shares no edge with the border");
    style.background_shape = kumihimo::FillShape::rectangle;
    style.background_antialias = false;
    check(edges() == std::pair{false, Over{}}, "An explicit false must keep the border hard with its fill");
}

void procedural_fills() {
    Fixture f(box({box()}));
    auto& style = f.styles[0];
    style.width = Dimension::points(40);
    style.height = Dimension::points(20);
    style.background = {1, 0, 0, .8f};
    style.opacity = .5f;
    style.corner_radius = 7;
    style.background_shape = kumihimo::FillShape::ellipse;
    style.background_antialias = true;
    style.background_procedural =
        kumihimo::ProceduralFill{"example.wave", {.25f, kumihimo::Point{1, 2}, kumihimo::Color{0, 0, 1, 1}}, 1.5f, .6f};
    f.compute();
    auto paint = f.paint();
    const auto fill = std::get<kumihimo::DrawRect>(paint.commands[0]);
    check(fill.procedural && fill.procedural->shader == "example.wave" && fill.procedural->time == 1.5f &&
              std::abs(fill.procedural->opacity - .3f) < 1e-6f && fill.procedural->parameters.size() == 3 &&
              fill.color.a == .4f && fill.shape == kumihimo::FillShape::ellipse && fill.antialias &&
              fill.corner_radius == 7 && fill.rect == f.layout.boxes[0].border_box,
          "Procedural fill must keep shape, coverage, faded fallback and inherited opacity in one command");
    style.background_gradient = kumihimo::LinearGradient{.start_color = {1, 1, 1, 1}, .end_color = {0, 0, 1, 1}};
    const auto gradient = std::get<kumihimo::DrawRect>(f.paint().commands[0]);
    check(gradient.procedural && gradient.gradient &&
              std::get<kumihimo::LinearGradient>(*gradient.gradient).start_color.a == .5f,
          "A gradient background must become the procedural fill's declared fallback");
    style.background_gradient.reset();
    style.background = {};
    check(std::get<kumihimo::DrawRect>(f.paint().commands[0]).procedural.has_value(),
          "A transparent fallback must still request the procedural fill");
    style.background_procedural->opacity = 0;
    check(f.paint().commands.empty(), "An invisible procedural fill with a transparent fallback paints nothing");
}

kumihimo::DrawRect fill_at(Fixture& f, double host_time) {
    auto input = f.input();
    input.host_time = host_time;
    const auto result = kumihimo::build_paint_list(input);
    check(result && result.diagnostics.empty(), "Valid timed paint rejected");
    return std::get<kumihimo::DrawRect>(result.value->commands[0]);
}

void procedural_motion() {
    Fixture f(box({box()}));
    auto& style = f.styles[0];
    style.width = Dimension::points(40);
    style.height = Dimension::points(20);
    style.background = {0, 0, 1, 1};
    style.background_procedural = kumihimo::ProceduralFill{"example.wave", {.25f}, 1.5f};
    f.compute();
    const auto layout = f.layout;
    check(fill_at(f, 120).procedural->time == 1.5f && !kumihimo::time_dependent(f.paint()),
          "A zero time rate must keep the declared static time at every host time");
    style.background_procedural->time_rate = -.5f;
    const auto moving = fill_at(f, 4);
    check(moving.procedural->time == -.5f && moving.procedural->time_rate == -.5f &&
              kumihimo::time_dependent(kumihimo::UiDrawList{{moving}}),
          "Paint must evaluate phase + rate * host time and keep the rate as a motion request");
    check(fill_at(f, 0).procedural->time == 1.5f, "Host time 0 must draw the declared phase");
    // Shader time is evaluated in double and rounded once, so long-running hosts lose only float rounding.
    check(fill_at(f, 86400.25).procedural->time == float(1.5 - .5 * 86400.25),
          "Large host times must round the evaluated time once");
    check(f.layout == layout && fill_at(f, 9).rect == moving.rect && fill_at(f, 9).color == moving.color,
          "Host time must change only the fill's evaluated time, not layout, geometry or fallback");

    auto input = f.input();
    input.host_time = std::numeric_limits<double>::infinity();
    auto rejected = kumihimo::build_paint_list(input);
    check(!rejected && has(rejected.diagnostics, "invalid_number", "/host_time"), "Nonfinite host time accepted");
    input.host_time = 1e300;
    rejected = kumihimo::build_paint_list(input);
    check(!rejected && has(rejected.diagnostics, "time_overflow", "/nodes/0/background_procedural/time"),
          "An evaluated time beyond float range must reject paint without a partial list");
    style.background_procedural->time_rate = 0;
    check(static_cast<bool>(kumihimo::build_paint_list(input)), "Static fills must ignore host time");
    style.background_procedural->time_rate = std::numeric_limits<float>::quiet_NaN();
    rejected = kumihimo::build_paint_list(f.input());
    check(!rejected && has(rejected.diagnostics, "invalid_number", "/styles/0/background_procedural/time_rate"),
          "Resolved styles must validate the time rate");
}

void shader_parameter_animation() {
    using namespace kumihimo;
    Fixture f(box({box()}));
    auto& style = f.styles[0];
    style.background = {0, 0, 1, 1};
    const float limit = std::numeric_limits<float>::max();
    const ShaderParameterTrack amount{{{0, -limit}, {1, limit}, {2, 6.f}}};
    const ShaderParameterTrack center{{{0, Point{2, 4}}, {2, Point{6, 12}}}, Easing::linear, true};
    const ShaderParameterTrack tint{{{0, Color{1, 0, 0, 0}}, {1, Color{0, 0, 1, 1}}}};
    const ShaderParameterTrack radius{{{0, 2.f}, {2, 6.f}}, Easing::ease_in};
    style.background_procedural = ProceduralFill{
        .shader = "example.wave",
        .named_parameters =
            NamedShaderParameters{{"amount", 3.f}, {"center", Point{}}, {"tint", Color{}}, {"tiles", ImageHandle{7}}},
        .parameter_animation = {{"amount", amount}, {"center", center}, {"tint", tint}}};
    style.background_custom_shape = CustomShape{.shader = "example.shape",
                                                .named_parameters = NamedShaderParameters{{"radius", 8.f}},
                                                .parameter_animation = {{"radius", radius}}};
    f.compute();
    const auto layout = f.layout;
    const auto early = fill_at(f, -10), middle = fill_at(f, .5), at_key = fill_at(f, 1), wrapped = fill_at(f, 2),
               later = fill_at(f, 2.5);
    const auto& values = *middle.procedural->named_parameters;
    check(early == fill_at(f, 0) && middle == fill_at(f, .5) && middle.rect == early.rect &&
              middle.color == early.color && middle.procedural->time == early.procedural->time && f.layout == layout,
          "Parameter animation must be deterministic and affect only shader uniforms and scheduling");
    check(values.at("amount") == ProceduralValue{0.f} && values.at("center") == ProceduralValue{Point{3, 6}} &&
              values.at("tint") == ProceduralValue{Color{.5f, 0, .5f, .5f}} &&
              values.at("tiles") == ProceduralValue{ImageHandle{7}} &&
              at_key.procedural->named_parameters->at("amount") == ProceduralValue{limit},
          "Typed shader uniforms must interpolate componentwise and reproduce exact keys");
    const auto eased = std::get<float>(middle.custom_shape->named_parameters->at("radius"));
    check(std::abs(eased - 2.37386f) < 1e-5f &&
              wrapped.custom_shape->named_parameters->at("radius") == ProceduralValue{6.f} &&
              later.custom_shape->named_parameters == wrapped.custom_shape->named_parameters &&
              wrapped.procedural->named_parameters->at("center") == ProceduralValue{Point{2, 4}} &&
              later.procedural->named_parameters->at("center") == values.at("center") &&
              later.procedural->named_parameters->at("amount") == ProceduralValue{6.f},
          "Tracks must ease each interval, wrap at the exact period or hold their last key");
    check(middle.procedural->parameter_animation.empty() && middle.custom_shape->parameter_animation.empty() &&
              style.background_procedural->named_parameters->at("amount") == ProceduralValue{3.f} &&
              style.background_procedural->parameter_animation.at("amount") == amount &&
              time_dependent(UiDrawList{{later}}),
          "Paint must own sampled values and request frames for a repeating track");

    auto& animation = style.background_procedural->parameter_animation;
    animation.erase("center");
    check(time_dependent(UiDrawList{{fill_at(f, 1.5)}}) && !time_dependent(UiDrawList{{fill_at(f, 2)}}),
          "Finite tracks must stop requesting frames at the final key when no other motion remains");
    auto invalid_draw = middle;
    invalid_draw.procedural->parameter_animation = animation;
    check(has(validate(UiDrawList{{invalid_draw}}), "unevaluated_animation",
              "/commands/0/procedural/parameter_animation"),
          "Renderers must receive sampled values");
    style.opacity = 0;
    check(f.paint().commands.empty() && !time_dependent(f.paint()), "Invisible tracks must not request frames");
    style.opacity = 1;

    animation["missing"] = radius;
    animation["tiles"] = radius;
    animation["amount"].keyframes[1] = {0, Color{}};
    animation["tint"].keyframes[1].value = Color{2, 0, 0, 1};
    style.background_custom_shape->parameter_animation["radius"].keyframes.resize(1);
    const auto rejected = build_paint_list(f.input());
    const std::string path = "/styles/0/background_procedural/parameter_animation/";
    check(!rejected && has(rejected.diagnostics, "unknown_parameter", path + "missing") &&
              has(rejected.diagnostics, "unsupported_combination", path + "tiles") &&
              has(rejected.diagnostics, "keyframe_time", path + "amount/keyframes/1/time") &&
              has(rejected.diagnostics, "parameter_kind", path + "amount/keyframes/1/value") &&
              has(rejected.diagnostics, "out_of_range", path + "tint/keyframes/1/value/r") &&
              has(rejected.diagnostics, "keyframe_limit",
                  "/styles/0/background_custom_shape/parameter_animation/radius/keyframes"),
          "Invalid parameter tracks must reject paint at the authored fields");
}

void custom_shapes() {
    Fixture f(box({box()}));
    auto& style = f.styles[0];
    style.width = Dimension::points(40);
    style.height = Dimension::points(20);
    style.background = {1, 0, 0, .8f};
    style.opacity = .5f;
    style.corner_radius = 7;
    style.border = {1, 1, 1, 1};
    style.border_color = {0, 0, 0, 1};
    style.background_antialias = true;
    style.background_custom_shape = kumihimo::CustomShape{"example.blob", {.25f, kumihimo::Point{1, 2}}, 1.5f};
    f.compute();
    const auto layout = f.layout;
    auto paint = f.paint();
    const auto fill = std::get<kumihimo::DrawRect>(paint.commands[0]);
    check(fill.custom_shape && fill.custom_shape->shader == "example.blob" && fill.custom_shape->time == 1.5f &&
              fill.custom_shape->parameters.size() == 2 && fill.color.a == .4f &&
              fill.shape == kumihimo::FillShape::rectangle && fill.corner_radius == 7 && fill.antialias &&
              fill.rect == f.layout.boxes[0].border_box,
          "A custom shape must keep the box, built-in fallback shape, coverage mode and faded paint in one command");
    check(std::get<kumihimo::DrawBorder>(paint.commands[1]).corner_radius == 7,
          "A custom shape must not reshape the rectangular border");
    style.background = {};
    check(f.paint().commands.size() == 1, "A custom shape with transparent paint must not emit a fill");
    style.background_gradient = kumihimo::RadialGradient{.start_color = {1, 1, 1, 1}, .end_color = {0, 0, 1, 1}};
    const auto gradient = std::get<kumihimo::DrawRect>(f.paint().commands[0]);
    check(gradient.custom_shape && gradient.gradient, "A gradient must paint inside the custom shape");

    style.background_custom_shape->time_rate = 2;
    check(fill_at(f, 3).custom_shape->time == 7.5f && kumihimo::time_dependent(f.paint()) && f.layout == layout,
          "A moving custom shape must evaluate phase + rate * host time without layout");
    auto input = f.input();
    input.host_time = 1e300;
    const auto rejected = kumihimo::build_paint_list(input);
    check(!rejected && has(rejected.diagnostics, "time_overflow", "/nodes/0/background_custom_shape/time"),
          "An evaluated shape time beyond float range must reject paint");
    // A procedural fill paints inside the custom shape: one command carries both requests, each evaluated at
    // host time, with the faded gradient as the fill's fallback and the built-in shape as the shape's.
    style.background_procedural = kumihimo::ProceduralFill{"example.wave", {1.f}, .5f, .8f, .25f};
    const auto shaped = fill_at(f, 2);
    check(shaped.custom_shape && shaped.custom_shape->time == 5.5f && shaped.procedural &&
              shaped.procedural->time == 1 && shaped.procedural->opacity == .4f && shaped.gradient &&
              shaped.shape == kumihimo::FillShape::rectangle && shaped.corner_radius == 7 && f.layout == layout,
          "A procedural fill must paint inside the custom shape in one command");
    style.background_gradient.reset();
    check(fill_at(f, 0).procedural && fill_at(f, 0).color.a == 0,
          "A visible procedural fill inside a custom shape needs no visible fallback paint");
    style.background_procedural->opacity = 0;
    check(f.paint().commands.size() == 1, "A transparent shaped fill without fallback paint must not emit a fill");
    style.background_custom_shape->stroke = kumihimo::SdfStroke{2, {1, 0, 0, .75f}};
    style.background_custom_shape->glow = kumihimo::SdfGlow{4, {0, 0, 1, .5f}};
    const auto effects = fill_at(f, 2);
    check(effects.rect == layout.boxes[0].border_box && effects.custom_shape->time == 5.5f &&
              effects.custom_shape->stroke == kumihimo::SdfStroke{2, {1, 0, 0, .375f}} &&
              effects.custom_shape->glow == kumihimo::SdfGlow{4, {0, 0, 1, .25f}} && f.layout == layout,
          "Visible effects must emit paint without a fill, with faded colors and unchanged geometry");
    style.background_custom_shape->stroke->width = 0;
    style.background_custom_shape->glow->color.a = 0;
    check(f.paint().commands.size() == 1, "Invisible effects must not emit a fill");
}

void box_shadows() {
    Fixture f(box({box()}));
    f.styles[0].overflow = kumihimo::Overflow::clip;
    f.styles[0].padding = {4, 4, 4, 4};
    f.styles[0].opacity = .5f;
    auto& style = f.styles[1];
    style.width = Dimension::points(20);
    style.height = Dimension::points(20);
    style.overflow = kumihimo::Overflow::clip;
    style.border = {1, 1, 1, 1};
    style.border_color = {0, 0, 0, 1};
    style.corner_radius = 4;
    style.background_gradient = kumihimo::RadialGradient{.start_color = {1, 1, 1, 1}, .end_color = {0, 0, 1, 1}};
    style.opacity = .5f;
    f.compute();
    const auto box = f.layout.boxes[1];
    style.box_shadow = kumihimo::BoxShadow{{-2, 4}, 8, {.2f, .3f, .4f, .5f}};
    f.compute();
    check(f.layout.boxes[1].border_box == box.border_box && f.layout.boxes[1].clip == box.clip,
          "Shadows must not expand allocation, scroll geometry or hit-test clips");
    const auto list = f.paint();
    check(
        list.commands.size() == 5 && std::get<kumihimo::PushClip>(list.commands[0]).rect == *box.clip &&
            std::get<kumihimo::DrawShadow>(list.commands[1]) ==
                kumihimo::DrawShadow{{{box.border_box.origin.x - 2, box.border_box.origin.y + 4}, box.border_box.size},
                                     {.2f, .3f, .4f, .125f},
                                     4,
                                     8,
                                     false,
                                     {},
                                     0,
                                     0,
                                     true} &&
            std::holds_alternative<kumihimo::DrawRect>(list.commands[2]) &&
            std::holds_alternative<kumihimo::DrawBorder>(list.commands[3]) &&
            std::holds_alternative<kumihimo::PopClip>(list.commands[4]),
        "Shadow must precede fill/border under the ancestor clip, with multiplied opacity and owned data");
    style.box_shadow->inset = true;
    f.compute();
    const auto inset = f.paint();
    check(f.layout.boxes[1].border_box == box.border_box && f.layout.boxes[1].clip == box.clip &&
              inset.commands.size() == 5 && std::holds_alternative<kumihimo::DrawRect>(inset.commands[1]) &&
              std::get<kumihimo::DrawShadow>(inset.commands[2]) ==
                  kumihimo::DrawShadow{box.border_box,
                                       {.2f, .3f, .4f, .125f},
                                       4,
                                       8,
                                       true,
                                       {-2, 4},
                                       0,
                                       0,
                                       true,
                                       kumihimo::BorderOver{box.border, .25f}} &&
              std::holds_alternative<kumihimo::DrawBorder>(inset.commands[3]),
          "Inset shadows must follow the fill and precede borders, with retained bounds, offset and opacity");
    style.box_shadow->inset = false;
    check(std::get<kumihimo::DrawShadow>(inset.commands[2]).inset,
          "Paint must own inset parameters independently of subsequent style edits");
    style.box_shadow->color.a = 0;
    check(f.paint().commands.size() == 4, "Transparent shadows must emit nothing");
    style.box_shadow->color.a = 1;
    style.visibility = kumihimo::Visibility::hidden;
    f.compute();
    check(f.paint().commands.empty(), "Hidden casters must not emit shadows");
    style.visibility = kumihimo::Visibility::visible;
    for (bool inset : {false, true}) {
        style.box_shadow = kumihimo::BoxShadow{
            .offset = {-2, 4}, .color = {.2f, .3f, .4f, .5f}, .inset = inset, .blur = 6, .spread = -1};
        f.compute();
        const auto blurred = f.paint();
        const auto shadow = std::ranges::find_if(blurred.commands, [](const auto& command) {
            return std::holds_alternative<kumihimo::DrawShadow>(command);
        });
        check(shadow != blurred.commands.end() && std::get<kumihimo::DrawShadow>(*shadow).blur == 6 &&
                  std::get<kumihimo::DrawShadow>(*shadow).spread == -1 &&
                  std::get<kumihimo::DrawShadow>(*shadow).softness == 0 &&
                  std::get<kumihimo::DrawShadow>(*shadow).inset == inset,
              "Outer and inset shadows must carry their Gaussian blur and spread to the draw list");
    }
    style.box_shadow = kumihimo::BoxShadow{{-2, 4}, 8, {.2f, .3f, .4f, .5f}};
    style.box_shadow->softness = std::numeric_limits<float>::max();
    f.compute();
    const auto rejected = kumihimo::build_paint_list(f.input());
    check(!rejected && has(rejected.diagnostics, "geometry_overflow", "/nodes/1/commands/0/rect"),
          "Expanded shadow overflow must reject the whole paint list");

    // A shadow list paints from its end: each shadow beneath the ones before it, outer before the fill and
    // inset after it, transparent entries omitted.
    const kumihimo::BoxShadow key{{0, 2}, 2, {1, 0, 0, .5f}},
        ambient{.offset = {0, 8}, .color = {0, 1, 0, .5f}, .blur = 12}, rim{{1, 1}, 1, {0, 0, 1, .5f}, true},
        glow{{-1, -1}, 2, {1, 1, 0, .5f}, true}, hidden{{3, 3}, 1, {}};
    style.box_shadow = key;
    style.extra_shadows = {rim, ambient, hidden, glow};
    f.compute();
    const auto stacked = f.paint();
    const auto shadow_at = [&](std::size_t i) { return std::get<kumihimo::DrawShadow>(stacked.commands[i]); };
    check(stacked.commands.size() == 8 && shadow_at(1).color == kumihimo::Color{0, 1, 0, .125f} &&
              shadow_at(1).blur == 12 && shadow_at(2).color == kumihimo::Color{1, 0, 0, .125f} &&
              std::holds_alternative<kumihimo::DrawRect>(stacked.commands[3]) &&
              shadow_at(4).color == kumihimo::Color{1, 1, 0, .125f} && shadow_at(4).inset &&
              shadow_at(5).color == kumihimo::Color{0, 0, 1, .125f} && shadow_at(5).offset == kumihimo::Point{1, 1} &&
              std::holds_alternative<kumihimo::DrawBorder>(stacked.commands[6]),
          "Listed shadows must paint last first, outer before the fill and inset after it");
    style.box_shadow.reset();
    f.compute();
    const auto extras = f.paint();
    check(extras.commands.size() == 7 &&
              std::get<kumihimo::DrawShadow>(extras.commands[1]).color == kumihimo::Color{0, 1, 0, .125f} &&
              std::holds_alternative<kumihimo::DrawRect>(extras.commands[2]),
          "Extra shadows must paint without box_shadow");
    style.extra_shadows = {ambient, {{0, 0}, std::numeric_limits<float>::max(), {0, 0, 0, 1}}};
    f.compute();
    const auto far = kumihimo::build_paint_list(f.input());
    check(!far && has(far.diagnostics, "geometry_overflow", "/nodes/1/commands/0/rect"),
          "An extra shadow's expanded overflow must reject the whole paint list");
    style.extra_shadows.clear();
}

void gradient_backgrounds() {
    Fixture f(box({box()}));
    f.styles[0].opacity = .5f;
    auto& style = f.styles[1];
    style.height = Dimension::points(20);
    style.opacity = .5f;
    style.background = {0, 1, 0, 1};
    style.background_gradient = kumihimo::LinearGradient{{0, 0}, {1, 0}, {1, 0, 0, .5f}, {0, 0, 1, 1}};
    style.border = {1, 2, 3, 4};
    style.border_color = {1, 1, 1, 1};
    style.corner_radius = 5;
    f.compute();
    const auto paint = f.paint();
    check(paint.commands.size() == 2, "Gradient replaces solid background without adding layers");
    const auto& rect = std::get<kumihimo::DrawRect>(paint.commands[0]);
    check(rect.rect == f.layout.boxes[1].border_box && rect.corner_radius == 5 && rect.gradient &&
              std::get<kumihimo::LinearGradient>(*rect.gradient).start_color == kumihimo::Color{1, 0, 0, .125f} &&
              std::get<kumihimo::LinearGradient>(*rect.gradient).end_color == kumihimo::Color{0, 0, 1, .25f} &&
              std::holds_alternative<kumihimo::DrawBorder>(paint.commands[1]),
          "Gradient must preserve box geometry, border order and inherited per-command opacity");
    auto& gradient = std::get<kumihimo::LinearGradient>(*style.background_gradient);
    gradient.start_color.a = 0;
    gradient.end_color.a = 0;
    check(f.paint().commands.size() == 1, "Transparent gradient must not reveal the replaced solid background");
    gradient.stops = {{.1f, {1, 0, 0, .5f}}, {.4f, {0, 1, 0, 1}}, {.9f, {0, 0, 1, .25f}}};
    const auto multi = f.paint();
    const auto& stops =
        std::get<kumihimo::LinearGradient>(*std::get<kumihimo::DrawRect>(multi.commands[0]).gradient).stops;
    check(multi.commands.size() == 2 && stops[0] == kumihimo::GradientStop{.1f, {1, 0, 0, .125f}} &&
              stops[1] == kumihimo::GradientStop{.4f, {0, 1, 0, .25f}} &&
              stops[2] == kumihimo::GradientStop{.9f, {0, 0, 1, .0625f}} && gradient.stops[1].color.a == 1,
          "Every explicit stop must receive opacity in the owned draw list without mutating its style");
    for (auto& stop : gradient.stops) stop.color.a = 0;
    gradient.start_color.a = 1;
    check(f.paint().commands.size() == 1,
          "Explicit transparent stops must replace, not fall back to, shorthand colors");
    style.background_gradient =
        kumihimo::RadialGradient{.center = {.25f, .75f},
                                 .radius = {1, .5f},
                                 .stops = {{0, {1, 0, 0, .5f}}, {.4f, {0, 1, 0, 1}}, {1, {0, 0, 1, .25f}}}};
    const auto radial_paint = f.paint();
    const auto& radial_rect = std::get<kumihimo::DrawRect>(radial_paint.commands[0]);
    const auto& radial = std::get<kumihimo::RadialGradient>(*radial_rect.gradient);
    check(radial_paint.commands.size() == 2 && radial.center == kumihimo::Point{.25f, .75f} &&
              radial.radius == kumihimo::Size{1, .5f} && radial.stops[1].color.a == .25f &&
              std::get<kumihimo::RadialGradient>(*style.background_gradient).stops[1].color.a == 1 &&
              std::holds_alternative<kumihimo::DrawBorder>(radial_paint.commands[1]),
          "Radial fills must preserve geometry, owned stops, opacity and border order");
    style.background_gradient = kumihimo::ConicGradient{
        .center = {.25f, .75f}, .start_angle = -45, .stops = {{0, {1, 0, 0, .5f}}, {1, {0, 0, 1, 1}}}};
    const auto conic_paint = f.paint();
    const auto& conic =
        std::get<kumihimo::ConicGradient>(*std::get<kumihimo::DrawRect>(conic_paint.commands[0]).gradient);
    check(conic_paint.commands.size() == 2 && conic.center == kumihimo::Point{.25f, .75f} && conic.start_angle == -45 &&
              conic.stops[1].color.a == .25f && std::holds_alternative<kumihimo::DrawBorder>(conic_paint.commands[1]),
          "Conic fills must preserve geometry, owned stops, opacity and border order");
    style.background_gradient.reset();
    check(!std::get<kumihimo::DrawRect>(f.paint().commands[0]).gradient,
          "Removing a gradient must restore the ordinary solid background");
}

void gradient_borders() {
    Fixture f(box({box()}));
    f.styles[0].opacity = .5f;
    auto& style = f.styles[1];
    style.height = Dimension::points(20);
    style.background = {0, 1, 0, 1};
    style.border = {1, 2, 3, 4};
    style.corner_radius = 5;
    const kumihimo::Color red{1, 0, 0, 1}, blue{0, 0, 1, 1}, clear{0, 0, 1, 0};
    style.border_gradient = kumihimo::LinearGradient{{0, 0}, {1, 0}, red, blue};
    f.compute();
    const auto paint = f.paint();
    const auto& border = std::get<kumihimo::DrawBorder>(paint.commands.at(1));
    const auto& drawn = std::get<kumihimo::LinearGradient>(*border.gradient);
    check(paint.commands.size() == 2 && border.widths == style.border && border.corner_radius == 5 &&
              drawn.start_color == kumihimo::Color{1, 0, 0, .5f} && drawn.end_color == kumihimo::Color{0, 0, 1, .5f},
          "A gradient border must paint without a border color, faded with its box");
    const auto over = [&] { return *std::get<kumihimo::DrawRect>(f.paint().commands.at(0)).border; };
    check(over().alpha == .5f && !over().gradient, "Stops of one alpha must reach the fill beneath as that alpha");
    std::get<kumihimo::LinearGradient>(*style.border_gradient).end_color = clear;
    check(over().gradient == std::get<kumihimo::DrawBorder>(f.paint().commands.at(1)).gradient,
          "The fill beneath must know the alpha of a gradient that varies");
    style.border_color = red;
    style.border_gradient = kumihimo::ConicGradient{.start_color = clear, .end_color = clear};
    const auto hidden = f.paint();
    check(hidden.commands.size() == 1 && !std::get<kumihimo::DrawRect>(hidden.commands[0]).border,
          "A transparent gradient must not reveal the border color it replaces");
    style.border_gradient.reset();
    check(std::get<kumihimo::DrawBorder>(f.paint().commands.at(1)).color.a == .5f,
          "Removing the gradient must restore the border color");
}

void outlines() {
    Fixture f(box({box()}));
    auto& style = f.styles[0];
    style.background = {1, 1, 1, 1};
    style.border = {1, 1, 1, 1};
    style.border_color = {0, 0, 1, 1};
    style.corner_radius = 100;
    style.opacity = .5f;
    style.outline = kumihimo::Outline{2, 3, {1, 0, 0, .8f}, 4, 2, -1};
    f.compute({40, 20});
    const auto boxes = f.layout.boxes;
    const auto list = f.paint();
    check(list.commands.size() == 3 && std::holds_alternative<kumihimo::DrawBorder>(list.commands[1]),
          "Outlines must follow the background and unchanged inside border");
    const auto& stroke = std::get<kumihimo::DrawStroke>(list.commands[2]);
    check(stroke.rect == kumihimo::Rect{{-5, -5}, {50, 30}} && stroke.corner_radius == 15 && stroke.width == 2 &&
              stroke.color == kumihimo::Color{1, 0, 0, .4f} && stroke.dash_length == 4 && stroke.gap_length == 2 &&
              stroke.dash_offset == -1,
          "Outline expansion must preserve the clamped box radius, gap, pattern and inherited alpha");
    check(stroke.around == kumihimo::StrokeAround{{{0, 0}, {40, 20}}, 100, 3},
          "An outline must name the box it surrounds and its distance");
    const kumihimo::Color red{1, 0, 0, 1}, clear{0, 0, 1, 0};
    style.outline->gradient = kumihimo::LinearGradient{{0, 0}, {1, 0}, red, clear};
    style.outline->color = clear;
    const auto painted = f.paint();
    const auto& ring = std::get<kumihimo::DrawStroke>(painted.commands.at(2));
    check(ring.rect == stroke.rect && ring.around == stroke.around && ring.dash_length == 4 &&
              std::get<kumihimo::LinearGradient>(*ring.gradient).start_color == kumihimo::Color{1, 0, 0, .5f},
          "An outline's gradient must paint without a color, faded with its box");
    style.outline->color = red;
    style.outline->gradient = kumihimo::ConicGradient{.start_color = clear, .end_color = clear};
    check(f.paint().commands.size() == 2, "A transparent gradient must not reveal the outline color it replaces");
    style.outline->gradient.reset();
    style.background_shape = kumihimo::FillShape::ellipse;
    check(!std::get<kumihimo::DrawStroke>(f.paint().commands[2]).around,
          "An outline around an ellipse, which has no straight edges, must stay continuous");
    style.background_shape = kumihimo::FillShape::rectangle;
    style.outline.reset();
    f.compute({40, 20});
    check(f.layout.boxes == boxes && f.paint().commands.size() == 2,
          "Outlines must not alter layout boxes, padding, descendants or the legacy paint list when absent");
    style.corner_radius = 0;
    style.outline = kumihimo::Outline{1, 0, {1, 0, 0, 1}};
    f.compute({40, 20});
    check(std::get<kumihimo::DrawStroke>(f.paint().commands[2]).corner_radius == 0,
          "Square outlines must retain square joins");
    style.outline->width = 0;
    check(f.paint().commands.size() == 2, "Zero-width outlines must not emit commands");
    style.outline->width = 1;
    style.outline->offset = std::numeric_limits<float>::max();
    const auto rejected = kumihimo::build_paint_list(f.input());
    check(!rejected && has(rejected.diagnostics, "geometry_overflow", "/nodes/0/outline"),
          "Unrepresentable outside decoration must reject without a partial paint list");
}

void visibility_display_and_empty() {
    Fixture f(box({box({text("omitted")}), box({text("visible child")}), text(""), text("transparent")}));
    f.styles[0].background = {1, 0, 0, 1};
    f.styles[1].display = kumihimo::Display::none;
    f.styles[3].visibility = kumihimo::Visibility::hidden;
    f.styles[3].opacity = 0.5f;
    f.styles[3].background = {0, 1, 0, 1};
    f.styles[6].color.a = 0;
    f.compute();
    auto list = f.paint();
    check(list.commands.size() == 2, "None subtrees, hidden boxes, empty and transparent text must emit nothing");
    check(std::get<kumihimo::DrawGlyphRun>(list.commands[1]).color.a == 0.5f,
          "Locally visible child of hidden box must paint with ancestor opacity");
    f.styles[0].opacity = 0;
    check(f.paint().commands.empty(), "Zero ancestor opacity must suppress descendant commands");
    f.styles[0].display = kumihimo::Display::none;
    f.compute();
    check(f.layout.boxes.empty() && f.paint().commands.empty(), "Non-displayed root must produce an empty list");

    Fixture defaults(box());
    defaults.styles[0].border = {2, 2, 2, 2};
    defaults.compute();
    check(defaults.paint().commands.empty(), "Transparent backgrounds/borders must emit nothing");
    defaults.styles[0].border_color = {1, 1, 1, 1};
    defaults.styles[0].border = {};
    defaults.compute({0, 0});
    check(defaults.paint().commands.empty(), "Zero-width border must emit nothing even when opaque");
}

void clip_runs() {
    // Preorder: 0 root (clips), 1 first, 2 nested (clips), 3 inner, 4 last.
    Fixture f(box({box(), box({box()}), box()}));
    f.styles[0].padding = {4, 4, 4, 4};
    f.styles[0].overflow = kumihimo::Overflow::clip;
    f.styles[2].height = Dimension::points(20);
    f.styles[2].overflow = kumihimo::Overflow::clip;
    f.styles[3].height = Dimension::points(30);
    for (auto& style : f.styles) style.background = {1, 1, 1, 1};
    f.styles[1].background = {};
    f.compute({100, 30});
    const auto& boxes = f.layout.boxes;
    const auto list = f.paint();
    const kumihimo::UiDrawList expected{{
        kumihimo::DrawRect{boxes[0].border_box, {1, 1, 1, 1}},
        kumihimo::PushClip{*boxes[2].clip},
        kumihimo::DrawRect{boxes[2].border_box, {1, 1, 1, 1}},
        kumihimo::PopClip{},
        kumihimo::PushClip{*boxes[3].clip},
        kumihimo::DrawRect{boxes[3].border_box, {1, 1, 1, 1}},
        kumihimo::PopClip{},
        kumihimo::PushClip{*boxes[4].clip},
        kumihimo::DrawRect{boxes[4].border_box, {1, 1, 1, 1}},
        kumihimo::PopClip{},
    }};
    check(list == expected, "Each emitting box must paint inside its own recorded clip");
    check(*boxes[3].clip == kumihimo::intersect(*boxes[2].clip, boxes[2].padding_box()), "Nested clip differs");

    f.styles[3].background = {};
    f.styles[4].background = {};
    f.styles[1].background = {1, 1, 1, 1};
    check(f.paint().commands.size() == 5, "Adjacent boxes under one clip must share a push/pop pair");

    f.styles[2].overflow = kumihimo::Overflow::visible;
    check(has(kumihimo::validate(f.input()), "layout_clip", "/layout/boxes/3/clip"), "Stale clip accepted");
    f.compute({100, 30});
    f.layout.boxes[1].clip->size.width = std::numeric_limits<float>::infinity();
    const auto invalid = kumihimo::validate(f.input());
    check(has(invalid, "invalid_number", "/layout/boxes/1/clip/size/width") &&
              has(invalid, "layout_clip", "/layout/boxes/1/clip"),
          "Non-finite clip accepted");
}

void layers() {
    using namespace kumihimo;
    // Preorder: 0 root (clips), 1 layer, 2 child, 3 nested layer, 4 sibling.
    Fixture f(box({box({box(), box()}), box()}));
    f.styles[0].padding = {4, 4, 4, 4};
    f.styles[0].overflow = Overflow::clip;
    for (auto& style : f.styles) {
        style.background = {1, 1, 1, 1};
        style.height = Dimension::points(10);
    }
    f.styles[0].height = {};
    f.styles[1].height = {};
    f.styles[1].composition = Composition::layer;
    f.styles[1].opacity = .5f;

    f.styles[2].opacity = .5f;
    f.styles[3].composition = Composition::layer;
    f.styles[3].opacity = .8f;
    f.compute();
    const auto& boxes = f.layout.boxes;
    const auto white = [](float alpha) { return Color{1, 1, 1, alpha}; };
    const auto clip = *boxes[1].clip;
    UiDrawList expected{{DrawRect{boxes[0].border_box, white(1)}, PushClip{clip}, PushLayer{.5f},
                         DrawRect{boxes[1].border_box, white(1)}, DrawRect{boxes[2].border_box, white(.5f)},
                         PushLayer{.8f}, DrawRect{boxes[3].border_box, white(1)}, PopLayer{}, PopLayer{},
                         DrawRect{boxes[4].border_box, white(1)}, PopClip{}}};
    check(f.paint() == expected, "Layer subtrees paint relative to the layer, which composes with its own opacity");

    f.styles[0].opacity = .5f;
    expected.commands[0] = DrawRect{boxes[0].border_box, white(.5f)};
    expected.commands[2] = PushLayer{.25f};
    expected.commands[9] = DrawRect{boxes[4].border_box, white(.5f)};
    check(f.paint() == expected, "Ancestor opacity attenuates the layer once, not its commands");
    f.styles[0].opacity = 1;

    f.styles[1].visibility = Visibility::hidden;
    f.compute();
    auto list = f.paint();
    check(list.commands.size() == 10 && std::get<PushLayer>(list.commands[2]) == PushLayer{.5f} &&
              std::get<DrawRect>(list.commands[3]) == DrawRect{boxes[2].border_box, white(.5f)},
          "A hidden layer node still collects its visible descendants");
    f.styles[1].visibility = Visibility::visible;
    f.compute();

    for (const auto i : {1, 2, 3}) f.styles[std::size_t(i)].background = {};
    const UiDrawList omitted{
        {DrawRect{boxes[0].border_box, white(1)}, PushClip{clip}, DrawRect{boxes[4].border_box, white(1)}, PopClip{}}};
    check(f.paint() == omitted, "Layers that paint nothing must be omitted");
    for (const auto i : {1, 2, 3}) f.styles[std::size_t(i)].background = white(1);
    f.styles[1].opacity = 0;
    check(f.paint() == omitted, "A layer with zero cumulative opacity omits its whole subtree");
    f.styles[1].opacity = .5f;

    f.styles[0].composition = Composition::layer;
    list = f.paint();
    check(std::get<PushLayer>(list.commands.front()) == PushLayer{1} &&
              std::holds_alternative<PopLayer>(list.commands.back()) &&
              std::holds_alternative<PopClip>(list.commands[list.commands.size() - 2]) &&
              std::get<PushClip>(list.commands[2]) == PushClip{clip},
          "An unclipped layer pushes its descendants' clips inside itself");
    for (const auto& command : list.commands)
        check(!std::holds_alternative<DrawRect>(command) || std::get<DrawRect>(command).color.a == 1 ||
                  std::get<DrawRect>(command).color.a == .5f,
              "Layer content keeps relative opacity");

    f.styles[0].composition = Composition::direct;
    f.styles[1].composition = Composition::direct;
    f.styles[1].backdrop_blur = 4.f;
    f.styles[1].corner_radius = 3.f;
    f.styles[1].transform.translation = {2, 1};
    f.styles[1].transform.scale = {1.25f, .75f};
    for (const auto i : {1, 2, 3}) f.styles[std::size_t(i)].background = {};
    f.compute();
    const auto& frosted = f.layout.boxes[1];
    list = f.paint();
    check(std::get<PushLayer>(list.commands[2]) ==
                  PushLayer{.5f, LayerBackdropBlur{frosted.border_box,
                                                   4,
                                                   3,
                                                   {{frosted.transform.tx, frosted.transform.ty},
                                                    {frosted.transform.a, frosted.transform.d}}}} &&
              std::holds_alternative<PopLayer>(list.commands[3]),
          "A visible blur-only node emits one isolated layer with its transformed border box and opacity");
    f.styles[1].visibility = Visibility::hidden;
    f.compute();
    check(f.paint() == omitted, "A hidden node does not blur earlier drawing");

    // A mask makes its box a layer over the border box in the box's own transform, beside a blur and under group opacity.
    f.styles[1].visibility = Visibility::visible;
    f.compute();
    f.styles[1].backdrop_blur = 0;
    f.styles[1].mask = LinearGradient{{0, 0}, {0, 1}, white(1), white(0)};
    check(f.styles[1].composition == Composition::direct && f.paint() == omitted, "A mask over nothing is omitted");
    f.styles[2].background = white(1);
    f.styles[1].transform.rotation = 30;
    f.compute();
    list = f.paint();
    const LayerMask fade{f.layout.boxes[1].border_box, *f.styles[1].mask, f.layout.boxes[1].transform};
    check(!fade.transform.upright() &&
              std::ranges::count(list.commands, DrawCommand{PushLayer{.5f, std::nullopt, std::nullopt, fade}}) == 1 &&
              std::ranges::any_of(list.commands,
                                  [](const DrawCommand& c) {
                                      const auto* rect = std::get_if<DrawRect>(&c);
                                      return rect && rect->color.a == 1;
                                  }),
          "A masked box paints at full strength into one layer that composes with its opacity and its mask");
    f.styles[1].transform.rotation = 0;
    f.styles[1].backdrop_blur = 4;
    f.compute();
    list = f.paint();
    const auto both =
        std::ranges::find_if(list.commands, [](const DrawCommand& c) { return std::holds_alternative<PushLayer>(c); });
    check(both != list.commands.end() && std::get<PushLayer>(*both).backdrop_blur && std::get<PushLayer>(*both).mask &&
              std::ranges::count_if(list.commands,
                                    [](const DrawCommand& c) { return std::holds_alternative<PushLayer>(c); }) == 1,
          "One layer both blurs its backdrop and fades by its mask");
    f.styles[1].color_matrix = ColorMatrix::saturation(0);
    auto recolored = list;
    std::get<PushLayer>(recolored.commands[std::size_t(both - list.commands.begin())]).color_matrix =
        f.styles[1].color_matrix;
    check(f.paint() == recolored, "The same layer recolors the box");
    f.styles[1].backdrop_blur = 0;
    f.styles[1].mask.reset();
    list = f.paint();
    check(std::ranges::count(list.commands, DrawCommand{PushLayer{.5f, std::nullopt, std::nullopt, std::nullopt,
                                                                  ColorMatrix::saturation(0)}}) == 1,
          "A color matrix alone makes its box a layer");
    f.styles[1].color_matrix.reset();
    f.styles[1].blur = 3;
    list = f.paint();
    check(std::ranges::count(list.commands, DrawCommand{PushLayer{.5f, std::nullopt, std::nullopt, std::nullopt,
                                                                  std::nullopt, 3}}) == 1,
          "A blur alone makes its box a layer");
    f.styles[1].blur = 0;
    LayerEffect shake{.shader = "test.shake", .time = 1, .time_rate = 2, .reach = 3};
    shake.named_parameters = NamedShaderParameters{{"amount", 1.f}};
    shake.parameter_animation["amount"].keyframes = {{0, 1.f}, {2, 3.f}};
    f.styles[1].effect = shake;
    auto timed = f.input();
    timed.host_time = 1;
    const auto shaken = build_paint_list(timed);
    check(bool(shaken), "An effect is painted");
    const auto asked = std::ranges::find_if(shaken.value->commands, [](const DrawCommand& c) {
        const auto* layer = std::get_if<PushLayer>(&c);
        return layer && layer->effect;
    });
    check(asked != shaken.value->commands.end(), "An effect alone makes its box a layer");
    const auto& effect = *std::get<PushLayer>(*asked).effect;
    check(effect.rect == f.layout.boxes[1].border_box && effect.request.time == 3 && effect.request.reach == 3 &&
              effect.request.named_parameters == NamedShaderParameters{{"amount", 2.f}} &&
              effect.request.parameter_animation.empty() && effect.parameter_animation_active,
          "An effect takes its box and the values of the painted time");
    timed.host_time = 3;
    const auto rested = build_paint_list(timed);
    check(rested && std::ranges::none_of(rested.value->commands,
                                         [](const DrawCommand& c) {
                                             const auto* layer = std::get_if<PushLayer>(&c);
                                             return layer && layer->effect && layer->effect->parameter_animation_active;
                                         }),
          "A track that ended asks for no frames");
    f.styles[1].effect->time = std::numeric_limits<float>::max();
    f.styles[1].effect->time_rate = std::numeric_limits<float>::max();
    const auto late = build_paint_list(timed);
    check(!late && has(late.diagnostics, "time_overflow", "/nodes/1/effect/time"), "An effect's time must stay finite");

    // Nine nested layer nodes exceed the surface limit at the ninth.
    UiNode chain = box();
    for (std::size_t i = 0; i < max_draw_layer_depth; ++i) chain = box({std::move(chain)});
    Fixture deep(std::move(chain));
    for (auto& style : deep.styles) {
        style.composition = Composition::layer;
        style.background = white(1);
    }
    deep.compute();
    const auto rejected = build_paint_list(deep.input());
    check(!rejected && rejected.diagnostics.size() == 1 &&
              has(rejected.diagnostics, "layer_limit", "/nodes/8/composition"),
          "Paint must reject layers nested beyond max_draw_layer_depth");
    deep.styles[8].composition = Composition::direct;
    const auto accepted = deep.paint();
    check(std::count_if(accepted.commands.begin(), accepted.commands.end(),
                        [](const DrawCommand& c) { return std::holds_alternative<PushLayer>(c); }) == 8,
          "Eight nested layers are allowed");
    deep.styles[8].mask = LinearGradient{{0, 0}, {0, 1}, white(1), white(0)};
    const auto masked = build_paint_list(deep.input());
    check(!masked && has(masked.diagnostics, "layer_limit", "/nodes/8/mask"),
          "A mask past the layer limit is reported at its own field");
    deep.styles[8].mask.reset();
    deep.styles[8].color_matrix = ColorMatrix{};
    const auto unlayered = build_paint_list(deep.input());
    check(!unlayered && has(unlayered.diagnostics, "layer_limit", "/nodes/8/color_matrix"),
          "A color matrix past the layer limit is reported at its own field");
    deep.styles[8].color_matrix.reset();
    deep.styles[8].blur = 1;
    const auto softened = build_paint_list(deep.input());
    check(!softened && has(softened.diagnostics, "layer_limit", "/nodes/8/blur"),
          "A blur past the layer limit is reported at its own field");
    deep.styles[8].blur = 0;
    deep.styles[8].effect = shake;
    const auto redrawn = build_paint_list(deep.input());
    check(!redrawn && has(redrawn.diagnostics, "layer_limit", "/nodes/8/effect"),
          "An effect past the layer limit is reported at its own field");
}

// Paint pushes a border box around descendants only where something meets the inside of the border.
void border_boxes() {
    using namespace kumihimo;
    // Preorder: 0 root, 1 bordered, 2 plain, 3 filled, 4 after it.
    Fixture f(box({box({box({box()})}), box()}));
    const Color white{1, 1, 1, 1};
    f.styles[1].border = {1, 1, 1, 1};
    f.styles[1].border_color = white;
    f.styles[3].background = f.styles[4].background = white;
    f.styles[3].height = f.styles[4].height = Dimension::points(10);
    const auto count = [](const UiDrawList& list) {
        return std::ranges::count_if(list.commands,
                                     [](const DrawCommand& c) { return std::holds_alternative<PushBorderBox>(c); });
    };
    f.compute();
    const auto& boxes = f.layout.boxes;
    const DrawBorder border{boxes[1].border_box, f.styles[1].border, white};
    const PushBorderBox pushed{boxes[1].border_box, f.styles[1].border};
    check(f.paint() == UiDrawList{{border, pushed, DrawRect{boxes[3].border_box, white}, PopBorderBox{},
                                   DrawRect{boxes[4].border_box, white}}},
          "A border box surrounds the descendants of a border that one of them meets, however deep");

    f.styles[1].overflow = Overflow::clip;
    f.styles[1].clip_shape = ClipShape::background;
    f.compute();
    check(f.paint() == UiDrawList{{border, pushed, PushClip{boxes[1].padding_box()},
                                   PushLayer{1, std::nullopt, LayerClip{boxes[1].padding_box()}},
                                   DrawRect{boxes[3].border_box, white}, PopLayer{}, PopBorderBox{}, PopClip{},
                                   DrawRect{boxes[4].border_box, white}}},
          "A clip and a mask inside a border are pushed within its border box");
    f.styles[1].composition = Composition::layer;
    f.styles[1].transform = {{3, 2}, {1.5f, 1}};
    f.compute();
    check(count(f.paint()) == 1, "A transformed layer keeps its border box inside it");

    f.styles[1] = {};
    f.styles[1].border = {1, 1, 1, 1};
    f.styles[1].border_color = white;
    f.styles[1].padding = {2, 2, 2, 2};
    f.compute();
    check(count(f.paint()) == 0, "Content apart from the border needs no border box");
    f.styles[1].padding = {};
    f.styles[1].border_color = {};
    f.compute();
    check(count(f.paint()) == 0, "A border that does not show needs no border box");
}
void clip_shapes() {
    using namespace kumihimo;
    // Preorder: 0 clipping root, 1 child, 2 grandchild.
    Fixture f(box({box({box()})}));
    const Color white{1, 1, 1, 1};
    f.styles[0].overflow = Overflow::clip;
    f.styles[0].clip_shape = ClipShape::background;
    f.styles[0].border = {2, 1, 2, 1};
    f.styles[0].padding = {4, 4, 4, 4};
    f.styles[0].corner_radius = 8;
    f.styles[0].background = white;
    f.styles[1].background = white;
    f.styles[1].height = Dimension::points(10);
    f.styles[2].background = white;
    f.styles[2].height = Dimension::points(4);
    f.compute();
    const auto& boxes = f.layout.boxes;
    const LayerClip clip{boxes[0].padding_box(), 6};
    UiDrawList expected{{DrawRect{boxes[0].border_box, white, 8}, PushClip{*boxes[1].clip},
                         PushLayer{1, std::nullopt, clip}, DrawRect{boxes[1].border_box, white},
                         DrawRect{boxes[2].border_box, white}, PopLayer{}, PopClip{}}};
    std::get<DrawRect>(expected.commands[0]).antialias = true; // The rounded box alone; its children are square.
    check(f.paint() == expected,
          "A box clipping to its background composes its descendants once through its inner rounded shape");

    f.styles[0].background_shape = FillShape::ellipse;
    std::get<DrawRect>(expected.commands[0]).shape = FillShape::ellipse;
    std::get<PushLayer>(expected.commands[2]).clip->shape = FillShape::ellipse;
    check(f.paint() == expected, "An elliptical background clips its descendants to the padding box's ellipse");
    f.styles[0].background_shape = FillShape::rectangle;
    std::get<DrawRect>(expected.commands[0]).shape = FillShape::rectangle;
    std::get<PushLayer>(expected.commands[2]).clip->shape = FillShape::rectangle;

    f.styles[0].corner_radius = 1;
    std::get<DrawRect>(expected.commands[0]).corner_radius = 1;
    std::get<PushLayer>(expected.commands[2]).clip->corner_radius = 0;
    check(f.paint() == expected, "Borders wider than the radius leave square inner corners");
    f.styles[0].corner_radius = 8;

    f.styles[0].transform = {{3, 2}, {1.5f, 1}};
    f.compute();
    const auto transformed = f.paint();
    const auto* layer = std::get_if<PushLayer>(&transformed.commands[4]);
    check(layer && layer->clip && layer->clip->transform == f.styles[0].transform &&
              layer->clip->rect == boxes[0].padding_box(),
          "The clip follows the box's presentation transform");
    f.styles[0].transform = {};
    f.compute();

    UiDrawList rectangular{{DrawRect{boxes[0].border_box, white, 8}, PushClip{*boxes[1].clip},
                            DrawRect{boxes[1].border_box, white}, DrawRect{boxes[2].border_box, white}, PopClip{}}};
    std::get<DrawRect>(rectangular.commands[0]).antialias = true;
    f.styles[0].clip_shape = ClipShape::box;
    check(f.paint() == rectangular, "The default clip shape stays the rectangular padding box");
    f.styles[0].clip_shape = ClipShape::background;
    f.styles[1].background = f.styles[2].background = Color{};
    check(f.paint() == UiDrawList{{rectangular.commands[0]}}, "Descendants that paint nothing open no layer");
    f.styles[0].overflow = Overflow::visible;
    f.styles[1].background = f.styles[2].background = white;
    f.compute();
    for (const auto& command : f.paint().commands)
        check(!std::holds_alternative<PushLayer>(command), "A box that does not clip ignores its clip shape");

    // Nine nested clipping boxes exceed the eight-layer limit at the ninth.
    UiNode chain = box();
    for (int i = 0; i < 9; ++i) chain = box({std::move(chain)});
    Fixture deep(std::move(chain));
    for (auto& style : deep.styles) {
        style.overflow = Overflow::clip;
        style.clip_shape = ClipShape::background;
        style.background = white;
        style.padding = {1, 1, 1, 1};
    }
    deep.compute();
    const auto rejected = build_paint_list(deep.input());
    check(!rejected && has(rejected.diagnostics, "layer_limit", "/nodes/8/clip_shape"),
          "Clip shape layers count toward the layer nesting limit");
}

void invalid_input_and_topology() {
    const auto missing = kumihimo::build_paint_list({});
    check(!missing && missing.diagnostics.size() == 3 && has(missing.diagnostics, "missing_input", "/layout"),
          "Missing paint dependencies accepted");
    Fixture f(box({text("label"), box()}));
    f.compute();
    auto input = f.input();
    input.styles = input.styles.first(1);
    check(has(kumihimo::validate(input), "style_count", "/styles"), "Wrong style count accepted");
    f.styles[2].opacity = 2;
    check(has(kumihimo::validate(f.input()), "out_of_range", "/styles/2/opacity"), "Invalid style accepted");
    f.styles[2].opacity = 1;
    const auto original = f.layout;
    Fixture other(box());
    f.layout.boxes[0].node = other.tree->root();
    check(has(kumihimo::validate(f.input()), "layout_node", "/layout/boxes/0/node"), "Foreign tree handle accepted");
    f.layout = original;
    std::swap(f.layout.boxes[1], f.layout.boxes[2]);
    check(has(kumihimo::validate(f.input()), "layout_node", "/layout/boxes/1/node"), "Reordered boxes accepted");
    f.layout = original;
    f.layout.boxes[1].parent = 2;
    check(has(kumihimo::validate(f.input()), "layout_parent", "/layout/boxes/1/parent"), "Forward parent accepted");
    f.layout = original;
    f.layout.boxes.pop_back();
    check(has(kumihimo::validate(f.input()), "layout_count", "/layout/boxes"), "Missing box accepted");
    f.layout = original;
    f.layout.boxes.push_back(original.boxes[0]);
    check(!kumihimo::build_paint_list(f.input()), "Extra box accepted");
    f.layout = original;
    f.styles[1].display = kumihimo::Display::none;
    check(!kumihimo::build_paint_list(f.input()), "Stale display topology accepted");
    f.styles[1].display = kumihimo::Display::flex;
    f.styles[1].padding.left = 2;
    check(has(kumihimo::validate(f.input()), "layout_style", "/layout/boxes/1"), "Stale padding accepted");
    f.styles[1].padding.left = 0;
    f.layout.boxes[1].visible = false;
    check(has(kumihimo::validate(f.input()), "layout_style", "/layout/boxes/1"), "Stale visibility accepted");
    f.layout = original;
    f.layout.boxes[1].border_box.size.width = -1;
    check(has(kumihimo::validate(f.input()), "out_of_range", "/layout/boxes/1/border_box/size/width"),
          "Negative layout size accepted");
    f.layout = original;
    f.layout.boxes[1].border_box.origin.x = std::numeric_limits<float>::infinity();
    check(has(kumihimo::validate(f.input()), "invalid_number", "/layout/boxes/1/border_box/origin/x"),
          "Non-finite layout geometry accepted");
    check(!kumihimo::build_paint_list(f.input()), "Invalid input exposed a partial draw list");
}

class InjectedShaper final : public kumihimo::TextShaper {
public:
    enum class Mode { failure, silent_failure, malformed, warning, error_with_value } mode = Mode::failure;
    int calls = 0;
    kumihimo::PlaceholderTextShaper placeholder;
    kumihimo::Result<kumihimo::TextMetrics> measure(std::string_view text, const kumihimo::TextStyle& style,
                                                    const kumihimo::TextConstraints& constraints) override {
        return placeholder.measure(text, style, constraints);
    }
    kumihimo::Result<kumihimo::GlyphRun> shape(std::string_view text, const kumihimo::TextStyle& style,
                                               const kumihimo::TextConstraints& constraints) override {
        ++calls;
        if (mode == Mode::failure)
            return {std::nullopt,
                    {{"font_missing", kumihimo::Severity::error, "/style/font", "Font unavailable.", {}}}};
        if (mode == Mode::silent_failure) return {};
        auto result = placeholder.shape(text, style, constraints);
        if (mode == Mode::malformed) result.value->glyphs[0].position.x = std::numeric_limits<float>::quiet_NaN();
        if (mode == Mode::warning || mode == Mode::error_with_value)
            result.diagnostics.push_back(
                {"font_fallback",
                 mode == Mode::warning ? kumihimo::Severity::warning : kumihimo::Severity::error,
                 "/style/font",
                 "Fallback font used.",
                 {}});
        return result;
    }
};

void shaping_failures_and_warnings() {
    Fixture f(box({text("abc")}));
    f.styles[0].background = {1, 0, 0, 1};
    f.compute();
    InjectedShaper injected;
    auto input = f.input();
    input.text = &injected;
    auto result = kumihimo::build_paint_list(input);
    check(!result && has(result.diagnostics, "font_missing", "/nodes/1/style/font"),
          "Shaping failure must be located and discard preceding background commands");
    injected.mode = InjectedShaper::Mode::silent_failure;
    result = kumihimo::build_paint_list(input);
    check(!result && has(result.diagnostics, "text_shape_failed", "/nodes/1/text"), "Silent shaping failure accepted");
    injected.mode = InjectedShaper::Mode::malformed;
    result = kumihimo::build_paint_list(input);
    check(!result && has(result.diagnostics, "invalid_number", "/nodes/1/commands/0/run/glyphs/0/position/x"),
          "Malformed injected glyph positions accepted");
    injected.mode = InjectedShaper::Mode::warning;
    result = kumihimo::build_paint_list(input);
    check(result && result.diagnostics.size() == 1 && result.diagnostics[0].path == "/nodes/1/style/font" &&
              result.diagnostics[0].severity == kumihimo::Severity::warning,
          "Successful shaping warning lost");
    injected.mode = InjectedShaper::Mode::error_with_value;
    check(!kumihimo::build_paint_list(input), "Error diagnostic accompanied by a glyph run must still fail");
    const int before = injected.calls;
    f.styles[1].color.a = 0;
    check(kumihimo::build_paint_list(input) && injected.calls == before, "Transparent text must not call the shaper");
}

} // namespace

void text_editing() {
    // 0 root (clips), 1 text, 2 box.
    Fixture f(box({text("ab"), box()}));
    f.styles[0].overflow = kumihimo::Overflow::clip;
    f.styles[1].padding = {2, 3, 2, 3};
    f.styles[1].color = {0, 0, 0, 1};
    f.styles[1].opacity = 0.5f;
    f.compute();
    const auto label = *f.tree->children(f.tree->root()).begin();
    const auto origin = f.layout.boxes[1].content_box().origin;
    const std::vector<kumihimo::TextEditingPaint> editing{{label,
                                                           {{{0, 0}, {8, 12}}, {{4, 12}, {0, 12}}},
                                                           {0, 0, 1, 0.5f},
                                                           kumihimo::Rect{{8, 0}, {1, 12}},
                                                           {1, 0, 0, 1}}};
    auto input = f.input();
    input.text_editing = editing;
    const auto result = kumihimo::build_paint_list(input);
    check(result && result.diagnostics.empty(), "Valid editing paint rejected");
    const auto& commands = result.value->commands;
    check(commands.size() == 5 && std::holds_alternative<kumihimo::PushClip>(commands[0]) &&
              std::holds_alternative<kumihimo::PopClip>(commands[4]),
          "Editing paint shares the text's recorded clip");
    check(std::get<kumihimo::DrawRect>(commands[1]) ==
              kumihimo::DrawRect{{{origin.x, origin.y}, {8, 12}}, {0, 0, 1, 0.25f}},
          "Selection paints under the glyphs at the content origin with the node's opacity; empty rectangles drop");
    check(std::holds_alternative<kumihimo::DrawGlyphRun>(commands[2]) &&
              std::get<kumihimo::DrawRect>(commands[3]) ==
                  kumihimo::DrawRect{{{origin.x + 8, origin.y}, {1, 12}}, {1, 0, 0, 0.5f}},
          "The caret paints above the glyphs");

    f.styles[1].color = {};
    const auto invisible = kumihimo::build_paint_list(input);
    check(invisible && invisible.value->commands.size() == 4, "Editing paints without visible glyphs");

    auto invalid = editing;
    invalid.push_back(editing[0]);
    invalid.push_back({f.tree->root()});
    invalid[0].selection[0].size.width = -1;
    invalid[0].caret_color.a = 2;
    input.text_editing = invalid;
    const auto rejected = kumihimo::validate(input);
    check(has(rejected, "text_editing_node", "/text_editing/1/node") &&
              has(rejected, "text_editing_node", "/text_editing/2/node") &&
              has(rejected, "out_of_range", "/text_editing/0/selection/0/size/width") &&
              has(rejected, "out_of_range", "/text_editing/0/caret_color/a") && !kumihimo::build_paint_list(input),
          "Duplicate, non-text and malformed editing presentations reject");
    invalid = editing;
    invalid[0].caret->origin.x = invalid[0].caret->size.width = std::numeric_limits<float>::max();
    input.text_editing = invalid;
    check(has(kumihimo::build_paint_list(input).diagnostics, "geometry_overflow", "/nodes/1/text_editing/caret"),
          "Editing geometry that leaves float range rejects");
}

void child_presence() {
    using namespace kumihimo;
    const auto named = [](std::string id, std::vector<UiNode> children = {}) {
        auto node = box(std::move(children));
        node.id = std::move(id);
        return node;
    };
    Fixture populated(named("root", {named("stack", {named("notice", {text("Done")})}), named("popup")}));
    Fixture empty(named("root", {named("stack"), named("popup")}));
    for (auto* fixture : {&populated, &empty}) {
        auto& stack = fixture->styles[1];
        stack.child_presence = ChildPresence{{1.f, Easing::linear}, {2.f, Easing::linear}};
        fixture->styles.back().position = Position::absolute;
        fixture->styles.back().background = {0, 0, 1, 1};
        fixture->styles.back().height = Dimension::points(16);
    }
    populated.styles[2].background = {1, 0, 0, 1};
    populated.styles[2].backdrop_blur = 5.f;
    populated.styles[2].mask = LinearGradient{{0, 0}, {0, 1}, {0, 0, 0, 1}, {0, 0, 0, 0}};
    populated.styles[2].color_matrix = ColorMatrix::saturation(0);
    populated.styles[2].blur = 2;
    populated.styles[2].effect = LayerEffect{"test.shake"};
    populated.styles[2].height = Dimension::points(24);
    populated.compute();
    empty.compute();

    PresenceTransitions motion;
    const auto paint = [&](Fixture& fixture, double now) {
        auto input = fixture.input();
        input.host_time = now;
        auto result = build_paint_list(input, motion);
        check(result && result.diagnostics.empty() && validate(*result.value).empty(), "Valid presence paint");
        return std::move(*result.value);
    };
    const auto alpha = [](const UiDrawList& list) {
        for (const auto& command : list.commands)
            if (const auto* layer = std::get_if<PushLayer>(&command)) return layer->opacity;
        return 0.f;
    };
    check(paint(populated, 0) == populated.paint(), "A populated first frame is settled");
    check(alpha(paint(empty, 1)) == 1.f, "Removal starts with the previous pixels");
    const auto half = paint(empty, 2);
    check(alpha(half) == .5f && motion.running(2) &&
              std::get<PushLayer>(half.commands.front()).backdrop_blur ==
                  LayerBackdropBlur{populated.layout.boxes[2].border_box, 5.f} &&
              std::get<PushLayer>(half.commands.front()).mask ==
                  LayerMask{populated.layout.boxes[2].border_box, *populated.styles[2].mask} &&
              std::get<PushLayer>(half.commands.front()).color_matrix == populated.styles[2].color_matrix &&
              std::get<PushLayer>(half.commands.front()).blur == 2 &&
              std::get<PushLayer>(half.commands.front()).effect ==
                  LayerEffectPass{{"test.shake"}, populated.layout.boxes[2].border_box} &&
              std::get<DrawRect>(half.commands.back()).color == empty.styles.back().background &&
              std::any_of(half.commands.begin(), half.commands.end(),
                          [](const DrawCommand& command) { return std::holds_alternative<DrawGlyphRun>(command); }),
          "A removed group keeps its complete paint under later siblings at half opacity");

    auto invalid = populated.input();
    invalid.host_time = 1.5;
    const auto rejected = build_paint_list(invalid, motion);
    check(!rejected && has(rejected.diagnostics, "presence_time", "/host_time") && paint(empty, 2) == half,
          "Time reversal leaves the last committed exit intact");
    check(alpha(paint(populated, 2)) == .5f && alpha(paint(populated, 2.5)) == .75f,
          "Reinsertion reuses the sampled exit opacity and eases back to full");
    check(paint(populated, 3) == populated.paint() && !motion.running(3), "Reinsertion settles at ordinary paint");
    paint(empty, 4);
    check(paint(empty, 6) == empty.paint() && !motion.running(6), "Completed exits retire exactly at their endpoint");
    check(paint(populated, 7) == empty.paint() && alpha(paint(populated, 7.5)) == .5f,
          "A new child enters from zero opacity");
    motion.clear();
    check(paint(populated, 0) == populated.paint(), "Clearing resets history and the clock origin");

    // A delay holds the start; a curve that passes its target stays within full opacity.
    for (auto* fixture : {&populated, &empty})
        fixture->styles[1].child_presence =
            ChildPresence{{1, Easing::linear, 1}, {1, Easing::linear, 1, CubicBezier{.5f, 3, .5f, 3}}};
    motion.clear();
    paint(populated, 0);
    check(alpha(paint(empty, 1)) == 1 && alpha(paint(empty, 1.9)) == 1 && motion.running(2.9) &&
              alpha(paint(empty, 2.5)) == 0 && paint(empty, 3) == empty.paint() && !motion.running(3),
          "A delayed exit must hold, stay within its opacity range and end after its delay and duration");
    paint(populated, 4);
    check(alpha(paint(populated, 5)) == 0 && alpha(paint(populated, 5.5)) == .5f &&
              paint(populated, 6) == populated.paint(),
          "A delayed entry must stay invisible through its delay");
}

// Counts what it shapes. `revision` is what it promises and `wide` what another font would change.
class CountingShaper final : public kumihimo::TextShaper {
public:
    kumihimo::PlaceholderTextShaper placeholder;
    std::optional<std::uint64_t> revision = 1;
    bool wide = false, warns = false;
    int calls = 0;
    std::optional<std::uint64_t> shaping_revision() const override { return revision; }
    kumihimo::Result<kumihimo::TextMetrics> measure(std::string_view text, const kumihimo::TextStyle& style,
                                                    const kumihimo::TextConstraints& constraints) override {
        return placeholder.measure(text, style, constraints);
    }
    kumihimo::Result<kumihimo::GlyphRun> shape(std::string_view text, const kumihimo::TextStyle& style,
                                               const kumihimo::TextConstraints& constraints) override {
        ++calls;
        auto result = placeholder.shape(text, style, constraints);
        if (wide)
            for (auto& glyph : result.value->glyphs) glyph.id += 1000;
        if (warns) result.diagnostics.push_back({"font_fallback", kumihimo::Severity::warning, "/text", "", {}});
        return result;
    }
};

// A paint that follows another one equals the paint of everything afresh, whatever changed between them.
void repeated_paint() {
    using namespace kumihimo;
    const auto scene = [](std::string title, int items) {
        const auto named = [](std::string id, std::vector<UiNode> children = {}) {
            auto node = box(std::move(children));
            node.id = std::move(id);
            return node;
        };
        auto icon = named("icon");
        icon.properties[std::string(property_names::vector_image)] = std::string(
            R"(<svg viewBox="0 0 8 8"><g opacity=".5"><rect width="4" height="4"/><rect x="2" width="4" height="4"/></g></svg>)");
        auto slot = named("slot");
        slot.properties[std::string(property_names::external_texture)] = std::string("scene");
        std::vector<UiNode> list;
        for (int i = 0; i < items; ++i)
            list.push_back(named("item" + std::to_string(i), {text("Item " + std::to_string(i))}));
        return Fixture(named("root", {named("title", {text(std::move(title))}), std::move(icon), std::move(slot),
                                      named("group", {named("inner", {text("Inner")}), named("masked", {text("M")})}),
                                      named("list", std::move(list)), named("timed"), named("turned", {text("T")})}));
    };
    struct Look {
        Color title{1, 1, 1, 1};
        float opacity = .5f, corner = 4, scroll = 0, rate = 0, turn = 0, size = 16;
        Composition group = Composition::layer;
        ClipShape clip = ClipShape::background;
        std::int32_t raised = 0;
        Visibility icon = Visibility::visible;
    };
    struct Step {
        const char* name;
        Look look;
        std::string title = "Title";
        int items = 3;
        double time = 0;
        std::vector<ExternalTexture> textures{};
    };
    const auto step = [](const char* name, auto set) {
        Step result{name};
        set(result);
        return result;
    };
    const std::vector<Step> steps{
        {"first"},
        {"same"},
        step("color", [](Step& s) { s.look.title = {1, 0, 0, 1}; }),
        step("clear", [](Step& s) { s.look.title = {1, 0, 0, 0}; }),
        step("text", [](Step& s) { s.title = "Other"; }),
        step("text size", [](Step& s) { s.look.size = 9; }),
        step("hidden group", [](Step& s) { s.look.opacity = 0; }),
        step("faded group", [](Step& s) { s.look.opacity = .25f; }),
        step("direct group", [](Step& s) { s.look.group = Composition::direct; }),
        step("unmasked", [](Step& s) { s.look.clip = ClipShape::box; }),
        step("raised", [](Step& s) { s.look.raised = 3; }),
        step("scrolled", [](Step& s) { s.look.scroll = 7; }),
        step("scrolled on", [](Step& s) { s.look.scroll = 7.3f; }),
        step("turned", [](Step& s) { s.look.turn = .5f; }),
        step("hidden icon", [](Step& s) { s.look.icon = Visibility::hidden; }),
        step("corner", [](Step& s) { s.look.corner = 6; }),
        step("fewer", [](Step& s) { s.items = 2; }),
        step("more", [](Step& s) { s.items = 5; }),
        step("fading", [](Step& s) { s.items = 5, s.time = .5; }),
        step("fading and colored", [](Step& s) { s.items = 5, s.time = .75, s.look.title = {0, 1, 0, 1}; }),
        step("leaving", [](Step& s) { s.items = 1, s.time = 1; }),
        step("left", [](Step& s) { s.items = 1, s.time = 5; }),
        step("timed", [](Step& s) { s.items = 1, s.time = 5, s.look.rate = 1; }),
        step("later", [](Step& s) { s.items = 1, s.time = 6, s.look.rate = 1; }),
        step("bound", [](Step& s) { s.items = 1, s.time = 6, s.textures = {{"scene", {7}, {16, 16}}}; }),
        step("bound still", [](Step& s) { s.items = 1, s.time = 7, s.textures = {{"scene", {7}, {16, 16}}}; }),
        step("bound and moved",
             [](Step& s) { s.items = 1, s.time = 7, s.look.size = 9.7f, s.textures = {{"scene", {7}, {16, 16}}}; }),
        step("rebound", [](Step& s) { s.items = 1, s.time = 7, s.textures = {{"scene", {8}, {16, 16}}}; }),
        step("unbound", [](Step& s) { s.items = 1, s.time = 7; }),
    };
    for (const bool fades : {false, true}) {
        CountingShaper shaper;
        PresenceTransitions motion, reference;
        std::unique_ptr<Fixture> prior;
        UiDrawList list, spare;
        detail::PaintPass pass;
        for (const auto& s : steps) {
            auto next = std::make_unique<Fixture>(scene(s.title, s.items));
            const auto styled = [&](std::string_view id) -> ResolvedStyle& {
                return next->styles[next->tree->find(id)->index];
            };
            for (auto& style : next->styles) style.background = {.2f, .3f, .4f, 1};
            auto& title = next->styles[next->tree->find("title")->index + 1];
            title.color = s.look.title;
            title.text.size = s.look.size;
            styled("title").corner_radius = s.look.corner;
            styled("title").border = {1, 1, 1, 1};
            styled("title").border_color = {1, 1, 0, 1};
            for (const auto* id : {"icon", "slot", "timed"}) {
                styled(id).width = Dimension::points(16);
                styled(id).height = Dimension::points(16);
            }
            styled("icon").visibility = s.look.icon;
            auto& group = styled("group");
            group.opacity = s.look.opacity;
            group.composition = s.look.group;
            styled("inner").z_index = s.look.raised;
            styled("masked").overflow = Overflow::clip;
            styled("masked").clip_shape = s.look.clip;
            styled("masked").corner_radius = 3;
            styled("list").overflow = Overflow::scroll;
            styled("list").height = Dimension::points(30);
            if (const auto item = next->tree->find("item0")) {
                next->styles[item->index].box_shadow = BoxShadow{{.7f, 1.3f}, 0, {0, 0, 0, .5f}, false, 3};
                next->styles[item->index].extra_shadows = {{{.1f, 0}, 0, {1, 1, 1, .5f}, true, 0, 1}};
            }
            if (const auto item = next->tree->find("item1")) {
                next->styles[item->index].outline = Outline{1.1f, .3f, {1, 0, 1, 1}};
                next->styles[item->index].border = {1, 1, 1, 1};
                next->styles[item->index].border_color = {1, 0, 0, 1};
            }
            if (const auto item = next->tree->find("item2")) {
                next->styles[item->index].border = {1.5f, 0, 2, 0};
                next->styles[item->index].border_color = {0, 0, 1, 1};
                next->styles[item->index].padding = {1, .3f, 1, .7f};
                next->styles[item->index].corner_radius = 2;
                next->styles[item->index + 1].padding = {.4f, 0, 0, 2.1f};
            }
            styled("list").child_presence = ChildPresence{{1.f, Easing::linear}, {2.f, Easing::linear}};
            ProceduralFill shader;
            shader.shader = "solid";
            shader.time_rate = s.look.rate;
            styled("timed").background_procedural = shader;
            styled("turned").transform = BoxTransform{{2, 0}, {1, 1}, s.look.turn};
            std::vector<Point> offsets(next->tree->size());
            offsets[next->tree->find("list")->index].y = s.look.scroll;
            auto laid_out = compute_layout({next->tree.get(), next->styles, {120, 200}, &shaper, offsets});
            for (const auto& d : laid_out.diagnostics) std::cerr << d.code << ' ' << d.path << ' ' << d.message << '\n';
            check(static_cast<bool>(laid_out), std::string("Layout rejected: ") + s.name);
            next->layout = std::move(*laid_out.value);

            auto input = next->input();
            input.text = &shaper;
            input.host_time = s.time;
            input.external_textures = s.textures;
            std::optional<detail::TreeMatch> match;
            std::optional<detail::PriorPaint> follows;
            if (prior) {
                match.emplace(*prior->tree, *next->tree);
                follows = {prior->tree.get(), prior->styles, &prior->layout, &list, &pass, match->from, &spare};
            }
            shaper.calls = 0;
            detail::PaintPass painted;
            const auto result =
                detail::build_paint_list(input, fades ? &motion : nullptr, follows ? &*follows : nullptr, painted);
            const int shaped = shaper.calls;
            const auto fresh = fades ? build_paint_list(input, reference) : build_paint_list(input);
            check(result && fresh && result.diagnostics == fresh.diagnostics,
                  std::string("Following paint rejected: ") + s.name);
            check(*result.value == *fresh.value, std::string("Following paint differs: ") + s.name);
            const std::string_view name(s.name);
            if (name == "same" || name == "color" || name == "scrolled" || name == "scrolled on" || name == "raised" ||
                name == "bound still")
                check(shaped == 0, std::string("Standing text was shaped again: ") + s.name);
            if (name == "text") check(shaped == 1, "Only the replaced text needs shaping");
            // The same tree and input again, from the recorded places.
            const detail::PriorPaint same{next->tree.get(), next->styles, &next->layout, &*result.value, &painted, {}};
            detail::PaintPass again;
            auto still = motion;
            const auto repeated = detail::build_paint_list(input, fades ? &still : nullptr, &same, again);
            check(repeated && *repeated.value == *fresh.value, std::string("Repeated paint differs: ") + s.name);
            // The next paint takes over the storage of the list before this one, whatever that list held.
            spare = std::exchange(list, *result.value);
            pass = std::move(painted);
            prior = std::move(next);
        }
    }
}

// Glyph runs stand only while the shaper promises it, and a box that reports something reports it again.
void repeated_glyphs() {
    using namespace kumihimo;
    Fixture f(box({text("abc")}));
    f.compute();
    CountingShaper shaper;
    auto input = f.input();
    input.text = &shaper;
    detail::PaintPass pass;
    UiDrawList list;
    const auto follow = [&](std::string_view what, int calls, std::size_t reports = 0) {
        const detail::PriorPaint prior{f.tree.get(), f.styles, &f.layout, &list, &pass, {}};
        shaper.calls = 0;
        detail::PaintPass next;
        auto result = detail::build_paint_list(input, nullptr, pass.boxes.empty() ? nullptr : &prior, next);
        const std::string at(what);
        check(result && shaper.calls == calls && result.diagnostics.size() == reports, "Wrong work: " + at);
        check(*result.value == *build_paint_list(input).value, "Paint differs: " + at);
        list = std::move(*result.value);
        pass = std::move(next);
    };
    follow("first", 1);
    follow("standing", 0);
    shaper.wide = true;
    shaper.revision = 2;
    follow("another font", 1);
    follow("standing font", 0);
    shaper.warns = true;
    shaper.revision = 3;
    follow("missing glyphs", 1, 1);
    follow("glyphs still missing", 1, 1);
    shaper.warns = false;
    shaper.revision = std::nullopt;
    follow("no promise", 1);
    follow("still no promise", 1);
    const TextEditingPaint caret{f.layout.boxes[1].node, {}, {}, Rect{{1, 1}, {1, 9}}};
    shaper.revision = 4;
    follow("promised again", 1);
    input.text_editing = {&caret, 1};
    follow("caret", 0);
    input.text_editing = {};
    follow("no caret", 1);
}

int main() {
    try {
        order_geometry_opacity_and_ownership();
        gradient_backgrounds();
        gradient_borders();
        box_shadows();
        outlines();
        fill_shapes();
        smooth_fill_defaults();
        procedural_fills();
        procedural_motion();
        shader_parameter_animation();
        custom_shapes();
        visibility_display_and_empty();
        clip_runs();
        layers();
        border_boxes();
        clip_shapes();
        child_presence();
        invalid_input_and_topology();
        shaping_failures_and_warnings();
        text_editing();
        repeated_paint();
        repeated_glyphs();
        std::cout << "Paint order/geometry/opacity, ownership, topology, and shaping checks passed.\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
