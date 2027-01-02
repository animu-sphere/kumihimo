#include <kumihimo/inspection/text_fonts.hpp>
#include <kumihimo/text/text_overflow.hpp>
#include <kumihimo/ui/property_metadata.hpp>
#include "../detail/layout_snapshot.hpp"
#include <algorithm>
#include <string>
#include <utility>
#include <variant>

namespace kumihimo {

Result<std::vector<TextFontObservation>> observe_text_fonts(const TextFontInput& input) {
    auto errors = detail::validate_layout_snapshot(input.tree, input.styles, input.layout);
    if (!input.text)
        errors.push_back({"missing_input", Severity::error, "/text", "Provide the TextShaper used for layout.", {}});
    if (!errors.empty()) return {std::nullopt, std::move(errors)};

    std::vector<TextFontObservation> result;
    for (const auto& box : input.layout->boxes) {
        const auto& node = *input.tree->get(box.node);
        if (node.kind != NodeKind::text || !box.visible) continue;
        const auto property = node.properties.find(property_names::text);
        const auto* text = property == node.properties.end() ? nullptr : std::get_if<std::string>(&property->second);
        if (!text || text->empty()) continue;
        const auto& style = input.styles[box.node.index];
        auto run = shape_text(*input.text, *text, style.text, {box.content_box().size.width}, style.text_overflow);
        if (!run) {
            for (auto& error : run.diagnostics) {
                error.path = "/nodes/" + std::to_string(box.node.index) + error.path;
                errors.push_back(std::move(error));
            }
            continue;
        }
        if (run.value->glyphs.empty()) continue;
        TextFontObservation seen{box.node, style.text, input.text->face_stack(style.text), {}, {}};
        for (const auto& glyph : run.value->glyphs) {
            if (glyph.id == 0) {
                seen.missing.push_back(glyph.cluster);
                continue;
            }
            auto use = std::ranges::find(seen.faces, glyph.font, &TextFaceUse::face);
            if (use == seen.faces.end())
                use = seen.faces.insert(use, {glyph.font, 0, !seen.stack.empty() && glyph.font != seen.stack.front()});
            ++use->glyphs;
        }
        std::ranges::sort(seen.missing);
        const auto repeated = std::ranges::unique(seen.missing);
        seen.missing.erase(repeated.begin(), repeated.end());
        result.push_back(std::move(seen));
    }
    if (!errors.empty()) return {std::nullopt, std::move(errors)};
    return {std::move(result), {}};
}

} // namespace kumihimo
