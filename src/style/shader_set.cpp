#include <kumihimo/style/shader_set.hpp>
#include "../detail/checks.hpp"
#include "../ui/json_detail.hpp"
#include <algorithm>
#include <set>
#include <tuple>
#include <utility>

namespace kumihimo {
namespace {
using Object = JsonValue::Object;
using Array = JsonValue::Array;
struct Failure {
    Diagnostic diagnostic;
};
[[noreturn]] void fail(std::string code, std::string path, std::string message) {
    throw Failure{{std::move(code), Severity::error, std::move(path), std::move(message), {}}};
}
template<class T> const T& as(const JsonValue& value, const std::string& path) {
    if (const auto* found = std::get_if<T>(&value.value)) return *found;
    fail("schema_type", path, "Use the shader set's JSON type.");
}
const JsonValue& field(const Object& object, std::string_view name, const std::string& path) {
    const auto found = object.find(name);
    if (found == object.end()) fail("missing_field", path + "/" + std::string(name), "Supply this field.");
    return found->second;
}
void only(const Object& object, std::initializer_list<std::string_view> names, const std::string& path) {
    for (const auto& [key, value] : object)
        if (std::find(names.begin(), names.end(), key) == names.end())
            fail("unknown_field", path + "/" + detail::pointer_token(key), "Remove this unknown shader set field.");
}

ShaderSet read(const JsonValue& json) {
    const auto& root = as<Object>(json, "");
    only(root, {"format", "version", "shaders"}, "");
    if (as<std::string>(field(root, "format", ""), "/format") != "kumihimo-shader-set")
        fail("unknown_format", "/format", "Use format kumihimo-shader-set.");
    if (as<double>(field(root, "version", ""), "/version") != 1)
        fail("unsupported_version", "/version", "Use shader set version 1.");
    ShaderSet result;
    const auto& shaders = as<Array>(field(root, "shaders", ""), "/shaders");
    for (std::size_t i = 0; i < shaders.size(); ++i) {
        const auto at = "/shaders/" + std::to_string(i);
        const auto& entry = as<Object>(shaders[i], at);
        only(entry, {"shape", "fill", "artifact", "shape_parameters", "fill_parameters", "effect", "effect_parameters"},
             at);
        const auto text = [&](std::string_view name) {
            const auto found = entry.find(name);
            return found == entry.end() ? std::string() : as<std::string>(found->second, at + "/" + std::string(name));
        };
        (void)field(entry, "artifact", at);
        result.shaders.push_back({text("shape"), text("fill"), text("artifact"), text("shape_parameters"),
                                  text("fill_parameters"), text("effect"), text("effect_parameters")});
    }
    return result;
}

// A name that stays in the set's own directory on every platform.
bool plain_file_name(std::string_view name) {
    return !name.empty() && name != "." && name != ".." && detail::valid_utf8(name) &&
           std::none_of(name.begin(), name.end(),
                        [](unsigned char c) { return c < 0x20 || c == 0x7f || c == '/' || c == '\\' || c == ':'; });
}
} // namespace

std::vector<Diagnostic> validate(const ShaderSet& set) {
    std::vector<Diagnostic> errors;
    detail::Checker check(errors);
    std::set<std::tuple<std::string_view, std::string_view, std::string_view>> identities;
    for (std::size_t i = 0; i < set.shaders.size(); ++i) {
        const auto& entry = set.shaders[i];
        const auto at = "/shaders/" + std::to_string(i);
        const auto identity = [&](const auto& request, const char* name) {
            std::vector<Diagnostic> found;
            detail::Checker checker(found);
            using Request = std::decay_t<decltype(request)>;
            if constexpr (std::is_same_v<Request, CustomShape>)
                checker.custom_shape(request, "");
            else if constexpr (std::is_same_v<Request, LayerEffect>)
                checker.layer_effect(request, "");
            else
                checker.procedural(request, "");
            for (auto& diagnostic : found) {
                diagnostic.path = at + name;
                errors.push_back(std::move(diagnostic));
            }
        };
        if (!entry.shape.empty()) identity(CustomShape{entry.shape}, "/shape");
        if (!entry.fill.empty()) identity(ProceduralFill{entry.fill}, "/fill");
        if (!entry.effect.empty()) identity(LayerEffect{entry.effect}, "/effect");
        if (entry.shape.empty() && entry.fill.empty() && entry.effect.empty())
            check.error("missing_shader", at, "Name the entry's shape, fill or both, or its effect.");
        else if (!entry.effect.empty() && !(entry.shape.empty() && entry.fill.empty()))
            check.error("unsupported_combination", at + "/effect", "List an effect in an entry of its own.");
        else if (!identities.insert({entry.shape, entry.fill, entry.effect}).second)
            check.error("duplicate_shader", at, "List each fill, shape, combination and effect once.");
        if (!plain_file_name(entry.artifact))
            check.error("invalid_shader_file", at + "/artifact", "Name a file beside the shader set.");
        const auto manifest = [&](const std::string& part, const std::string& file, const char* name) {
            if (part.empty() ? !file.empty() : !plain_file_name(file))
                check.error("invalid_shader_file", at + name,
                            part.empty() ? "Remove the manifest of a part this entry does not have."
                                         : "Name this part's parameter manifest beside the shader set.");
        };
        manifest(entry.shape, entry.shape_parameters, "/shape_parameters");
        manifest(entry.fill, entry.fill_parameters, "/fill_parameters");
        manifest(entry.effect, entry.effect_parameters, "/effect_parameters");
    }
    return errors;
}

Result<ShaderSet> load_shader_set(std::string_view source) {
    auto json = detail::parse_json(source, max_serialized_shader_set_bytes, 4096);
    if (!json) return {std::nullopt, std::move(json.diagnostics)};
    std::vector<Diagnostic> errors;
    try {
        auto set = read(json.value->root);
        errors = validate(set);
        if (errors.empty()) return {std::move(set), {}};
    } catch (Failure& failure) {
        errors.push_back(std::move(failure.diagnostic));
    }
    detail::annotate_json(errors, *json.value);
    return {std::nullopt, std::move(errors)};
}

Result<CompiledShader> load_compiled_shader(const ShaderSetEntry& entry, const ShaderFileReader& read_file) {
    std::vector<Diagnostic> errors;
    detail::Checker check(errors);
    CompiledShader result{entry.shape, entry.fill, {}, {}, {}, entry.effect, {}};
    const auto open = [&](const std::string& file, const char* at) {
        auto bytes = read_file ? read_file(file) : std::nullopt;
        if (!bytes) check.error("missing_shader_file", at, "Cannot read " + file + "; build the shader set.");
        return bytes;
    };
    if (const auto bytes = open(entry.artifact, "/artifact")) {
        if (bytes->empty() || bytes->size() % 4)
            check.error("invalid_shader", "/artifact", entry.artifact + " is not a whole number of 32-bit words.");
        // Words are little-endian in the file, whatever the host's order.
        for (std::size_t i = 0; i + 4 <= bytes->size(); i += 4) {
            std::uint32_t word = 0;
            for (std::size_t byte = 0; byte < 4; ++byte)
                word |= std::uint32_t(static_cast<unsigned char>((*bytes)[i + byte])) << (8 * byte);
            result.spirv.push_back(word);
        }
    }
    const auto declare = [&](const std::string& part, const std::string& file, const char* at, ShaderParameters& out) {
        if (part.empty()) return;
        const auto bytes = open(file, at);
        if (!bytes) return;
        auto loaded = load_shader_parameters(*bytes);
        for (auto& diagnostic : loaded.diagnostics) {
            diagnostic.path = at + diagnostic.path;
            errors.push_back(std::move(diagnostic));
        }
        if (loaded) out = std::move(*loaded.value);
    };
    declare(entry.shape, entry.shape_parameters, "/shape_parameters", result.shape_declaration);
    declare(entry.fill, entry.fill_parameters, "/fill_parameters", result.fill_declaration);
    declare(entry.effect, entry.effect_parameters, "/effect_parameters", result.effect_declaration);
    if (!errors.empty()) return {std::nullopt, std::move(errors)};
    return {std::move(result), {}};
}

void declare_shader(ShaderCatalog& catalog, const CompiledShader& shader) {
    if (!shader.effect.empty())
        catalog.effects.insert_or_assign(shader.effect, shader.effect_declaration);
    else if (shader.shape.empty())
        catalog.fills.insert_or_assign(shader.fill, shader.fill_declaration);
    else if (shader.fill.empty())
        catalog.shapes.insert_or_assign(shader.shape, shader.shape_declaration);
    else
        catalog.shaped_fills.insert_or_assign(std::pair(shader.shape, shader.fill),
                                              ShapedFillDeclaration{shader.shape_declaration, shader.fill_declaration});
}

} // namespace kumihimo
