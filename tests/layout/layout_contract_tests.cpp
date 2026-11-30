#include <kumihimo/layout/layout_box.hpp>
#include "../check.hpp"
#include <algorithm>
#include <cmath>
#include <iostream>
#include <limits>
#include <string>
#include <vector>

using kumihimo::test::check;
using kumihimo::test::has;

namespace {

void resolved_style() {
    check(kumihimo::validate(kumihimo::ResolvedStyle{}).empty(), "Primitive defaults rejected");
    kumihimo::ResolvedStyle style;
    style.width = kumihimo::Dimension::points(std::nanf(""));
    style.min_width = 10;
    style.max_width = 5;
    style.max_height = std::nanf("");
    style.padding.left = -1;
    style.opacity = 2;
    style.direction = static_cast<kumihimo::FlexDirection>(7);
    style.background.a = std::numeric_limits<float>::infinity();
    style.text.size = 0;
    const auto errors = kumihimo::validate(style, "/styles/4");
    check(has(errors, "invalid_number", "/styles/4/width/value"), "Non-finite width accepted");
    check(has(errors, "conflicting_constraints", "/styles/4/min_width"), "min > max accepted");
    check(has(errors, "invalid_number", "/styles/4/max_height"), "NaN maximum accepted");
    check(has(errors, "out_of_range", "/styles/4/padding/left"), "Negative padding accepted");
    check(has(errors, "out_of_range", "/styles/4/opacity"), "Opacity range unchecked");
    check(has(errors, "unknown_value", "/styles/4/direction"), "Unknown enum accepted");
    check(has(errors, "invalid_number", "/styles/4/background/a"), "Non-finite color accepted");
    check(has(errors, "out_of_range", "/styles/4/text/size"), "Zero font size accepted");
    check(errors.size() == 8, "Each invalid value should report exactly once");
    const auto conflict = std::find_if(errors.begin(), errors.end(),
                                       [](const auto& error) { return error.code == "conflicting_constraints"; });
    check(conflict != errors.end() &&
              conflict->message == "min_width exceeds max_width; lower the minimum or raise the maximum.",
          "Constraint message should name both fields");

    // Indexed and nested paths are spelled out only for a diagnostic; their text must not change.
    kumihimo::ResolvedStyle nested;
    nested.grid_rows = {kumihimo::GridTrack::points(1), kumihimo::GridTrack::points(-1)};
    kumihimo::LinearGradient gradient;
    gradient.end = {2, 1};
    gradient.stops = {{0, {}}, {0.5f, {}}, {0.25f, {0, 0, 0, 2}}};
    nested.background_gradient = gradient;
    nested.background_procedural = kumihimo::ProceduralFill{"test:fill", {1.0f, kumihimo::Point{0, std::nanf("")}}};
    nested.text.line_height = -1;
    const auto paths = kumihimo::validate(nested, std::string("/nodes/12"));
    check(has(paths, "out_of_range", "/nodes/12/grid_rows/1/value"), "Grid track index path changed");
    check(has(paths, "out_of_range", "/nodes/12/background_gradient/end/x"), "Gradient endpoint path changed");
    check(has(paths, "invalid_gradient_stops", "/nodes/12/background_gradient/stops/2/offset"),
          "Gradient stop order path changed");
    check(has(paths, "out_of_range", "/nodes/12/background_gradient/stops/2/color/a"),
          "Gradient stop color path changed");
    check(has(paths, "invalid_number", "/nodes/12/background_procedural/parameters/1/y"),
          "Procedural parameter path changed");
    check(has(paths, "out_of_range", "/nodes/12/text/line_height"), "Text style path changed");
    check(paths.size() == 6, "Each nested invalid value should report exactly once");
    check(has(kumihimo::validate(nested), "out_of_range", "/grid_rows/1/value"), "Default empty base path changed");
}

void layout_input() {
    kumihimo::UiDocument document;
    document.root.children.resize(2);
    auto tree = kumihimo::UiTree::create(document);
    check(static_cast<bool>(tree), "Tree creation failed");
    kumihimo::PlaceholderTextShaper text;
    std::vector<kumihimo::ResolvedStyle> styles(3);
    kumihimo::LayoutInput input{tree.value->get(), styles, {640, 480}, &text};
    check(kumihimo::validate(input).empty(), "Valid layout input rejected");

    styles[1].gap = -4;
    input.styles = std::span(styles).first(2);
    input.viewport.width = std::numeric_limits<float>::infinity();
    input.text = nullptr;
    const auto errors = kumihimo::validate(input);
    check(has(errors, "style_count", "/styles"), "Style count mismatch accepted");
    check(has(errors, "out_of_range", "/styles/1/gap"), "Style errors not located by node index");
    check(has(errors, "invalid_number", "/viewport/width"), "Unbounded viewport accepted");
    check(has(errors, "missing_input", "/text"), "Missing text shaper accepted");
    check(has(kumihimo::validate(kumihimo::LayoutInput{}), "missing_input", "/tree"), "Missing tree accepted");

    styles[1].gap = 0;
    styles[2].overflow = kumihimo::Overflow::scroll;
    std::vector<kumihimo::Point> offsets(3);
    input = {tree.value->get(), styles, {640, 480}, &text, offsets};
    check(kumihimo::validate(input).empty(), "Valid scroll offsets rejected");
    offsets[1].y = std::nanf("");
    input.scroll_offsets = std::span(offsets).first(2);
    const auto scroll = kumihimo::validate(input);
    check(has(scroll, "scroll_count", "/scroll_offsets"), "Scroll offset count mismatch accepted");
    check(has(scroll, "invalid_number", "/scroll_offsets/1/y"), "Non-finite scroll offset accepted");
    styles[2].overflow = static_cast<kumihimo::Overflow>(3);
    check(has(kumihimo::validate(styles[2], "/styles/2"), "unknown_value", "/styles/2/overflow"),
          "Unknown overflow accepted");
}

void box_geometry() {
    kumihimo::LayoutBox box;
    box.border_box = {{10, 20}, {100, 50}};
    box.border = {1, 1, 1, 1};
    box.padding = {2, 3, 4, 5};
    check(box.padding_box() == kumihimo::Rect{{11, 21}, {98, 48}}, "Padding box differs");
    check(box.content_box() == kumihimo::Rect{{16, 23}, {90, 42}}, "Content box differs");
    box.padding.left = 200;
    check(box.content_box() == kumihimo::Rect{{211, 23}, {0, 42}}, "Overconstrained content box must clamp to zero");
}

} // namespace

int main() {
    try {
        resolved_style();
        layout_input();
        box_geometry();
        std::cout << "Resolved-style, layout input, and LayoutBox geometry checks passed.\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
