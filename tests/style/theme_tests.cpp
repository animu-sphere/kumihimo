#include <kumihimo/style/style_sheet.hpp>
#include <kumihimo/ui/component.hpp>
#include <kumihimo/ui/keyed.hpp>
#include <kumihimo/input/focus.hpp>
#include <kumihimo/input/pointer.hpp>
#include <kumihimo/render/paint.hpp>
#include <kumihimo/semantics/semantic_snapshot.hpp>
#include "../check.hpp"
#include <iostream>
#include <limits>

using namespace kumihimo;
using kumihimo::test::check;
using kumihimo::test::has;

namespace {
constexpr Color red{1, 0, 0, 1}, green{0, 1, 0, 1}, blue{0, 0, 1, 1};
ThemeBinding binding(std::string property, std::string name, std::optional<ThemeValue> fallback = {}) {
    return {std::move(property), {std::move(name), std::move(fallback)}};
}
std::unique_ptr<UiTree> tree() {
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
    auto created = UiTree::create(document);
    check(bool(created), "Theme fixture document is valid");
    return std::move(*created.value);
}

void cascade_and_inheritance() {
    const auto ui = tree();
    Theme theme;
    theme.variables = {{"accent", ThemeValue{red}},
                       {"alias", ThemeReference{"accent", ThemeValue{blue}}},
                       {"font-size", ThemeValue{20.0f}},
                       {"pad", ThemeValue{Edges{2, 2, 2, 2}}}};
    theme.defaults.rules = {{StyleSelector::of_id("root"),
                             {},
                             {binding("color", "alias"), binding("text/size", "font-size"), binding("padding", "pad")}},
                            {StyleSelector::of_class("button", {.hover = true}), {}, {binding("background", "accent")}},
                            {StyleSelector::of_id("button"), {}, {binding("background", "absent", ThemeValue{blue})}}};
    StyleSheet sheet;
    auto resolved = resolve_styles({ui.get(), &sheet, {{*ui->find("label")}}, {}, &theme});
    check(resolved && resolved.value->at(1).background == red, "Theme state rules follow theme base rules");
    check(resolved.value->at(2).color == red && resolved.value->at(2).text.size == 20 &&
              resolved.value->at(1).padding == Edges{} && resolved.value->at(0).padding == Edges{2, 2, 2, 2},
          "Theme output uses the ordinary inheritance whitelist");
    StyleDeclarations explicit_rule;
    explicit_rule.background = green;
    sheet.rules.push_back({StyleSelector::of_id("button"), explicit_rule});
    resolved = resolve_styles({ui.get(), &sheet, {{*ui->find("label")}}, {}, &theme});
    check(resolved && resolved.value->at(1).background == green, "Explicit base rule outranks theme state rule");
    std::vector<StyleDeclarations> overrides(ui->size());
    overrides[1].background = blue;
    resolved = resolve_styles({ui.get(), &sheet, {{*ui->find("label")}}, overrides, &theme});
    check(resolved && resolved.value->at(1).background == blue, "Instance override follows both layers");

    // Bindings replace same-rule literals, including aliases declared after their consumers.
    theme.variables = {{"alias", ThemeReference{"accent", {}}}, {"accent", ThemeValue{red}}};
    theme.defaults.rules.clear();
    sheet.rules = {{StyleSelector::of_id("button"), explicit_rule, {binding("background", "alias")}}};
    resolved = resolve_styles({ui.get(), &sheet, {}, {}, &theme});
    check(resolved && resolved.value->at(1).background == red,
          "Bindings replace literals without declaration-order dependence");
    auto repeated = resolve_styles({ui.get(), &sheet, {}, {}, &theme});
    check(repeated.value == resolved.value, "Repeated theme resolution is deterministic");

    sheet.rules[0].variables = {binding("background", "absent", ThemeValue{blue})};
    resolved = resolve_styles({ui.get(), &sheet});
    check(resolved && resolved.value->at(1).background == blue, "A literal fallback works without a supplied theme");
    theme.variables = {{"alias", ThemeReference{"absent", ThemeValue{red}}}};
    sheet.rules[0].variables = {binding("background", "alias")};
    check(resolve_styles({ui.get(), &sheet, {}, {}, &theme}).value->at(1).background == red,
          "Missing alias uses its own fallback");
}

void exact_types_and_destinations() {
    const auto ui = tree();
    // Every destination type passes through the ordinary declaration validator.
    const std::vector<std::pair<std::string, ThemeValue>> fields{
        {"display", Display::flex},
        {"direction", FlexDirection::row},
        {"justify", Justify::center},
        {"align", Align::start},
        {"overflow", Overflow::clip},
        {"width", Dimension::points(90)},
        {"height", Dimension::points(30)},
        {"min_width", 1.0f},
        {"min_height", 2.0f},
        {"max_width", std::numeric_limits<float>::infinity()},
        {"max_height", 80.0f},
        {"margin", Edges{1, 2, 3, 4}},
        {"border", Edges{1, 1, 1, 1}},
        {"padding", Edges{2, 2, 2, 2}},
        {"gap", 3.0f},
        {"grow", 1.0f},
        {"shrink", 0.5f},
        {"visibility", Visibility::visible},
        {"opacity", 0.7f},
        {"background", red},
        {"border_color", green},
        {"corner_radius", 4.0f},
        {"text/font", FontId{9}},
        {"text/size", 24.0f},
        {"text/line_height", std::optional<float>{28.0f}},
        {"text/weight", std::uint16_t{600}},
        {"text/letter_spacing", 1.5f},
        {"color", blue},
        {"stack_horizontal", Align::end},
        {"stack_vertical", Align::center},
        {"grid_columns", std::vector<GridTrack>{GridTrack::points(80), GridTrack::fraction(2, 20, 200)}},
        {"grid_rows", std::vector<GridTrack>{GridTrack{}}},
        {"column_gap", 8.f},
        {"row_gap", 4.f},
        {"grid_horizontal", Align::center},
        {"grid_vertical", Align::end},
        {"grid_column_span", std::uint16_t{2}},
        {"grid_row_span", std::uint16_t{3}},
        {"position", Position::absolute},
        {"left", std::optional<float>{-2.0f}},
        {"top", std::optional<float>{0.0f}},
        {"right", std::optional<float>{}},
        {"bottom", std::optional<float>{5.0f}},
        {"flex_wrap", FlexWrap::wrap},
        {"z_index", std::int32_t{-3}},
        {"align_self", AlignSelf::end},
        {"aspect_ratio", 1.5f},
        {"grid_auto_rows", std::optional<GridTrack>{GridTrack::points(14)}},
        {"grid_column", std::optional<std::uint16_t>{1}},
        {"align_content", AlignContent::center},
        {"grid_row", std::optional<std::uint16_t>{}},
        {"grid_fill_columns", std::optional<GridTrack>{GridTrack::fraction(1, 60)}},
        {"grid_auto_columns", std::optional<GridTrack>{GridTrack::points(18)}},
        {"grid_auto_flow", GridAutoFlow::dense},
        {"containing", Containing::positioned},
        {"positioned", true},
        {"child_presence", std::optional<ChildPresence>{ChildPresence{{1, Easing::linear}, {2, Easing::ease_in}}}},
        {"background_gradient", std::optional<Gradient>{LinearGradient{{0, 0}, {1, 1}, red, blue}}}};
    Theme theme;
    StyleRule rule{StyleSelector::of_id("button"), {}};
    for (const auto& [field, value] : fields) {
        theme.variables.push_back({field, value});
        rule.variables.push_back(binding(field, field));
    }
    const StyleSheet sheet{{rule}};
    auto result = resolve_styles({ui.get(), &sheet, {}, {}, &theme});
    check(bool(result), "All supported exact types resolve");
    ResolvedStyle expected;
    expected.direction = FlexDirection::row;
    expected.justify = Justify::center;
    expected.align = Align::start;
    expected.overflow = Overflow::clip;
    expected.width = Dimension::points(90);
    expected.height = Dimension::points(30);
    expected.min_width = 1;
    expected.min_height = 2;
    expected.max_height = 80;
    expected.margin = {1, 2, 3, 4};
    expected.border = {1, 1, 1, 1};
    expected.padding = {2, 2, 2, 2};
    expected.gap = 3;
    expected.grow = 1;
    expected.shrink = 0.5f;
    expected.opacity = 0.7f;
    expected.background = red;
    expected.background_gradient = LinearGradient{{0, 0}, {1, 1}, red, blue};
    expected.child_presence = ChildPresence{{1, Easing::linear}, {2, Easing::ease_in}};
    expected.border_color = green;
    expected.corner_radius = 4;
    expected.text = {FontId{9}, 24, 28.0f, 600, 1.5f};
    expected.color = blue;
    expected.stack_horizontal = Align::end;
    expected.stack_vertical = Align::center;
    expected.grid_columns = {GridTrack::points(80), GridTrack::fraction(2, 20, 200)};
    expected.grid_rows = {GridTrack{}};
    expected.column_gap = 8;
    expected.row_gap = 4;
    expected.grid_horizontal = Align::center;
    expected.grid_vertical = Align::end;
    expected.grid_column_span = 2;
    expected.grid_row_span = 3;
    expected.position = Position::absolute;
    expected.left = -2.0f;
    expected.top = 0.0f;
    expected.bottom = 5.0f;
    expected.flex_wrap = FlexWrap::wrap;
    expected.z_index = -3;
    expected.align_self = AlignSelf::end;
    expected.aspect_ratio = 1.5f;
    expected.grid_auto_rows = GridTrack::points(14);
    expected.grid_column = std::uint16_t{1};
    expected.grid_fill_columns = GridTrack::fraction(1, 60);
    expected.align_content = AlignContent::center;
    expected.grid_auto_columns = GridTrack::points(18);
    expected.grid_auto_flow = GridAutoFlow::dense;
    expected.containing = Containing::positioned;
    expected.positioned = true;
    check(result.value->at(1) == expected, "Every token reaches the declared style destination");
    theme.variables[24].value = ThemeValue{std::optional<float>{}};
    result = resolve_styles({ui.get(), &sheet, {}, {}, &theme});
    check(result && !result.value->at(1).text.line_height, "Empty optional selects default line height");
    theme.variables.back().value = ThemeValue{std::optional<Gradient>{}};
    result = resolve_styles({ui.get(), &sheet, {}, {}, &theme});
    check(result && !result.value->at(1).background_gradient, "Empty gradient token must clear the fill");
    const LinearGradient multi{{0, 0}, {1, 1}, {}, {}, {{0, red}, {.3f, green}, {1, blue}}};
    theme.variables.back().value = ThemeValue{std::optional<Gradient>{multi}};
    result = resolve_styles({ui.get(), &sheet, {}, {}, &theme});
    check(result && result.value->at(1).background_gradient == Gradient{multi},
          "Theme tokens must preserve owned stop lists");
    auto invalid_stops = multi;
    invalid_stops.stops[1].offset = -1;
    theme.variables.back().value = ThemeValue{std::optional<Gradient>{invalid_stops}};
    check(has(validate(theme), "out_of_range",
              "/theme/variables/" + std::to_string(fields.size() - 1) + "/value/stops/1/offset"),
          "Theme stop errors must retain the token and stop location");
    theme.variables.back().value = ThemeValue{std::optional<Gradient>{LinearGradient{{0, 0}, {0, 0}, red, blue}}};
    check(has(validate(theme), "degenerate_gradient",
              "/theme/variables/" + std::to_string(fields.size() - 1) + "/value/end"),
          "Invalid gradient tokens must validate even before matching a destination");
    const RadialGradient radial{.center = {.25f, .5f}, .radius = {1, .5f}, .stops = multi.stops};
    theme.variables.back().value = ThemeValue{std::optional<Gradient>{radial}};
    result = resolve_styles({ui.get(), &sheet, {}, {}, &theme});
    check(result && result.value->at(1).background_gradient == Gradient{radial},
          "Radial theme tokens must replace linear fills with owned stops");
    auto invalid_radial = radial;
    invalid_radial.radius.height = 0;
    theme.variables.back().value = ThemeValue{std::optional<Gradient>{invalid_radial}};
    check(has(validate(theme), "out_of_range",
              "/theme/variables/" + std::to_string(fields.size() - 1) + "/value/radius/height"),
          "Invalid radial token geometry must retain its variable location");
    const ConicGradient conic{.center = {.25f, .5f}, .start_angle = 90, .stops = multi.stops};
    theme.variables.back().value = ThemeValue{std::optional<Gradient>{conic}};
    result = resolve_styles({ui.get(), &sheet, {}, {}, &theme});
    check(result && result.value->at(1).background_gradient == Gradient{conic},
          "Conic theme tokens must replace linear fills with owned stops");
    auto invalid_conic = conic;
    invalid_conic.center.y = -1;
    theme.variables.back().value = ThemeValue{std::optional<Gradient>{invalid_conic}};
    check(has(validate(theme), "out_of_range",
              "/theme/variables/" + std::to_string(fields.size() - 1) + "/value/center/y"),
          "Invalid conic token geometry must retain its variable location");

    StyleSheet wrong{
        {{StyleSelector::of_id("button"), {}, {binding("width", "number", ThemeValue{Dimension::points(3)})}}}};
    theme.variables = {{"number", ThemeValue{3.0f}}};
    theme.defaults.rules.clear();
    auto rejected = resolve_styles({ui.get(), &wrong, {}, {}, &theme});
    check(!rejected && has(rejected.diagnostics, "theme_type", "/sheet/rules/0/variables/0/variable"),
          "Fallback cannot conceal a type mismatch or convert float to Dimension");
    wrong.rules[0].variables = {binding("text/weight", "number")};
    check(!resolve_styles({ui.get(), &wrong, {}, {}, &theme}), "Float does not convert to text weight");
    wrong.rules[0].variables = {binding("text/size", "number")};
    theme.variables[0].value = ThemeValue{0.0f};
    rejected = resolve_styles({ui.get(), &wrong, {}, {}, &theme});
    check(has(rejected.diagnostics, "out_of_range", "/sheet/rules/0/declarations/text/size"),
          "Binding applies destination constraints");
    theme.variables[0].value = ThemeValue{std::numeric_limits<float>::infinity()};
    check(!resolve_styles({ui.get(), &wrong, {}, {}, &theme}), "Infinity is allowed only at a valid destination");
}

void outline_tokens() {
    const auto ui = tree();
    const Outline outline{1.5f, 1, blue, 4, 2, -1};
    Theme theme{{{"outline", ThemeValue{std::optional<Outline>{outline}}}}};
    StyleSheet sheet{{{StyleSelector::of_id("button"), {}, {binding("outline", "outline")}}}};
    auto result = resolve_styles({ui.get(), &sheet, {}, {}, &theme});
    check(result && result.value->at(1).outline == outline && !result.value->at(2).outline,
          "Typed outline tokens must reach their destination without inheriting");
    theme.variables[0].value = ThemeValue{std::optional<Outline>{}};
    result = resolve_styles({ui.get(), &sheet, {}, {}, &theme});
    check(result && !result.value->at(1).outline, "Empty outline tokens must clear the decoration");
    auto invalid = outline;
    invalid.dash_length = 0;
    theme.variables[0].value = ThemeValue{std::optional<Outline>{invalid}};
    check(has(validate(theme), "invalid_dash", "/theme/variables/0/value/dash_length"),
          "Invalid outline tokens must reject even before binding");
    theme.variables[0].value = ThemeValue{1.f};
    result = resolve_styles({ui.get(), &sheet, {}, {}, &theme});
    check(!result && has(result.diagnostics, "theme_type", "/sheet/rules/0/variables/0/variable"),
          "Outline tokens must not coerce numeric values");
}

// One outline field binds alone: it refines the outline its rule declares or binds, whatever the binding order, or
// makes a default 1-unit outline; it neither coerces types nor reaches another rule's outline.
void outline_field_tokens() {
    const auto ui = tree();
    Theme theme{{{"focus", ThemeValue{blue}}, {"ring", ThemeValue{2.5f}}}};
    StyleSheet sheet{{{StyleSelector::of_id("button"),
                       {.outline = std::optional<Outline>{Outline{.width = 3, .offset = 1, .color = red}}},
                       {binding("outline/color", "focus")}}}};
    auto result = resolve_styles({ui.get(), &sheet, {}, {}, &theme});
    check(result && result.value->at(1).outline == Outline{.width = 3, .offset = 1, .color = blue},
          "An outline color token must refine the declared outline and keep its width and offset");
    sheet.rules[0].declarations = {};
    sheet.rules[0].variables = {binding("outline/color", "focus"), binding("outline/width", "ring")};
    result = resolve_styles({ui.get(), &sheet, {}, {}, &theme});
    check(result && result.value->at(1).outline == Outline{.width = 2.5f, .color = blue},
          "Outline field tokens without a declared outline must make one from the default");
    theme.variables.push_back({"whole", ThemeValue{std::optional<Outline>{Outline{.width = 4, .offset = 2}}}});
    sheet.rules[0].variables = {binding("outline/color", "focus"), binding("outline", "whole")};
    result = resolve_styles({ui.get(), &sheet, {}, {}, &theme});
    check(result && result.value->at(1).outline == Outline{.width = 4, .offset = 2, .color = blue},
          "An outline field token must refine a whole outline token bound after it");
    sheet.rules = {{StyleSelector::of_id("button"), {.outline = std::optional<Outline>{Outline{.width = 3}}}, {}},
                   {StyleSelector::of_id("button"), {}, {binding("outline/color", "focus")}}};
    result = resolve_styles({ui.get(), &sheet, {}, {}, &theme});
    check(result && result.value->at(1).outline == Outline{.color = blue},
          "An outline field token must not reach another rule's outline");
    sheet.rules = {{StyleSelector::of_id("button"), {}, {binding("outline/width", "focus")}}};
    result = resolve_styles({ui.get(), &sheet, {}, {}, &theme});
    check(!result && has(result.diagnostics, "theme_type", "/sheet/rules/0/variables/0/variable"),
          "Outline field tokens must not coerce types");
    const std::optional<Gradient> dawn{LinearGradient{{0, 0}, {1, 1}, red, blue}};
    theme.variables.push_back({"dawn", ThemeValue{dawn}});
    sheet.rules = {{StyleSelector::of_id("button"),
                    {.outline = std::optional<Outline>{Outline{.width = 3}}},
                    {binding("outline/gradient", "dawn")}}};
    result = resolve_styles({ui.get(), &sheet, {}, {}, &theme});
    check(result && result.value->at(1).outline == Outline{.width = 3, .gradient = dawn},
          "An outline gradient token must refine the declared outline");
    sheet.rules = {{StyleSelector::of_id("button"), {}, {binding("outline/dash_length", "ring")}}};
    check(has(validate(sheet), "theme_property", "/rules/0/variables/0/property"),
          "Only the outline's color, gradient, width and offset bind alone");
}

void fill_shape_tokens() {
    const auto ui = tree();
    Theme theme{{{"shape", ThemeValue{FillShape::ellipse}}, {"smooth", ThemeValue{false}}}};
    StyleSheet sheet{{{StyleSelector::of_id("button"),
                       {},
                       {binding("background_shape", "shape"), binding("background_antialias", "smooth")}}}};
    auto result = resolve_styles({ui.get(), &sheet, {}, {}, &theme});
    check(result && result.value->at(1).background_shape == FillShape::ellipse &&
              !result.value->at(1).background_antialias && result.value->at(2).background_antialias,
          "Shape and boolean tokens must resolve through ordinary noninherited declarations");
    theme.variables[0].value = ThemeValue{FillShape::rectangle};
    theme.variables[1].value = ThemeValue{true};
    result = resolve_styles({ui.get(), &sheet, {}, {}, &theme});
    check(result && result.value->at(1).background_shape == FillShape::rectangle &&
              result.value->at(1).background_antialias,
          "Default-valued tokens must replace the previous fill");
    theme.variables[1].value = ThemeValue{1.f};
    result = resolve_styles({ui.get(), &sheet, {}, {}, &theme});
    check(!result && has(result.diagnostics, "theme_type", "/sheet/rules/0/variables/1/variable"),
          "Numeric tokens must not coerce to boolean coverage");
    theme.variables[0].value = ThemeValue{static_cast<FillShape>(255)};
    check(has(validate(theme), "unknown_value", "/theme/variables/0/value"),
          "Unknown shape tokens must validate before binding");
}

void shadow_tokens() {
    const auto ui = tree();
    const BoxShadow shadow{{-2, 4}, 8, {.2f, .3f, .4f, .5f}};
    Theme theme{{{"shadow", ThemeValue{std::optional<BoxShadow>{shadow}}}}};
    StyleSheet sheet{{{StyleSelector::of_id("button"), {}, {binding("box_shadow", "shadow")}}}};
    auto result = resolve_styles({ui.get(), &sheet, {}, {}, &theme});
    check(result && result.value->at(1).box_shadow == shadow && !result.value->at(2).box_shadow,
          "Typed shadow tokens must reach their destination without inheriting");
    auto inset = shadow;
    inset.inset = true;
    theme.variables[0].value = ThemeValue{std::optional<BoxShadow>{inset}};
    result = resolve_styles({ui.get(), &sheet, {}, {}, &theme});
    check(result && result.value->at(1).box_shadow == inset && !result.value->at(2).box_shadow,
          "Typed tokens must replace outer shadows with inset shadows without inheriting");
    theme.variables[0].value = ThemeValue{std::optional<BoxShadow>{}};
    result = resolve_styles({ui.get(), &sheet, {}, {}, &theme});
    check(result && !result.value->at(1).box_shadow, "Empty shadow tokens must clear the effect");
    auto invalid = shadow;
    invalid.softness = -1;
    theme.variables[0].value = ThemeValue{std::optional<BoxShadow>{invalid}};
    check(has(validate(theme), "out_of_range", "/theme/variables/0/value/softness"),
          "Invalid shadow tokens must reject even before use");
    theme.variables[0].value = ThemeValue{1.f};
    result = resolve_styles({ui.get(), &sheet, {}, {}, &theme});
    check(!result && has(result.diagnostics, "theme_type", "/sheet/rules/0/variables/0/variable"),
          "Shadow bindings must not accept numeric tokens");
    StyleSheet fallback{{{StyleSelector::of_id("button"),
                          {},
                          {binding("box_shadow", "missing", ThemeValue{std::optional<BoxShadow>{shadow}})}}}};
    result = resolve_styles({ui.get(), &fallback});
    check(result && result.value->at(1).box_shadow == shadow,
          "Missing shadow variables must use the explicitly typed fallback");
    auto ambient = shadow;
    ambient.offset = {0, 8};
    Theme layered{{{"shadows", ThemeValue{std::vector{shadow, ambient}}}}};
    StyleSheet listed{{{StyleSelector::of_id("button"), {}, {binding("extra_shadows", "shadows")}}}};
    result = resolve_styles({ui.get(), &listed, {}, {}, &layered});
    check(result && result.value->at(1).extra_shadows == std::vector{shadow, ambient} &&
              result.value->at(2).extra_shadows.empty(),
          "Shadow list tokens must reach their destination without inheriting");
    ambient.softness = -1;
    layered.variables[0].value = ThemeValue{std::vector{shadow, ambient}};
    check(has(validate(layered), "out_of_range", "/theme/variables/0/value/1/softness"),
          "Invalid shadow list tokens must reject at their index");
}

void procedural_tokens() {
    const auto ui = tree();
    const ProceduralFill dusk{"kumihimo.test.wash", {red, 2.f, Point{.25f, .5f}}, .5f, .8f, 1.5f};
    auto dawn = dusk;
    dawn.parameters.clear();
    dawn.named_parameters = NamedShaderParameters{{"color", green}, {"cycles", 3.f}, {"center", Point{.75f, .5f}}};
    dawn.time_rate = 0;
    Theme theme{{{"surface", ThemeValue{std::optional<ProceduralFill>{dusk}}},
                 {"surface-alias", ThemeReference{"surface", {}}}}};
    StyleSheet sheet{{{StyleSelector::of_id("button"), {}, {binding("background_procedural", "surface-alias")}}}};
    sheet.rules[0].declarations.background = blue;
    auto result = resolve_styles({ui.get(), &sheet, {}, {}, &theme});
    check(result && result.value->at(1).background_procedural == dusk && result.value->at(1).background == blue &&
              !result.value->at(2).background_procedural,
          "Procedural tokens must reach their destination through aliases, keep the literal fallback and not "
          "inherit");

    // A theme switch replaces only the request; geometry, fallback and other commands stay identical.
    PlaceholderTextShaper text;
    const auto paint_of = [&](const std::vector<ResolvedStyle>& styles) {
        auto layout = compute_layout({ui.get(), styles, {200, 60}, &text});
        check(bool(layout), "Procedural theme fixture lays out");
        auto paint = build_paint_list({ui.get(), styles, &*layout.value, &text});
        check(bool(paint), "Procedural theme fixture paints");
        return std::pair{layout.value->boxes, std::move(*paint.value)};
    };
    const auto [dusk_boxes, dusk_paint] = paint_of(*result.value);
    theme.variables[0].value = ThemeValue{std::optional<ProceduralFill>{dawn}};
    auto switched = resolve_styles({ui.get(), &sheet, {}, {}, &theme});
    check(switched && switched.value->at(1).background_procedural == dawn, "Theme switch replaces the request");
    const auto [dawn_boxes, dawn_paint] = paint_of(*switched.value);
    std::size_t requests = 0, differing = 0;
    bool fallback_kept = dusk_paint.commands.size() == dawn_paint.commands.size();
    for (std::size_t i = 0; fallback_kept && i < dusk_paint.commands.size(); ++i) {
        const auto* before = std::get_if<DrawRect>(&dusk_paint.commands[i]);
        const auto* after = std::get_if<DrawRect>(&dawn_paint.commands[i]);
        if (!before || !before->procedural) {
            differing += dusk_paint.commands[i] != dawn_paint.commands[i];
            continue;
        }
        ++requests;
        fallback_kept = after && after->rect == before->rect && after->color == blue && before->color == blue &&
                        after->procedural && after->procedural->named_parameters == dawn.named_parameters &&
                        after->procedural->time_rate == 0 && before->procedural->time_rate == 1.5f;
    }
    check(dusk_boxes == dawn_boxes && fallback_kept && requests == 1 && differing == 0,
          "Procedural theme switches must change only the paint request");
    check(time_dependent(dusk_paint) && !time_dependent(dawn_paint),
          "Token time rates must decide whether the host keeps requesting frames");

    // Theme defaults may request a fill that an explicit rule clears with an empty token.
    Theme layered{{{"surface", ThemeValue{std::optional<ProceduralFill>{dusk}}},
                   {"none", ThemeValue{std::optional<ProceduralFill>{}}}},
                  {{{StyleSelector::of_class("button"), {}, {binding("background_procedural", "surface")}}}}};
    StyleSheet clear{{{StyleSelector::of_id("button"), {}, {binding("background_procedural", "none")}}}};
    result = resolve_styles({ui.get(), &clear, {}, {}, &layered});
    check(result && !result.value->at(1).background_procedural,
          "Empty procedural tokens in a later layer must clear a theme default request");
    const StyleSheet empty;
    result = resolve_styles({ui.get(), &empty, {}, {}, &layered});
    check(result && result.value->at(1).background_procedural == dusk, "Theme default layers request fills alone");

    auto invalid = dusk;
    invalid.shader = "has space";
    invalid.parameters[1] = std::numeric_limits<float>::infinity();
    invalid.opacity = 2;
    theme.variables[0].value = ThemeValue{std::optional<ProceduralFill>{invalid}};
    const auto errors = validate(theme);
    check(has(errors, "invalid_identifier", "/theme/variables/0/value/shader") &&
              has(errors, "invalid_number", "/theme/variables/0/value/parameters/1") &&
              has(errors, "out_of_range", "/theme/variables/0/value/opacity"),
          "Invalid procedural tokens must reject at their variable even before binding");
    invalid = dusk;
    invalid.parameters.assign(max_procedural_parameters + 1, 0.f);
    theme.variables[0].value = ThemeValue{std::optional<ProceduralFill>{invalid}};
    check(has(validate(theme), "procedural_parameter_limit", "/theme/variables/0/value/parameters"),
          "Procedural token parameter bounds must apply to unused variables");

    theme.variables[0].value = ThemeValue{blue};
    result = resolve_styles({ui.get(), &sheet, {}, {}, &theme});
    check(!result && has(result.diagnostics, "theme_type", "/sheet/rules/0/variables/0/variable"),
          "Color tokens must not coerce to procedural fills");
    StyleSheet gradient{{{StyleSelector::of_id("button"),
                          {},
                          {binding("background_procedural", "missing",
                                   ThemeValue{std::optional<Gradient>{LinearGradient{{0, 0}, {1, 1}, red, blue}}})}}}};
    check(has(validate(gradient), "theme_type", "/rules/0/variables/0/variable/fallback"),
          "Gradient fallbacks must not convert to procedural fills");
    StyleSheet fallback{
        {{StyleSelector::of_id("button"),
          {},
          {binding("background_procedural", "missing", ThemeValue{std::optional<ProceduralFill>{dawn}})}}}};
    result = resolve_styles({ui.get(), &fallback});
    check(result && result.value->at(1).background_procedural == dawn,
          "Missing procedural variables must use the explicitly typed fallback");
    fallback.rules[0].variables[0].variable.fallback = ThemeValue{std::optional<ProceduralFill>{invalid}};
    check(has(validate(fallback), "procedural_parameter_limit",
              "/rules/0/variables/0/variable/fallback/background_procedural/parameters"),
          "Unused procedural fallbacks must validate at their destination");
}

void shader_parameter_tokens() {
    const auto ui = tree();
    ProceduralFill wash{"kumihimo.test.wash"};
    wash.named_parameters = NamedShaderParameters{{"cycles", 2.f}};
    Theme theme{{{"grout", ThemeValue{red}}, {"grout-alias", ThemeReference{"grout", {}}}, {"rings", ThemeValue{3.f}}}};
    // The parameter binding precedes the fill binding it refines; whole fields bind first.
    StyleSheet sheet{{{StyleSelector::of_id("button"),
                       {},
                       {binding("background_procedural/parameters/color", "grout-alias"),
                        binding("background", "grout"), binding("background_procedural", "wash")}}}};
    theme.variables.push_back({"wash", ThemeValue{std::optional<ProceduralFill>{wash}}});
    auto result = resolve_styles({ui.get(), &sheet, {}, {}, &theme});
    auto expected = wash;
    expected.named_parameters->insert_or_assign("color", red);
    check(result && result.value->at(1).background_procedural == expected && result.value->at(1).background == red &&
              !result.value->at(2).background_procedural,
          "A parameter token must refine the rule's bound request and share a token with the fallback");
    theme.variables[0].value = ThemeValue{green};
    result = resolve_styles({ui.get(), &sheet, {}, {}, &theme});
    expected.named_parameters->insert_or_assign("color", green);
    check(result && result.value->at(1).background_procedural == expected && result.value->at(1).background == green,
          "A theme switch must replace the parameter and the fallback together");

    // A literal request in the same rule takes number tokens and keeps its other parameters.
    StyleSheet literal{{{StyleSelector::of_id("button"),
                         {},
                         {binding("background_procedural/parameters/cycles", "rings"),
                          binding("background_custom_shape/parameters/radius", "missing", ThemeValue{.25f})}}}};
    literal.rules[0].declarations.background_procedural = wash;
    CustomShape blob{"kumihimo.test.blob"};
    blob.named_parameters = NamedShaderParameters{{"radius", 1.f}, {"edge", blue}};
    literal.rules[0].declarations.background_custom_shape = blob;
    result = resolve_styles({ui.get(), &literal, {}, {}, &theme});
    check(result &&
              result.value->at(1).background_procedural->named_parameters == NamedShaderParameters{{"cycles", 3.f}} &&
              result.value->at(1).background_custom_shape->named_parameters ==
                  NamedShaderParameters{{"radius", .25f}, {"edge", blue}} &&
              literal.rules[0].declarations.background_procedural == wash,
          "Parameter tokens and fallbacks must replace one named value of a literal request");

    // A layer effect's parameters bind the same way.
    StyleSheet shaken{{{StyleSelector::of_id("button"), {}, {binding("effect/parameters/amount", "rings")}}}};
    LayerEffect shake{"kumihimo.test.shake"};
    shake.named_parameters = NamedShaderParameters{{"amount", 1.f}, {"band", 5.f}};
    shaken.rules[0].declarations.effect = shake;
    result = resolve_styles({ui.get(), &shaken, {}, {}, &theme});
    check(result &&
              result.value->at(1).effect->named_parameters == NamedShaderParameters{{"amount", 3.f}, {"band", 5.f}},
          "A parameter token must replace one named value of an effect");
    shaken.rules[0].declarations.effect.reset();
    result = resolve_styles({ui.get(), &shaken, {}, {}, &theme});
    check(!result && has(result.diagnostics, "theme_parameter_request", "/sheet/rules/0/variables/0/property"),
          "An effect's parameter token needs the effect in its rule");

    // The request must come from the same rule and use names.
    StyleSheet orphan{
        {{StyleSelector::of_id("button"), {}, {binding("background_procedural/parameters/color", "grout")}}}};
    result = resolve_styles({ui.get(), &orphan, {}, {}, &theme});
    check(!result && has(result.diagnostics, "theme_parameter_request", "/sheet/rules/0/variables/0/property"),
          "A parameter token without a request in its rule must be rejected");
    orphan.rules[0].declarations.background_procedural = ProceduralFill{"kumihimo.test.wash", {2.f}};
    result = resolve_styles({ui.get(), &orphan, {}, {}, &theme});
    check(!result && has(result.diagnostics, "theme_parameter_request", "/sheet/rules/0/variables/0/property"),
          "A parameter token must not mix into a positional request");
    orphan.rules[0].declarations.background_procedural = wash;
    orphan.rules[0].variables[0].variable.name = "wash";
    result = resolve_styles({ui.get(), &orphan, {}, {}, &theme});
    check(!result && has(result.diagnostics, "theme_type", "/sheet/rules/0/variables/0/variable"),
          "Only number and color tokens bind to a shader parameter");
    theme.variables[2].value = ThemeValue{std::numeric_limits<float>::infinity()};
    result = resolve_styles({ui.get(), &literal, {}, {}, &theme});
    check(!result && has(result.diagnostics, "invalid_number",
                         "/sheet/rules/0/declarations/background_procedural/parameters/cycles"),
          "A bound parameter must satisfy the request's value rules");

    StyleSheet malformed{
        {{StyleSelector::of_id("button"),
          {},
          {binding("background_procedural/parameters/has space", "grout"),
           binding("background_procedural/parameters/cycles", "rings"),
           binding("background_procedural/parameters/cycles", "rings"),
           binding("background_custom_shape/parameters/radius", "missing", ThemeValue{Dimension::points(4)}),
           binding("background_procedural/parameter/cycles", "rings")}}}};
    const auto errors = validate(malformed);
    check(has(errors, "invalid_identifier", "/rules/0/variables/0/property") &&
              has(errors, "theme_duplicate_binding", "/rules/0/variables/2/property") &&
              has(errors, "theme_type", "/rules/0/variables/3/variable/fallback") &&
              has(errors, "theme_property", "/rules/0/variables/4/property"),
          "Parameter binding names, duplicates and fallback types must validate without a theme");
}

void custom_shape_tokens() {
    const auto ui = tree();
    const CustomShape round{"kumihimo.test.blob", {2.f, Point{.25f, .5f}}, .5f, 1.5f};
    auto calm = round;
    calm.parameters = {3.f, Point{.75f, .5f}};
    calm.time_rate = 0;
    Theme theme{
        {{"badge", ThemeValue{std::optional<CustomShape>{round}}}, {"badge-alias", ThemeReference{"badge", {}}}}};
    StyleSheet sheet{{{StyleSelector::of_id("button"), {}, {binding("background_custom_shape", "badge-alias")}}}};
    sheet.rules[0].declarations.background = blue;
    auto result = resolve_styles({ui.get(), &sheet, {}, {}, &theme});
    check(result && result.value->at(1).background_custom_shape == round && result.value->at(1).background == blue &&
              !result.value->at(2).background_custom_shape,
          "Custom shape tokens must reach their destination through aliases and not inherit");
    theme.variables[0].value = ThemeValue{std::optional<CustomShape>{calm}};
    result = resolve_styles({ui.get(), &sheet, {}, {}, &theme});
    check(result && result.value->at(1).background_custom_shape == calm, "Theme switch replaces the shape request");

    auto invalid = round;
    invalid.shader = "has space";
    invalid.parameters.assign(max_custom_shape_parameters + 1, 0.f);
    theme.variables[0].value = ThemeValue{std::optional<CustomShape>{invalid}};
    const auto errors = validate(theme);
    check(has(errors, "invalid_identifier", "/theme/variables/0/value/shader") &&
              has(errors, "shape_parameter_limit", "/theme/variables/0/value/parameters"),
          "Invalid custom shape tokens must reject at their variable even before binding");
    theme.variables[0].value = ThemeValue{std::optional<ProceduralFill>{ProceduralFill{"kumihimo.test.wash"}}};
    result = resolve_styles({ui.get(), &sheet, {}, {}, &theme});
    check(!result && has(result.diagnostics, "theme_type", "/sheet/rules/0/variables/0/variable"),
          "Procedural fill tokens must not coerce to custom shapes");
}

void diagnostic_and_candidate_boundaries() {
    const auto ui = tree();
    StyleSheet sheet;
    Theme theme;
    theme.variables = {{"unused", ThemeReference{"missing", {}}}};
    auto rejected = resolve_styles({ui.get(), &sheet, {}, {}, &theme});
    check(!rejected && has(rejected.diagnostics, "theme_missing", "/theme/variables/0/value/name"),
          "The complete candidate validates unused aliases");
    theme.variables = {{"a", ThemeReference{"b", ThemeValue{red}}}, {"b", ThemeReference{"a", ThemeValue{blue}}}};
    rejected = resolve_styles({ui.get(), &sheet, {}, {}, &theme});
    check(!rejected && has(rejected.diagnostics, "theme_cycle", "/theme/variables/1/value/name"),
          "Fallback does not conceal a two-node cycle");
    theme.variables = {{"a", ThemeReference{"a", ThemeValue{red}}}};
    check(has(validate(theme), "theme_cycle", "/theme/variables/0/value/name"), "Self alias is a located cycle");
    theme.variables = {{"same", ThemeValue{red}},
                       {"same", ThemeValue{blue}},
                       {"bad\n", ThemeValue{red}},
                       {"\xff", ThemeValue{red}},
                       {std::string(129, 'x'), ThemeValue{red}},
                       {"", ThemeValue{red}}};
    auto errors = validate(theme);
    check(has(errors, "theme_duplicate_variable", "/theme/variables/1/name") &&
              has(errors, "invalid_identifier", "/theme/variables/2/name") &&
              has(errors, "invalid_utf8", "/theme/variables/3/name") &&
              has(errors, "theme_name_bound", "/theme/variables/4/name") &&
              has(errors, "invalid_identifier", "/theme/variables/5/name"),
          "Names, exact duplicate identity, and name bounds are checked");
    theme.variables = {{"unused", ThemeValue{Color{2, 0, 0, 1}}}};
    errors = validate(theme);
    check(has(errors, "out_of_range", "/theme/variables/0/value/r"), "Unused literals validate their primitive type");
    theme.variables[0].value = ThemeValue{std::numeric_limits<float>::quiet_NaN()};
    check(has(validate(theme), "invalid_number", "/theme/variables/0/value"), "Unused NaN is rejected");

    theme = {};
    sheet.rules = {{StyleSelector::of_id("unmatched"), {}, {binding("background", "missing")}}};
    rejected = resolve_styles({ui.get(), &sheet, {}, {}, &theme});
    check(has(rejected.diagnostics, "theme_missing", "/sheet/rules/0/variables/0/variable/name"),
          "Unmatched rules are validated");
    sheet.rules[0].variables = {binding("unknown", "x"), binding("opacity", "x", ThemeValue{red}),
                                binding("opacity", "x", ThemeValue{0.5f})};
    errors = validate(sheet);
    check(has(errors, "theme_property", "/rules/0/variables/0/property") &&
              has(errors, "theme_type", "/rules/0/variables/1/variable/fallback") &&
              has(errors, "theme_duplicate_binding", "/rules/0/variables/2/property"),
          "Property, fallback type and duplicate bindings diagnose syntax");
    sheet.rules[0].variables = {binding("opacity", "missing", ThemeValue{2.0f})};
    check(!resolve_styles({ui.get(), &sheet}), "Invalid destination fallback is rejected");
    theme.variables = {{"opacity", ThemeValue{0.5f}}};
    sheet.rules[0].variables[0].variable.name = "opacity";
    check(!resolve_styles({ui.get(), &sheet, {}, {}, &theme}), "Unused invalid fallback is rejected");

    // Bounds precede traversal/copies; an exactly bounded alias chain is valid.
    theme = {};
    sheet = {};
    for (std::size_t i = 0; i < max_theme_variables; ++i) {
        const auto name = std::to_string(i);
        if (i + 1 == max_theme_variables)
            theme.variables.push_back({name, ThemeValue{red}});
        else
            theme.variables.push_back({name, ThemeReference{std::to_string(i + 1), {}}});
    }
    sheet.rules = {{StyleSelector::of_id("button"), {}, {binding("background", "0")}}};
    check(resolve_styles({ui.get(), &sheet, {}, {}, &theme}).value->at(1).background == red,
          "Exactly bounded alias chain resolves");
    theme.variables.push_back({"extra", ThemeValue{red}});
    check(has(validate(theme), "theme_variable_bound", "/theme/variables"),
          "Over-limit variables reject before alias traversal");
    theme = {};
    theme.defaults.rules.resize(max_theme_rules + 1);
    check(has(validate(theme), "theme_rule_bound", "/theme/defaults/rules"), "Theme rule bound is enforced");
    theme = {};
    theme.defaults.rules = {{StyleSelector::of_id("root"), {}, {binding("gap", "space", ThemeValue{1.0f})}}};
    sheet.rules.clear();
    for (std::size_t i = 0; i < max_theme_bindings; ++i)
        sheet.rules.push_back({StyleSelector::of_id("button"), {}, {binding("gap", "space", ThemeValue{1.0f})}});
    check(bool(resolve_styles({ui.get(), &sheet})), "Exactly bounded binding table is valid");
    check(has(resolve_styles({ui.get(), &sheet, {}, {}, &theme}).diagnostics, "theme_binding_bound", "/theme/bindings"),
          "Theme and sheet share one binding budget");

    // A cross-layer conflict is located at the final node, with no candidate output.
    theme = {};
    sheet = {};
    StyleDeclarations minimum;
    minimum.min_height = 50.0f;
    theme.defaults.rules = {{StyleSelector::of_id("button"), minimum}};
    StyleDeclarations maximum;
    maximum.max_height = 20.0f;
    sheet.rules = {{StyleSelector::of_id("button"), maximum}};
    rejected = resolve_styles({ui.get(), &sheet, {}, {}, &theme});
    check(!rejected && has(rejected.diagnostics, "conflicting_constraints", "/nodes/1/min_height"),
          "Combined theme/sheet constraints are checked");
}

void component_presentation_and_rejected_switch() {
    ReactiveRuntime runtime;
    KeyedCollection instances(runtime.owner(runtime.root(), "rows"));
    const auto keyed = instances.reconcile(runtime, std::vector<KeyedChild>{{"row", "item"}});
    check(bool(keyed), "Keyed component owner created");
    const auto owner = keyed.value->instances[0].owner;
    auto pinned = runtime.signal(owner, "pinned", true);
    int evaluations = 0;
    auto caption = runtime.computed<std::string>(owner, "caption", [&] {
        ++evaluations;
        return pinned.read() ? "Tools (pinned)" : "Tools";
    });
    runtime.flush();
    ComponentDescription component;
    component.kind = "item";
    component.document.root.id = "row";
    UiNode label;
    label.kind = NodeKind::text;
    label.id = "label";
    label.properties["text"] = std::string{};
    component.document.root.children.push_back(label);
    component.document.root.properties["focusable"] = true;
    component.props = {{"caption", PropertyType::string, {}}};
    component.properties = {{"caption", "label", "text"}};
    StyleDeclarations override;
    override.height = Dimension::points(40);
    component.styles = {{"row", override}};
    component.style_bindings = {{"row", "row"}};
    ComponentArguments arguments;
    arguments.props["caption"] = caption;
    auto lowered = lower_component(runtime, component, arguments);
    check(bool(lowered), "Component lowers to the ordinary document");
    auto ui = UiTree::create(lowered.value->document);
    StyleSheet sheet{{{StyleSelector::of_id("row"), {}, {binding("color", "ink"), binding("text/size", "size")}}}};
    Theme theme;
    theme.variables = {{"ink", ThemeValue{red}}, {"size", ThemeValue{16.0f}}};
    PlaceholderTextShaper text;
    FocusDispatcher focus;
    auto styles = resolve_styles({ui.value->get(), &sheet, {}, lowered.value->overrides, &theme});
    auto layout = compute_layout({ui.value->get(), *styles.value, {240, 80}, &text});
    check(styles && layout && bool(focus.focus({ui.value->get(), *styles.value, &*layout.value}, (*ui.value)->root())),
          "Initial full presentation focused");
    const auto old_styles = *styles.value;
    const auto old_layout = layout.value->boxes;
    theme.variables[0].value = ThemeValue{blue};
    theme.variables[1].value = ThemeValue{20.0f};
    auto switched = resolve_styles({ui.value->get(), &sheet, {}, lowered.value->overrides, &theme});
    check(switched && switched.value->at(0).height == Dimension::points(40),
          "Component overrides remain above theme rules");
    StyleDeclarations authored = override;
    authored.color = blue;
    authored.text.size = 20.0f;
    std::vector<StyleDeclarations> direct((*ui.value)->size());
    direct[0] = authored;
    const StyleSheet empty;
    auto reference = resolve_styles({ui.value->get(), &empty, {}, direct});
    check(reference.value == switched.value, "Theme switch agrees with literal full-tree style reference");
    auto actual_layout = compute_layout({ui.value->get(), *switched.value, {240, 80}, &text});
    auto reference_layout = compute_layout({ui.value->get(), *reference.value, {240, 80}, &text});
    check(actual_layout && reference_layout && actual_layout.value->boxes == reference_layout.value->boxes &&
              actual_layout.value->boxes != old_layout,
          "Text-size theme change recomputes full geometry");
    const HitTestInput hit{ui.value->get(), *switched.value, &*actual_layout.value};
    const auto refreshed = focus.refresh(hit);
    check(refreshed && refreshed.value->focused == (*ui.value)->root() && pinned.read() && evaluations == 1 &&
              instances.current("row", keyed.value->instances[0].lifetime),
          "Theme switch preserves focus, local state and owner without reactive evaluation");
    check(hit_test(hit, {1, 1}).value ==
              hit_test({ui.value->get(), *reference.value, &*reference_layout.value}, {1, 1}).value,
          "Theme switch and reference agree on pointer targeting");
    auto ap = build_paint_list({ui.value->get(), *switched.value, &*actual_layout.value, &text});
    auto rp = build_paint_list({ui.value->get(), *reference.value, &*reference_layout.value, &text});
    auto as = capture_semantics({ui.value->get(), *switched.value, &*actual_layout.value}, 2);
    auto rs = capture_semantics({ui.value->get(), *reference.value, &*reference_layout.value}, 2);
    check(ap && rp && ap.value == rp.value && as && rs && as.value == rs.value,
          "Theme switch paint/semantics match the authored reference");
    theme.variables[1].value = ThemeValue{0.0f};
    const auto bad = resolve_styles({ui.value->get(), &sheet, {}, lowered.value->overrides, &theme});
    check(!bad && *styles.value == old_styles && layout.value->boxes == old_layout &&
              instances.current("row", keyed.value->instances[0].lifetime) && evaluations == 1,
          "Rejected candidate leaves accepted owned styles and geometry untouched");
}
} // namespace

int main() {
    try {
        shadow_tokens();
        outline_tokens();
        outline_field_tokens();
        fill_shape_tokens();
        procedural_tokens();
        custom_shape_tokens();
        shader_parameter_tokens();
        cascade_and_inheritance();
        exact_types_and_destinations();
        diagnostic_and_candidate_boundaries();
        component_presentation_and_rejected_switch();
        std::cout << "Theme variables and presentation checks passed\n";
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
