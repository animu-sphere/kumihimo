#include <kumihimo/style/style_sheet.hpp>
#include <kumihimo/style/style_transitions.hpp>
#include <kumihimo/input/scroll.hpp>
#include <kumihimo/render/paint.hpp>
#include <kumihimo/semantics/semantic_snapshot.hpp>
#include "../check.hpp"
#include <cmath>
#include <iostream>
#include <limits>
#include <random>
#include <tuple>

using namespace kumihimo;
using kumihimo::test::check;
using kumihimo::test::has;

namespace {
constexpr Color white{1, 1, 1, 1}, blue{.2f, .4f, .8f, 1}, clear{0, 0, 0, 0};
bool near(double a, double b, double tolerance = 1e-5) { return std::abs(a - b) <= tolerance; }
bool near(const Color& a, const Color& b, float tolerance = 1e-5f) {
    return near(a.r, b.r, tolerance) && near(a.g, b.g, tolerance) && near(a.b, b.b, tolerance) &&
           near(a.a, b.a, tolerance);
}

// root > button ("button", focusable) > label (text); plus an anonymous box beside the button.
std::unique_ptr<UiTree> tree(bool with_extra = false) {
    UiDocument document;
    document.root.id = "root";
    UiNode button;
    button.id = "button";
    button.classes = {"button"};
    button.properties["focusable"] = true;
    UiNode label;
    label.id = "label";
    label.kind = NodeKind::text;
    label.properties["text"] = std::string("Tools");
    button.children.push_back(label);
    document.root.children.push_back(button);
    document.root.children.push_back(UiNode{});
    if (with_extra) {
        UiNode extra;
        extra.id = "extra";
        document.root.children.push_back(extra);
    }
    auto created = UiTree::create(document);
    check(bool(created), "Transition fixture document is valid");
    return std::move(*created.value);
}

// Generations that share the styles that stand ease exactly as generations of copies do, and the presented styles share
// every target shown as it is.
void shared_generations() {
    const auto small = tree(), large = tree(true);
    const auto made = [](float opacity) {
        ResolvedStyle style;
        style.opacity = opacity;
        style.transition = Transition{{.opacity = true}, 1, Easing::linear};
        return std::make_shared<const ResolvedStyle>(style);
    };
    std::mt19937 random(5);
    int rejected = 0, eased = 0;
    StyleTransitions sharing, copying;
    SharedStyles accepted;
    for (int step = 0; step < 400; ++step) {
        const auto& next = random() % 2 ? large : small;
        // Another count takes nodes away from the front, or adds them there.
        SharedStyles styles = accepted;
        while (styles.size() > next->size()) styles.erase(styles.begin());
        while (styles.size() < next->size()) styles.insert(styles.begin(), made(float(random() % 5) / 4));
        if (random() % 2) styles[random() % styles.size()] = made(float(random() % 5) / 4);
        if (random() % 6 == 0) styles[random() % styles.size()] = made(2);
        const StyleView view(styles);
        const std::vector<ResolvedStyle> copies(view.begin(), view.end());
        const double now = step * .3;
        const auto errors = sharing.update(*next, styles, now);
        check(errors == copying.update(*next, copies, now), "A shared generation is accepted as its copies are");
        if (!errors.empty()) {
            check(errors[0].path.ends_with("/opacity"), "Only the invalid style is reported");
            ++rejected;
        } else {
            accepted = styles;
        }
        for (const double at : {now, now + .15, now + 5}) {
            const auto shown = sharing.present_shared(at);
            check(StyleView(shown) == copying.present(at), "A shared presentation equals that of copies");
            for (std::size_t i = 0; i < shown.size(); ++i) {
                check((shown[i] == accepted[i]) == (*shown[i] == *accepted[i]) || sharing.running(at),
                      "A settled target is shared");
                eased += shown[i] != accepted[i];
            }
        }
    }
    check(rejected > 20 && eased > 100, "The generations must be rejected and eased too");
}

void easing_curves() {
    for (auto easing : {Easing::linear, Easing::ease, Easing::ease_in, Easing::ease_out, Easing::ease_in_out}) {
        check(ease(easing, 0) == 0 && ease(easing, 1) == 1 && ease(easing, -2) == 0 && ease(easing, 3) == 1 &&
                  ease(easing, std::numeric_limits<double>::quiet_NaN()) == 0,
              "Every curve starts at exactly 0, ends at exactly 1 and clamps outside [0, 1]");
        double previous = 0;
        for (int i = 1; i <= 100; ++i) {
            const double value = ease(easing, i / 100.0);
            check(value >= previous && value <= 1, "Every curve is monotonic within [0, 1]");
            previous = value;
        }
    }
    check(ease(Easing::linear, .3) == .3, "Linear easing is the identity");
    // Reference values of the CSS cubic-bezier presets.
    check(near(ease(Easing::ease, .5), .8024033877, 1e-6) && near(ease(Easing::ease_in, .5), .3153568, 1e-6) &&
              near(ease(Easing::ease_out, .5), .6846432, 1e-6) && near(ease(Easing::ease_in_out, .5), .5, 1e-9),
          "Cubic presets match the CSS control points");
    check(near(ease(Easing::ease_in_out, .2) + ease(Easing::ease_in_out, .8), 1, 1e-9),
          "ease_in_out is symmetric about its midpoint");
}

void geometry_and_transform() {
    const auto ui = tree();
    auto styles = std::vector<ResolvedStyle>(ui->size());
    styles[0].width = Dimension::points(120);
    styles[0].height = Dimension::points(60);
    styles[0].overflow = Overflow::scroll;
    styles[0].transform = {{10, 20}, {2, 2}};
    auto& button = styles[1];
    button.width = Dimension::points(40);
    button.height = Dimension::points(40);
    button.min_height = 40;
    button.background = blue;
    button.transition = Transition{{.width = true, .height = true, .transform = true}, 1, Easing::linear};
    styles[3].height = Dimension::points(40);
    StyleTransitions transitions;
    check(transitions.update(*ui, styles, 1).empty(), "Initial geometry is accepted");
    button.width = Dimension::points(80);
    button.transform = {{20, 4}, {2, 1}};
    check(transitions.update(*ui, styles, 2).empty() && transitions.geometry_running(2.5),
          "Fixed sizes and transform start geometry tracks");
    const auto halfway = transitions.present(2.5);
    check(halfway[1].width == Dimension::points(60) && halfway[1].transform == BoxTransform{{10, 2}, {1.5f, 1}},
          "Geometry and transform interpolate at the same progress");
    PlaceholderTextShaper text;
    auto layout = compute_layout({ui.get(), halfway, {300, 200}, &text});
    check(bool(layout), "Composed transforms lay out");
    const auto& boxes = layout.value->boxes;
    check(boxes[1].border_box == Rect{{0, 0}, {60, 40}} && boxes[1].visual_bounds() == Rect{{30, 24}, {180, 80}} &&
              boxes[1].clip == Rect{{10, 20}, {240, 120}} && boxes[2].transform == boxes[1].transform &&
              boxes[3].visual_bounds().origin.y == 100,
          "Transforms compose and clips use presented geometry while siblings keep their flow");
    const HitTestInput hit{ui.get(), halfway, &*layout.value};
    const auto routed = route_scroll(hit, {{80, 40}, {0, 20}});
    check(routed && routed.value->updates.size() == 1 && routed.value->updates[0].offset.y == 10,
          "Scrolling a scaled viewport converts presented deltas to allocation offsets");
    auto semantic = build_semantic_tree({ui.get(), halfway, &*layout.value});
    check(semantic && semantic.value->nodes.at(1).bounds(*layout.value) == boxes[2].visual_bounds(),
          "Semantic bounds use presented coordinates");
    check(!build_paint_list({ui.get(), styles, &*layout.value, &text}),
          "A target transform cannot be paired with a layout from a different sample");
    button.width = Dimension::points(100);
    button.height = {};
    button.transform = {};
    check(transitions.update(*ui, styles, 2.5).empty(), "Geometry can retarget midflight");
    const auto reversed = transitions.present(2.5);
    check(reversed[1].width == halfway[1].width && reversed[1].transform == halfway[1].transform &&
              reversed[1].height.kind == Dimension::Kind::automatic && transitions.present(3.5) == styles &&
              !transitions.geometry_running(3.5),
          "Retargeting starts from the sampled values, automatic sizes snap and the end is exact");

    StyleSheet sheet{{{StyleSelector::of_id("button"), {}, {{"transform", {"offset", {}}}}}}};
    Theme theme{{{"offset", ThemeValue{BoxTransform{{4, 6}, {1, 2}}}}}};
    auto resolved = resolve_styles({ui.get(), &sheet, {}, {}, &theme});
    check(resolved && resolved.value->at(1).transform == BoxTransform{{4, 6}, {1, 2}} &&
              resolved.value->at(2).transform == BoxTransform{},
          "The transform token binds to the node and descendants get composition from layout");
}

std::vector<ResolvedStyle> styles_for(const UiTree& ui, Color background, std::optional<Transition> transition) {
    std::vector<ResolvedStyle> styles(ui.size());
    styles[1].background = background;
    styles[1].transition = transition;
    // The anonymous box changes the same way and must never transition.
    styles[3].background = background;
    styles[3].transition = transition;
    return styles;
}

void interpolation_and_retargeting() {
    const auto ui = tree();
    const Transition linear{{.background = true}, 1, Easing::linear};
    StyleTransitions transitions;
    check(transitions.present(0).empty() && !transitions.settles_at(), "An empty presentation has no transitions");
    const auto first = styles_for(*ui, white, linear);
    check(transitions.update(*ui, first, 10).empty() && transitions.present(10) == first && !transitions.running(10),
          "The first generation presents its targets immediately");

    const auto second = styles_for(*ui, blue, linear);
    check(transitions.update(*ui, second, 10).empty(), "A changed generation is accepted");
    check(transitions.settles_at() == 11.0 && transitions.running(10.5) && !transitions.running(11),
          "A started transition reports when it settles");
    auto shown = transitions.present(10);
    check(shown[1].background == white && shown[3].background == blue,
          "A transition starts at the presented value; an anonymous node presents its target");
    shown = transitions.present(10.5);
    check(near(shown[1].background, {.6f, .7f, .9f, 1}) && shown[1].transition == linear,
          "Linear progress interpolates sRGB-encoded components halfway");
    check(transitions.present(9) == transitions.present(10), "Times before the start present the start value");
    check(transitions.present(11) == second && transitions.present(12) == second,
          "The end of a transition presents exactly the target");
    check(transitions.present(std::numeric_limits<double>::infinity()) == second,
          "A non-finite presentation time presents the targets");

    // Interruption: returning to white at 10.5 starts from the presented midpoint, without a jump.
    const auto midpoint = transitions.present(10.5)[1].background;
    check(transitions.update(*ui, first, 10.5).empty(), "A retargeting generation is accepted");
    check(transitions.present(10.5)[1].background == midpoint && transitions.settles_at() == 11.5,
          "Retargeting restarts the duration from the presented value");
    check(near(transitions.present(11)[1].background, {.8f, .85f, .95f, 1}),
          "The retargeted transition moves from the midpoint toward the new target");

    // An unrelated generation leaves the running transition untouched.
    auto unrelated = first;
    unrelated[2].color = blue;
    check(transitions.update(*ui, unrelated, 11).empty() &&
              near(transitions.present(11)[1].background, {.8f, .85f, .95f, 1}) &&
              transitions.present(11)[2].color == blue && transitions.settles_at() == 11.5,
          "An unchanged target continues its transition through later generations");

    // Equal inputs present equal styles in a separate instance.
    StyleTransitions replica;
    check(replica.update(*ui, first, 10).empty() && replica.update(*ui, second, 10).empty() &&
              replica.update(*ui, first, 10.5).empty() && replica.update(*ui, unrelated, 11).empty(),
          "A replica accepts the same generations");
    for (double t : {11.0, 11.2, 11.5})
        check(replica.present(t) == transitions.present(t), "Equal inputs present equal styles");

    transitions.settle();
    check(transitions.present(11.1) == unrelated && !transitions.settles_at(), "Settling presents the targets");
    transitions.clear();
    check(transitions.update(*ui, second, 0).empty() && transitions.present(0) == second,
          "Clearing forgets nodes and the previous time, so the next generation snaps");
}

void layer_composition() {
    const auto ui = tree();
    const Transition fade{{.opacity = true}, 1, Easing::linear};
    auto resting = styles_for(*ui, white, fade);
    auto dimmed = resting;
    dimmed[1].opacity = .4f;
    dimmed[1].composition = Composition::layer;
    StyleTransitions transitions;
    check(transitions.update(*ui, resting, 0).empty() && transitions.update(*ui, dimmed, 0).empty(),
          "Dimming a group is accepted");
    auto shown = transitions.present(.5);
    check(near(shown[1].opacity, .7f) && shown[1].composition == Composition::layer,
          "A group fading out composes as a layer from the start");
    check(transitions.update(*ui, resting, .5).empty(), "Restoring the group is accepted");
    shown = transitions.present(1);
    check(near(shown[1].opacity, .85f) && shown[1].composition == Composition::layer,
          "A group fading back keeps composing as a layer until opacity settles");
    auto unrelated = resting;
    unrelated[2].color = blue;
    check(transitions.update(*ui, unrelated, 1).empty() &&
              transitions.present(1.2)[1].composition == Composition::layer,
          "The layer persists through unrelated generations while opacity eases");
    check(transitions.present(1.5)[1] == unrelated[1], "Settled opacity presents the target composition");
    auto recolored = resting;
    recolored[1].composition = Composition::layer;
    recolored[1].transition = Transition{{.background = true}, 1, Easing::linear};
    recolored[1].background = blue;
    StyleTransitions other;
    check(other.update(*ui, recolored, 0).empty() && other.update(*ui, resting, 0).empty() &&
              other.present(.5)[1].composition == Composition::direct,
          "Only an easing opacity holds a layer");
}

void snapping_rules() {
    const auto ui = tree();
    StyleTransitions transitions;
    // Fields a transition does not name, zero durations and absent transitions snap.
    const Transition outline_only{{.outline = true}, 1, Easing::linear};
    check(transitions.update(*ui, styles_for(*ui, white, outline_only), 0).empty() &&
              transitions.update(*ui, styles_for(*ui, blue, outline_only), 0).empty() &&
              transitions.present(0)[1].background == blue && !transitions.settles_at(),
          "A field the transition does not name presents its target immediately");
    const Transition instant{{.background = true}, 0, Easing::linear};
    check(transitions.update(*ui, styles_for(*ui, white, instant), 1).empty() &&
              transitions.present(1)[1].background == white && !transitions.settles_at(),
          "A zero duration presents its target immediately");
    // The target's transition applies: leaving a transitioned state without one snaps.
    const Transition linear{{.background = true}, 1, Easing::linear};
    check(transitions.update(*ui, styles_for(*ui, blue, linear), 2).empty() && transitions.settles_at() == 3.0 &&
              transitions.update(*ui, styles_for(*ui, white, std::nullopt), 2.5).empty() &&
              transitions.present(2.5)[1].background == white && !transitions.settles_at(),
          "A target without a transition ends a running one at its own value");
    // A new node presents its target; a replaced tree matches by author ID.
    const auto grown = tree(true);
    auto styles = styles_for(*grown, blue, linear);
    styles[4].background = blue;
    styles[4].transition = linear;
    check(transitions.update(*grown, styles, 3).empty(), "A grown tree is accepted");
    const auto shown = transitions.present(3);
    check(shown[1].background == white && shown[4].background == blue,
          "Matching nodes transition by author ID across trees; new nodes present their target");
}

void effects_and_paint_fields() {
    const auto ui = tree();
    const Transition all{TransitionProperties::all(), 1, Easing::linear};
    std::vector<ResolvedStyle> start(ui->size()), end(ui->size());
    start[1].transition = end[1].transition = all;
    start[1].opacity = 0;
    end[1].opacity = 1;
    start[1].corner_radius = 2;
    end[1].corner_radius = 6;
    start[1].border_color = clear;
    end[1].border_color = blue;
    start[1].color = Color{0, 0, 0, 1};
    end[1].color = white;
    end[1].box_shadow = BoxShadow{{0, 4}, 6, {0, 0, 0, .4f}};
    end[1].outline = Outline{2, 1, blue, 4, 2, 0};
    StyleTransitions transitions;
    check(transitions.update(*ui, start, 0).empty() && transitions.update(*ui, end, 0).empty(),
          "Every paint field accepts a transition");
    auto mid = transitions.present(.5)[1];
    check(near(mid.opacity, .5) && near(mid.corner_radius, 4) && near(mid.color, {.5f, .5f, .5f, 1}),
          "Opacity, corner radius and text color interpolate");
    check(near(mid.border_color, {.2f, .4f, .8f, .5f}),
          "Premultiplied interpolation from transparent keeps the target hue");
    check(mid.box_shadow && mid.box_shadow->offset == Point{0, 4} && mid.box_shadow->softness == 6 &&
              near(mid.box_shadow->color, {0, 0, 0, .2f}) && !mid.box_shadow->inset,
          "An absent shadow fades in as the target geometry with a transparent color");
    check(mid.outline && mid.outline->width == 2 && mid.outline->dash_length == 4 &&
              near(mid.outline->color, {.2f, .4f, .8f, .5f}),
          "An absent outline fades in as the target outline");
    check(validate(mid).empty(), "Intermediate styles are valid resolved styles");
    check(transitions.present(1)[1] == end[1], "The end presents the exact target, including effects");

    // Fading an effect out ends with no effect.
    check(transitions.update(*ui, start, 2).empty(), "Fading out is accepted");
    mid = transitions.present(2.5)[1];
    check(mid.box_shadow && near(mid.box_shadow->color, {0, 0, 0, .2f}) && mid.outline &&
              near(mid.outline->color, {.2f, .4f, .8f, .5f}),
          "A removed effect fades out with its own geometry");
    check(!transitions.present(3)[1].box_shadow && !transitions.present(3)[1].outline,
          "A faded-out effect ends absent");

    // Shadows of different kinds switch; a solid outline becoming dashed keeps a valid pattern.
    auto inset = end;
    inset[1].box_shadow->inset = true;
    inset[1].outline = Outline{2, 1, blue, 0, 0, 0};
    check(transitions.update(*ui, end, 4).empty() && transitions.update(*ui, inset, 5).empty(),
          "A shadow kind change is accepted");
    mid = transitions.present(5.5)[1];
    check(mid.box_shadow == inset[1].box_shadow && mid.outline->dash_length == 2 && mid.outline->gap_length == 1,
          "Outer and inset shadows cannot blend and present the target; dash lengths interpolate");
    check(validate(mid).empty(), "Interpolated dash patterns stay valid");

    // An outline's gradient fades with its outline and switches between two outlines.
    auto painted = start, plain = end;
    painted[1].outline = Outline{.width = 4, .gradient = LinearGradient{{0, 0}, {1, 0}, blue, white}};
    plain[1].outline = Outline{2, 0, blue};
    StyleTransitions rings;
    const auto first_stop = [&](double at) {
        return std::get<LinearGradient>(*rings.present(at)[1].outline->gradient).start_color;
    };
    check(rings.update(*ui, start, 0).empty() && rings.update(*ui, painted, 0).empty() &&
              near(first_stop(.25), {.2f, .4f, .8f, .25f}) && rings.present(1)[1] == painted[1],
          "An outline that appears must fade its gradient in");
    check(rings.update(*ui, plain, 2).empty(), "A gradient outline may change to a color");
    mid = rings.present(2.5)[1];
    check(!mid.outline->gradient && mid.outline->color == blue && mid.outline->width == 3,
          "An outline must take a color for its gradient at once, while its width interpolates");
    check(rings.update(*ui, painted, 4).empty() && first_stop(4.5) == blue && rings.update(*ui, start, 6).empty() &&
              near(first_stop(6.75), {.2f, .4f, .8f, .25f}) && !rings.present(7)[1].outline,
          "An outline must take a gradient at once and fade it out when it disappears");

    // Presented styles never change layout or semantics: only paint differs.
    PlaceholderTextShaper text;
    const auto observe = [&](const std::vector<ResolvedStyle>& styles) {
        auto layout = compute_layout({ui.get(), styles, {200, 60}, &text});
        check(bool(layout), "Transition fixture lays out");
        auto semantics = capture_semantics({ui.get(), styles, &*layout.value}, 1);
        auto paint = build_paint_list({ui.get(), styles, &*layout.value, &text});
        check(semantics && paint, "Transition fixture projects semantics and paints");
        return std::tuple{layout.value->boxes, std::move(*semantics.value), std::move(*paint.value)};
    };
    const auto [target_boxes, target_semantics, target_paint] = observe(inset);
    const auto [shown_boxes, shown_semantics, shown_paint] = observe(transitions.present(5.5));
    check(shown_boxes == target_boxes && shown_semantics == target_semantics && !(shown_paint == target_paint),
          "An intermediate presentation keeps target layout and semantics and changes only paint");

    // Gaussian shadows blend blur and spread; softness against blur switches to the target.
    auto blurred = inset;
    blurred[1].box_shadow = BoxShadow{.offset = {0, 8}, .color = {0, 0, 0, .4f}, .blur = 12, .spread = -4};
    auto wider = blurred;
    wider[1].box_shadow->blur = 20;
    wider[1].box_shadow->spread = 0;
    check(transitions.update(*ui, blurred, 6).empty() && transitions.update(*ui, wider, 7).empty(),
          "Gaussian shadow changes are accepted");
    mid = transitions.present(7.5)[1];
    check(mid.box_shadow && near(mid.box_shadow->blur, 16) && near(mid.box_shadow->spread, -2) &&
              mid.box_shadow->softness == 0 && validate(mid).empty(),
          "Blur and spread interpolate");
    check(transitions.update(*ui, end, 8).empty(), "Changing to a distance shadow is accepted");
    mid = transitions.present(8.5)[1];
    check(mid.box_shadow == end[1].box_shadow && validate(mid).empty(),
          "Softness and blur cannot blend and present the target");

    // Shadow lists blend entry by entry under the box_shadow flag; extra entries fade in and out.
    auto listed = end;
    listed[1].extra_shadows = {BoxShadow{.offset = {0, 8}, .color = {0, 0, 0, .4f}, .blur = 12}};
    auto longer = listed;
    longer[1].extra_shadows[0].blur = 20;
    longer[1].extra_shadows.push_back(BoxShadow{{0, 1}, 2, {0, 0, 1, .4f}});
    check(transitions.update(*ui, listed, 9).empty() && transitions.update(*ui, longer, 10).empty(),
          "Shadow list changes are accepted");
    mid = transitions.present(10.5)[1];
    check(mid.extra_shadows.size() == 2 && near(mid.extra_shadows[0].blur, 16) &&
              near(mid.extra_shadows[1].color, {0, 0, 1, .2f}) && mid.extra_shadows[1].softness == 2 &&
              mid.box_shadow == end[1].box_shadow && validate(mid).empty(),
          "Shadow list entries interpolate, and a new entry fades in with its own geometry");
    check(transitions.update(*ui, end, 11).empty(), "Removing the list is accepted");
    mid = transitions.present(11.5)[1];
    check(mid.extra_shadows.size() == 2 && near(mid.extra_shadows[0].color, {0, 0, 0, .2f}) &&
              transitions.present(12)[1].extra_shadows.empty(),
          "Removed list entries fade out and end absent");
    auto unnamed = end;
    unnamed[1].transition->properties.box_shadow = false;
    check(transitions.update(*ui, longer, 13).empty() && transitions.update(*ui, unnamed, 13.5).empty() &&
              transitions.present(13.5)[1].extra_shadows.empty(),
          "Without the box_shadow flag a shadow list changes at once");
}

// A field's own timing replaces the transition's duration and easing for it, so one change eases two fields over
// different times; validation requires the transition to name a timed field.
void per_field_timing() {
    const auto ui = tree();
    Transition mixed{{.background = true, .corner_radius = true}, 1, Easing::linear};
    mixed.timings.corner_radius = TransitionTiming{.5f, Easing::linear};
    check(mixed.timing(&TransitionTimings::corner_radius) == TransitionTiming{.5f, Easing::linear} &&
              mixed.timing(&TransitionTimings::background) == TransitionTiming{1, Easing::linear},
          "A field's timing must be its own entry, or the transition's duration and easing");
    auto first = styles_for(*ui, white, mixed), second = styles_for(*ui, blue, mixed);
    second[1].corner_radius = 8;
    StyleTransitions transitions;
    check(transitions.update(*ui, first, 0).empty() && transitions.update(*ui, second, 0).empty(),
          "Generations with per-field timing are accepted");
    const auto quarter = transitions.present(.25)[1];
    check(near(quarter.corner_radius, 4) && near(quarter.background, {.8f, .85f, .95f, 1}),
          "Each field must ease over its own time");
    const auto half = transitions.present(.5)[1];
    check(half.corner_radius == 8 && near(half.background, {.6f, .7f, .9f, 1}) && transitions.settles_at() == 1.0,
          "A field whose own time has passed must present its target while a longer one runs on");

    auto unnamed = styles_for(*ui, blue, Transition{{.background = true}, 1});
    unnamed[1].transition->timings.opacity = TransitionTiming{1, Easing::ease};
    check(has(validate(unnamed[1], "/style"), "transition_timing", "/style/transition/timings/opacity"),
          "A timing for a field the transition does not name must be rejected");
    auto negative = styles_for(*ui, blue, Transition{{.background = true}, 1});
    negative[1].transition->timings.background = TransitionTiming{-1, Easing::ease};
    check(has(validate(negative[1], "/style"), "out_of_range", "/style/transition/timings/background/duration"),
          "A negative field timing must be rejected");
    negative[1].transition->timings.background = TransitionTiming{1, static_cast<Easing>(9)};
    check(has(validate(negative[1], "/style"), "unknown_value", "/style/transition/timings/background/easing"),
          "An undeclared field easing must be rejected");
}

void diagnostics_and_resolution() {
    const auto ui = tree();
    StyleTransitions transitions;
    const auto first = styles_for(*ui, white, Transition{{.background = true}, 1});
    check(transitions.update(*ui, first, 5).empty(), "A valid generation is accepted");
    const auto before = transitions.present(5);
    std::vector<ResolvedStyle> short_styles(2);
    check(has(transitions.update(*ui, short_styles, 6), "transition_style_count", "/styles"),
          "A style count that differs from the tree rejects");
    check(has(transitions.update(*ui, first, 4), "transition_time", "/now") &&
              has(transitions.update(*ui, first, std::numeric_limits<double>::quiet_NaN()), "transition_time", "/now"),
          "Earlier and non-finite times reject");
    auto invalid = styles_for(*ui, blue, Transition{{.background = true}, -1});
    check(has(transitions.update(*ui, invalid, 6), "out_of_range", "/styles/1/transition/duration"),
          "Negative durations reject at their style");
    invalid[1].transition->duration = std::numeric_limits<float>::infinity();
    check(has(transitions.update(*ui, invalid, 6), "invalid_number", "/styles/1/transition/duration"),
          "Non-finite durations reject");
    invalid[1].transition = Transition{{.background = true}, 1, static_cast<Easing>(9)};
    check(has(transitions.update(*ui, invalid, 6), "unknown_value", "/styles/1/transition/easing"),
          "Unknown easings reject");
    check(transitions.present(5) == before && !transitions.settles_at(), "Rejected updates leave state unchanged");

    // Rules declare transitions like any other field; state rules can replace them.
    const Transition quick{{.background = true, .outline = true}, .12f, Easing::ease_out};
    const Transition slow{{.background = true}, .3f, Easing::ease_in_out};
    StyleSheet sheet{{{StyleSelector::of_class("button"), {.background = white, .transition = quick}},
                      {StyleSelector::of_class("button", {.hover = true}), {.background = blue, .transition = slow}}}};
    auto resolved = resolve_styles({ui.get(), &sheet, {}});
    check(resolved && resolved.value->at(1).transition == quick && !resolved.value->at(2).transition,
          "A rule declares a transition and it does not inherit");
    resolved = resolve_styles({ui.get(), &sheet, {{*ui->find("button")}}});
    check(resolved && resolved.value->at(1).transition == slow, "A state rule replaces the transition");
    StyleDeclarations cleared;
    cleared.transition = std::optional<Transition>{};
    std::vector<StyleDeclarations> overrides(ui->size());
    overrides[1] = cleared;
    resolved = resolve_styles({ui.get(), &sheet, {}, overrides});
    check(resolved && !resolved.value->at(1).transition, "An empty declaration clears the transition");
    sheet.rules[0].declarations.transition = Transition{{.background = true}, -1};
    check(has(validate(sheet), "out_of_range", "/rules/0/declarations/transition/duration"),
          "Rule declarations validate their transition");

    // A theme token supplies the whole transition, so a host can switch motion off in one place.
    Theme theme{{{"motion", ThemeValue{std::optional<Transition>{quick}}}}};
    sheet.rules[0].declarations.transition.reset();
    sheet.rules[0].variables = {{"transition", {"motion", {}}}};
    resolved = resolve_styles({ui.get(), &sheet, {}, {}, &theme});
    check(resolved && resolved.value->at(1).transition == quick, "A theme token binds the transition");
    theme.variables[0].value = ThemeValue{std::optional<Transition>{}};
    resolved = resolve_styles({ui.get(), &sheet, {}, {}, &theme});
    check(resolved && !resolved.value->at(1).transition, "An empty token clears it");
    theme.variables[0].value = ThemeValue{std::optional<Transition>{Transition{{}, -2}}};
    check(has(validate(theme), "out_of_range", "/theme/variables/0/value/duration"),
          "Theme transition tokens validate their duration");
    theme.variables[0].value = ThemeValue{.2f};
    resolved = resolve_styles({ui.get(), &sheet, {}, {}, &theme});
    check(!resolved && has(resolved.diagnostics, "theme_type", "/sheet/rules/0/variables/0/variable"),
          "Transition bindings require the exact token type");
}
// A delay presents the start before a field moves; a custom curve replaces the easing and may pass its target.
void delays_and_curves() {
    check(near(ease(CubicBezier{.25f, .1f, .25f, 1}, .5), ease(Easing::ease, .5), 1e-6) &&
              ease(CubicBezier{0, 3, 1, 3}, 0) == 0 && ease(CubicBezier{0, 3, 1, 3}, 1) == 1 &&
              ease(CubicBezier{0, 3, 1, 3}, .5) > 1,
          "A curve must match the preset with its points, keep exact ends and pass 1 where its points do");

    const auto ui = tree();
    Transition late{{.background = true, .corner_radius = true}, 1, Easing::linear};
    late.delay = .5f;
    late.timings.corner_radius = TransitionTiming{0, Easing::linear, .25f};
    auto first = styles_for(*ui, white, late), second = styles_for(*ui, blue, late);
    second[1].corner_radius = 8;
    StyleTransitions transitions;
    check(transitions.update(*ui, first, 0).empty() && transitions.update(*ui, second, 0).empty() &&
              transitions.settles_at() == 1.5 && transitions.running(.4),
          "A delay must count toward when a transition settles");
    check(near(transitions.present(.2)[1].background, white) && transitions.present(.2)[1].corner_radius == 0 &&
              transitions.present(.25)[1].corner_radius == 8 && near(transitions.present(.5)[1].background, white) &&
              near(transitions.present(1)[1].background, {.6f, .7f, .9f, 1}) &&
              transitions.present(1.5)[1] == second[1],
          "A field must present its start through its delay; a zero duration switches after it");
    check(transitions.update(*ui, first, .1).empty() && !transitions.settles_at(),
          "A target that returns during the delay has nothing to move");

    // Every value a curve overshoots stays a valid style.
    Transition far{TransitionProperties::all(), 1, Easing::linear};
    far.curve = CubicBezier{.5f, -3, .5f, 4};
    auto small = std::vector<ResolvedStyle>(ui->size()), large = small;
    small[1].transition = large[1].transition = far;
    small[1].opacity = 0;
    small[1].width = Dimension::points(1);
    large[1].width = Dimension::points(100);
    large[1].gap = 10.f;
    large[1].corner_radius = 10;
    large[1].padding = {4, 4, 4, 4};
    large[1].left = -20.f;
    small[1].left = 20.f;
    small[1].transform.scale = {.1f, 1};
    large[1].transform.scale = {4, 1};
    large[1].background = blue;
    large[1].box_shadow = BoxShadow{{0, 4}, 6, {0, 0, 0, .4f}};
    large[1].outline = Outline{2, 1, blue, 4, 2, 0};
    StyleTransitions wild;
    check(wild.update(*ui, small, 0).empty() && wild.update(*ui, large, 0).empty(),
          "An overshooting curve is accepted");
    bool under = false, over = false;
    for (int i = 1; i < 20; ++i) {
        const auto shown = wild.present(i / 20.0)[1];
        check(validate(shown).empty(), "Every overshooting style must be valid");
        under |= *shown.left > 20;
        over |= shown.width.value > 100;
    }
    check(under && over && wild.present(1)[1] == large[1], "The curve must pass both ends and end at the target");

    auto invalid = styles_for(*ui, blue, Transition{{.background = true}, 1});
    invalid[1].transition->delay = -1;
    invalid[1].transition->curve = CubicBezier{1.5f, 0, 0, std::numeric_limits<float>::infinity()};
    const auto errors = validate(invalid[1], "/style");
    check(has(errors, "out_of_range", "/style/transition/delay") &&
              has(errors, "out_of_range", "/style/transition/curve/x1") &&
              has(errors, "invalid_number", "/style/transition/curve/y2"),
          "Negative delays and curves out of range must be rejected");
}
// A color matrix eases from and to no matrix, which changes no color, and a curve keeps it within its values.
void color_matrices() {
    const auto ui = tree();
    const auto style = [&](std::optional<ColorMatrix> matrix, std::optional<CubicBezier> curve = {}) {
        std::vector<ResolvedStyle> styles(ui->size());
        styles[1].color_matrix = matrix;
        Transition eased{{.color_matrix = true}, 1, Easing::linear};
        eased.curve = curve;
        styles[1].transition = eased;
        return styles;
    };
    const auto gray = ColorMatrix::saturation(0);
    StyleTransitions transitions;
    check(transitions.update(*ui, style({}), 0).empty() && transitions.update(*ui, style(gray), 0).empty(),
          "A color matrix must accept a transition");
    const auto half = [&](double now) {
        const auto shown = transitions.present(now)[1].color_matrix;
        const auto expected = ColorMatrix::saturation(.5f);
        for (std::size_t i = 0; i < expected.values.size(); ++i)
            if (!shown || !near(shown->values[i], expected.values[i])) return false;
        return true;
    };
    check(half(.5) && transitions.present(1)[1].color_matrix == gray, "No matrix must ease to one as the identity");
    check(!transitions.geometry_running(.5), "A color matrix must ease without layout");
    check(transitions.update(*ui, style({}), 2).empty() && half(2.5) && !transitions.present(3)[1].color_matrix,
          "A removed matrix must ease away and end absent");
    StyleTransitions wild;
    const CubicBezier far{.5f, -3, .5f, 4};
    check(wild.update(*ui, style(ColorMatrix::brightness(0), far), 0).empty() &&
              wild.update(*ui, style(ColorMatrix::brightness(16), far), 0).empty(),
          "An overshooting color matrix is accepted");
    for (int i = 1; i < 20; ++i)
        check(validate(wild.present(i / 20.0)[1]).empty(), "Every overshooting color matrix must be valid");
}
// A blur eases without layout, and a curve keeps it within its radii.
void blurs() {
    const auto ui = tree();
    const auto style = [&](float radius, std::optional<CubicBezier> curve = {}) {
        std::vector<ResolvedStyle> styles(ui->size());
        styles[1].blur = radius;
        Transition eased{{.blur = true}, 1, Easing::linear};
        eased.curve = curve;
        styles[1].transition = eased;
        return styles;
    };
    StyleTransitions transitions;
    check(transitions.update(*ui, style(0), 0).empty() && transitions.update(*ui, style(8), 0).empty() &&
              near(transitions.present(.25)[1].blur, 2) && transitions.present(1)[1].blur == 8 &&
              !transitions.geometry_running(.5),
          "A blur must ease without layout");
    StyleTransitions wild;
    const CubicBezier far{.5f, -3, .5f, 4};
    check(wild.update(*ui, style(0, far), 0).empty() && wild.update(*ui, style(64, far), 0).empty(),
          "An overshooting blur is accepted");
    for (int i = 1; i < 20; ++i)
        check(validate(wild.present(i / 20.0)[1]).empty(), "Every overshooting blur must be valid");
}
// The motion preference limits how styles get to their targets and leaves every target as it is.
void motion_preference() {
    const auto ui = tree();
    Transition fade{TransitionProperties::all(), .4f, Easing::ease_in};
    fade.delay = 1;
    fade.curve = CubicBezier{.2f, 0, 0, 1};
    fade.timings.opacity = TransitionTiming{.05f, Easing::linear};
    fade.timings.color = TransitionTiming{2, Easing::linear};
    fade.timings.width = TransitionTiming{.05f, Easing::linear};
    StyleSheet sheet;
    sheet.rules = {{StyleSelector::of_id("root"),
                    {.transition = Transition{{.layout = true}, .4f},
                     .child_presence = ChildPresence{{.4f, Easing::ease_out}, {.05f, Easing::ease_in}}}},
                   {StyleSelector::of_id("button"), {.width = Dimension::points(40), .transition = fade}}};
    const auto resolved = [&](Motion motion, float width = 40) {
        sheet.rules[1].declarations.width = Dimension::points(width);
        auto styles = resolve_styles({.tree = ui.get(), .sheet = &sheet, .motion = motion});
        check(bool(styles), "Every motion preference must resolve");
        return std::move(*styles.value);
    };
    const auto full = resolved(Motion::full), reduced = resolved(Motion::reduced), none = resolved(Motion::none);
    check(full[1].transition == std::optional{fade}, "Full motion must keep the declared timing");
    Transition kept{{.opacity = true,
                     .background = true,
                     .border_color = true,
                     .color = true,
                     .corner_radius = true,
                     .box_shadow = true,
                     .outline = true,
                     .color_matrix = true,
                     .blur = true},
                    reduced_motion_duration,
                    Easing::ease_in};
    kept.curve = fade.curve;
    kept.timings.opacity = TransitionTiming{.05f, Easing::linear};
    kept.timings.color = TransitionTiming{reduced_motion_duration, Easing::linear};
    check(reduced[1].transition == std::optional{kept} && !reduced[0].transition &&
              reduced[0].child_presence ==
                  ChildPresence{{reduced_motion_duration, Easing::ease_out}, {.05f, Easing::ease_in}},
          "Reduced motion must keep paint fades no longer than its limit and drop movement");
    check(!none[1].transition && !none[0].transition && !none[0].child_presence, "No motion must declare no timing");
    for (auto styles : {full, reduced, none}) {
        for (std::size_t i = 0; i < styles.size(); ++i) {
            styles[i].transition = full[i].transition;
            styles[i].child_presence = full[i].child_presence;
        }
        check(styles == full, "A motion preference must change timing only");
    }

    // Reducing motion while a box moves ends the move at its target.
    StyleTransitions transitions;
    check(transitions.update(*ui, full, 0).empty() && transitions.update(*ui, resolved(Motion::full, 80), 1).empty() &&
              transitions.geometry_running(1.01),
          "A width must ease under full motion");
    const auto still = resolved(Motion::reduced, 80);
    check(transitions.update(*ui, still, 1.01).empty() && !transitions.running(1.01) &&
              transitions.present(1.01) == still,
          "Reducing motion must end a running move at its target");
}
} // namespace

int main() {
    try {
        shared_generations();
        motion_preference();
        layer_composition();
        easing_curves();
        geometry_and_transform();
        interpolation_and_retargeting();
        snapping_rules();
        effects_and_paint_fields();
        diagnostics_and_resolution();
        per_field_timing();
        delays_and_curves();
        color_matrices();
        blurs();
        std::cout << "Style transition checks passed\n";
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
