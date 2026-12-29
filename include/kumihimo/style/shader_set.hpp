#pragma once

#include <kumihimo/style/shader_parameters.hpp>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace kumihimo {

// One artifact of a shader set. With only `fill` it is a procedural fill, with only `shape` a custom shape, with
// both the shaped fill that paints the fill inside the shape, and with only `effect` a layer effect. File names lie
// beside the set's own file.
struct ShaderSetEntry {
    std::string shape;             // The identity CustomShape::shader requests, or empty.
    std::string fill;              // The identity ProceduralFill::shader requests, or empty.
    std::string artifact;          // The SPIR-V file.
    std::string shape_parameters;  // The shape's parameter manifest, present exactly with a shape.
    std::string fill_parameters;   // The fill's parameter manifest, present exactly with a fill.
    std::string effect;            // The identity LayerEffect::shader requests, or empty.
    std::string effect_parameters; // The effect's parameter manifest, present exactly with an effect.
    bool operator==(const ShaderSetEntry&) const = default;
};
// The fills, shapes and effects a host builds together and the shaped fills that combine the first two, as the
// build wrote them (backends own the build function; see kumihimo_add_shader_set for Vulkan).
struct ShaderSet {
    std::vector<ShaderSetEntry> shaders;
    bool operator==(const ShaderSet&) const = default;
};

inline constexpr std::size_t max_serialized_shader_set_bytes = std::size_t(256) << 10;

// Checks that each entry names a shape, a fill or both, or an effect (missing_shader), an effect with neither
// (unsupported_combination), by valid identities (invalid_identifier), no two entries the same ones (duplicate_shader),
// and plain file names for exactly the files it needs (invalid_shader_file).
std::vector<Diagnostic> validate(const ShaderSet&);
// Reads shader set JSON v1.
Result<ShaderSet> load_shader_set(std::string_view json);

// The bytes of a file an entry names, or no value when it cannot be read.
using ShaderFileReader = std::function<std::optional<std::string>(std::string_view file)>;

// An entry's artifact and declarations in memory. A renderer registers it, which checks both against its ABI.
struct CompiledShader {
    std::string shape, fill;             // As in ShaderSetEntry.
    std::vector<std::uint32_t> spirv;    // The artifact's words.
    ShaderParameters shape_declaration;  // Used with a shape.
    ShaderParameters fill_declaration;   // Used with a fill.
    std::string effect;                  // As in ShaderSetEntry.
    ShaderParameters effect_declaration; // Used with an effect.
    bool operator==(const CompiledShader&) const = default;
};
// Reads the files of one entry of a valid set. A file that cannot be read reports missing_shader_file and an artifact
// that is not whole 32-bit words invalid_shader, both at the entry's field; a manifest that does not load reports its
// own diagnostics under that field. Every problem is reported.
Result<CompiledShader> load_compiled_shader(const ShaderSetEntry&, const ShaderFileReader&);
// Adds the shader's declarations to the identity space the shader belongs to, replacing those of the same identity.
void declare_shader(ShaderCatalog&, const CompiledShader&);

} // namespace kumihimo
