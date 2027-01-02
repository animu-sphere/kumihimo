#include <kumihimo/inspection/text_fonts.hpp>
#include "../check.hpp"
#include <iostream>
#include <memory>
#include <utility>

using namespace kumihimo;
using kumihimo::test::check;
using kumihimo::test::has;

namespace {

// Placeholder cells in which face 1 has lowercase letters and the space, face 2 uppercase ones, and no face digits.
class TwoFaces final : public TextShaper {
public:
    bool refuse = false;
    Result<TextMetrics> measure(std::string_view text, const TextStyle& style,
                                const TextConstraints& constraints) override {
        return cells_.measure(text, style, constraints);
    }
    Result<GlyphRun> shape(std::string_view text, const TextStyle& style, const TextConstraints& constraints) override {
        if (refuse) return {std::nullopt, {{"refused", Severity::error, "/text", "Refused.", {}}}};
        auto run = cells_.shape(text, style, constraints);
        if (run)
            for (auto& glyph : run.value->glyphs) {
                glyph.font = {glyph.id >= 'A' && glyph.id <= 'Z' ? 2u : 1u};
                if (glyph.id >= '0' && glyph.id <= '9') glyph.id = 0;
            }
        return run;
    }
    std::vector<FontId> face_stack(const TextStyle& style) const override {
        return style.weight == 700 ? std::vector<FontId>{{2}, {1}} : std::vector<FontId>{{1}, {2}};
    }

private:
    PlaceholderTextShaper cells_;
};

// 0 root, 1 "ab CD", 2 "AB", bold, 3 "a1b2", 4 hidden, 5 "", 6 not displayed.
struct Fixture {
    std::unique_ptr<UiTree> tree;
    std::vector<ResolvedStyle> styles;
    TwoFaces faces;
    LayoutResult layout;

    Fixture() {
        UiDocument document;
        for (const auto* text : {"ab CD", "AB", "a1b2", "hidden", "", "gone"}) {
            UiNode node;
            node.kind = NodeKind::text;
            node.properties["text"] = std::string(text);
            document.root.children.push_back(std::move(node));
        }
        auto created = UiTree::create(document);
        check(static_cast<bool>(created), "Fixture tree rejected");
        tree = std::move(*created.value);
        styles.resize(tree->size());
        styles[2].text.weight = 700;
        styles[4].visibility = Visibility::hidden;
        styles[6].display = Display::none;
        auto computed = compute_layout({tree.get(), styles, {400, 400}, &faces});
        check(static_cast<bool>(computed), "Fixture layout rejected");
        layout = std::move(*computed.value);
    }
    TextFontInput input() { return {tree.get(), styles, &layout, &faces}; }
};

void shown_texts_name_their_faces() {
    Fixture fixture;
    const auto observed = observe_text_fonts(fixture.input());
    check(observed && observed.value->size() == 3, "Hidden, empty and undisplayed texts are left out");
    const auto& mixed = (*observed.value)[0];
    check(mixed.node.index == 1 && mixed.stack == std::vector<FontId>{{1}, {2}} &&
              mixed.faces == std::vector<TextFaceUse>{{{1}, 3, false}, {{2}, 2, true}} && mixed.missing.empty(),
          "A text counts the glyphs of its first face and of its fallback");
    const auto& bold = (*observed.value)[1];
    check(bold.style.weight == 700 && bold.faces == std::vector<TextFaceUse>{{{2}, 2, false}},
          "The same face is no fallback where it comes first");
    const auto& lacking = (*observed.value)[2];
    check(lacking.faces == std::vector<TextFaceUse>{{{1}, 2, false}} &&
              lacking.missing == std::vector<std::uint32_t>{1, 3},
          "Characters no face has are located instead of counted");
}

void a_shaper_without_faces_reports_no_fallback() {
    Fixture fixture;
    PlaceholderTextShaper cells;
    auto input = fixture.input();
    input.text = &cells;
    const auto observed = observe_text_fonts(input);
    check(observed && observed.value->front().stack.empty() &&
              observed.value->front().faces == std::vector<TextFaceUse>{{{0}, 5, false}},
          "No stack means no fallback to report");
}

void rejected_input_is_located() {
    Fixture fixture;
    auto input = fixture.input();
    input.text = nullptr;
    check(has(observe_text_fonts(input).diagnostics, "missing_input", "/text"), "A missing shaper must be rejected");
    fixture.faces.refuse = true;
    const auto refused = observe_text_fonts(fixture.input());
    check(!refused && has(refused.diagnostics, "refused", "/nodes/1/text"), "Rejected shaping names its node");
}

} // namespace

int main() {
    try {
        shown_texts_name_their_faces();
        a_shaper_without_faces_reports_no_fallback();
        rejected_input_is_located();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    std::cout << "Text font observation checks passed.\n";
    return 0;
}
