#pragma once

#include <kumihimo/layout/layout_box.hpp>
#include <kumihimo/text/text.hpp>
#include <kumihimo/ui/tree.hpp>
#include <cstdint>
#include <vector>

namespace kumihimo {

// Glyphs one concrete face supplied to a text.
struct TextFaceUse {
    FontId face;
    std::uint32_t glyphs = 0;
    bool fallback = false; // The face is not the first of the text's stack, which lacked these characters.
    bool operator==(const TextFaceUse&) const = default;
};

// The fonts one Text is shown with.
struct TextFontObservation {
    NodeHandle node;
    TextStyle style;                    // As asked for; its font may be a logical alias, which the weight resolves.
    std::vector<FontId> stack;          // TextShaper::face_stack of the style; empty when the shaper does not say.
    std::vector<TextFaceUse> faces;     // In the order of their first glyph. Glyphs no face has are not counted.
    std::vector<std::uint32_t> missing; // Ascending byte offsets, in the text, of clusters no tried face has.
    bool operator==(const TextFontObservation&) const = default;
};

// Borrowed for one call; a coherent tree/styles/layout snapshot and the shaper that measured it.
struct TextFontInput {
    const UiTree* tree = nullptr;
    StyleView styles;
    const LayoutResult* layout = nullptr;
    TextShaper* text = nullptr;
};

// The fonts of every displayed, visible Text that shows glyphs, in tree order, whether or not it is scrolled or clipped
// out of view. It shapes each of them as paint does, so call it when a tool shows or records the result rather than in
// every frame. A glyph with id 0 is missing. Rejected shaping is reported at /nodes/<index>/text and fails the call.
Result<std::vector<TextFontObservation>> observe_text_fonts(const TextFontInput&);

} // namespace kumihimo
