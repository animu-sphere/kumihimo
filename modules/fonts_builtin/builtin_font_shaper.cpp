#include <kumihimo/fonts_builtin/builtin_font_shaper.hpp>
#include "../../src/detail/decode_scalar.hpp"
#include "../../src/detail/font_registry.hpp"
#include "../../src/detail/grapheme_breaks.hpp"
#include "../../src/detail/letter_spacing.hpp"
#include <kumihimo/text/text_boundary.hpp>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>

// Every stb_truetype function stays internal to this translation unit, so a host that
// links its own copy of stb_truetype never sees a duplicate symbol.
#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#if defined(_MSC_VER)
#pragma warning(push, 0)
#elif defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wall"
#pragma GCC diagnostic ignored "-Wextra"
#pragma GCC diagnostic ignored "-Wpedantic"
#pragma GCC diagnostic ignored "-Wunused-function"
#endif
#include "../../third_party/stb/stb_truetype.h"
#if defined(_MSC_VER)
#pragma warning(pop)
#elif defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

namespace kumihimo {
namespace {

// stb_truetype reads offsets as int and asserts on CFF buffers of 1 GiB or more.
constexpr std::size_t max_font_bytes = std::size_t(1) << 30;
constexpr float curve_flatness = 0.05f;

struct Face {
    // stb_truetype borrows these bytes; the vector's buffer never moves after admission.
    std::vector<std::byte> bytes;
    stbtt_fontinfo info{};
    int upem = 0;
    int ascender = 0, descender = 0, line_gap = 0;
    int space = 0; // Glyph of U+0020, or 0.
    std::uint64_t revision = 0;
};

// One glyph in the font units of its face. `kern` adjusts the pen before the next glyph
// of the same line; a line break drops it. `offset` moves the glyph alone, from its pen.
struct Shaped {
    const Face* face;
    std::uint32_t font;
    std::uint32_t id;
    std::uint32_t cluster;
    std::int32_t advance;
    std::int32_t kern;
    std::int32_t offset;
    double extra = 0; // Letter spacing after the glyph, in logical units.
};

std::vector<Diagnostic> invalid_font(std::string message) {
    return {{"invalid_font", Severity::error, "/font", std::move(message), {}}};
}

std::uint32_t read16(const std::vector<std::byte>& data, std::size_t at) {
    return (std::uint32_t(data[at]) << 8) | std::uint32_t(data[at + 1]);
}
std::uint32_t read32(const std::vector<std::byte>& data, std::size_t at) {
    return (read16(data, at) << 16) | read16(data, at + 2);
}

struct Table {
    std::size_t offset = 0, length = 0;
};

// The table directory of the font at `start`, each table inside the data, or nothing.
std::optional<std::unordered_map<std::uint32_t, Table>> table_directory(const std::vector<std::byte>& data,
                                                                        std::size_t start) {
    if (start > data.size() || data.size() - start < 12) return std::nullopt;
    const std::size_t count = read16(data, start + 4);
    if ((data.size() - start - 12) / 16 < count) return std::nullopt;
    std::unordered_map<std::uint32_t, Table> tables;
    for (std::size_t i = 0; i < count; ++i) {
        const auto record = start + 12 + i * 16;
        const Table table{read32(data, record + 8), read32(data, record + 12)};
        if (table.offset > data.size() || table.length > data.size() - table.offset) return std::nullopt;
        tables.emplace(read32(data, record), table);
    }
    return tables;
}

constexpr std::uint32_t tag(const char (&name)[5]) {
    return (std::uint32_t(std::uint8_t(name[0])) << 24) | (std::uint32_t(std::uint8_t(name[1])) << 16) |
           (std::uint32_t(std::uint8_t(name[2])) << 8) | std::uint32_t(std::uint8_t(name[3]));
}

std::int32_t signed16(std::uint32_t value) { return std::int16_t(std::uint16_t(value)); }

// Nonspacing marks of the common combining blocks: drawn over the letter before them, without advance.
bool nonspacing(char32_t c) {
    return (c >= 0x0300 && c <= 0x036f) || (c >= 0x0483 && c <= 0x0487) || (c >= 0x1ab0 && c <= 0x1abd) ||
           (c >= 0x1abf && c <= 0x1aff) || (c >= 0x1dc0 && c <= 0x1dff) || (c >= 0x20d0 && c <= 0x20dc) ||
           c == 0x20e1 || (c >= 0x20e5 && c <= 0x20f0) || (c >= 0x3099 && c <= 0x309a) || (c >= 0xfe20 && c <= 0xfe2f);
}

// Default-ignorable code points (Unicode DerivedCoreProperties).
bool ignorable(char32_t c) {
    return c == 0x00ad || c == 0x034f || (c >= 0xfe00 && c <= 0xfe0f) || c == 0x061c || c == 0x115f || c == 0x1160 ||
           c == 0x17b4 || c == 0x17b5 || (c >= 0x180b && c <= 0x180f) || (c >= 0x200b && c <= 0x200f) ||
           (c >= 0x202a && c <= 0x202e) || (c >= 0x2060 && c <= 0x206f) || c == 0x3164 || c == 0xfeff || c == 0xffa0 ||
           (c >= 0xfff0 && c <= 0xfff8) || (c >= 0x1bca0 && c <= 0x1bca3) || (c >= 0x1d173 && c <= 0x1d17a) ||
           (c >= 0xe0000 && c <= 0xe0fff);
}

// Pen positions accumulate per face in font units and convert once per query, so
// measurement involves no accumulated rounding even when a line mixes faces.
class Pens {
public:
    explicit Pens(double size) : size_(size) {}
    void add(const Face* face, std::int64_t units) {
        auto at = std::find_if(pens_.begin(), pens_.end(), [&](const auto& entry) { return entry.first == face; });
        if (at == pens_.end()) at = pens_.insert(pens_.end(), {face, 0});
        at->second += units;
    }
    void add(double extra) { extra_ += extra; }
    double x() const {
        double x = extra_;
        for (const auto& [face, units] : pens_) x += static_cast<double>(units) * (size_ / face->upem);
        return x;
    }
    void clear() {
        pens_.clear();
        extra_ = 0;
    }

private:
    double size_;
    double extra_ = 0;
    std::vector<std::pair<const Face*, std::int64_t>> pens_;
};

// Width of glyphs[begin, end) as one line: every advance, and the kerning between them.
double line_width(const std::vector<Shaped>& glyphs, std::size_t begin, std::size_t end, double size) {
    Pens pens(size);
    for (auto i = begin; i < end; ++i) {
        pens.add(glyphs[i].face, glyphs[i].advance + (i + 1 < end ? glyphs[i].kern : 0));
        pens.add(glyphs[i].extra);
    }
    return pens.x();
}

} // namespace

struct BuiltinFontShaper::Impl {
    std::unordered_map<std::uint32_t, Face> faces;
    detail::FontRegistry registry;
    std::uint64_t next_revision = 1;

    // Glyphs of one LF-free line, in logical order, with clusters relative to the line.
    std::vector<Shaped> shape_line(const Face& primary, FontId font, const std::vector<FontId>& stack,
                                   std::string_view text, const TextStyle& style) const {
        std::vector<Shaped> glyphs;
        const auto glyph_of = [](const Face& face, char32_t c) {
            return std::max(stbtt_FindGlyphIndex(&face.info, static_cast<int>(c)), 0);
        };
        // One face draws a whole grapheme cluster: the first that maps all of it, or else the first that
        // maps its first scalar, or else the last, as in the font shaper.
        std::vector<char32_t> scalars;
        const auto append = [&](std::uint32_t cluster) {
            const Face* chosen = nullptr;
            FontId id = font;
            const Face* partial = nullptr;
            FontId partial_id = font;
            for (std::size_t i = 0; !chosen && i <= stack.size(); ++i) {
                id = i ? stack[i - 1] : font;
                const Face& face = i ? faces.at(id.value) : primary;
                if (std::ranges::all_of(scalars, [&](char32_t c) { return ignorable(c) || glyph_of(face, c); }))
                    chosen = &face;
                else if (!partial && (i == stack.size() || glyph_of(face, scalars.front()))) {
                    partial = &face;
                    partial_id = id;
                }
            }
            if (!chosen) {
                chosen = partial;
                id = partial_id;
            }
            std::int32_t base = 0; // The advance of the glyph that marks attach to.
            for (const auto c : scalars) {
                if (ignorable(c)) {
                    // Drawn as the face's invisible space glyph, as HarfBuzz hides them.
                    if (chosen->space)
                        glyphs.push_back({chosen, id.value, std::uint32_t(chosen->space), cluster, 0, 0, 0});
                    continue;
                }
                const auto glyph = glyph_of(*chosen, c);
                int advance = 0, bearing = 0, offset = 0;
                stbtt_GetGlyphHMetrics(&chosen->info, glyph, &advance, &bearing);
                if (glyph && advance > 0 && base > 0 && nonspacing(c)) {
                    // A mark drawn on an advance of its own is centered over its letter; one without is
                    // drawn to the left of its pen already.
                    offset = -(base + advance) / 2;
                    advance = 0;
                } else if (advance > 0)
                    base = advance;
                glyphs.push_back({chosen, id.value, static_cast<std::uint32_t>(glyph), cluster, advance, 0, offset});
            }
            scalars.clear();
        };
        detail::GraphemeBreaks breaks;
        std::uint32_t cluster = 0;
        for (std::size_t at = 0; at < text.size();) {
            const auto begin = static_cast<std::uint32_t>(at);
            const auto c = detail::decode_scalar(text, at);
            if (breaks.begins(detail::grapheme_properties_of(c)) && !scalars.empty()) {
                append(cluster);
                cluster = begin;
            }
            scalars.push_back(c);
        }
        if (!scalars.empty()) append(cluster);
        for (std::size_t i = 0; i + 1 < glyphs.size(); ++i)
            if (glyphs[i].face == glyphs[i + 1].face && glyphs[i].id && glyphs[i + 1].id)
                glyphs[i].kern = stbtt_GetGlyphKernAdvance(&glyphs[i].face->info, static_cast<int>(glyphs[i].id),
                                                           static_cast<int>(glyphs[i + 1].id));
        detail::space_letters(glyphs, text, style.letter_spacing, [&style](const Shaped& glyph) {
            return (glyph.advance + glyph.kern) * (static_cast<double>(style.size) / glyph.face->upem);
        });
        return glyphs;
    }
};

BuiltinFontShaper::BuiltinFontShaper() : impl_(std::make_unique<Impl>()) {}
BuiltinFontShaper::~BuiltinFontShaper() = default;
BuiltinFontShaper::BuiltinFontShaper(BuiltinFontShaper&&) noexcept = default;
BuiltinFontShaper& BuiltinFontShaper::operator=(BuiltinFontShaper&&) noexcept = default;

std::vector<Diagnostic> BuiltinFontShaper::set_face(FontId id, std::vector<std::byte> data, std::uint32_t face_index) {
    if (impl_->registry.is_alias(id)) return {detail::FontRegistry::alias_conflict()};
    if (data.empty()) return invalid_font("Font data is empty.");
    if (data.size() >= max_font_bytes) return invalid_font("Font data must be smaller than 1 GiB.");
    if (data.size() < 12) return invalid_font("Data is not a TTF, OTF, or TTC font.");
    Face face;
    face.bytes = std::move(data);
    const auto& bytes = face.bytes;
    const auto* raw = reinterpret_cast<const unsigned char*>(bytes.data());
    std::size_t start = 0;
    if (read32(bytes, 0) == tag("ttcf")) {
        // stb_truetype reads the offset table of a collection without checking its length.
        const std::size_t count = read32(bytes, 8);
        if ((bytes.size() - 12) / 4 < count) return invalid_font("The collection header exceeds the data.");
        if (face_index >= count)
            return invalid_font("Face index " + std::to_string(face_index) + " is out of range; the data has " +
                                std::to_string(count) + " face(s).");
        start = read32(bytes, 12 + std::size_t(face_index) * 4);
    } else {
        if (stbtt_GetNumberOfFonts(raw) != 1) return invalid_font("Data is not a TTF, OTF, or TTC font.");
        if (face_index != 0)
            return invalid_font("Face index " + std::to_string(face_index) +
                                " is out of range; the data has 1 face(s).");
    }
    const auto tables = table_directory(bytes, start);
    if (!tables) return invalid_font("The font's table directory exceeds the data.");
    const auto table = [&](const char (&name)[5], std::size_t minimum) -> std::optional<Table> {
        const auto at = tables->find(tag(name));
        if (at == tables->end() || at->second.length < minimum) return std::nullopt;
        return at->second;
    };
    const auto head = table("head", 54), hhea = table("hhea", 36);
    if (!head || !hhea || !stbtt_InitFont(&face.info, raw, static_cast<int>(start)) || face.info.numGlyphs <= 0)
        return invalid_font("The face has no head, hhea, cmap or outline tables, or no glyphs.");
    face.upem = static_cast<int>(read16(bytes, head->offset + 18));
    if (face.upem < 16 || face.upem > 16384) return invalid_font("The face's units per em are outside 16..16384.");
    // HarfBuzz's horizontal extents: OS/2 typographic metrics when USE_TYPO_METRICS is set, else hhea.
    face.ascender = signed16(read16(bytes, hhea->offset + 4));
    face.descender = signed16(read16(bytes, hhea->offset + 6));
    face.line_gap = signed16(read16(bytes, hhea->offset + 8));
    if (const auto os2 = table("OS/2", 78); os2 && (read16(bytes, os2->offset + 62) & 0x80)) {
        face.ascender = signed16(read16(bytes, os2->offset + 68));
        face.descender = signed16(read16(bytes, os2->offset + 70));
        face.line_gap = signed16(read16(bytes, os2->offset + 72));
    }
    if (face.ascender - face.descender <= 0)
        return invalid_font("The face has no positive ascender-to-descender extent.");
    face.space = std::max(stbtt_FindGlyphIndex(&face.info, ' '), 0);
    if (impl_->next_revision == std::numeric_limits<std::uint64_t>::max())
        return invalid_font("Font face revision space is exhausted; create a new text service.");
    face.revision = impl_->next_revision++;
    impl_->registry.changed();
    impl_->faces.insert_or_assign(id.value, std::move(face));
    return {};
}

bool BuiltinFontShaper::has_face(FontId id) const { return impl_->faces.contains(id.value); }

std::uint64_t BuiltinFontShaper::face_revision(FontId id) const {
    const auto at = impl_->faces.find(id.value);
    return at == impl_->faces.end() ? 0 : at->second.revision;
}

Result<GlyphBitmap> BuiltinFontShaper::rasterize(const GlyphRasterRequest& request) {
    auto errors = validate(request);
    const auto at = impl_->faces.find(request.font.value);
    if (at == impl_->faces.end())
        errors.push_back(
            {"unknown_font", Severity::error, "/font", "Register this FontId with set_face before rasterizing.", {}});
    if (!errors.empty()) return {std::nullopt, std::move(errors)};
    const auto& info = at->second.info;
    if (request.glyph >= static_cast<std::uint32_t>(info.numGlyphs))
        return {std::nullopt,
                {{"invalid_glyph", Severity::error, "/glyph", "Glyph index is outside the registered face.", {}}}};
    const auto glyph = static_cast<int>(request.glyph);
    const float scale = stbtt_ScaleForMappingEmToPixels(&info, static_cast<float>(request.pixel_size_64) / 64.0f);
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    stbtt_GetGlyphBitmapBoxSubpixel(&info, glyph, scale, scale, 0, 0, &x0, &y0, &x1, &y1);
    const auto width = static_cast<std::int64_t>(x1) - x0, height = static_cast<std::int64_t>(y1) - y0;
    GlyphBitmap bitmap;
    if (width <= 0 || height <= 0 || stbtt_IsGlyphEmpty(&info, glyph)) return {std::move(bitmap), {}};
    if (width > 1024 * 1024 || height > 1024 * 1024 || width * height > 1024 * 1024)
        return {
            std::nullopt,
            {{"glyph_raster_failed", Severity::error, "/glyph", "Glyph outline exceeds the 1 MiB raster bound.", {}}}};
    bitmap.width = static_cast<std::uint32_t>(width);
    bitmap.height = static_cast<std::uint32_t>(height);
    bitmap.left = x0;
    bitmap.top = -y0;
    bitmap.coverage.resize(static_cast<std::size_t>(width * height));
    // stb_truetype's own bitmap functions flatten curves to within 0.35 pixels, which visibly thins
    // small round glyphs; this tolerance keeps coverage close to an exact outline.
    stbtt_vertex* vertices = nullptr;
    const auto count = stbtt_GetGlyphShape(&info, glyph, &vertices);
    stbtt__bitmap target{static_cast<int>(width), static_cast<int>(height), static_cast<int>(width),
                         bitmap.coverage.data()};
    stbtt_Rasterize(&target, curve_flatness, vertices, count, scale, scale, 0, 0, x0, y0, 1, nullptr);
    stbtt_FreeShape(&info, vertices);
    return {std::move(bitmap), {}};
}

std::vector<Diagnostic> BuiltinFontShaper::set_fallback(FontId font, std::vector<FontId> fallbacks) {
    return impl_->registry.set_fallback(font, std::move(fallbacks), [this](FontId id) { return has_face(id); });
}

std::vector<Diagnostic> BuiltinFontShaper::set_family(std::string name, std::vector<FontFamilyFace> faces) {
    return impl_->registry.set_family(std::move(name), std::move(faces), [this](FontId id) { return has_face(id); });
}

std::vector<Diagnostic> BuiltinFontShaper::set_alias(FontId font, std::string name, std::vector<std::string> families) {
    return impl_->registry.set_alias(font, std::move(name), std::move(families), has_face(font));
}

std::optional<FontId> BuiltinFontShaper::find_alias(std::string_view name) const {
    return impl_->registry.find_alias(name);
}

FontBackend BuiltinFontShaper::backend() { return {"stb_truetype", KUMIHIMO_STB_TRUETYPE_VERSION}; }

std::optional<std::uint64_t> BuiltinFontShaper::shaping_revision() const {
    if (!impl_) return std::nullopt;
    return impl_->registry.revision();
}

std::vector<FontId> BuiltinFontShaper::face_stack(const TextStyle& style) const {
    if (!impl_) return {};
    return impl_->registry.face_stack(style);
}

Result<GlyphRun> BuiltinFontShaper::shape(std::string_view utf8, const TextStyle& style,
                                          const TextConstraints& constraints) {
    auto errors = validate_text_input(utf8, style, constraints);
    // An alias selects its faces by weight; every glyph records the concrete face that supplied it.
    const auto selection = impl_->registry.select(style);
    const FontId primary = selection.primary;
    const auto& fallbacks = selection.fallbacks;
    const auto found = impl_->faces.find(primary.value);
    if (found == impl_->faces.end())
        errors.push_back({"unknown_font",
                          Severity::error,
                          "/style/font",
                          "No face or alias is registered for FontId " + std::to_string(style.font.value) +
                              "; call set_face or set_alias.",
                          {}});
    if (!errors.empty()) return {std::nullopt, std::move(errors)};

    // The primary face alone sets line metrics, so they do not depend on which faces a line uses.
    const Face& face = found->second;
    const double size = style.size;
    const double scale = size / face.upem;
    const float line =
        style.line_height.value_or(static_cast<float>((face.ascender - face.descender + face.line_gap) * scale));
    // Half-leading: the ascender-to-descender extent is centered in each line.
    const auto baseline =
        static_cast<float>((line - (face.ascender - face.descender) * scale) / 2 + face.ascender * scale);

    GlyphRun run{style.font, style.size, {}, {}};
    run.metrics.line_height = line;
    run.metrics.baseline = baseline;
    Pens pens(size);
    double widest = 0;
    std::uint32_t lines = 0;
    std::size_t missing = 0;
    std::uint32_t first_missing = 0;
    for (std::size_t start = 0;;) {
        const auto end = utf8.find('\n', start);
        const auto text = utf8.substr(start, (end == std::string_view::npos ? utf8.size() : end) - start);
        const auto glyphs = impl_->shape_line(face, primary, fallbacks, text, style);
        const auto length = static_cast<std::uint32_t>(text.size());
        std::uint32_t consumed = 0;
        std::vector<TextBreak> breaks; // Of `text`, once a line is too wide.
        std::size_t first = 0;
        do {
            auto taken = length - consumed;
            auto last = glyphs.size();
            if (constraints.max_width &&
                exceeds(static_cast<float>(line_width(glyphs, first, last, size)), *constraints.max_width)) {
                // Cluster boundaries are the only split points, as in FontShaper.
                if (breaks.empty()) breaks = text_line_breaks(text);
                std::size_t accepted = first, preferred = first;
                std::uint32_t accepted_end = 0, preferred_end = 0;
                for (auto i = first + 1; i <= glyphs.size(); ++i) {
                    if (i < glyphs.size() && glyphs[i].cluster == glyphs[i - 1].cluster) continue;
                    const auto boundary = (i < glyphs.size() ? glyphs[i].cluster : length) - consumed;
                    const auto opportunity = breaks[consumed + boundary];
                    if (opportunity == TextBreak::prohibited) continue;
                    const bool overflow =
                        exceeds(static_cast<float>(line_width(glyphs, first, i, size)), *constraints.max_width);
                    if (overflow && accepted_end != 0) break;
                    accepted = i;
                    accepted_end = boundary;
                    if (overflow) break; // One indivisible group still makes progress.
                    if (opportunity == TextBreak::allowed) {
                        preferred = i;
                        preferred_end = boundary;
                    }
                }
                last = preferred_end != 0 ? preferred : accepted;
                taken = preferred_end != 0 ? preferred_end : accepted_end;
            }
            const float pen_y = baseline + static_cast<float>(lines) * line;
            pens.clear();
            for (auto i = first; i < last; ++i) {
                const auto& glyph = glyphs[i];
                const auto cluster = static_cast<std::uint32_t>(start + glyph.cluster);
                if (glyph.id == 0 && missing++ == 0) first_missing = cluster;
                run.glyphs.push_back({glyph.id,
                                      cluster,
                                      {static_cast<float>(pens.x() + glyph.offset * (size / glyph.face->upem)), pen_y},
                                      FontId{glyph.font}});
                pens.add(glyph.face, glyph.advance + (i + 1 < last ? glyph.kern : 0));
                pens.add(glyph.extra);
            }
            widest = std::max(widest, pens.x());
            ++lines;
            consumed += taken;
            first = last;
        } while (consumed < length);
        if (end == std::string_view::npos) break;
        start = end + 1;
    }
    run.metrics.size = {static_cast<float>(widest), static_cast<float>(lines) * line};
    run.metrics.lines = lines;
    std::vector<Diagnostic> warnings;
    if (missing > 0)
        warnings.push_back({"missing_glyph",
                            Severity::warning,
                            "/text",
                            std::to_string(missing) + " glyph(s) missing from FontId " +
                                std::to_string(style.font.value) +
                                (fallbacks.empty() ? "" : " and its fallback stack") + ", first at UTF-8 byte " +
                                std::to_string(first_missing) + "; they use glyph 0 (.notdef).",
                            {}});
    return {std::move(run), std::move(warnings)};
}

Result<TextMetrics> BuiltinFontShaper::measure(std::string_view utf8, const TextStyle& style,
                                               const TextConstraints& constraints) {
    // Measurement is derived from shaping so the two can never disagree.
    auto shaped = shape(utf8, style, constraints);
    if (!shaped) return {std::nullopt, std::move(shaped.diagnostics)};
    return {shaped.value->metrics, std::move(shaped.diagnostics)};
}

} // namespace kumihimo
