#include <kumihimo/fonts/font_shaper.hpp>
#include "../../src/detail/font_registry.hpp"
#include "../../src/detail/grapheme_breaks.hpp"
#include "../../src/detail/letter_spacing.hpp"
#include <kumihimo/text/text_boundary.hpp>
#include <hb-ot.h>
#include <hb.h>
#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_OUTLINE_H
#include FT_PARAMETER_TAGS_H
#include <algorithm>
#include <array>
#include <climits>
#include <cmath>
#include <cstdint>
#include <iterator>
#include <limits>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>

namespace kumihimo {
namespace {

template<class T, void (*destroy)(T*)> struct HbRelease {
    void operator()(T* object) const { destroy(object); }
};
using HbBlob = std::unique_ptr<hb_blob_t, HbRelease<hb_blob_t, hb_blob_destroy>>;
using HbFace = std::unique_ptr<hb_face_t, HbRelease<hb_face_t, hb_face_destroy>>;
using HbFont = std::unique_ptr<hb_font_t, HbRelease<hb_font_t, hb_font_destroy>>;
using HbBuffer = std::unique_ptr<hb_buffer_t, HbRelease<hb_buffer_t, hb_buffer_destroy>>;

struct FtLibraryRelease {
    void operator()(FT_Library object) const { FT_Done_FreeType(object); }
};
struct FtFaceRelease {
    void operator()(FT_Face object) const { FT_Done_Face(object); }
};
using FtLibrary = std::unique_ptr<FT_LibraryRec_, FtLibraryRelease>;
using FtFace = std::unique_ptr<FT_FaceRec_, FtFaceRelease>;

// Positions stay in font units (font scale = units per em) until converted per glyph,
// so pen advances accumulate exactly.
struct Face {
    HbFace face;
    HbFont font;
    unsigned upem = 0;
    hb_font_extents_t extents{};
    // FreeType borrows the bytes owned by the HarfBuzz blob retained by face/font.
    // Declared last so this face is released before that blob's final reference.
    FtFace raster_face;
    std::uint64_t revision = 0;
};

// One shaped glyph in the font units of its face, with a cluster relative to its line.
struct Shaped {
    const Face* face;
    std::uint32_t font;
    std::uint32_t id;
    std::uint32_t cluster;
    hb_position_t advance;
    hb_position_t x_offset;
    hb_position_t y_offset;
    double extra = 0; // Letter spacing after the glyph, in logical units.
};

std::vector<Diagnostic> invalid_font(std::string message) {
    return {{"invalid_font", Severity::error, "/font", std::move(message), {}}};
}

bool has_table(hb_face_t* face, hb_tag_t tag) {
    HbBlob table(hb_face_reference_table(face, tag));
    return hb_blob_get_length(table.get()) > 0;
}

using Range = std::pair<std::uint32_t, std::uint32_t>;

// Byte ranges of a line, in logical order, whose clusters contain glyph 0: one for each cluster, or
// `joined` with those beside it. A shaped cluster that begins inside a grapheme cluster counts with the
// one before it, so a range never divides what one face has to draw. Clusters are monotone in one shaped
// segment, so each range is one contiguous span of glyphs.
std::vector<Range> missing_ranges(const std::vector<Shaped>& glyphs, std::string_view text, bool joined) {
    if (std::ranges::none_of(glyphs, [](const Shaped& glyph) { return glyph.id == 0; })) return {};
    const auto length = static_cast<std::uint32_t>(text.size());
    std::vector<std::pair<std::uint32_t, bool>> clusters;
    for (const auto& glyph : glyphs) {
        if (clusters.empty() || clusters.back().first != glyph.cluster) clusters.push_back({glyph.cluster, false});
        clusters.back().second = clusters.back().second || glyph.id == 0;
    }
    std::sort(clusters.begin(), clusters.end());
    std::size_t kept = 0, read = 0, begun = 0; // `begun`: the start of the last grapheme cluster read.
    detail::GraphemeBreaks breaks;
    for (const auto& cluster : clusters) {
        while (read <= cluster.first && read < text.size()) {
            const auto at = read;
            if (breaks.begins(detail::grapheme_properties_of(detail::decode_scalar(text, read)))) begun = at;
        }
        if (kept && begun != cluster.first)
            clusters[kept - 1].second = clusters[kept - 1].second || cluster.second;
        else
            clusters[kept++] = cluster;
    }
    clusters.resize(kept);
    std::vector<Range> ranges;
    for (std::size_t i = 0; i < clusters.size(); ++i) {
        if (!clusters[i].second) continue;
        const auto end = i + 1 < clusters.size() ? clusters[i + 1].first : length;
        if (joined && !ranges.empty() && ranges.back().second == clusters[i].first)
            ranges.back().second = end;
        else
            ranges.push_back({clusters[i].first, end});
    }
    return ranges;
}

double advance_width(const std::vector<Shaped>& glyphs, double size) {
    std::vector<std::pair<const Face*, std::int64_t>> advances;
    for (const auto& glyph : glyphs) {
        auto at = std::find_if(advances.begin(), advances.end(),
                               [&](const auto& entry) { return entry.first == glyph.face; });
        if (at == advances.end()) at = advances.insert(advances.end(), {glyph.face, 0});
        at->second += glyph.advance;
    }
    double width = 0;
    for (const auto& [face, units] : advances) width += units * (size / face->upem);
    for (const auto& glyph : glyphs) width += glyph.extra;
    return width;
}

} // namespace

struct FontShaper::Impl {
    FtLibrary library; // Outlives every raster face (reverse member destruction order).
    std::unordered_map<std::uint32_t, Face> faces;
    detail::FontRegistry registry;
    HbBuffer buffer{hb_buffer_create()};
    // A fixed language keeps shaping independent of the process locale.
    hb_language_t language = hb_language_from_string("und", -1);
    std::uint64_t next_revision = 1;

    Impl() {
        FT_Library initialized = nullptr;
        const auto error = FT_Init_FreeType(&initialized);
        if (error) throw std::runtime_error("FT_Init_FreeType failed: " + std::to_string(error));
        library.reset(initialized);
        FT_Int major = 0, minor = 0, patch = 0;
        FT_Library_Version(library.get(), &major, &minor, &patch);
        if (major != 2 || minor != 13 || patch != 3)
            throw std::runtime_error("FontShaper requires FreeType runtime 2.13.3 for its raster profile.");
    }

    // Shapes line[begin, end) with the rest of the line as context and appends its glyphs; an
    // invalid direction is guessed from the text. `apart` keeps letters from joining into optional
    // ligatures. Returns false when the buffer cannot hold it.
    bool shape_segment(const Face& face, FontId font, std::string_view line, std::uint32_t begin, std::uint32_t end,
                       hb_direction_t direction, bool apart, std::vector<Shaped>& out) {
        hb_buffer_t* segment = buffer.get();
        hb_buffer_clear_contents(segment);
        if (line.size() > INT_MAX) return false;
        hb_buffer_add_utf8(segment, line.data(), static_cast<int>(line.size()), begin, static_cast<int>(end - begin));
        if (!hb_buffer_allocation_successful(segment)) return false;
        hb_buffer_set_direction(segment, direction);
        hb_buffer_set_language(segment, language);
        hb_buffer_guess_segment_properties(segment);
        static constexpr std::array<hb_feature_t, 3> separate{{
            {HB_TAG('l', 'i', 'g', 'a'), 0, HB_FEATURE_GLOBAL_START, HB_FEATURE_GLOBAL_END},
            {HB_TAG('c', 'l', 'i', 'g'), 0, HB_FEATURE_GLOBAL_START, HB_FEATURE_GLOBAL_END},
            {HB_TAG('c', 'a', 'l', 't'), 0, HB_FEATURE_GLOBAL_START, HB_FEATURE_GLOBAL_END},
        }};
        hb_shape(face.font.get(), segment, apart ? separate.data() : nullptr,
                 apart ? static_cast<unsigned>(separate.size()) : 0);
        unsigned count = 0;
        const auto* infos = hb_buffer_get_glyph_infos(segment, &count);
        const auto* positions = hb_buffer_get_glyph_positions(segment, nullptr);
        for (unsigned i = 0; i < count; ++i)
            out.push_back({&face, font.value, infos[i].codepoint, infos[i].cluster, positions[i].x_advance,
                           positions[i].x_offset, positions[i].y_offset});
        return true;
    }

    bool shape_line(const Face& face, FontId font, const std::vector<FontId>& stack, std::string_view text,
                    const TextStyle& style, std::vector<Shaped>& glyphs, hb_direction_t& direction) {
        if (!shape_faces(face, font, stack, text, style.letter_spacing != 0, glyphs, direction)) return false;
        detail::space_letters(glyphs, text, style.letter_spacing, [&style](const Shaped& glyph) {
            return glyph.advance * (static_cast<double>(style.size) / glyph.face->upem);
        });
        return true;
    }

    bool shape_faces(const Face& face, FontId font, const std::vector<FontId>& stack, std::string_view text, bool apart,
                     std::vector<Shaped>& glyphs, hb_direction_t& direction) {
        glyphs.clear();
        direction = HB_DIRECTION_LTR;
        const auto length = static_cast<std::uint32_t>(text.size());
        if (length == 0) return true;
        if (!shape_segment(face, font, text, 0, length, HB_DIRECTION_INVALID, apart, glyphs)) return false;
        direction = hb_buffer_get_direction(buffer.get());
        const auto replace = [&](const Face& with, FontId id, const Range& range) {
            std::vector<Shaped> replacement;
            if (!shape_segment(with, id, text, range.first, range.second, direction, apart, replacement)) return false;
            const auto inside = [&range](const Shaped& glyph) {
                return glyph.cluster >= range.first && glyph.cluster < range.second;
            };
            const auto first = std::find_if(glyphs.begin(), glyphs.end(), inside);
            const auto at = glyphs.erase(first, std::find_if_not(first, glyphs.end(), inside));
            glyphs.insert(at, replacement.begin(), replacement.end());
            return true;
        };
        for (const auto fallback : stack)
            for (const auto& range : missing_ranges(glyphs, text, true))
                if (!replace(faces.at(fallback.value), fallback, range)) return false;
        if (stack.empty()) return true;
        // No face maps all of these clusters. The first that maps the first scalar draws the cluster, so a
        // mark that is missing everywhere does not take its letter with it.
        for (const auto& range : missing_ranges(glyphs, text, false)) {
            std::size_t at = range.first;
            const auto scalar = detail::decode_scalar(text, at);
            for (std::size_t i = 0; i < stack.size(); ++i) { // The last face drew it already.
                const auto id = i ? stack[i - 1] : font;
                const Face& candidate = i ? faces.at(id.value) : face;
                hb_codepoint_t glyph = 0;
                if (!hb_font_get_nominal_glyph(candidate.font.get(), scalar, &glyph)) continue;
                if (!replace(candidate, id, range)) return false;
                break;
            }
        }
        return true;
    }
};

FontShaper::FontShaper() : impl_(std::make_unique<Impl>()) {}
FontShaper::~FontShaper() = default;
FontShaper::FontShaper(FontShaper&&) noexcept = default;
FontShaper& FontShaper::operator=(FontShaper&&) noexcept = default;

std::vector<Diagnostic> FontShaper::set_face(FontId id, std::vector<std::byte> data, std::uint32_t face_index) {
    if (impl_->registry.is_alias(id)) return {detail::FontRegistry::alias_conflict()};
    if (data.empty()) return invalid_font("Font data is empty.");
    if (data.size() > UINT_MAX) return invalid_font("Font data exceeds 4 GiB.");
    if (data.size() > LONG_MAX) return invalid_font("Font data exceeds FreeType's memory-face size limit.");
    // The blob owns the bytes; HarfBuzz releases them with the last face reference.
    auto* bytes = new std::vector<std::byte>(std::move(data));
    HbBlob blob(hb_blob_create(reinterpret_cast<const char*>(bytes->data()), static_cast<unsigned>(bytes->size()),
                               HB_MEMORY_MODE_READONLY, bytes,
                               [](void* owned) { delete static_cast<std::vector<std::byte>*>(owned); }));
    const auto count = hb_face_count(blob.get());
    if (count == 0) return invalid_font("Data is not a TTF, OTF, TTC, or OTC font.");
    if (face_index >= count)
        return invalid_font("Face index " + std::to_string(face_index) + " is out of range; the data has " +
                            std::to_string(count) + " face(s).");

    Face face{HbFace(hb_face_create(blob.get(), face_index)), {}, 0, {}, {}, 0};
    if (!has_table(face.face.get(), HB_TAG('h', 'e', 'a', 'd')) || hb_face_get_glyph_count(face.face.get()) == 0)
        return invalid_font("The face has no head table or no glyphs.");
    face.upem = hb_face_get_upem(face.face.get());
    face.font.reset(hb_font_create(face.face.get()));
    hb_ot_font_set_funcs(face.font.get());
    hb_font_set_scale(face.font.get(), static_cast<int>(face.upem), static_cast<int>(face.upem));
    hb_font_get_h_extents(face.font.get(), &face.extents);
    if (face.extents.ascender - face.extents.descender <= 0)
        return invalid_font("The face has no positive ascender-to-descender extent.");
    FT_Face raster_face = nullptr;
    const auto error =
        FT_New_Memory_Face(impl_->library.get(), reinterpret_cast<const FT_Byte*>(bytes->data()),
                           static_cast<FT_Long>(bytes->size()), static_cast<FT_Long>(face_index), &raster_face);
    if (error) return invalid_font("FreeType rejected this face (error " + std::to_string(error) + ").");
    face.raster_face.reset(raster_face);
    if (!FT_IS_SCALABLE(raster_face) || raster_face->units_per_EM != face.upem ||
        raster_face->num_glyphs != static_cast<FT_Long>(hb_face_get_glyph_count(face.face.get())))
        return invalid_font(
            "A scalable outline face with matching shaping/raster glyph indices and units per em is required.");
    // Per-face policy overrides FREETYPE_PROPERTIES without changing process state.
    // CFF stem darkening can otherwise change grayscale pixels even with hinting off.
    FT_Bool stem_darkening = false;
    FT_Parameter parameter{FT_PARAM_TAG_STEM_DARKENING, &stem_darkening};
    if (FT_Face_Properties(raster_face, 1, &parameter))
        return invalid_font("FreeType could not disable stem darkening for this face.");
    if (impl_->next_revision == std::numeric_limits<std::uint64_t>::max())
        return invalid_font("Font face revision space is exhausted; create a new text service.");
    face.revision = impl_->next_revision++;
    impl_->registry.changed();
    hb_face_make_immutable(face.face.get());
    hb_font_make_immutable(face.font.get());
    const auto [at, inserted] = impl_->faces.try_emplace(id.value, std::move(face));
    // Retain the old blob until its FreeType face is destroyed. Memberwise assignment
    // would release the old HarfBuzz references before releasing the borrowing FT face.
    if (!inserted) std::swap(at->second, face);
    return {};
}

bool FontShaper::has_face(FontId id) const { return impl_->faces.contains(id.value); }

std::uint64_t FontShaper::face_revision(FontId id) const {
    const auto at = impl_->faces.find(id.value);
    return at == impl_->faces.end() ? 0 : at->second.revision;
}

Result<GlyphBitmap> FontShaper::rasterize(const GlyphRasterRequest& request) {
    auto errors = validate(request);
    const auto at = impl_->faces.find(request.font.value);
    if (at == impl_->faces.end())
        errors.push_back(
            {"unknown_font", Severity::error, "/font", "Register this FontId with set_face before rasterizing.", {}});
    if (!errors.empty()) return {std::nullopt, std::move(errors)};
    const auto face = at->second.raster_face.get();
    if (request.glyph >= static_cast<std::uint32_t>(face->num_glyphs))
        return {std::nullopt,
                {{"invalid_glyph", Severity::error, "/glyph", "Glyph index is outside the registered face.", {}}}};
    const auto failed = [](std::string message, std::string path = "/glyph") -> Result<GlyphBitmap> {
        return {std::nullopt, {{"glyph_raster_failed", Severity::error, std::move(path), std::move(message), {}}}};
    };
    // 72 dpi makes the 26.6 point size equal the requested 26.6 physical pixel size.
    auto error = FT_Set_Char_Size(face, 0, static_cast<FT_F26Dot6>(request.pixel_size_64), 72, 72);
    if (error) return failed("FT_Set_Char_Size failed: " + std::to_string(error), "/pixel_size_64");
    error = FT_Load_Glyph(face, request.glyph, FT_LOAD_NO_HINTING | FT_LOAD_NO_AUTOHINT | FT_LOAD_NO_BITMAP);
    if (error) return failed("FT_Load_Glyph failed: " + std::to_string(error));
    const auto slot = face->glyph;
    if (slot->format != FT_GLYPH_FORMAT_OUTLINE) return failed("Only scalable outline glyphs are supported.");
    // Bound the prospective bitmap before FreeType allocates it. A control box encloses
    // the outline, so the actual raster cannot exceed this area.
    FT_BBox box{};
    FT_Outline_Get_CBox(&slot->outline, &box);
    const auto width = std::ceil(box.xMax / 64.0) - std::floor(box.xMin / 64.0);
    const auto height = std::ceil(box.yMax / 64.0) - std::floor(box.yMin / 64.0);
    if (width < 0 || height < 0 || width > 1024 * 1024 || height > 1024 * 1024 || width * height > 1024 * 1024)
        return failed("Glyph outline exceeds the 1 MiB raster bound.");
    error = FT_Render_Glyph(slot, FT_RENDER_MODE_NORMAL);
    if (error) return failed("FT_Render_Glyph failed: " + std::to_string(error));
    const auto& source = slot->bitmap;
    GlyphBitmap bitmap;
    bitmap.left = slot->bitmap_left;
    bitmap.top = slot->bitmap_top;
    if (source.width == 0 || source.rows == 0) return {std::move(bitmap), {}};
    if (source.pixel_mode != FT_PIXEL_MODE_GRAY || source.num_grays != 256 || !source.buffer ||
        std::abs(static_cast<std::int64_t>(source.pitch)) < source.width ||
        static_cast<std::uint64_t>(source.width) * source.rows > 1024 * 1024)
        return failed("FreeType did not produce bounded 8-bit grayscale coverage.");
    bitmap.width = source.width;
    bitmap.height = source.rows;
    bitmap.coverage.resize(static_cast<std::size_t>(bitmap.width) * bitmap.height);
    for (std::uint32_t row = 0; row < bitmap.height; ++row) {
        // Pitch is the signed offset to the next lower scanline; copy without padding.
        const auto* pixels = source.buffer + static_cast<std::ptrdiff_t>(row) * source.pitch;
        std::copy_n(pixels, bitmap.width, bitmap.coverage.data() + static_cast<std::size_t>(row) * bitmap.width);
    }
    return {std::move(bitmap), {}};
}

std::vector<Diagnostic> FontShaper::set_fallback(FontId font, std::vector<FontId> fallbacks) {
    return impl_->registry.set_fallback(font, std::move(fallbacks), [this](FontId id) { return has_face(id); });
}

std::vector<Diagnostic> FontShaper::set_family(std::string name, std::vector<FontFamilyFace> faces) {
    return impl_->registry.set_family(std::move(name), std::move(faces), [this](FontId id) { return has_face(id); });
}

std::vector<Diagnostic> FontShaper::set_alias(FontId font, std::string name, std::vector<std::string> families) {
    return impl_->registry.set_alias(font, std::move(name), std::move(families), has_face(font));
}

std::optional<FontId> FontShaper::find_alias(std::string_view name) const { return impl_->registry.find_alias(name); }

FontBackend FontShaper::backend() {
    FT_Library library = nullptr;
    if (const auto error = FT_Init_FreeType(&library))
        throw std::runtime_error("FT_Init_FreeType failed: " + std::to_string(error));
    FT_Int major = 0, minor = 0, patch = 0;
    FT_Library_Version(library, &major, &minor, &patch);
    FT_Done_FreeType(library);
    return {"harfbuzz+freetype", std::string(hb_version_string()) + "+" + std::to_string(major) + "." +
                                     std::to_string(minor) + "." + std::to_string(patch)};
}

std::optional<std::uint64_t> FontShaper::shaping_revision() const {
    if (!impl_) return std::nullopt;
    return impl_->registry.revision();
}

std::vector<FontId> FontShaper::face_stack(const TextStyle& style) const {
    if (!impl_) return {};
    return impl_->registry.face_stack(style);
}

Result<GlyphRun> FontShaper::shape(std::string_view utf8, const TextStyle& style, const TextConstraints& constraints) {
    auto errors = validate_text_input(utf8, style, constraints);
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

    // Faces/families cannot be removed. Alias selection changes neither face revisions
    // nor raster identities; every glyph records the concrete face that supplied it.
    // The primary face alone sets line metrics, so they do not depend on which faces a line uses.
    const Face& face = found->second;
    const double size = style.size;
    const double scale = size / face.upem;
    const auto& extents = face.extents;
    const float line = style.line_height.value_or(
        static_cast<float>((extents.ascender - extents.descender + extents.line_gap) * scale));
    // Half-leading: the ascender-to-descender extent is centered in each line.
    const auto baseline =
        static_cast<float>((line - (extents.ascender - extents.descender) * scale) / 2 + extents.ascender * scale);

    GlyphRun run{style.font, style.size, {}, {}};
    run.metrics.line_height = line;
    run.metrics.baseline = baseline;
    const auto too_long = [] {
        return Result<GlyphRun>{
            std::nullopt,
            {{"text_too_long", Severity::error, "/text", "A line is too long for the shaping buffer.", {}}}};
    };
    std::vector<Shaped> glyphs;
    std::vector<std::pair<const Face*, std::int64_t>> pens;
    double widest = 0;
    std::uint32_t lines = 0;
    std::size_t missing = 0;
    std::uint32_t first_missing = 0;
    for (std::size_t start = 0;;) {
        const auto end = utf8.find('\n', start);
        const auto text = utf8.substr(start, (end == std::string_view::npos ? utf8.size() : end) - start);
        if (text.size() > INT_MAX) return too_long();
        const auto length = static_cast<std::uint32_t>(text.size());
        std::uint32_t consumed = 0;
        std::vector<TextBreak> breaks; // Of `text`, once a line is too wide.
        do {
            const auto remaining = text.substr(consumed);
            hb_direction_t direction;
            if (!impl_->shape_line(face, primary, fallbacks, remaining, style, glyphs, direction)) return too_long();
            if (constraints.max_width && direction != HB_DIRECTION_LTR)
                return {std::nullopt,
                        {{"unsupported_wrapping_direction",
                          Severity::error,
                          "/text",
                          "Width-constrained wrapping currently requires left-to-right text.",
                          {}}}};
            auto taken = static_cast<std::uint32_t>(remaining.size());
            if (constraints.max_width &&
                exceeds(static_cast<float>(advance_width(glyphs, size)), *constraints.max_width)) {
                // Only shaped cluster boundaries can split a line. Shape each candidate as its
                // own line so kerning/ligatures never include text beyond a selected break.
                std::vector<std::uint32_t> boundaries;
                for (const auto& glyph : glyphs)
                    if (glyph.cluster > 0 && (boundaries.empty() || boundaries.back() != glyph.cluster))
                        boundaries.push_back(glyph.cluster);
                boundaries.push_back(taken);
                if (breaks.empty()) breaks = text_line_breaks(text);
                std::vector<Shaped> accepted;
                std::vector<Shaped> preferred;
                std::uint32_t preferred_end = 0;
                for (const auto boundary : boundaries) {
                    const auto opportunity = breaks[consumed + boundary];
                    if (opportunity == TextBreak::prohibited) continue;
                    std::vector<Shaped> candidate;
                    if (!impl_->shape_line(face, primary, fallbacks, remaining.substr(0, boundary), style, candidate,
                                           direction))
                        return too_long();
                    const bool overflow =
                        exceeds(static_cast<float>(advance_width(candidate, size)), *constraints.max_width);
                    if (overflow && !accepted.empty()) break;
                    taken = boundary;
                    accepted = std::move(candidate);
                    if (overflow) break; // One indivisible group still makes progress.
                    if (opportunity == TextBreak::allowed) {
                        preferred_end = boundary;
                        preferred = accepted;
                    }
                }
                if (preferred_end != 0) {
                    taken = preferred_end;
                    glyphs = std::move(preferred);
                } else {
                    glyphs = std::move(accepted);
                }
            }
            const float pen_y = baseline + static_cast<float>(lines) * line;
            // Pens accumulate per face in font units and are scaled per glyph, so measurement
            // involves no accumulated rounding even when a line mixes faces.
            pens.clear();
            double spaced = 0;
            const auto pen_x = [&pens, &spaced, size](const Face* current, std::int64_t offset) {
                double x = spaced;
                for (const auto& [owner, units] : pens)
                    x += static_cast<double>(units + (owner == current ? offset : 0)) * (size / owner->upem);
                return x;
            };
            for (const auto& glyph : glyphs) {
                auto pen = std::find_if(pens.begin(), pens.end(),
                                        [&](const auto& entry) { return entry.first == glyph.face; });
                if (pen == pens.end()) pen = pens.insert(pens.end(), {glyph.face, 0});
                const auto cluster = static_cast<std::uint32_t>(start + consumed + glyph.cluster);
                if (glyph.id == 0 && missing++ == 0) first_missing = cluster;
                run.glyphs.push_back({glyph.id,
                                      cluster,
                                      {static_cast<float>(pen_x(glyph.face, glyph.x_offset)),
                                       pen_y - static_cast<float>(glyph.y_offset * (size / glyph.face->upem))},
                                      FontId{glyph.font}});
                pen->second += glyph.advance;
                spaced += glyph.extra;
            }
            widest = std::max(widest, pen_x(nullptr, 0));
            ++lines;
            consumed += taken;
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

Result<TextMetrics> FontShaper::measure(std::string_view utf8, const TextStyle& style,
                                        const TextConstraints& constraints) {
    // Measurement is derived from shaping so the two can never disagree.
    auto shaped = shape(utf8, style, constraints);
    if (!shaped) return {std::nullopt, std::move(shaped.diagnostics)};
    return {shaped.value->metrics, std::move(shaped.diagnostics)};
}

} // namespace kumihimo
