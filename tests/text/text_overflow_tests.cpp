#include <kumihimo/layout/layout_box.hpp>
#include <kumihimo/render/paint.hpp>
#include <kumihimo/text/text_overflow.hpp>
#include "../check.hpp"
#include <iostream>
#include <limits>
#include <string>

using namespace kumihimo;
using kumihimo::test::check;
using kumihimo::test::has;

namespace {
TextStyle style20() {
    TextStyle style;
    style.size = 20; // Placeholder advance 10, line height 25.
    return style;
}
// The displayed scalars, which the placeholder's glyph IDs are, with U+2026 as '~'.
std::string shown(const GlyphRun& run) {
    std::string text;
    float y = -1;
    for (const auto& glyph : run.glyphs) {
        if (y >= 0 && glyph.position.y > y) text += '\n';
        y = glyph.position.y;
        text += glyph.id == 0x2026 ? '~' : glyph.id < 0x80 ? static_cast<char>(glyph.id) : '?';
    }
    return text;
}
GlyphRun cut(TextShaper& shaper, std::string_view text, float width) {
    const auto run = shape_text(shaper, text, style20(), {width}, TextOverflow::ellipsis);
    const auto measured = measure_text(shaper, text, style20(), {width}, TextOverflow::ellipsis);
    check(run && measured && run.value->metrics == *measured.value, "Measurement and shaping differ");
    return *run.value;
}

void lines() {
    PlaceholderTextShaper shaper;
    check(cut(shaper, "Hello world", 110) == *shaper.shape("Hello world", style20()).value &&
              cut(shaper, "Hello world", 109.99f).metrics.size.width == 110,
          "A text that fits, also by rounding, is unchanged");
    const auto narrow = cut(shaper, "Hello world", 85);
    check(shown(narrow) == "Hello w~" && narrow.metrics.size == Size{85, 25} && narrow.metrics.lines == 1 &&
              narrow.glyphs.back().cluster == 7,
          "The ellipsis stands for the first hidden byte, in a text as wide as its room");
    check(shown(cut(shaper, "Hello world", 70)) == "Hello~", "No space stands before the ellipsis");
    check(shown(cut(shaper, "Hello", 10)) == "~" && shown(cut(shaper, "Hello", 0)) == "~" &&
              cut(shaper, "Hello", 0).metrics.size.width == 10,
          "The ellipsis alone is the least that shows");
    check(cut(shaper, "", 0).metrics.size == Size{0, 25}, "Empty text has no ellipsis");
    // e with U+0301 is one character of two scalars.
    check(shown(cut(shaper, "ae\xcc\x81xyz", 30)) == "a~" && shown(cut(shaper, "ae\xcc\x81xyz", 40)) == "ae?~",
          "A cut divided a character");
    const auto rows = cut(shaper, "ab\nabcdef\n\nabcd", 40);
    check(shown(rows) == "ab\nabc~\nabcd" && rows.metrics.lines == 4 && rows.metrics.size == Size{40, 100} &&
              rows.glyphs[2].cluster == 3 && rows.glyphs[5].cluster == 6 && rows.glyphs[6].cluster == 11,
          "Every line is cut by itself and its glyphs keep their source offsets");
    check(shape_text(shaper, "Hello world", style20(), {60.f}, TextOverflow::wrap).value ==
                  shaper.shape("Hello world", style20(), {60.f}).value &&
              shape_text(shaper, "Hello world", style20(), {}, TextOverflow::ellipsis).value ==
                  shaper.shape("Hello world", style20()).value,
          "Wrapping, and a text without a width, are the shaper's own");
    for (const float width : {-1.f, std::numeric_limits<float>::infinity()})
        check(has(measure_text(shaper, "a", style20(), {width}, TextOverflow::ellipsis).diagnostics,
                  width < 0 ? "out_of_range" : "invalid_number", "/constraints/max_width") &&
                  !shape_text(shaper, "a", style20(), {width}, TextOverflow::ellipsis),
              "A width is checked as the shaper checks it");
    check(
        has(shape_text(shaper, "\xff", style20(), {5.f}, TextOverflow::ellipsis).diagnostics, "invalid_utf8", "/text"),
        "Shaping failures pass through");
}

// A font without U+2026.
class PeriodShaper final : public TextShaper {
public:
    Result<TextMetrics> measure(std::string_view text, const TextStyle& style, const TextConstraints& width) override {
        auto run = shape(text, style, width);
        if (!run) return {std::nullopt, std::move(run.diagnostics)};
        return {run.value->metrics, std::move(run.diagnostics)};
    }
    Result<GlyphRun> shape(std::string_view text, const TextStyle& style, const TextConstraints& width) override {
        auto run = base_.shape(text, style, width);
        if (text.find("\xe2\x80\xa6") != std::string_view::npos)
            run.diagnostics.push_back({"missing_glyph", Severity::warning, "/text", "No ellipsis.", {}});
        return run;
    }

private:
    PlaceholderTextShaper base_;
};
void periods() {
    PeriodShaper shaper;
    const auto run = shape_text(shaper, "Hello world", style20(), {80.f}, TextOverflow::ellipsis);
    check(run && run.diagnostics.empty() && shown(*run.value) == "Hello..." && run.value->glyphs.back().cluster == 5,
          "A font without an ellipsis shows three periods");
}

// Layout gives the text its room and paint draws the run that was measured.
void boxes() {
    PlaceholderTextShaper shaper;
    UiDocument document;
    UiNode text;
    text.kind = NodeKind::text;
    text.properties["text"] = std::string("Hello world");
    document.root.children = {text};
    const auto tree = UiTree::create(document);
    check(bool(tree), "Fixture tree rejected");
    std::vector<ResolvedStyle> styles((*tree.value)->size());
    styles[0].direction = FlexDirection::row;
    styles[1].text = style20();
    styles[1].text_overflow = TextOverflow::ellipsis;
    styles[1].shrink = 1;
    const auto layout = compute_layout({tree.value->get(), styles, {85, 100}, &shaper});
    check(layout && layout.value->boxes[1].border_box.size == Size{85, 100}, "A shrinking text takes its room");
    const auto paint = build_paint_list({tree.value->get(), styles, &*layout.value, &shaper});
    check(bool(paint), "Paint rejected");
    std::string drawn;
    for (const auto& command : paint.value->commands)
        if (const auto* text = std::get_if<DrawGlyphRun>(&command)) drawn += shown(text->run);
    check(drawn == "Hello w~", "Paint draws what layout measured");
    styles[1].width = Dimension::min_content();
    const auto least = compute_layout({tree.value->get(), styles, {85, 100}, &shaper});
    check(least && least.value->boxes[1].border_box.size.width == 10, "The ellipsis is the min-content width");
}
} // namespace

int main() {
    try {
        lines();
        periods();
        boxes();
        std::cout << "Ellipsis, source offset, measurement, layout and paint checks passed.\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
