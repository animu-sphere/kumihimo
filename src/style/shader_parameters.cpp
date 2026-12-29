#include <kumihimo/style/shader_parameters.hpp>
#include <kumihimo/style/resolved_style.hpp>
#include "../detail/checks.hpp"
#include "../detail/sha256.hpp"
#include "../ui/json_detail.hpp"
#include <algorithm>
#include <array>
#include <limits>
#include <set>

namespace kumihimo {
namespace {
using Object = JsonValue::Object;
using Array = JsonValue::Array;
constexpr std::array<std::string_view, 4> profiles{"fill-v1", "sdf-v1", "fill-texture-v1", "effect-v1"};
constexpr std::array<std::string_view, 4> kinds{"number", "point", "color", "texture"};
struct Failure {
    std::vector<Diagnostic> diagnostics;
};

[[noreturn]] void fail(std::string code, std::string path, std::string message) {
    throw Failure{{{std::move(code), Severity::error, std::move(path), std::move(message), {}}}};
}
template<class T> const T& as(const JsonValue& value, const std::string& path) {
    if (const auto* found = std::get_if<T>(&value.value)) return *found;
    fail("schema_type", path, "Use the declared shader parameter JSON type.");
}
const Object& object(const JsonValue& value, const std::string& path, std::initializer_list<std::string_view> required,
                     std::initializer_list<std::string_view> optional = {}) {
    const auto& result = as<Object>(value, path);
    for (const auto& [key, child] : result) {
        (void)child;
        if (std::find(required.begin(), required.end(), key) == required.end() &&
            std::find(optional.begin(), optional.end(), key) == optional.end())
            fail("unknown_field", path + "/" + detail::pointer_token(key), "Remove this unknown manifest field.");
    }
    for (const auto field : required)
        if (!result.contains(field)) fail("missing_field", path + "/" + std::string(field), "Supply this field.");
    return result;
}
template<class E, std::size_t N>
E choice(const JsonValue& value, const std::string& path, const std::array<std::string_view, N>& names) {
    const auto& text = as<std::string>(value, path);
    for (std::size_t i = 0; i < names.size(); ++i)
        if (text == names[i]) return static_cast<E>(i);
    fail("unknown_value", path, "Use a declared manifest enumeration name.");
}

float number(const JsonValue& value, const std::string& path) {
    const auto real = as<double>(value, path);
    constexpr double limit = std::numeric_limits<float>::max();
    if (real < -limit || real > limit) fail("out_of_range", path, "Use a finite 32-bit floating-point number.");
    return static_cast<float>(real);
}

ProceduralValue read_default(const JsonValue& value, ProceduralValueKind kind, const std::string& path) {
    switch (kind) {
        case ProceduralValueKind::number:
            return number(value, path);
        case ProceduralValueKind::point: {
            const auto& point = object(value, path, {"x", "y"});
            return Point{number(point.at("x"), path + "/x"), number(point.at("y"), path + "/y")};
        }
        case ProceduralValueKind::color: {
            const auto& color = object(value, path, {"r", "g", "b", "a"});
            return Color{number(color.at("r"), path + "/r"), number(color.at("g"), path + "/g"),
                         number(color.at("b"), path + "/b"), number(color.at("a"), path + "/a")};
        }
        case ProceduralValueKind::texture:
            fail("unsupported_default", path, "Choose a texture from the host's images.");
    }
    fail("unknown_value", path, "Use a declared parameter kind.");
}

ShaderParameterEditorMetadata read_editor(const JsonValue& value, ProceduralValueKind kind, const std::string& path) {
    const auto& data = object(value, path, {}, {"label", "description", "group", "default", "range"});
    ShaderParameterEditorMetadata result;
    if (const auto it = data.find("label"); it != data.end())
        result.label = as<std::string>(it->second, path + "/label");
    if (const auto it = data.find("description"); it != data.end())
        result.description = as<std::string>(it->second, path + "/description");
    if (const auto it = data.find("group"); it != data.end())
        result.group = as<std::string>(it->second, path + "/group");
    if (const auto it = data.find("default"); it != data.end())
        result.default_value = read_default(it->second, kind, path + "/default");
    if (const auto it = data.find("range"); it != data.end()) {
        const auto at = path + "/range";
        const auto& range = object(it->second, at, {"min", "max"}, {"step"});
        result.range = ShaderParameterRange{number(range.at("min"), at + "/min"), number(range.at("max"), at + "/max")};
        if (const auto step = range.find("step"); step != range.end())
            result.range->step = number(step->second, at + "/step");
    }
    return result;
}

void validate_editor(const ShaderParameterEditorMetadata& editor, ProceduralValueKind kind, const std::string& path,
                     detail::Checker& check) {
    const auto text = [&](const std::optional<std::string>& value, const std::string& at, std::size_t limit,
                          bool multiline = false) {
        if (!value) return;
        if (!detail::valid_utf8(*value))
            check.error("invalid_utf8", at, "Use valid UTF-8 for editor text.");
        else if (value->empty() || value->size() > limit ||
                 std::any_of(value->begin(), value->end(), [multiline](unsigned char c) {
                     return (c < 0x20 || c == 0x7f) && !(multiline && (c == '\n' || c == '\r' || c == '\t'));
                 }))
            check.error("invalid_editor_text", at, "Use 1-" + std::to_string(limit) + " bytes of editor text.");
    };
    text(editor.label, path + "/label", max_shader_parameter_editor_text_bytes);
    text(editor.group, path + "/group", max_shader_parameter_editor_text_bytes);
    text(editor.description, path + "/description", max_shader_parameter_editor_description_bytes, true);

    const auto at = path + "/default";
    const auto* number_default = editor.default_value ? std::get_if<float>(&*editor.default_value) : nullptr;
    if (editor.default_value) {
        if (kind == ProceduralValueKind::texture)
            check.error("unsupported_default", at, "Choose a texture from the host's images.");
        else if (kind_of(*editor.default_value) != kind)
            check.error("default_kind", at, "Use the declared parameter kind for the default.");
        else if (number_default)
            check.finite(*number_default, at);
        else if (const auto* point = std::get_if<Point>(&*editor.default_value))
            check.point(*point, at);
        else if (const auto* color = std::get_if<Color>(&*editor.default_value))
            check.color(*color, at);
    }
    if (editor.range) {
        const auto range_at = path + "/range";
        if (kind != ProceduralValueKind::number) {
            check.error("unsupported_range", range_at, "Use a range for a number parameter.");
            return;
        }
        const auto& [min, max, step] = *editor.range;
        const bool min_finite = check.finite(min, range_at + "/min");
        const bool max_finite = check.finite(max, range_at + "/max");
        if (min_finite && max_finite) {
            if (min >= max)
                check.error("invalid_range", range_at + "/max", "Use a maximum greater than the minimum.");
            else if (number_default && (*number_default < min || *number_default > max) &&
                     std::isfinite(*number_default))
                check.error("out_of_range", at, "Use a default within the editor range.");
        }
        if (step) check.positive(*step, range_at + "/step");
    }
}

ShaderParameters read(const JsonValue& json) {
    const auto& root = as<Object>(json, "");
    // Read the version first: it decides which root fields exist.
    const auto found_version = root.find("version");
    if (found_version == root.end()) fail("missing_field", "/version", "Supply this field.");
    const auto version = as<double>(found_version->second, "/version");
    if (version != 1 && version != 2 && version != 3)
        fail("unsupported_version", "/version", "Use shader parameter manifest version 1, 2 or 3.");
    if (version == 3)
        object(json, "", {"format", "version", "profile", "parameters"}, {"artifact"});
    else
        object(json, "", {"format", "version", "profile", "parameters"});
    const auto& format = as<std::string>(root.at("format"), "/format");
    if (format != "kumihimo-shader-parameters" && format != "tessera-shader-parameters")
        fail("unknown_format", "/format", "Use format kumihimo-shader-parameters.");
    ShaderParameters result;
    result.profile = choice<ShaderProfile>(root.at("profile"), "/profile", profiles);
    if (const auto it = root.find("artifact"); it != root.end()) {
        const auto& artifact = object(it->second, "/artifact", {"sha256"});
        result.artifact_sha256 = as<std::string>(artifact.at("sha256"), "/artifact/sha256");
    }
    const auto& parameters = as<Array>(root.at("parameters"), "/parameters");
    if (parameters.size() > max_procedural_parameters)
        fail("parameter_limit", "/parameters", "Declare at most 16 shader parameters.");
    for (std::size_t i = 0; i < parameters.size(); ++i) {
        const auto at = "/parameters/" + std::to_string(i);
        const auto& entry = version < 2 ? object(parameters[i], at, {"name", "kind"})
                                        : object(parameters[i], at, {"name", "kind"}, {"editor"});
        ShaderParameter parameter{as<std::string>(entry.at("name"), at + "/name"),
                                  choice<ProceduralValueKind>(entry.at("kind"), at + "/kind", kinds)};
        if (const auto it = entry.find("editor"); it != entry.end())
            parameter.editor = read_editor(it->second, parameter.kind, at + "/editor");
        result.parameters.push_back(std::move(parameter));
    }
    return result;
}

JsonValue write_editor(const ShaderParameterEditorMetadata& editor) {
    Object result;
    if (editor.label) result.emplace("label", JsonValue{*editor.label});
    if (editor.description) result.emplace("description", JsonValue{*editor.description});
    if (editor.group) result.emplace("group", JsonValue{*editor.group});
    if (editor.default_value) {
        const auto& value = *editor.default_value;
        if (const auto* number = std::get_if<float>(&value))
            result.emplace("default", JsonValue{double(*number)});
        else if (const auto* point = std::get_if<Point>(&value))
            result.emplace("default",
                           JsonValue{Object{{"x", JsonValue{double(point->x)}}, {"y", JsonValue{double(point->y)}}}});
        else if (const auto* color = std::get_if<Color>(&value))
            result.emplace("default", JsonValue{Object{{"a", JsonValue{double(color->a)}},
                                                       {"b", JsonValue{double(color->b)}},
                                                       {"g", JsonValue{double(color->g)}},
                                                       {"r", JsonValue{double(color->r)}}}});
    }
    if (editor.range) {
        const auto& [min, max, step] = *editor.range;
        Object range{{"min", JsonValue{double(min)}}, {"max", JsonValue{double(max)}}};
        if (step) range.emplace("step", JsonValue{double(*step)});
        result.emplace("range", JsonValue{std::move(range)});
    }
    return JsonValue{std::move(result)};
}

} // namespace

std::vector<Diagnostic> validate(const ShaderParameters& declaration) {
    std::vector<Diagnostic> errors;
    detail::Checker check(errors);
    check.enumeration(declaration.profile, ShaderProfile::effect_v1, "/profile");
    if (declaration.parameters.size() > max_procedural_parameters)
        check.error("parameter_limit", "/parameters", "Declare at most 16 shader parameters.");
    std::set<std::string_view> names;
    std::size_t textures = 0;
    for (std::size_t i = 0; i < declaration.parameters.size(); ++i) {
        const auto& parameter = declaration.parameters[i];
        const auto at = "/parameters/" + std::to_string(i);
        if (!detail::shader_parameter_identifier(parameter.name))
            check.error("invalid_identifier", at + "/name", std::string(detail::shader_parameter_identifier_hint));
        else if (!names.insert(parameter.name).second)
            check.error("duplicate_parameter", at + "/name", "Declare each parameter name once.");
        check.enumeration(parameter.kind, ProceduralValueKind::texture, at + "/kind");
        if (parameter.editor) validate_editor(*parameter.editor, parameter.kind, at + "/editor", check);
        if (parameter.kind == ProceduralValueKind::texture) {
            if (declaration.profile != ShaderProfile::fill_texture_v1)
                check.error("texture_profile", at + "/kind",
                            "Declare texture parameters only in profile fill-texture-v1.");
            ++textures;
        }
    }
    if (declaration.profile == ShaderProfile::fill_texture_v1 && (textures == 0 || textures > max_shader_textures))
        check.error("texture_limit", "/parameters",
                    "Declare one to three texture parameters in fill-texture-v1; a fill without textures is fill-v1.");
    if (const auto& digest = declaration.artifact_sha256;
        digest && (digest->size() != 64 || !std::all_of(digest->begin(), digest->end(), [](char c) {
                       return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
                   })))
        check.error("invalid_digest", "/artifact/sha256", "Use 64 lowercase hexadecimal digits of SHA-256.");
    return errors;
}

Result<ShaderParameters> load_shader_parameters(std::string_view source) {
    auto json = detail::parse_json(source, max_serialized_shader_parameters_bytes, 1024);
    if (!json) return {std::nullopt, std::move(json.diagnostics)};
    try {
        auto declaration = read(json.value->root);
        auto errors = validate(declaration);
        if (!errors.empty()) {
            detail::annotate_json(errors, *json.value);
            return {std::nullopt, std::move(errors)};
        }
        return {std::move(declaration), {}};
    } catch (Failure& failure) {
        detail::annotate_json(failure.diagnostics, *json.value);
        return {std::nullopt, std::move(failure.diagnostics)};
    }
}

Result<std::string> save_shader_parameters(const ShaderParameters& declaration) {
    auto errors = validate(declaration);
    if (!errors.empty()) return {std::nullopt, std::move(errors)};
    Array parameters;
    double version = 1;
    for (const auto& parameter : declaration.parameters) {
        Object entry{{"name", JsonValue{parameter.name}},
                     {"kind", JsonValue{std::string(kinds[std::size_t(parameter.kind)])}}};
        if (parameter.editor) {
            entry.emplace("editor", write_editor(*parameter.editor));
            version = 2;
        }
        parameters.push_back(JsonValue{std::move(entry)});
    }
    Object root{{"format", JsonValue{std::string("kumihimo-shader-parameters")}},
                {"profile", JsonValue{std::string(profiles[std::size_t(declaration.profile)])}},
                {"parameters", JsonValue{std::move(parameters)}}};
    if (declaration.artifact_sha256) {
        root.emplace("artifact", JsonValue{Object{{"sha256", JsonValue{*declaration.artifact_sha256}}}});
        version = 3;
    }
    root.emplace("version", JsonValue{version});
    return {detail::write_json_value(JsonValue{std::move(root)}) + '\n', {}};
}

std::string shader_artifact_sha256(std::span<const std::uint32_t> words) {
    std::string bytes;
    bytes.reserve(words.size() * 4);
    for (const auto word : words)
        for (int shift = 0; shift < 32; shift += 8) bytes.push_back(static_cast<char>((word >> shift) & 0xff));
    return detail::sha256_hex(bytes);
}

std::vector<Diagnostic> verify_shader_artifact(const ShaderParameters& declaration,
                                               std::span<const std::uint32_t> words) {
    if (!declaration.artifact_sha256 || *declaration.artifact_sha256 == shader_artifact_sha256(words)) return {};
    return {{"shader_artifact_mismatch",
             Severity::error,
             "/artifact/sha256",
             "Register the parameter manifest written with this artifact; it records another build.",
             {}}};
}

Result<ShaderParameters> apply_shader_parameter_editor_metadata(const ShaderParameters& declaration,
                                                                std::string_view source) {
    auto errors = validate(declaration);
    if (!errors.empty()) return {std::nullopt, std::move(errors)};
    auto json = detail::parse_json(source, max_serialized_shader_parameters_bytes, 1024);
    if (!json) return {std::nullopt, std::move(json.diagnostics)};
    try {
        auto result = declaration;
        detail::Checker check(errors);
        for (const auto& [name, value] : as<Object>(json.value->root, "")) {
            const auto at = "/" + detail::pointer_token(name);
            const auto slot = find_parameter(declaration, name);
            if (!slot) fail("unknown_parameter", at, "Use the name of a declared shader parameter.");
            auto& parameter = result.parameters[*slot];
            parameter.editor = read_editor(value, parameter.kind, at);
            validate_editor(*parameter.editor, parameter.kind, at, check);
        }
        if (errors.empty()) return {std::move(result), {}};
    } catch (Failure& failure) {
        errors = std::move(failure.diagnostics);
    }
    detail::annotate_json(errors, *json.value);
    return {std::nullopt, std::move(errors)};
}

std::optional<std::size_t> find_parameter(const ShaderParameters& declaration, std::string_view name) {
    for (std::size_t i = 0; i < declaration.parameters.size(); ++i)
        if (declaration.parameters[i].name == name) return i;
    return std::nullopt;
}

namespace {
constexpr const char* kind_names[] = {"number", "point", "color", "texture"};
constexpr const char* profile_names[] = {"fill-v1", "sdf-v1", "fill-texture-v1", "effect-v1"};
Diagnostic mismatch(const char* code, std::string path, std::string message) {
    return {code, Severity::error, std::move(path), std::move(message), {}};
}
template<class Request>
void check_values(const Request& request, const ShaderParameters& declaration, const std::string& at, const char* code,
                  std::vector<Diagnostic>& errors) {
    const auto& declared = declaration.parameters;
    const auto kind = [&](const ShaderParameter& parameter, const std::string& key) {
        errors.push_back(
            mismatch(code, at + "/" + key,
                     "Parameter " + parameter.name + " takes a " + kind_names[std::size_t(parameter.kind)] + "."));
    };
    if (request.named_parameters) {
        const auto& values = *request.named_parameters;
        for (const auto& entry : values)
            if (!find_parameter(declaration, entry.first))
                errors.push_back(mismatch(code, at + "/" + entry.first,
                                          "The shader does not declare parameter " + entry.first + "."));
        for (const auto& parameter : declared) {
            const auto found = values.find(parameter.name);
            if (found == values.end())
                errors.push_back(
                    mismatch(code, at + "/" + parameter.name, "Supply the declared parameter " + parameter.name + "."));
            else if (kind_of(found->second) != parameter.kind)
                kind(parameter, parameter.name);
        }
        return;
    }
    const auto& values = request.parameters;
    if (values.size() != declared.size()) {
        errors.push_back(mismatch(
            code, at, "Supply exactly the " + std::to_string(declared.size()) + " parameters the shader declares."));
        return;
    }
    for (std::size_t v = 0; v < values.size(); ++v)
        if (kind_of(values[v]) != declared[v].kind) kind(declared[v], std::to_string(v));
}
// How a request of each kind is checked: the code of a mismatch, what messages call it and the profiles it takes.
struct RequestKind {
    const char* code;
    const char* name;
    bool (*takes)(ShaderProfile);
};
constexpr RequestKind kind_of_request(const ProceduralFill&) {
    return {"procedural_parameter_mismatch", "fill",
            [](ShaderProfile p) { return p == ShaderProfile::fill_v1 || p == ShaderProfile::fill_texture_v1; }};
}
constexpr RequestKind kind_of_request(const CustomShape&) {
    return {"shape_parameter_mismatch", "shape", [](ShaderProfile p) { return p == ShaderProfile::sdf_v1; }};
}
constexpr RequestKind kind_of_request(const LayerEffect&) {
    return {"effect_parameter_mismatch", "layer effect", [](ShaderProfile p) { return p == ShaderProfile::effect_v1; }};
}
// Checks a request against a declaration that must have one of the request's profiles.
template<class Request>
void check_request(const Request& request, const ShaderParameters& declaration, const std::string& at,
                   std::vector<Diagnostic>& errors) {
    const auto kind = kind_of_request(request);
    if (!kind.takes(declaration.profile)) {
        errors.push_back(mismatch(kind.code, at + "/shader",
                                  "Shader " + request.shader + " is declared with profile " +
                                      profile_names[std::size_t(declaration.profile)] + ", not as a " + kind.name +
                                      "."));
        return;
    }
    check_values(request, declaration, at + "/parameters", kind.code, errors);
}
} // namespace

std::vector<Diagnostic> check_shader_values(const ProceduralFill& request, const ShaderParameters& declaration,
                                            const std::string& path) {
    std::vector<Diagnostic> errors;
    check_values(request, declaration, path, "procedural_parameter_mismatch", errors);
    return errors;
}
std::vector<Diagnostic> check_shader_values(const CustomShape& request, const ShaderParameters& declaration,
                                            const std::string& path) {
    std::vector<Diagnostic> errors;
    check_values(request, declaration, path, "shape_parameter_mismatch", errors);
    return errors;
}
std::vector<Diagnostic> check_shader_values(const LayerEffect& request, const ShaderParameters& declaration,
                                            const std::string& path) {
    std::vector<Diagnostic> errors;
    check_values(request, declaration, path, "effect_parameter_mismatch", errors);
    return errors;
}

std::vector<Diagnostic> check_shaders(const ShaderCatalog& catalog, StyleView styles) {
    std::vector<Diagnostic> errors;
    for (std::size_t i = 0; i < styles.size(); ++i) {
        const auto& fill = styles[i].background_procedural;
        const auto& shape = styles[i].background_custom_shape;
        const auto node = "/nodes/" + std::to_string(i);
        if (const auto& effect = styles[i].effect)
            if (const auto found = catalog.effects.find(effect->shader); found != catalog.effects.end())
                check_request(*effect, found->second, node + "/effect", errors);
        if (fill && shape)
            if (const auto pair = catalog.shaped_fills.find(std::pair(shape->shader, fill->shader));
                pair != catalog.shaped_fills.end()) {
                check_request(*shape, pair->second.shape, node + "/background_custom_shape", errors);
                check_request(*fill, pair->second.fill, node + "/background_procedural", errors);
                continue;
            }
        if (fill)
            if (const auto found = catalog.fills.find(fill->shader); found != catalog.fills.end())
                check_request(*fill, found->second, node + "/background_procedural", errors);
        if (shape)
            if (const auto found = catalog.shapes.find(shape->shader); found != catalog.shapes.end())
                check_request(*shape, found->second, node + "/background_custom_shape", errors);
    }
    return errors;
}

} // namespace kumihimo
