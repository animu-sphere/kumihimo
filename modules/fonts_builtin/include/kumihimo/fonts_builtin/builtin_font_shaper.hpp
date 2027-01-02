#pragma once

#include <kumihimo/text/glyph_cache.hpp>
#include <kumihimo/text/text.hpp>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace kumihimo {

// Real-font shaping and grayscale rasterization without an external library, through the
// vendored stb_truetype in third_party/stb. Single-threaded, non-reentrant; mutate fonts only
// at update points, like FontShaper, whose registration and diagnostics it follows.
//
// Basic shaping: one glyph per Unicode scalar from the face's cmap, advanced by its hmtx
// advance plus the pair kerning of adjacent glyphs of one face (`kern`, or GPOS pair
// adjustment as stb_truetype reads it). No ligatures, contextual forms, mark positioning,
// bidirectional reordering or vertical text: text is laid out left to right in logical order.
// Combining marks and variation selectors join the cluster of the scalar before them and
// keep its face when it maps them. Default-ignorable scalars draw nothing and count as no
// missing glyph. Constrained lines break by text_line_breaks, as in FontShaper, at cluster
// boundaries. A FontId names either a concrete face, which ignores weight, or a logical
// alias to an ordered family stack, which selects the nearest declared weight in each family
// exactly as FontShaper does.
//
// stb_truetype does not range-check offsets inside font tables: register only fonts the
// application trusts, such as its own embedded fonts. Admission checks that the table
// directory lies inside the data, and nothing more.
class BuiltinFontShaper final : public TextShaper, public GlyphRasterizer, public FontRegistrar {
public:
    BuiltinFontShaper();
    ~BuiltinFontShaper() override;
    BuiltinFontShaper(BuiltinFontShaper&&) noexcept;
    BuiltinFontShaper& operator=(BuiltinFontShaper&&) noexcept;

    // Registers or replaces the face for `font` (FontId 0 is the default font) from TTF/OTF
    // bytes with TrueType or CFF outlines, or one face of a TTC collection. Rejected data
    // leaves the previous face in place. Replacing a face changes geometry; the host must
    // lay out and paint again.
    std::vector<Diagnostic> set_face(FontId font, std::vector<std::byte> data, std::uint32_t face_index = 0) override;
    bool has_face(FontId font) const override;
    // Shared by shaping and rasterization; changes with every successful set_face.
    std::uint64_t face_revision(FontId font) const override;
    // Unhinted outline, 8-bit box-filtered coverage at baseline phase zero.
    Result<GlyphBitmap> rasterize(const GlyphRasterRequest&) override;
    // Sets the faces tried, in order, for scalars the face of `font` cannot map; an empty
    // list clears the stack. Every FontId needs a registered face and may appear once,
    // excluding `font` itself. Stacks are not transitive. Rejected stacks change nothing.
    std::vector<Diagnostic> set_fallback(FontId font, std::vector<FontId> fallbacks) override;

    // Families and aliases with FontShaper's rules and diagnostics: a family names 1..64
    // registered faces with distinct weights in 1..1000; an alias binds a stable logical
    // FontId and name to 1..64 distinct families and ignores concrete-face fallback stacks.
    // Rejected updates preserve the previous registration. Faces cannot be removed.
    std::vector<Diagnostic> set_family(std::string name, std::vector<FontFamilyFace> faces) override;
    std::vector<Diagnostic> set_alias(FontId font, std::string name, std::vector<std::string> families) override;
    std::optional<FontId> find_alias(std::string_view name) const override;

    Result<TextMetrics> measure(std::string_view utf8, const TextStyle&, const TextConstraints& = {}) override;
    Result<GlyphRun> shape(std::string_view utf8, const TextStyle&, const TextConstraints& = {}) override;
    // Changes with every successful registration, and differs between services.
    std::optional<std::uint64_t> shaping_revision() const override;
    std::vector<FontId> face_stack(const TextStyle&) const override;
    // "stb_truetype" and the version of the vendored copy this library was built from.
    static FontBackend backend();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace kumihimo
