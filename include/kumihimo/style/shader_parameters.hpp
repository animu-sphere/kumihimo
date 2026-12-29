#pragma once

#include <kumihimo/style/custom_shape.hpp>
#include <kumihimo/style/layer_effect.hpp>
#include <kumihimo/style/procedural_fill.hpp>
#include <kumihimo/ui/document.hpp>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace kumihimo {

class StyleView;

// Shader ABI profiles whose shaders declare typed parameters: procedural fills without textures
// (fill-v1), custom shapes (sdf-v1), procedural fills that sample host images (fill-texture-v1) and layer effects
// (effect-v1).
enum class ShaderProfile : std::uint8_t { fill_v1, sdf_v1, fill_texture_v1, effect_v1 };

// Suggested inclusive interval and optional positive increment for a number editor.
struct ShaderParameterRange {
    float min = 0;
    float max = 1;
    std::optional<float> step = std::nullopt;
    bool operator==(const ShaderParameterRange&) const = default;
};

// Authoring hints. Hosts can use a default when creating or resetting an explicit value.
// A range guides editing without constraining the values a shader can receive.
struct ShaderParameterEditorMetadata {
    std::optional<std::string> label = std::nullopt;
    std::optional<std::string> description = std::nullopt;
    std::optional<std::string> group = std::nullopt;
    std::optional<ProceduralValue> default_value = std::nullopt;
    std::optional<ShaderParameterRange> range = std::nullopt;
    bool operator==(const ShaderParameterEditorMetadata&) const = default;
};

// One declared parameter in slot order, with optional editor metadata.
struct ShaderParameter {
    std::string name; // An ASCII identifier: a letter or '_', then letters, digits or '_'.
    ProceduralValueKind kind = ProceduralValueKind::number;
    std::optional<ShaderParameterEditorMetadata> editor = std::nullopt;
    bool operator==(const ShaderParameter&) const = default;
};

// A shader's parameters in slot order, reflected from its source at build time (backends own
// compilation and reflection). Requests supply exactly these values by slot or by field name.
struct ShaderParameters {
    ShaderProfile profile = ShaderProfile::fill_v1;
    std::vector<ShaderParameter> parameters;
    // SHA-256 of the compiled artifact the declaration was reflected from, as 64 lowercase hexadecimal
    // digits (see shader_artifact_sha256). Build-generated manifests record it; absent, nothing is checked.
    std::optional<std::string> artifact_sha256 = std::nullopt;
    bool operator==(const ShaderParameters&) const = default;
};

inline constexpr std::size_t max_shader_parameter_name_bytes = 64;
// Texture parameters of a fill-texture-v1 declaration: at least one, at most this many. Three keeps each
// texture in its own descriptor set within the four that every Vulkan device can bind.
inline constexpr std::size_t max_shader_textures = 3;
inline constexpr std::size_t max_shader_parameter_editor_text_bytes = 128;
inline constexpr std::size_t max_shader_parameter_editor_description_bytes = 512;
inline constexpr std::size_t max_serialized_shader_parameters_bytes = std::size_t(64) << 10;

// Checks the profile and kind enums, at most 16 parameters and unique identifier names. Texture
// parameters appear only in fill-texture-v1 (texture_profile), which declares 1-3 (texture_limit).
// Editor metadata is checked against the field's kind and its declared interval, and an artifact digest
// must be 64 lowercase hexadecimal digits (invalid_digest).
std::vector<Diagnostic> validate(const ShaderParameters&);
// Shader parameter manifest JSON v1 declares the profile and ordered name/kind pairs.
// v2 adds an optional "editor" object per pair; v3 adds an optional root "artifact" object holding the
// compiled artifact's "sha256".
Result<ShaderParameters> load_shader_parameters(std::string_view json);
// Canonical manifest: v3 with an artifact digest, otherwise v2 with editor metadata and v1 without.
Result<std::string> save_shader_parameters(const ShaderParameters&);
// SHA-256 of SPIR-V words in their little-endian file encoding: the digest of a .spv file's bytes.
std::string shader_artifact_sha256(std::span<const std::uint32_t> words);
// Empty when the declaration records no artifact digest or records this artifact's; otherwise
// shader_artifact_mismatch at /artifact/sha256, because the manifest was written for another build.
std::vector<Diagnostic> verify_shader_artifact(const ShaderParameters&, std::span<const std::uint32_t> words);
// Applies a JSON object of editor metadata keyed by declared field name to a copy of a declaration.
// New metadata replaces existing metadata for those fields. Diagnostics point into the supplied JSON.
Result<ShaderParameters> apply_shader_parameter_editor_metadata(const ShaderParameters&, std::string_view json);
// The parameter's slot index, or no value when the declaration has no parameter of that name.
std::optional<std::size_t> find_parameter(const ShaderParameters&, std::string_view name);

// Checks a request's values against the declaration a backend binds them with: named values supply every declared
// parameter with its kind and no other name, and positional values exactly the declared kinds in order. A fill
// reports procedural_parameter_mismatch, a shape shape_parameter_mismatch and an effect effect_parameter_mismatch, at
// `path` (the request's parameters) followed by the name or index, or at `path` itself for a positional count. Request
// validation is separate.
std::vector<Diagnostic> check_shader_values(const ProceduralFill&, const ShaderParameters&, const std::string& path);
std::vector<Diagnostic> check_shader_values(const CustomShape&, const ShaderParameters&, const std::string& path);
std::vector<Diagnostic> check_shader_values(const LayerEffect&, const ShaderParameters&, const std::string& path);

// A shaped fill's two declarations, as its artifact was reflected: the shape's (sdf-v1) and the fill's.
struct ShapedFillDeclaration {
    ShaderParameters shape;
    ShaderParameters fill{};
    bool operator==(const ShapedFillDeclaration&) const = default;
};

// The declarations of the shaders a host registers, by logical identity, in the identity spaces a backend keeps:
// procedural fills (fill-v1 or fill-texture-v1), custom shapes (sdf-v1), shaped fills keyed by (shape, fill) and layer
// effects (effect-v1).
struct ShaderCatalog {
    std::map<std::string, ShaderParameters, std::less<>> fills;
    std::map<std::string, ShaderParameters, std::less<>> shapes;
    std::map<std::pair<std::string, std::string>, ShapedFillDeclaration, std::less<>> shaped_fills;
    std::map<std::string, ShaderParameters, std::less<>> effects;
    bool operator==(const ShaderCatalog&) const = default;
};

// Checks the shader requests of resolved styles against the catalog, selecting declarations as a backend selects
// artifacts: a style that requests a shape and a fill whose pair is declared checks both against the pair, and
// otherwise each request against its own space. A request whose shader the catalog lacks is not checked, since a
// backend without it paints the declared fallback. Paths are /nodes/<index>/background_procedural,
// /nodes/<index>/background_custom_shape or /nodes/<index>/effect, then /parameters/...; a declaration of the
// wrong profile reports the request's mismatch code at its /shader.
std::vector<Diagnostic> check_shaders(const ShaderCatalog&, StyleView);

} // namespace kumihimo
