#pragma once

#include <kumihimo/layout/geometry.hpp>
#include <kumihimo/ui/document.hpp>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace kumihimo {

// Host-assigned logical font identity. Value 0 selects the host default font.
struct FontId {
    std::uint32_t value = 0;
    bool operator==(const FontId&) const = default;
};

// Host-declared weight of a registered face in a font family; no metadata inference or
// synthetic weight. The text services that offer families and aliases take these.
struct FontFamilyFace {
    FontId font;
    std::uint16_t weight = 400;
    bool operator==(const FontFamilyFace&) const = default;
};

struct TextStyle {
    FontId font;
    float size = 16;                  // Logical units per em; finite and positive.
    std::optional<float> line_height; // Logical units; absent selects the shaper's default.
    std::uint16_t weight = 400;       // 1-1000.
    float letter_spacing = 0;         // Logical units added after every character; finite, and may be negative.
    bool operator==(const TextStyle&) const = default;
};

struct TextMetrics {
    Size size;          // Widest line advance by lines * line_height.
    float baseline = 0; // First-line baseline below the top of the text box.
    float line_height = 0;
    std::uint32_t lines = 0;
    bool operator==(const TextMetrics&) const = default;
};

struct TextConstraints {
    // Absent preserves LF-only lines. Finite, non-negative logical width enables wrapping.
    // A line breaks when its advance exceeds() the width, so an advance past it by rounding alone still fits.
    // An indivisible unit under the shaper's wrapping policy may overflow, including at width zero.
    std::optional<float> max_width;
    bool operator==(const TextConstraints&) const = default;
};

struct Glyph {
    std::uint32_t id = 0;      // Font-specific glyph index.
    std::uint32_t cluster = 0; // UTF-8 byte offset of the source cluster.
    Point position;            // Baseline pen position relative to the text box top left.
    FontId font;               // Concrete face whose `id` indexes; selection/fallback may differ from run.font.
    bool operator==(const Glyph&) const = default;
};

struct GlyphRun {
    FontId font; // Requested font (TextStyle::font).
    float size = 0;
    std::vector<Glyph> glyphs;
    TextMetrics metrics; // Equal to measure() for the same text, style, and constraints.
    bool operator==(const GlyphRun&) const = default;
};

// The libraries a real-font service shapes and rasterizes with, as a record of what drew some text: equal
// fonts give other advances and pixels under another name or version. Both are 1-256 UTF-8 bytes without
// ASCII controls.
struct FontBackend {
    std::string name;    // e.g. "stb_truetype".
    std::string version; // Of each library the name lists, in its order.
    bool operator==(const FontBackend&) const = default;
};

// Borrowed by layout and paint for one call; implementations may cache internally.
// Results are owned values. Implementation (font library) types never cross this boundary.
class TextShaper {
public:
    virtual ~TextShaper() = default;
    virtual Result<TextMetrics> measure(std::string_view utf8, const TextStyle&, const TextConstraints& = {}) = 0;
    virtual Result<GlyphRun> shape(std::string_view utf8, const TextStyle&, const TextConstraints& = {}) = 0;
    // Calls made under equal values give equal results for equal arguments, so a runtime may keep metrics and glyph
    // runs instead of measuring and shaping again. Anything that can change a result, such as registering a font, must
    // change the value to one that never stood for other results. None promises nothing, and every text is measured and
    // shaped each time.
    virtual std::optional<std::uint64_t> shaping_revision() const { return std::nullopt; }
    // The concrete faces tried for text of this style, in order: the first supplies line metrics and every glyph it has,
    // and the others, its fallback, what it lacks. A face that is not registered can be listed. Empty says nothing
    // about the faces, as for a service without any.
    virtual std::vector<FontId> face_stack(const TextStyle&) const { return {}; }

protected:
    TextShaper() = default;
    TextShaper(const TextShaper&) = default;
    TextShaper& operator=(const TextShaper&) = default;
};

// Font registration that FontShaper and BuiltinFontShaper both offer with the same rules and
// diagnostics, so a host or a font pack registers faces, families and aliases without naming
// a backend. Mutate only at update points; rejected registrations change nothing.
class FontRegistrar {
public:
    virtual ~FontRegistrar() = default;
    // Registers or replaces the face of a concrete FontId from TTF/OTF bytes or one face of a collection.
    virtual std::vector<Diagnostic> set_face(FontId font, std::vector<std::byte> data,
                                             std::uint32_t face_index = 0) = 0;
    virtual bool has_face(FontId font) const = 0;
    // Faces tried, in order, for clusters the face of `font` cannot map; empty clears the stack.
    virtual std::vector<Diagnostic> set_fallback(FontId font, std::vector<FontId> fallbacks) = 0;
    // 1..64 registered faces with distinct declared weights.
    virtual std::vector<Diagnostic> set_family(std::string name, std::vector<FontFamilyFace> faces) = 0;
    // Binds or rebinds a logical FontId and name to 1..64 distinct families.
    virtual std::vector<Diagnostic> set_alias(FontId font, std::string name, std::vector<std::string> families) = 0;
    virtual std::optional<FontId> find_alias(std::string_view name) const = 0;

protected:
    FontRegistrar() = default;
    FontRegistrar(const FontRegistrar&) = default;
    FontRegistrar& operator=(const FontRegistrar&) = default;
};

std::vector<Diagnostic> validate(const TextStyle&, std::string_view path = "");
// What `letter_spacing` adds after one grapheme cluster that is `advance` wide: nothing after a control character, such
// as a tab or a zero width space, and a negative spacing takes back at most the advance. Every shaper of the library
// spaces by this rule, and a host's own shaper that supports spacing does too, in measurement and shaping alike.
float letter_spacing_after(std::string_view cluster, const TextStyle&, float advance);
// Input checks shared by every shaper: style errors under /style, width errors under
// /constraints, then text_too_long (above 4 GiB) or invalid_utf8 at /text.
std::vector<Diagnostic> validate_text_input(std::string_view utf8, const TextStyle&, const TextConstraints& = {});

// Deterministic metrics without font data, for geometry tests and placeholder Text.
// Every Unicode scalar advances 0.5 em; LF starts a new line; constrained lines wrap by scalar.
// The default line height is 1.25 em, with a 0.8 em ascent centered in each line.
// Glyph IDs are Unicode scalar values.
class PlaceholderTextShaper final : public TextShaper {
public:
    static constexpr float advance_em = 0.5f;
    static constexpr float line_height_em = 1.25f;
    static constexpr float ascent_em = 0.8f;
    Result<TextMetrics> measure(std::string_view utf8, const TextStyle&, const TextConstraints& = {}) override;
    Result<GlyphRun> shape(std::string_view utf8, const TextStyle&, const TextConstraints& = {}) override;
    std::optional<std::uint64_t> shaping_revision() const override { return 0; }
};

} // namespace kumihimo
