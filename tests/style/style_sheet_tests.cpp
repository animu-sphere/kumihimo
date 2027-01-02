#include <kumihimo/style/style_sheet.hpp>
#include "../../src/detail/layout_inputs.hpp"
#include "../../src/detail/style_resolution.hpp"
#include "../check.hpp"
#include <cmath>
#include <iostream>
#include <limits>
#include <memory>
#include <utility>

using kumihimo::test::check;
using kumihimo::test::has;

namespace {

constexpr kumihimo::Color red{1, 0, 0, 1}, green{0, 1, 0, 1}, blue{0, 0, 1, 1}, white{1, 1, 1, 1};

kumihimo::UiNode box(std::string id, std::vector<std::string> classes, std::vector<kumihimo::UiNode> children = {}) {
    kumihimo::UiNode result;
    result.id = std::move(id);
    result.classes = std::move(classes);
    result.children = std::move(children);
    return result;
}
kumihimo::UiNode label(std::string id) {
    kumihimo::UiNode result;
    result.kind = kumihimo::NodeKind::text;
    result.id = std::move(id);
    result.properties["text"] = std::string("label");
    return result;
}

// root > panel(.panel) > { a(.button .wide) > a-label, b(.wide .button, disabled) > b-label }
std::unique_ptr<kumihimo::UiTree> menu() {
    auto a = box("a", {"button", "wide"}, {label("a-label")});
    auto b = box("b", {"wide", "button"}, {label("b-label")});
    b.properties["disabled"] = true;
    kumihimo::UiDocument document;
    document.root = box("root", {}, {box("panel", {"panel"}, {std::move(a), std::move(b)})});
    auto created = kumihimo::UiTree::create(document);
    check(static_cast<bool>(created), "Fixture tree rejected");
    return std::move(*created.value);
}

struct Resolved {
    const kumihimo::UiTree& tree;
    std::vector<kumihimo::ResolvedStyle> styles;
    const kumihimo::ResolvedStyle& operator[](const char* id) const { return styles[tree.find(id)->index]; }
};

Resolved resolve(const kumihimo::UiTree& tree, const kumihimo::StyleSheet& sheet, kumihimo::InteractionState state = {},
                 std::span<const kumihimo::StyleDeclarations> overrides = {}) {
    auto result = kumihimo::resolve_styles({&tree, &sheet, std::move(state), overrides});
    check(static_cast<bool>(result), "Resolution rejected");
    check(result.diagnostics.empty(), "Accepted resolution reported diagnostics");
    return {tree, std::move(*result.value)};
}

kumihimo::StyleDeclarations background(kumihimo::Color color) {
    kumihimo::StyleDeclarations result;
    result.background = color;
    return result;
}

void test_selectors_and_order() {
    const auto tree = menu();
    using S = kumihimo::StyleSelector;
    // Without rules every node has primitive defaults.
    for (const auto& style : resolve(*tree, {}).styles)
        check(style == kumihimo::ResolvedStyle{}, "Empty sheet changed a style");

    kumihimo::StyleDeclarations text_rule;
    text_rule.text.size = 20.0f;
    const kumihimo::StyleSheet sheet{{
        {S::of_class("button", {.hover = true}), background(green)}, // State rules follow base rules.
        {S::of_id("a"), background(blue)},
        {S::of_class("wide"), background(red)}, // A later base rule replaces the ID rule: no specificity.
        {S::of_type(kumihimo::NodeKind::text), text_rule},
    }};
    const auto plain = resolve(*tree, sheet);
    check(plain["a"].background == red && plain["b"].background == red, "Source order did not decide base rules");
    check(plain["panel"].background == kumihimo::Color{}, "Unmatched class applied");
    check(plain["a-label"].text.size == 20 && plain["a"].text.size == 16, "Type selector matched the wrong kind");

    const auto hovered = resolve(*tree, sheet, {{*tree->find("a")}});
    check(hovered["a"].background == green, "State rule declared first did not follow base rules");

    // Reordering a node's classes changes nothing: class lists are sets for matching.
    kumihimo::StyleSheet swapped{{{S::of_class("wide"), background(red)}, {S::of_class("button"), background(blue)}}};
    const auto styles = resolve(*tree, swapped);
    check(styles["a"].background == blue && styles["b"].background == blue, "Class-list order affected precedence");
    std::swap(swapped.rules[0], swapped.rules[1]);
    const auto reversed = resolve(*tree, swapped);
    check(reversed["a"].background == red && reversed["b"].background == red, "Rule order did not decide the tie");

    // Rules of every selector kind interleave in rule order, however a node is matched against them.
    const kumihimo::StyleSheet interleaved{{{S::of_type(kumihimo::NodeKind::box), background(red)},
                                            {S::of_id("a"), background(blue)},
                                            {S::of_class("wide"), background(green)},
                                            {S::of_id("b"), background(blue)},
                                            {S::of_type(kumihimo::NodeKind::box), background(red)},
                                            {S::of_class("button"), background(green)},
                                            {S::of_id("panel"), background(blue)}}};
    const auto mixed = resolve(*tree, interleaved);
    check(mixed["a"].background == green && mixed["b"].background == green && mixed["panel"].background == blue &&
              mixed["root"].background == red && mixed["a-label"].background == kumihimo::Color{},
          "Rules of different selector kinds did not apply in rule order");
}

void test_gradients() {
    const auto tree = menu();
    const kumihimo::LinearGradient gradient{{0, 0}, {1, 1}, red, blue, {{.1f, red}, {.4f, white}, {.9f, blue}}};
    kumihimo::StyleDeclarations fill;
    fill.background_gradient = gradient;
    const kumihimo::StyleSheet sheet{
        {{kumihimo::StyleSelector::of_id("panel"), fill}, {kumihimo::StyleSelector::of_id("a"), fill}}};
    const auto plain = resolve(*tree, sheet);
    check(plain["panel"].background_gradient == kumihimo::Gradient{gradient} &&
              plain["a"].background_gradient == kumihimo::Gradient{gradient} && !plain["a-label"].background_gradient &&
              !plain["b"].background_gradient,
          "Gradient declarations must resolve without inheritance");
    std::vector<kumihimo::StyleDeclarations> overrides(tree->size());
    overrides[tree->find("a")->index].background_gradient = std::optional<kumihimo::Gradient>{};
    check(!resolve(*tree, sheet, {}, overrides)["a"].background_gradient,
          "An explicitly empty gradient override must clear a rule's gradient");
    std::get<kumihimo::LinearGradient>(fill.background_gradient->value()).start.x = NAN;
    check(has(kumihimo::validate(fill), "invalid_number", "/background_gradient/start/x"),
          "Non-finite gradient geometry must produce located style diagnostics");
    fill.background_gradient = kumihimo::LinearGradient{{0, 0}, {0, 0}, red, blue};
    check(has(kumihimo::validate(fill), "degenerate_gradient", "/background_gradient/end"),
          "Style validation must reject coincident gradient endpoints");
    const kumihimo::RadialGradient radial{
        .center = {.2f, .3f}, .radius = {.8f, 1.2f}, .stops = {{0, white}, {.4f, red}, {1, blue}}};
    overrides[tree->find("a")->index].background_gradient = radial;
    const auto changed = resolve(*tree, sheet, {}, overrides);
    check(changed["a"].background_gradient == kumihimo::Gradient{radial} &&
              changed["panel"].background_gradient == kumihimo::Gradient{gradient} &&
              !changed["a-label"].background_gradient,
          "Radial instance overrides must replace linear fills without inheritance");
    fill.background_gradient = radial;
    std::get<kumihimo::RadialGradient>(fill.background_gradient->value()).radius.height = 0;
    check(has(kumihimo::validate(fill), "out_of_range", "/background_gradient/radius/height"),
          "Radial style geometry must validate before resolution");
    const kumihimo::ConicGradient conic{.center = {.2f, .3f}, .start_angle = 30, .stops = {{0, white}, {1, blue}}};
    overrides[tree->find("a")->index].background_gradient = conic;
    check(resolve(*tree, sheet, {}, overrides)["a"].background_gradient == kumihimo::Gradient{conic},
          "Conic instance overrides must replace linear fills");
    fill.background_gradient = conic;
    std::get<kumihimo::ConicGradient>(fill.background_gradient->value()).start_angle = NAN;
    check(has(kumihimo::validate(fill), "invalid_number", "/background_gradient/start_angle"),
          "Conic style geometry must validate before resolution");
}

void test_border_gradients() {
    using namespace kumihimo;
    const auto tree = menu();
    const Gradient gradient = LinearGradient{{0, 0}, {1, 1}, red, blue};
    StyleDeclarations ring;
    ring.border_gradient = gradient;
    const StyleSheet sheet{{{StyleSelector::of_id("panel"), ring}, {StyleSelector::of_id("a"), ring}}};
    std::vector<StyleDeclarations> overrides(tree->size());
    overrides[tree->find("a")->index].border_gradient = std::optional<Gradient>{};
    const auto styles = resolve(*tree, sheet, {}, overrides);
    check(styles["panel"].border_gradient == gradient && !styles["a"].border_gradient &&
              !styles["a-label"].border_gradient && !styles["panel"].background_gradient,
          "A border's gradient must resolve without inheritance, and an explicitly empty one clear it");
    auto plain = styles["panel"];
    plain.border_gradient.reset();
    check(kumihimo::detail::same_layout_inputs(styles["panel"], plain), "A border's gradient must not ask for layout");
    ring.border_gradient = LinearGradient{{0, 0}, {0, 0}, red, blue};
    check(has(validate(ring), "degenerate_gradient", "/border_gradient/end"),
          "A border's gradient must be checked at its own field");
}

void test_masks() {
    using namespace kumihimo;
    const auto tree = menu();
    const Gradient gradient = LinearGradient{{0, 0}, {0, 1}, red, {0, 0, 0, 0}};
    StyleDeclarations faded;
    faded.mask = gradient;
    const StyleSheet sheet{{{StyleSelector::of_id("panel"), faded}, {StyleSelector::of_id("a"), faded}}};
    std::vector<StyleDeclarations> overrides(tree->size());
    overrides[tree->find("a")->index].mask = std::optional<Gradient>{};
    const auto styles = resolve(*tree, sheet, {}, overrides);
    check(styles["panel"].mask == gradient && !styles["a"].mask && !styles["a-label"].mask &&
              styles["panel"].composition == Composition::direct,
          "A mask must resolve without inheritance, and an explicitly empty one clear it");
    auto plain = styles["panel"];
    plain.mask.reset();
    check(kumihimo::detail::same_layout_inputs(styles["panel"], plain), "A mask must not ask for layout");
    faded.mask = LinearGradient{{0, 0}, {0, 0}, red, blue};
    check(has(validate(faded), "degenerate_gradient", "/mask/end"), "A mask must be checked at its own field");
}

void test_color_matrices() {
    using namespace kumihimo;
    const auto tree = menu();
    StyleDeclarations gray;
    gray.color_matrix = ColorMatrix::saturation(0);
    const StyleSheet sheet{{{StyleSelector::of_id("panel"), gray}, {StyleSelector::of_id("a"), gray}}};
    std::vector<StyleDeclarations> overrides(tree->size());
    overrides[tree->find("a")->index].color_matrix = std::optional<ColorMatrix>{};
    const auto styles = resolve(*tree, sheet, {}, overrides);
    check(styles["panel"].color_matrix == ColorMatrix::saturation(0) && !styles["a"].color_matrix &&
              !styles["a-label"].color_matrix && styles["panel"].composition == Composition::direct,
          "A color matrix must resolve without inheritance, and an explicitly empty one clear it");
    auto plain = styles["panel"];
    plain.color_matrix.reset();
    check(kumihimo::detail::same_layout_inputs(styles["panel"], plain), "A color matrix must not ask for layout");
    gray.color_matrix = ColorMatrix::brightness(17);
    (**gray.color_matrix).values[3] = std::numeric_limits<float>::infinity();
    const auto errors = validate(gray);
    check(errors.size() == 4 && has(errors, "out_of_range", "/color_matrix/0") &&
              has(errors, "invalid_number", "/color_matrix/3") && has(errors, "out_of_range", "/color_matrix/10"),
          "A color matrix must be checked value by value");

    // One after the other is not the other way round, and doing nothing changes nothing.
    constexpr ColorMatrix lift{{1, 0, 0, .5f, 0, 1, 0, .5f, 0, 0, 1, .5f}}, dim = ColorMatrix::brightness(.5f);
    check(lift.then(dim).values[3] == .25f && dim.then(lift).values[3] == .5f && lift.then(ColorMatrix{}) == lift &&
              ColorMatrix{}.then(lift) == lift && ColorMatrix::saturation(1) == ColorMatrix{} &&
              ColorMatrix::brightness(1) == ColorMatrix{},
          "Color matrices must combine in order");
}

void test_blur() {
    using namespace kumihimo;
    const auto tree = menu();
    using S = StyleSelector;
    const StyleSheet sheet{{{S::of_id("panel"), {.blur = 12.f}}, {S::of_id("panel", {.hover = true}), {.blur = 0.f}}}};
    const auto styles = resolve(*tree, sheet);
    check(styles["panel"].blur == 12.f && styles["a"].blur == 0.f &&
              resolve(*tree, sheet, {{*tree->find("panel")}})["panel"].blur == 0.f,
          "A blur must resolve without inheritance, and a declared zero clear it");
    auto plain = styles["panel"];
    plain.blur = 0;
    check(kumihimo::detail::same_layout_inputs(styles["panel"], plain), "A blur must not ask for layout");
    check(has(validate(StyleDeclarations{.blur = 65.f}, "/style"), "out_of_range", "/style/blur") &&
              has(validate(ResolvedStyle{.blur = std::nanf("")}, "/style"), "invalid_number", "/style/blur"),
          "A blur must be checked at its own field");
}

void test_effect() {
    using namespace kumihimo;
    const auto tree = menu();
    using S = StyleSelector;
    LayerEffect ripple{"test.ripple", {2.f}};
    ripple.reach = 8;
    const StyleSheet sheet{{{S::of_id("panel"), {.effect = std::optional{ripple}}},
                            {S::of_id("panel", {.hover = true}), {.effect = std::optional<LayerEffect>{}}}}};
    const auto styles = resolve(*tree, sheet);
    check(styles["panel"].effect == ripple && !styles["a"].effect &&
              !resolve(*tree, sheet, {{*tree->find("panel")}})["panel"].effect,
          "An effect must resolve without inheritance, and a declared empty one clear it");
    auto plain = styles["panel"];
    plain.effect.reset();
    check(kumihimo::detail::same_layout_inputs(styles["panel"], plain), "An effect must not ask for layout");
    auto wrong = ripple;
    wrong.shader = "bad id";
    wrong.reach = -1;
    wrong.parameters = {ImageHandle{7}};
    const auto errors = validate(ResolvedStyle{.effect = wrong}, "/style");
    check(has(errors, "invalid_identifier", "/style/effect/shader") &&
              has(errors, "out_of_range", "/style/effect/reach") &&
              has(errors, "unsupported_combination", "/style/effect/parameters/0"),
          "An effect must be checked at its own fields and take no texture");
    wrong = ripple;
    wrong.parameters.assign(max_procedural_parameters + 1, 0.f);
    check(has(validate(StyleDeclarations{.effect = std::optional{wrong}}, "/style"), "effect_parameter_limit",
              "/style/effect/parameters"),
          "An effect must bound its parameters");
}

void test_backdrop_blur() {
    using namespace kumihimo;
    const auto tree = menu();
    using S = StyleSelector;
    StyleSheet sheet{
        {{S::of_id("panel"), {.backdrop_blur = 12.f}}, {S::of_id("panel", {.hover = true}), {.backdrop_blur = 0.f}}}};
    const auto plain = resolve(*tree, sheet);
    check(plain["panel"].backdrop_blur == 12.f && plain["a"].backdrop_blur == 0.f &&
              plain["panel"].composition == Composition::direct,
          "Backdrop blur is local and independent of the authored composition");
    check(resolve(*tree, sheet, {{*tree->find("panel")}})["panel"].backdrop_blur == 0.f,
          "A declaration of zero clears the effect");
    check(has(validate(StyleDeclarations{.backdrop_blur = -1.f}, "/style"), "out_of_range", "/style/backdrop_blur") &&
              has(validate(ResolvedStyle{.backdrop_blur = std::nanf("")}, "/style"), "invalid_number",
                  "/style/backdrop_blur"),
          "Invalid style radii must report the declaration");
    StyleSheet clipped{{{S::of_id("panel"), {.overflow = Overflow::clip, .clip_shape = ClipShape::background}},
                        {S::of_id("panel", {.hover = true}), {.clip_shape = ClipShape::box}}}};
    check(resolve(*tree, clipped)["panel"].clip_shape == ClipShape::background &&
              resolve(*tree, clipped)["a"].clip_shape == ClipShape::box &&
              resolve(*tree, clipped, {{*tree->find("panel")}})["panel"].clip_shape == ClipShape::box,
          "Clip shape is local and replaced by later declarations");
    check(has(validate(StyleDeclarations{.clip_shape = static_cast<ClipShape>(2)}, "/style"), "unknown_value",
              "/style/clip_shape"),
          "Unknown clip shapes must report the declaration");
    StyleSheet cut{{{S::of_id("panel"), {.text_overflow = TextOverflow::ellipsis}}}};
    check(resolve(*tree, cut)["panel"].text_overflow == TextOverflow::ellipsis &&
              resolve(*tree, cut)["a"].text_overflow == TextOverflow::wrap &&
              has(validate(StyleDeclarations{.text_overflow = static_cast<TextOverflow>(2)}, "/style"), "unknown_value",
                  "/style/text_overflow"),
          "Text overflow is local and checked");
    StyleSheet spaced{{{S::of_id("panel"), {.text = {.letter_spacing = -1.5f}}}}};
    check(resolve(*tree, spaced)["panel"].text.letter_spacing == -1.5f &&
              resolve(*tree, spaced)["a"].text.letter_spacing == -1.5f &&
              has(validate(StyleDeclarations{.text = {.letter_spacing = std::nanf("")}}, "/style"), "invalid_number",
                  "/style/text/letter_spacing"),
          "Letter spacing is inherited with the text and checked");
}

void test_outlines() {
    const auto tree = menu();
    const kumihimo::Outline outline{1.5f, 1, blue, 4, 2, -1};
    kumihimo::StyleSheet sheet{{{kumihimo::StyleSelector::of_class("button", {.focus = true}), {.outline = outline}}}};
    auto resolved = resolve(*tree, sheet, {.focused = *tree->find("a")});
    check(resolved["a"].outline == outline && !resolved["a-label"].outline && !resolved["b"].outline,
          "Focus outlines must be local, typed decoration rather than inherited layout state");
    sheet.rules.push_back({kumihimo::StyleSelector::of_id("a"), {.outline = std::optional<kumihimo::Outline>{}}});
    check(resolve(*tree, sheet, {.focused = *tree->find("a")})["a"].outline == outline,
          "State outlines must follow the existing base/state cascade");
    std::vector<kumihimo::StyleDeclarations> overrides(tree->size());
    overrides[tree->find("a")->index].outline = std::optional<kumihimo::Outline>{};
    check(!resolve(*tree, sheet, {.focused = *tree->find("a")}, overrides)["a"].outline,
          "Instance overrides must explicitly clear outlines");
    kumihimo::StyleDeclarations invalid;
    invalid.outline = outline;
    invalid.outline->value().offset = -1;
    invalid.outline->value().gap_length = NAN;
    check(has(kumihimo::validate(invalid), "out_of_range", "/outline/offset") &&
              has(kumihimo::validate(invalid), "invalid_number", "/outline/gap_length"),
          "Outline declarations must use located shared validation");
}

void test_fill_shapes() {
    const auto tree = menu();
    kumihimo::StyleSheet sheet{{{kumihimo::StyleSelector::of_id("a"),
                                 {.background_shape = kumihimo::FillShape::ellipse, .background_antialias = false}}}};
    const auto resolved = resolve(*tree, sheet);
    check(resolved["a"].background_shape == kumihimo::FillShape::ellipse && !resolved["a"].background_antialias &&
              resolved["a-label"].background_shape == kumihimo::FillShape::rectangle &&
              resolved["a-label"].background_antialias,
          "Fill shape and coverage must not inherit into children");
    std::vector<kumihimo::StyleDeclarations> overrides(tree->size());
    overrides[tree->find("a")->index] = {.background_shape = kumihimo::FillShape::rectangle,
                                         .background_antialias = true};
    const auto cleared = resolve(*tree, sheet, {}, overrides);
    check(cleared["a"].background_shape == kumihimo::FillShape::rectangle && cleared["a"].background_antialias,
          "Instance declarations must restore rectangle and smooth coverage explicitly");
    overrides[0].background_shape = static_cast<kumihimo::FillShape>(255);
    check(has(kumihimo::validate(overrides[0]), "unknown_value", "/background_shape"),
          "Unknown fill shapes must reject with a located diagnostic");
}

void test_procedural_fills() {
    const auto tree = menu();
    const kumihimo::ProceduralFill wave{"example.wave", {.5f}, 2};
    kumihimo::StyleSheet sheet{{{kumihimo::StyleSelector::of_id("a"), {.background_procedural = wave}}}};
    const auto resolved = resolve(*tree, sheet);
    check(resolved["a"].background_procedural == wave && !resolved["a-label"].background_procedural,
          "Procedural fills must apply to the matched node without inheriting");
    std::vector<kumihimo::StyleDeclarations> overrides(tree->size());
    overrides[tree->find("a")->index].background_procedural = std::optional<kumihimo::ProceduralFill>{};
    check(!resolve(*tree, sheet, {}, overrides)["a"].background_procedural,
          "An explicit empty declaration must clear a procedural fill");
    overrides[0].background_procedural = kumihimo::ProceduralFill{"", {}, 0, 2};
    const auto errors = kumihimo::validate(overrides[0]);
    check(has(errors, "invalid_identifier", "/background_procedural/shader") &&
              has(errors, "out_of_range", "/background_procedural/opacity"),
          "Procedural declarations must use located shared validation");
}

void test_custom_shapes() {
    const auto tree = menu();
    const kumihimo::CustomShape blob{"example.blob", {.5f, kumihimo::Point{1, 2}}, 2, .25f};
    kumihimo::StyleSheet sheet{{{kumihimo::StyleSelector::of_id("a"), {.background_custom_shape = blob}}}};
    const auto resolved = resolve(*tree, sheet);
    check(resolved["a"].background_custom_shape == blob && !resolved["a-label"].background_custom_shape,
          "Custom shapes must apply to the matched node without inheriting");
    std::vector<kumihimo::StyleDeclarations> overrides(tree->size());
    overrides[tree->find("a")->index].background_custom_shape = std::optional<kumihimo::CustomShape>{};
    check(!resolve(*tree, sheet, {}, overrides)["a"].background_custom_shape,
          "An explicit empty declaration must clear a custom shape");
    overrides[0].background_custom_shape = kumihimo::CustomShape{"", {}, std::numeric_limits<float>::infinity()};
    auto errors = kumihimo::validate(overrides[0]);
    check(has(errors, "invalid_identifier", "/background_custom_shape/shader") &&
              has(errors, "invalid_number", "/background_custom_shape/time"),
          "Custom shape declarations must use located shared validation");
    kumihimo::ResolvedStyle combined;
    combined.background_custom_shape = blob;
    combined.background_procedural = kumihimo::ProceduralFill{"example.wave"};
    check(kumihimo::validate(combined, "/styles/0").empty(),
          "A resolved procedural fill may paint inside a custom shape");
}

void test_shadows() {
    const auto tree = menu();
    const kumihimo::BoxShadow shadow{{-2, 4}, 8, {.2f, .3f, .4f, .5f}};
    kumihimo::StyleDeclarations declarations;
    declarations.box_shadow = shadow;
    kumihimo::StyleSheet sheet{
        {{kumihimo::StyleSelector::of_id("panel"), declarations}, {kumihimo::StyleSelector::of_id("a"), declarations}}};
    auto resolved = resolve(*tree, sheet);
    check(resolved["panel"].box_shadow == shadow && resolved["a"].box_shadow == shadow &&
              !resolved["a-label"].box_shadow && !resolved["b"].box_shadow,
          "Shadows must resolve through ordinary rules without inheriting");
    auto inset = shadow;
    inset.inset = true;
    sheet.rules.push_back({kumihimo::StyleSelector::of_id("a"), {.box_shadow = inset}});
    const auto inset_resolved = resolve(*tree, sheet);
    check(inset_resolved["panel"].box_shadow == shadow && inset_resolved["a"].box_shadow == inset &&
              !inset_resolved["a-label"].box_shadow,
          "Inset shadows must replace outer shadows without inheriting or changing siblings");
    kumihimo::StyleDeclarations cleared;
    cleared.box_shadow = std::optional<kumihimo::BoxShadow>{};
    sheet.rules.push_back({kumihimo::StyleSelector::of_id("a", {.focus = true}), cleared});
    check(!resolve(*tree, sheet, {.focused = *tree->find("a")})["a"].box_shadow,
          "State rules must explicitly clear a shadow");
    std::vector<kumihimo::StyleDeclarations> overrides(tree->size());
    overrides[tree->find("panel")->index] = cleared;
    check(!resolve(*tree, sheet, {}, overrides)["panel"].box_shadow,
          "Instance overrides must clear shadows without changing other nodes");
    declarations.box_shadow->value().offset.x = NAN;
    declarations.box_shadow->value().softness = -1;
    declarations.box_shadow->value().color.a = 2;
    const auto diagnostics = kumihimo::validate(declarations);
    check(diagnostics.size() == 3 && has(diagnostics, "invalid_number", "/box_shadow/offset/x") &&
              has(diagnostics, "out_of_range", "/box_shadow/softness") &&
              has(diagnostics, "out_of_range", "/box_shadow/color/a"),
          "Shadow geometry and colors must reject with exact style locations");

    auto ambient = shadow;
    ambient.blur = 12;
    ambient.softness = 0;
    sheet.rules.push_back({kumihimo::StyleSelector::of_id("panel"), {.extra_shadows = std::vector{ambient, inset}}});
    auto listed_resolved = resolve(*tree, sheet);
    check(listed_resolved["panel"].extra_shadows == std::vector{ambient, inset} &&
              listed_resolved["a"].extra_shadows.empty() && listed_resolved["panel"].box_shadow == shadow,
          "Extra shadows must resolve beside box_shadow without inheriting");
    overrides[tree->find("panel")->index] = {.extra_shadows = std::vector<kumihimo::BoxShadow>{}};
    check(resolve(*tree, sheet, {}, overrides)["panel"].extra_shadows.empty(),
          "A declared empty list must clear extra shadows");
    ambient.spread = NAN;
    const auto listed = kumihimo::validate(kumihimo::StyleDeclarations{.extra_shadows = std::vector{shadow, ambient}});
    check(listed.size() == 1 && has(listed, "invalid_number", "/extra_shadows/1/spread"),
          "Extra shadows must validate at their list index");
}

void test_inheritance() {
    const auto tree = menu();
    using S = kumihimo::StyleSelector;
    kumihimo::StyleDeclarations panel;
    panel.color = white;
    panel.text.size = 24.0f;
    panel.text.weight = std::uint16_t{700};
    panel.text.line_height = 30.0f;
    panel.background = red;
    panel.padding = kumihimo::Edges{4, 4, 4, 4};
    panel.opacity = 0.5f;
    panel.visibility = kumihimo::Visibility::hidden;
    kumihimo::StyleDeclarations label;
    label.text.size = 12.0f;
    label.text.line_height = std::optional<float>{};
    const kumihimo::StyleSheet sheet{{{S::of_class("panel"), panel}, {S::of_id("b-label"), label}}};
    const auto styles = resolve(*tree, sheet);
    const auto& a = styles["a-label"];
    check(a.color == white && a.text.size == 24 && a.text.weight == 700 && a.text.line_height == 30.0f,
          "Text and color did not inherit through descendants");
    check(a.background == kumihimo::Color{} && a.padding == kumihimo::Edges{} && a.opacity == 1 &&
              a.visibility == kumihimo::Visibility::visible && styles["a"].background == kumihimo::Color{},
          "A non-inherited value reached a descendant");
    const auto& b = styles["b-label"];
    check(b.text.size == 12 && !b.text.line_height && b.text.weight == 700 && b.color == white,
          "A rule did not replace only its declared inherited values");
    check(styles["root"] == kumihimo::ResolvedStyle{}, "Inheritance flowed toward the root");
}

void test_states() {
    const auto tree = menu();
    using S = kumihimo::StyleSelector;
    const auto a = *tree->find("a"), b = *tree->find("b"), a_label = *tree->find("a-label"),
               b_label = *tree->find("b-label");
    const auto panel = *tree->find("panel");
    kumihimo::StyleDeclarations hover, active, focus, disabled, both;
    hover.background = green;
    active.border_color = red;
    focus.color = blue;
    disabled.opacity = 0.5f;
    both.corner_radius = 3.0f;
    const kumihimo::StyleSheet sheet{{
        {S::of_type(kumihimo::NodeKind::box, {.hover = true}), hover},
        {S::of_type(kumihimo::NodeKind::box, {.active = true}), active},
        {S::of_class("button", {.focus = true}), focus},
        {S::of_type(kumihimo::NodeKind::text, {.disabled = true}), disabled},
        {S::of_class("button", {.hover = true, .focus = true}), both},
    }};

    // Hovering a label matches its box ancestors; focus matches the node only and its descendants inherit.
    const auto styles = resolve(*tree, sheet, {{a_label}, {a}, a});
    check(styles["a"].background == green && styles["panel"].background == green && styles["root"].background == green,
          "Hover did not match the target's ancestors");
    check(styles["a"].border_color == red && styles["panel"].border_color == red &&
              styles["a-label"].border_color == kumihimo::Color{},
          "Active did not match the owner and its ancestors only");
    check(styles["a"].color == blue && styles["a-label"].color == blue && styles["panel"].color != blue,
          "Focus did not match only the focused node");
    check(styles["a"].corner_radius == 3, "A rule requiring two matching states did not apply");
    const auto unfocused = resolve(*tree, sheet, {{a_label}});
    check(unfocused["a"].corner_radius == 0 && unfocused["a"].color != blue, "A partial state match applied");

    // Disabled is inherited from the node or an ancestor and suppresses every interaction state.
    check(styles["b-label"].opacity == 0.5f && styles["a-label"].opacity == 1,
          "Disabled did not inherit to descendants");
    const auto stale = resolve(*tree, sheet, {{b_label}, {b}, b});
    check(stale["b"].background == kumihimo::Color{} && stale["b"].border_color == kumihimo::Color{} &&
              stale["b"].color != blue,
          "A disabled node matched an interaction state");
    check(stale["panel"].background == green && stale["panel"].border_color == red,
          "An enabled ancestor lost its state");

    // Multiple pointers mark every hovered/active path; the result is deterministic.
    const auto two = resolve(*tree, sheet, {{a_label, panel}, {}, {}});
    check(two["a"].background == green && two["panel"].background == green, "A second hovered target was ignored");
    check(resolve(*tree, sheet, {{a_label}, {a}, a}).styles == styles.styles, "Repeated resolution differed");
}

void test_drop_states() {
    const auto tree = menu();
    using S = kumihimo::StyleSelector;
    const auto a = *tree->find("a"), b = *tree->find("b"), panel = *tree->find("panel");
    kumihimo::StyleDeclarations droppable, over, hovered;
    droppable.border_color = blue;
    over.background = green;
    hovered.background = red;
    const kumihimo::StyleSheet sheet{{
        {S::of_type(kumihimo::NodeKind::box, {.drop_target = true}), droppable},
        {S::of_type(kumihimo::NodeKind::box, {.hover = true}), hovered},
        {S::of_type(kumihimo::NodeKind::box, {.drop_over = true}), over},
    }};

    // Drop targets match on the node only; the target under the pointer also matches drop_target.
    const auto styles = resolve(*tree, sheet, {.drop_targets = {panel}, .drop_over = a});
    check(styles["panel"].border_color == blue && styles["a"].border_color == blue &&
              styles["root"].border_color == kumihimo::Color{} && styles["a-label"].border_color == kumihimo::Color{},
          "Drop targets did not match their own nodes only");
    check(styles["a"].background == green && styles["panel"].background == kumihimo::Color{},
          "drop_over did not match the target under the pointer only");
    check(resolve(*tree, sheet, {.hovered = {a}, .drop_over = a})["a"].background == green,
          "A later drop_over rule did not replace an earlier hover rule");
    const kumihimo::StyleSheet both{{{S::of_id("a", {.drop_target = true, .drop_over = true}), droppable}}};
    check(resolve(*tree, both, {.drop_over = a})["a"].border_color == blue &&
              resolve(*tree, both, {.drop_targets = {a}})["a"].border_color == kumihimo::Color{},
          "A rule requiring both drop states matched a target that is not under the pointer");
    const auto disabled = resolve(*tree, sheet, {.drop_targets = {b}, .drop_over = b});
    check(disabled["b"].border_color == kumihimo::Color{} && disabled["b"].background == kumihimo::Color{},
          "A disabled node matched a drop state");
    check(resolve(*tree, sheet)["a"].border_color == kumihimo::Color{} &&
              resolve(*tree, sheet)["panel"].background == kumihimo::Color{},
          "Drop states matched without a drag");

    const auto other = menu();
    auto rejected = kumihimo::resolve_styles(
        {tree.get(), &sheet, {.drop_targets = {a, *other->find("a")}, .drop_over = kumihimo::NodeHandle{a.tree, 99}}});
    check(!rejected && has(rejected.diagnostics, "stale_target", "/state/drop_targets/1") &&
              has(rejected.diagnostics, "stale_target", "/state/drop_over"),
          "Stale drop state handles were accepted");
}

void test_scoped_rules() {
    const auto tree = menu();
    using S = kumihimo::StyleSelector;
    const auto scoped = [](S selector, kumihimo::Color color) {
        return kumihimo::StyleRule{std::move(selector), background(color), {}, true};
    };
    // Wherever the sheet puts it, a scoped base rule follows the other rules' states and precedes a scoped state.
    const kumihimo::StyleSheet base{{scoped(S::of_id("a"), red),
                                     {S::of_id("a"), background(white)},
                                     {S::of_id("a", {.hover = true}), background(blue)}}};
    check(resolve(*tree, base, {{*tree->find("a")}})["a"].background == red,
          "A scoped base rule did not follow an ordinary state rule");
    auto state = base;
    state.rules.insert(state.rules.begin(), scoped(S::of_id("a", {.hover = true}), green));
    check(resolve(*tree, state, {{*tree->find("a")}})["a"].background == green &&
              resolve(*tree, state)["a"].background == red,
          "A scoped state rule did not follow a scoped base rule");
}

void test_overrides() {
    const auto tree = menu();
    using S = kumihimo::StyleSelector;
    const kumihimo::StyleSheet sheet{
        {{S::of_id("a"), background(blue)}, {S::of_class("button", {.hover = true}), background(green)}}};
    std::vector<kumihimo::StyleDeclarations> overrides(tree->size());
    overrides[tree->find("a")->index].background = red;
    overrides[tree->find("panel")->index].color = white;
    const auto styles = resolve(*tree, sheet, {{*tree->find("a")}}, overrides);
    check(styles["a"].background == red, "An ID or state rule outranked the instance override");
    check(styles["a-label"].color == white, "An override did not provide the inherited value");
    check(styles["b"].background == kumihimo::Color{} && styles["root"].color != white,
          "An override reached an unrelated node");
}

// Widget defaults sit below theme and sheet rules and above inheritance; they inherit like any declared value.
void test_widget_defaults() {
    const auto tree = menu();
    using S = kumihimo::StyleSelector;
    const kumihimo::StyleSheet sheet{{{S::of_id("a"), background(blue)}}};
    std::vector<kumihimo::WidgetDefault> defaults(tree->size());
    defaults[tree->find("a")->index].declarations.background = red;
    defaults[tree->find("b")->index].declarations.background = red;
    defaults[tree->find("b")->index].declarations.color = green;
    defaults[tree->find("panel")->index].declarations.color = white;
    kumihimo::Theme theme;
    theme.defaults.rules.push_back({S::of_id("b"), {.corner_radius = 2.0f}, {}});
    theme.defaults.rules.push_back({S::of_class("panel"), {.color = blue}, {}});
    auto result = kumihimo::resolve_styles({tree.get(), &sheet, {}, {}, &theme, defaults});
    check(static_cast<bool>(result), "Widget defaults rejected");
    const Resolved styles{*tree, std::move(*result.value)};
    check(styles["a"].background == blue, "A sheet rule must replace a widget default");
    check(styles["b"].background == red && styles["b"].corner_radius == 2 && styles["b-label"].color == green,
          "A widget default must stand where no rule replaces it, and inherit");
    check(styles["panel"].color == blue, "A theme rule must replace a widget default");
    std::vector<kumihimo::StyleDeclarations> overrides(tree->size());
    overrides[tree->find("b")->index].background = white;
    const auto overridden = kumihimo::resolve_styles({tree.get(), &sheet, {}, overrides, nullptr, defaults});
    check(overridden && (*overridden.value)[tree->find("b")->index].background == white,
          "An instance override must replace a widget default");
    std::vector<kumihimo::WidgetDefault> wrong(1);
    wrong[0].declarations.gap = -1.0f;
    const auto rejected = kumihimo::resolve_styles({tree.get(), &sheet, {}, {}, nullptr, wrong});
    check(!rejected && has(rejected.diagnostics, "default_count", "/defaults") &&
              has(rejected.diagnostics, "out_of_range", "/defaults/0/gap"),
          "Widget defaults must come one per node with valid values");
}

// A node whose `selected` property is true matches `selected` rules; a node without the property takes its parent's,
// so a checked toggle's parts match too.
void test_selected_state() {
    const auto toggle = [](std::string id, bool selected, std::vector<kumihimo::UiNode> parts) {
        auto node = box(id, {"toggle"}, std::move(parts));
        node.properties["toggle_role"] = std::string("switch");
        node.properties["selected"] = selected;
        node.events["activate"] = id + ".toggle";
        return node;
    };
    kumihimo::UiDocument document;
    document.root =
        box("root", {},
            {toggle("on", true, {box("on-track", {"toggle::track"}, {box("on-thumb", {"toggle::thumb"}, {})})}),
             toggle("off", false, {box("off-track", {"toggle::track"}, {})})});
    const auto tree = kumihimo::UiTree::create(document, {{"on.toggle", "off.toggle"}});
    check(static_cast<bool>(tree), "Selected fixture rejected");
    using S = kumihimo::StyleSelector;
    const kumihimo::StyleSheet sheet{{{S::of_class("toggle::track"), background(red)},
                                      {S::of_class("toggle::track", {.selected = true}), background(blue)},
                                      {S::of_class("toggle::thumb", {.selected = true}), background(green)},
                                      {S::of_class("toggle", {.selected = true}), background(white)}}};
    const auto styles = resolve(**tree.value, sheet);
    check(styles["on-track"].background == blue && styles["on-thumb"].background == green,
          "A selected toggle's parts must match selected rules");
    check(styles["off-track"].background == red, "An unselected toggle's parts must not match selected rules");
    check(styles["on"].background == white && styles["off"].background != white,
          "A node's own selected property must decide its state");
}

void test_diagnostics() {
    const auto tree = menu();
    const auto other = menu();
    using S = kumihimo::StyleSelector;
    kumihimo::StyleDeclarations invalid;
    invalid.opacity = 2.0f;
    invalid.min_width = 10.0f;
    invalid.max_width = 5.0f;
    invalid.text.size = 0.0f;
    invalid.text.line_height = std::nanf("");
    invalid.display = static_cast<kumihimo::Display>(7);
    const auto declared = kumihimo::validate(invalid, "/x");
    check(has(declared, "out_of_range", "/x/opacity") && has(declared, "conflicting_constraints", "/x/min_width") &&
              has(declared, "out_of_range", "/x/text/size") && has(declared, "invalid_number", "/x/text/line_height") &&
              has(declared, "unknown_value", "/x/display") && declared.size() == 5,
          "Declarations were not validated once per declared value");
    check(kumihimo::validate(kumihimo::StyleDeclarations{}).empty(), "Empty declarations reported diagnostics");

    kumihimo::StyleSelector bad_kind;
    bad_kind.kind = static_cast<kumihimo::StyleSelector::Kind>(9);
    const kumihimo::StyleSheet sheet{{
        {S::of_class(""), {}},
        {S::of_id("bad\n"), {}},
        {S::of_class("\xff"), {}},
        {bad_kind, {}},
        {S::of_type(static_cast<kumihimo::NodeKind>(5)), invalid},
    }};
    std::vector<kumihimo::StyleDeclarations> short_overrides(1);
    short_overrides[0].gap = -1.0f;
    auto result = kumihimo::resolve_styles(
        {tree.get(), &sheet, {{*other->find("a")}, {{tree->root().tree, 99}}, *other->find("a")}, short_overrides});
    check(!result, "Invalid style input accepted");
    const auto& d = result.diagnostics;
    check(has(d, "invalid_identifier", "/sheet/rules/0/selector/name") &&
              has(d, "invalid_identifier", "/sheet/rules/1/selector/name") &&
              has(d, "invalid_utf8", "/sheet/rules/2/selector/name") &&
              has(d, "unknown_value", "/sheet/rules/3/selector/kind") &&
              has(d, "unknown_value", "/sheet/rules/4/selector/type") &&
              has(d, "out_of_range", "/sheet/rules/4/declarations/opacity") &&
              has(d, "stale_target", "/state/hovered/0") && has(d, "stale_target", "/state/active/0") &&
              has(d, "stale_target", "/state/focused") && has(d, "override_count", "/overrides") &&
              has(d, "out_of_range", "/overrides/0/gap"),
          "Style input diagnostics missing");
    check(has(kumihimo::validate(kumihimo::StyleInput{}), "missing_input", "/tree") &&
              has(kumihimo::validate(kumihimo::StyleInput{}), "missing_input", "/sheet"),
          "Missing inputs accepted");

    // Values valid per rule can still conflict once resolved; the node is reported.
    kumihimo::StyleDeclarations minimum, maximum;
    minimum.min_height = 50.0f;
    maximum.max_height = 20.0f;
    const kumihimo::StyleSheet conflict{{{S::of_class("button"), minimum}, {S::of_id("a"), maximum}}};
    auto conflicting = kumihimo::resolve_styles({tree.get(), &conflict, {}, {}});
    check(!conflicting &&
              has(conflicting.diagnostics, "conflicting_constraints",
                  "/nodes/" + std::to_string(tree->find("a")->index) + "/min_height") &&
              conflicting.diagnostics.size() == 1,
          "Resolved conflict was not located at its node");
}

void test_placement_declarations() {
    kumihimo::StyleDeclarations placed;
    placed.grid_column_span = std::uint16_t{2};
    placed.grid_row_span = std::uint16_t{3};
    placed.position = kumihimo::Position::absolute;
    placed.top = std::optional<float>{-4.0f};
    placed.right = std::optional<float>{6.0f};
    placed.flex_wrap = kumihimo::FlexWrap::wrap_reverse;
    placed.align_content = kumihimo::AlignContent::end;
    placed.z_index = std::int32_t{-2};
    placed.align_self = kumihimo::AlignSelf::center;
    placed.aspect_ratio = 2.f;
    placed.grid_column = std::optional<std::uint16_t>{3};
    placed.grid_auto_rows = std::optional<kumihimo::GridTrack>{kumihimo::GridTrack::points(9)};
    placed.grid_auto_columns = std::optional<kumihimo::GridTrack>{kumihimo::GridTrack::points(7)};
    placed.grid_auto_flow = kumihimo::GridAutoFlow::dense;
    placed.containing = kumihimo::Containing::positioned;
    placed.positioned = true;
    placed.composition = kumihimo::Composition::layer;
    kumihimo::ResolvedStyle style;
    style.left = 1.0f;
    kumihimo::apply(placed, style);
    check(style.grid_column_span == 2 && style.grid_row_span == 3 && style.position == kumihimo::Position::absolute &&
              style.top == -4.0f && style.right == 6.0f && style.left == 1.0f && !style.bottom &&
              style.flex_wrap == kumihimo::FlexWrap::wrap_reverse &&
              style.align_content == kumihimo::AlignContent::end && style.z_index == -2 &&
              style.align_self == kumihimo::AlignSelf::center && style.aspect_ratio == 2.f &&
              style.grid_column == std::uint16_t{3} && !style.grid_row &&
              style.grid_auto_rows == kumihimo::GridTrack::points(9) &&
              style.grid_auto_columns == kumihimo::GridTrack::points(7) &&
              style.grid_auto_flow == kumihimo::GridAutoFlow::dense &&
              style.containing == kumihimo::Containing::positioned && style.positioned &&
              style.composition == kumihimo::Composition::layer,
          "Placement declarations must replace only the declared span, position, offsets, wrapping, z_index, "
          "align_self, aspect ratio and composition");
    kumihimo::ResolvedStyle unknown;
    unknown.composition = static_cast<kumihimo::Composition>(7);
    check(has(kumihimo::validate(unknown, "/s"), "unknown_value", "/s/composition"),
          "Unknown composition values must reject");
    kumihimo::StyleDeclarations cleared;
    cleared.left = std::optional<float>{};
    cleared.position = kumihimo::Position::flow;
    kumihimo::apply(cleared, style);
    check(!style.left && style.position == kumihimo::Position::flow && style.top == -4.0f,
          "An empty offset declaration must select automatic placement");
    kumihimo::StyleDeclarations invalid;
    invalid.grid_column_span = std::uint16_t{0};
    invalid.grid_row_span = std::uint16_t{257};
    invalid.position = static_cast<kumihimo::Position>(5);
    invalid.bottom = std::optional<float>{std::nanf("")};
    invalid.flex_wrap = static_cast<kumihimo::FlexWrap>(4);
    invalid.align_self = static_cast<kumihimo::AlignSelf>(9);
    invalid.aspect_ratio = -1.f;
    invalid.grid_row = std::optional<std::uint16_t>{256};
    invalid.grid_auto_rows = std::optional<kumihimo::GridTrack>{kumihimo::GridTrack::fraction(0)};
    invalid.grid_fill_columns = std::optional<kumihimo::GridTrack>{kumihimo::GridTrack{}};
    invalid.grid_auto_columns = std::optional<kumihimo::GridTrack>{kumihimo::GridTrack::points(-1)};
    invalid.grid_auto_flow = static_cast<kumihimo::GridAutoFlow>(3);
    invalid.containing = static_cast<kumihimo::Containing>(2);
    const auto declared = kumihimo::validate(invalid, "/x");
    check(has(declared, "out_of_range", "/x/grid_column_span") && has(declared, "out_of_range", "/x/grid_row_span") &&
              has(declared, "unknown_value", "/x/position") && has(declared, "invalid_number", "/x/bottom") &&
              has(declared, "unknown_value", "/x/flex_wrap") && has(declared, "unknown_value", "/x/align_self") &&
              has(declared, "out_of_range", "/x/aspect_ratio") && has(declared, "out_of_range", "/x/grid_row") &&
              has(declared, "out_of_range", "/x/grid_auto_rows/value") &&
              has(declared, "out_of_range", "/x/grid_fill_columns") &&
              has(declared, "out_of_range", "/x/grid_auto_columns/value") &&
              has(declared, "unknown_value", "/x/grid_auto_flow") && has(declared, "unknown_value", "/x/containing") &&
              declared.size() == 13,
          "Placement declarations must validate once per declared value");
}

// Resolving another interaction state from a kept resolution finds what comparing two full resolutions finds, through
// rules on kinds, classes and IDs, the looks of parts, inherited values, disabled nodes, overrides and reduced motion.
void test_restyle_matches_full_resolution() {
    using kumihimo::StyleSelector;
    auto off = box("off", {"button"}, {label("off-label")});
    off.properties["disabled"] = true;
    auto on = box("on", {"button"}, {label("on-label")});
    on.properties["toggle_role"] = std::string("switch");
    on.properties["selected"] = true;
    on.events["activate"] = "on.toggle";
    kumihimo::UiDocument document;
    document.root =
        box("root", {},
            {box("panel", {"panel"}, {box("a", {"button"}, {label("a-label")}), std::move(off), std::move(on)}),
             box("slider", {}, {box("track", {}, {box("row", {}, {box("thumb", {})})}), label("value")}),
             box("still", {}, {label("still-label")})});
    auto created = kumihimo::UiTree::create(document, {{"on.toggle"}});
    check(static_cast<bool>(created), "Restyle tree rejected");
    const auto& tree = **created.value;

    const auto declared = [](auto set) {
        kumihimo::StyleDeclarations result;
        set(result);
        return result;
    };
    const kumihimo::StyleSheet sheet{{
        {StyleSelector::of_class("panel", {.hover = true}), declared([](auto& d) { d.color = blue; }), {}},
        {StyleSelector::of_class("button", {.hover = true}), background(green), {}},
        {StyleSelector::of_class("button", {.active = true}), declared([](auto& d) { d.z_index = 2; }), {}},
        {StyleSelector::of_class("button", {.hover = true, .selected = true}), background(white), {}},
        {StyleSelector::of_id("slider", {.focus = true}), declared([](auto& d) { d.text.size = 20.f; }), {}},
        {StyleSelector::of_type(kumihimo::NodeKind::text, {.active = true}),
         declared([](auto& d) { d.opacity = .5f; }),
         {}},
        {StyleSelector::of_id("a", {.drop_over = true}),
         declared([](auto& d) { d.padding = kumihimo::Edges{4, 4, 4, 4}; }),
         {}},
        {StyleSelector::of_class("button", {.drop_target = true}), declared([](auto& d) { d.border_color = red; }), {}},
        {StyleSelector::of_id("a", {.focus = true}),
         declared([](auto& d) {
             d.transition = std::optional<kumihimo::Transition>{{.properties = {.background = true}, .duration = 1}};
         }),
         {}},
    }};
    kumihimo::Theme theme;
    theme.defaults.rules = {{StyleSelector::of_class("button", {.focus = true}), background(red), {}}};
    // The thumb follows its owner, two levels up, and the row its parent.
    auto look = std::make_shared<kumihimo::WidgetLook>();
    look->declarations = background(white);
    look->states = {
        {{.hover = true}, background(green), {}, kumihimo::StateSubject::owner},
        {{.focus = true}, background(blue), {}, kumihimo::StateSubject::parent},
        {{.active = true}, declared([](auto& d) { d.corner_radius = 3.f; }), {}, kumihimo::StateSubject::self}};
    std::vector<kumihimo::WidgetDefault> defaults(tree.size());
    defaults[tree.find("thumb")->index] = {{}, look, tree.find("slider")->index};
    defaults[tree.find("row")->index] = {{}, look};
    std::vector<kumihimo::StyleDeclarations> overrides(tree.size());
    overrides[tree.find("on")->index] = background(red);

    std::uint32_t seed = 7;
    const auto next = [&](std::uint32_t bound) {
        seed = seed * 1664525u + 1013904223u;
        return (seed >> 16) % bound;
    };
    const auto node = [&] {
        return kumihimo::NodeHandle{tree.root().tree, next(static_cast<std::uint32_t>(tree.size()))};
    };
    bool painted = false, ordered = false, laid_out = false, unchanged = false;
    for (const auto motion : {kumihimo::Motion::full, kumihimo::Motion::reduced}) {
        kumihimo::StyleInput input{&tree, &sheet, {}, overrides, &theme, defaults, motion};
        kumihimo::detail::StyleResolution resolution;
        check(!resolution.keeps(input), "An empty resolution must keep nothing");
        auto current = *resolution.resolve(input).value;
        check(kumihimo::StyleView(current) == *kumihimo::resolve_styles(input).value && resolution.keeps(input),
              "A kept resolution must resolve as resolve_styles does");
        kumihimo::StyleSheet other;
        auto replaced = input;
        replaced.sheet = &other;
        check(!resolution.keeps(replaced), "A resolution must not stand for another sheet");
        for (int step = 0; step < 300; ++step) {
            const auto from = input.state;
            input.state = {};
            for (auto count = next(3); count > 0; --count) input.state.hovered.push_back(node());
            if (next(2)) input.state.active.push_back(node());
            if (next(2)) input.state.focused = node();
            if (next(3) == 0) input.state.drop_targets.push_back(node());
            if (next(3) == 0) input.state.drop_over = node();
            const auto full = *kumihimo::resolve_styles(input).value;
            const auto restyled = resolution.restyle(input, from, current);
            check(static_cast<bool>(restyled), "A valid state must restyle");
            auto stages = kumihimo::PropertyStages::none;
            for (const auto& [index, style] : *restyled.value) {
                check(*style != *current[index], "Restyling must report only nodes whose style changed");
                stages = stages | kumihimo::detail::affected_stages(*current[index], *style);
            }
            check(kumihimo::affects(stages, kumihimo::PropertyStages::layout) !=
                      kumihimo::detail::same_layout_inputs(current, full),
                  "The layout stage must be affected exactly when a layout input changed");
            unchanged = unchanged || stages == kumihimo::PropertyStages::none;
            painted = painted || stages == kumihimo::PropertyStages::paint;
            ordered = ordered || stages == (kumihimo::PropertyStages::paint | kumihimo::PropertyStages::input);
            laid_out = laid_out || kumihimo::affects(stages, kumihimo::PropertyStages::layout);
            for (const auto& [index, style] : *restyled.value) current[index] = style;
            check(kumihimo::StyleView(current) == full, "A restyle must give the styles a full resolution gives");
        }
        auto stale = input;
        stale.state.focused = kumihimo::NodeHandle{tree.root().tree + 1, 0};
        check(has(resolution.restyle(stale, input.state, current).diagnostics, "stale_target", "/state/focused"),
              "Restyling must reject a node of another tree");
    }
    check(painted && ordered && laid_out && unchanged, "The states must reach every kind of change");
}

// A replacement takes the styles of the nodes it leaves alone, and gives what resolving every node gives.
void test_follow_matches_full_resolution() {
    using kumihimo::StyleSelector;
    using kumihimo::detail::no_counterpart;
    using kumihimo::detail::TreeMatch;
    struct Built {
        std::unique_ptr<kumihimo::UiTree> tree;
        std::vector<kumihimo::StyleDeclarations> overrides;
        std::vector<kumihimo::WidgetDefault> defaults;
        kumihimo::InteractionState state;
        kumihimo::SharedStyles styles;
        kumihimo::detail::StyleResolution resolution;
    };
    std::uint32_t seed = 11;
    const auto next = [&](std::uint32_t bound) {
        seed = seed * 1664525u + 1013904223u;
        return (seed >> 16) % bound;
    };
    const auto look = [](kumihimo::Color base, kumihimo::StateSubject subject) {
        auto made = std::make_shared<kumihimo::WidgetLook>();
        made->declarations = background(base);
        made->states = {{{.hover = true}, background(green), {}, subject},
                        {{.focus = true}, background(blue), {}, subject}};
        return made;
    };
    const auto owned = look(white, kumihimo::StateSubject::owner), own = look(red, kumihimo::StateSubject::self);
    // Rows come, go and change; each holds a label and a thumb whose look follows the row.
    std::vector<std::uint32_t> rows{0, 1, 2, 3};
    std::uint32_t added = 4;
    std::vector<bool> off(64), recolored(64);
    bool dark = false, plain = false;
    const auto build = [&] {
        std::vector<kumihimo::UiNode> children;
        for (const auto row : rows) {
            const auto id = "row" + std::to_string(row);
            auto made = box(id.c_str(), {recolored[row] ? "warm" : "cool"},
                            {label((id + "-label").c_str()), box((id + "-thumb").c_str(), {})});
            if (off[row]) made.properties["disabled"] = true;
            children.push_back(std::move(made));
        }
        kumihimo::UiDocument document;
        document.root = box("root", {dark ? "dark" : "light"}, {box("list", {}, std::move(children)), label("end")});
        Built built;
        auto created = kumihimo::UiTree::create(document);
        check(static_cast<bool>(created), "Followed tree rejected");
        built.tree = std::move(*created.value);
        const auto& tree = *built.tree;
        built.overrides.resize(tree.size());
        built.defaults.resize(tree.size());
        for (const auto row : rows) {
            const auto id = "row" + std::to_string(row);
            const auto at = tree.find(id)->index;
            built.defaults[at] = {{}, plain ? nullptr : own};
            built.defaults[tree.find(id + "-thumb")->index] = {{}, owned, at};
            if (recolored[row]) built.overrides[tree.find(id + "-label")->index] = background(red);
        }
        const auto node = [&] {
            return kumihimo::NodeHandle{tree.root().tree, next(static_cast<std::uint32_t>(tree.size()))};
        };
        if (next(2)) built.state.hovered.push_back(node());
        if (next(2)) built.state.focused = node();
        return built;
    };
    kumihimo::StyleDeclarations dim, large;
    dim.color = blue;
    large.text.size = 20.f;
    const kumihimo::StyleSheet sheet{{{StyleSelector::of_class("dark"), dim, {}},
                                      {StyleSelector::of_class("warm"), large, {}},
                                      {StyleSelector::of_class("cool", {.hover = true}), dim, {}}}},
        other = sheet;
    const auto input = [](const Built& of, const kumihimo::StyleSheet& rules) {
        return kumihimo::StyleInput{of.tree.get(), &rules, of.state, of.overrides, nullptr, of.defaults};
    };
    auto accepted = build();
    accepted.styles = *accepted.resolution.resolve(input(accepted, sheet)).value;
    int shared = 0;
    for (int step = 0; step < 400; ++step) {
        const auto row = rows.empty() ? 0 : rows[next(static_cast<std::uint32_t>(rows.size()))];
        switch (next(8)) {
            case 0:
                rows.insert(rows.begin() + next(static_cast<std::uint32_t>(rows.size() + 1)), added++ % 64);
                break;
            case 1:
                if (rows.size() > 1) rows.erase(rows.begin() + next(static_cast<std::uint32_t>(rows.size())));
                break;
            case 2:
                off[row] = !off[row];
                break;
            case 3:
                recolored[row] = !recolored[row];
                break;
            case 4:
                dark = !dark;
                break;
            case 5:
                plain = !plain;
                break;
            case 6:
                std::swap(rows.front(), rows.back());
                break;
            default:
                break;
        }
        std::sort(rows.begin() + 1, rows.end());
        rows.erase(std::unique(rows.begin(), rows.end()), rows.end());
        if (std::count(rows.begin(), rows.end(), rows.front()) > 1) rows.erase(rows.begin());
        auto candidate = build();
        const TreeMatch match(*accepted.tree, *candidate.tree);
        for (std::uint32_t i = 0; i < match.from.size(); ++i) {
            if (match.from[i] == no_counterpart) continue;
            const auto& from = *accepted.tree->get({accepted.tree->root().tree, match.from[i]});
            check(from.kind == candidate.tree->get({candidate.tree->root().tree, i})->kind,
                  "Counterparts must have the same kind");
        }
        const auto& rules = step % 50 == 49 ? other : sheet;
        const kumihimo::detail::StyleRequest before(input(accepted, sheet));
        const auto followed = candidate.resolution.follow(
            {&accepted.resolution, before.nodes, &accepted.state, accepted.styles}, match, input(candidate, rules));
        check(followed &&
                  kumihimo::StyleView(*followed.value) == *kumihimo::resolve_styles(input(candidate, rules)).value,
              "Following an accepted resolution must give the styles a full resolution gives");
        candidate.styles = *followed.value;
        // Unless everything had to be resolved, a style equal to its counterpart's is the same object.
        int equal = 0, same = 0;
        for (std::uint32_t i = 0; i < match.from.size(); ++i)
            if (const auto from = match.from[i]; from != no_counterpart) {
                equal += *candidate.styles[i] == *accepted.styles[from];
                same += candidate.styles[i] == accepted.styles[from];
            }
        check(same == 0 || same == equal, "A followed resolution must share every style that stands");
        shared += same != 0;
        // What was followed can be restyled and followed in turn.
        const auto from = candidate.state;
        candidate.state = {};
        candidate.state.active.push_back(candidate.tree->root());
        const auto restyled = candidate.resolution.restyle(input(candidate, rules), from, candidate.styles);
        for (const auto& [index, style] : *restyled.value) candidate.styles[index] = style;
        check(kumihimo::StyleView(candidate.styles) == *kumihimo::resolve_styles(input(candidate, rules)).value,
              "A followed resolution must restyle as a full one does");
        accepted = std::move(candidate);
    }
    check(shared > 200, "Most steps must follow");

    // A row added in the middle leaves the others paired.
    rows = {10, 11, 12};
    const auto before = build();
    rows = {10, 20, 11, 12};
    const auto after = build();
    const TreeMatch match(*before.tree, *after.tree);
    const auto paired = [&](std::string_view id) {
        const auto from = match.from[after.tree->find(id)->index];
        const auto was = before.tree->find(id);
        return was ? from == was->index : from == no_counterpart;
    };
    check(!match.same_shape && paired("row10-thumb") && paired("row20") && paired("row20-label") &&
              paired("row11-label") && paired("row12-thumb") && paired("end"),
          "A row added to a list must leave the others paired");
    check(TreeMatch(*before.tree, *before.tree).same_shape, "A tree must have its own shape");

    // An invalid declaration is reported as a full resolution reports it.
    auto invalid = build();
    invalid.overrides[1].opacity = 7.f;
    const kumihimo::detail::StyleRequest earlier(input(accepted, sheet));
    const auto rejected =
        invalid.resolution.follow({&accepted.resolution, earlier.nodes, &accepted.state, accepted.styles},
                                  TreeMatch(*accepted.tree, *invalid.tree), input(invalid, sheet));
    const auto reference = kumihimo::resolve_styles(input(invalid, sheet));
    check(!rejected && rejected.diagnostics.size() == reference.diagnostics.size() &&
              has(rejected.diagnostics, "out_of_range", "/overrides/1/opacity"),
          "A followed input must be rejected with a full resolution's diagnostics");
}

// A view reads a contiguous range and shared styles alike.
void test_style_view() {
    using kumihimo::ResolvedStyle;
    using kumihimo::StyleView;
    static_assert(std::random_access_iterator<StyleView::iterator> && std::ranges::random_access_range<StyleView>);
    std::vector<ResolvedStyle> plain(3);
    for (int i = 0; i < 3; ++i) plain[i].z_index = i;
    kumihimo::SharedStyles shared;
    for (const auto& style : plain) shared.push_back(std::make_shared<const ResolvedStyle>(style));
    for (const StyleView view : {StyleView(plain), StyleView(shared)}) {
        check(view.size() == 3 && !view.empty() && view.front().z_index == 0 && view[1].z_index == 1 &&
                  view.back().z_index == 2 && view.end() - view.begin() == 3 && view.begin()[2].z_index == 2 &&
                  (view.end() - 1)->z_index == 2 && view.begin() < view.end(),
              "A view must read every style in order");
        check(view == plain && view == shared && view.first(2) != view && view.first(2).size() == 2 &&
                  std::equal(view.begin(), view.end(), plain.begin(), plain.end()),
              "Views must compare the styles they show");
    }
    check(&StyleView(plain)[1] == &plain[1] && StyleView(shared).share(1) == shared[1] &&
              *StyleView(plain).share(1) == plain[1] && StyleView(plain).share(1).get() != &plain[1],
          "Sharing must copy only a style that nothing shares");
    check(StyleView(plain).address() == plain.data() && StyleView(shared).address() == shared.data() &&
              StyleView{}.empty() && StyleView{} == StyleView(std::vector<ResolvedStyle>{}),
          "A view must know its range");
    plain[2].z_index = 7;
    check(StyleView(plain) != StyleView(shared), "A different style must differ");
}

} // namespace

int main() {
    try {
        test_style_view();
        test_selectors_and_order();
        test_gradients();
        test_border_gradients();
        test_masks();
        test_color_matrices();
        test_blur();
        test_effect();
        test_backdrop_blur();
        test_shadows();
        test_outlines();
        test_fill_shapes();
        test_procedural_fills();
        test_custom_shapes();
        test_inheritance();
        test_states();
        test_drop_states();
        test_scoped_rules();
        test_overrides();
        test_widget_defaults();
        test_selected_state();
        test_diagnostics();
        test_placement_declarations();
        test_restyle_matches_full_resolution();
        test_follow_matches_full_resolution();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    std::cout << "style sheet checks passed\n";
}
