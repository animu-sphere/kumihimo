#include <kumihimo/style/shader_set.hpp>
#include "../check.hpp"
#include <iostream>
#include <map>

using namespace kumihimo;
using kumihimo::test::check;
using kumihimo::test::has;

namespace {
constexpr std::string_view fill_entry =
    R"({"fill":"app.wash","artifact":"procedural.wash.spv","fill_parameters":"procedural.wash.parameters.json"})";
constexpr std::string_view shape_entry =
    R"({"shape":"app.leaf","artifact":"shape.leaf.spv","shape_parameters":"shape.leaf.parameters.json"})";
constexpr std::string_view pair_entry = R"({"shape":"app.leaf","fill":"app.wash","artifact":"shaped.leaf-wash.spv",)"
                                        R"("shape_parameters":"shaped.leaf-wash.shape.parameters.json",)"
                                        R"("fill_parameters":"shaped.leaf-wash.fill.parameters.json"})";
constexpr std::string_view effect_entry =
    R"({"effect":"app.wash","artifact":"effect.wash.spv","effect_parameters":"effect.wash.parameters.json"})";
std::string set_of(std::string_view entries) {
    return R"({"format":"kumihimo-shader-set","version":1,"shaders":[)" + std::string(entries) + "]}";
}

void sets_load() {
    const auto loaded = load_shader_set(
        set_of(std::string(fill_entry) + "," + std::string(shape_entry) + "," + std::string(pair_entry)));
    check(loaded && loaded.value->shaders.size() == 3, "A set of a fill, a shape and their combination loads");
    check(loaded.value->shaders[0] ==
                  ShaderSetEntry{"", "app.wash", "procedural.wash.spv", "", "procedural.wash.parameters.json"} &&
              loaded.value->shaders[2] == ShaderSetEntry{"app.leaf", "app.wash", "shaped.leaf-wash.spv",
                                                         "shaped.leaf-wash.shape.parameters.json",
                                                         "shaped.leaf-wash.fill.parameters.json"},
          "Entries keep their identities and files");
    const auto effects = load_shader_set(set_of(std::string(fill_entry) + "," + std::string(effect_entry)));
    check(effects && effects.value->shaders[1] ==
                         ShaderSetEntry{"", "", "effect.wash.spv", "", "", "app.wash", "effect.wash.parameters.json"},
          "An effect may share a fill's name");
    const auto rejects = [](const std::string& json, std::string_view code, std::string_view path) {
        const auto result = load_shader_set(json);
        return !result && has(result.diagnostics, code, path) && result.diagnostics.front().byte_offset;
    };
    check(rejects(R"({"format":"other","version":1,"shaders":[]})", "unknown_format", "/format") &&
              rejects(R"({"format":"kumihimo-shader-set","version":2,"shaders":[]})", "unsupported_version",
                      "/version") &&
              rejects(R"({"format":"kumihimo-shader-set","version":1})", "missing_field", "/shaders"),
          "Another format or version and a missing list are rejected");
    check(rejects(set_of(R"({"fill":"a","artifact":"a.spv","fill_parameters":"a.json","entry":"main"})"),
                  "unknown_field", "/shaders/0/entry") &&
              rejects(set_of(R"({"fill":"a","fill_parameters":"a.json"})"), "missing_field", "/shaders/0/artifact") &&
              rejects(set_of(R"({"fill":1,"artifact":"a.spv"})"), "schema_type", "/shaders/0/fill"),
          "Unknown, missing and mistyped fields are rejected");
    check(rejects(set_of(std::string(pair_entry) + "," + std::string(pair_entry)), "duplicate_shader", "/shaders/1"),
          "A combination is listed once");
    check(rejects(set_of(std::string(effect_entry) + "," + std::string(effect_entry)), "duplicate_shader",
                  "/shaders/1") &&
              rejects(set_of(R"({"effect":"a","artifact":"a.spv"})"), "invalid_shader_file",
                      "/shaders/0/effect_parameters") &&
              rejects(set_of(R"({"effect":"a","fill":"b","artifact":"a.spv","effect_parameters":"a.json",)"
                             R"("fill_parameters":"b.json"})"),
                      "unsupported_combination", "/shaders/0/effect"),
          "An effect is listed once, with its manifest and in an entry of its own");
    check(rejects(set_of(R"({"artifact":"a.spv"})"), "missing_shader", "/shaders/0"),
          "An entry names a shape or a fill");
    check(rejects(set_of(R"({"fill":"a b","artifact":"a.spv","fill_parameters":"a.json"})"), "invalid_identifier",
                  "/shaders/0/fill"),
          "Identities follow the request's rules");
    check(rejects(set_of(R"({"fill":"a","artifact":"a.spv"})"), "invalid_shader_file", "/shaders/0/fill_parameters") &&
              rejects(set_of(R"({"fill":"a","artifact":"a.spv","fill_parameters":"a.json","shape_parameters":"s"})"),
                      "invalid_shader_file", "/shaders/0/shape_parameters"),
          "An entry names exactly the manifests of its parts");
    for (const auto* name : {"", "..", "../a.spv", "sub/a.spv", "C:a.spv", "sub\\\\a.spv"})
        check(rejects(set_of(std::string(R"({"fill":"a","fill_parameters":"a.json","artifact":")") + name + "\"}"),
                      "invalid_shader_file", "/shaders/0/artifact"),
              "Files lie beside the set");
}

void entries_load() {
    std::map<std::string, std::string, std::less<>> files{
        {"pair.spv", std::string("\x03\x02\x23\x07\xff\x00\x00\x80", 8)},
        {"shape.json", R"({"format":"kumihimo-shader-parameters","version":1,"profile":"sdf-v1","parameters":[]})"},
        {"fill.json", R"({"format":"kumihimo-shader-parameters","version":1,"profile":"fill-v1",)"
                      R"("parameters":[{"name":"glow","kind":"color"}]})"}};
    const ShaderFileReader read = [&](std::string_view name) -> std::optional<std::string> {
        const auto found = files.find(name);
        return found == files.end() ? std::nullopt : std::optional(found->second);
    };
    const ShaderSetEntry pair{"leaf", "wash", "pair.spv", "shape.json", "fill.json"};
    const auto loaded = load_compiled_shader(pair, read);
    check(loaded && loaded.value->spirv == std::vector<std::uint32_t>{0x07230203, 0x800000ff},
          "Artifact words are read in little-endian order");
    const ShaderParameters shape{ShaderProfile::sdf_v1, {}},
        fill{ShaderProfile::fill_v1, {{"glow", ProceduralValueKind::color}}};
    check(loaded.value->shape == "leaf" && loaded.value->fill == "wash" && loaded.value->shape_declaration == shape &&
              loaded.value->fill_declaration == fill,
          "Each part has its own declaration");

    // Each shader declares into its own identity space, and a replacement replaces.
    ShaderCatalog catalog;
    declare_shader(catalog, *loaded.value);
    declare_shader(catalog, *load_compiled_shader({"leaf", "", "pair.spv", "shape.json", ""}, read).value);
    declare_shader(catalog, *load_compiled_shader({"", "wash", "pair.spv", "", "fill.json"}, read).value);
    const ShaderCatalog expected{{{"wash", fill}}, {{"leaf", shape}}, {{{"leaf", "wash"}, {shape, fill}}}};
    check(catalog == expected, "A fill, a shape and their combination are declared apart");
    files["effect.json"] = R"({"format":"kumihimo-shader-parameters","version":1,"profile":"effect-v1",)"
                           R"("parameters":[{"name":"depth","kind":"number"}]})";
    const auto effect = load_compiled_shader({"", "", "pair.spv", "", "", "wash", "effect.json"}, read);
    check(effect && effect.value->effect == "wash" && effect.value->fill.empty(), "An effect loads as one");
    auto with_effect = catalog;
    declare_shader(with_effect, *effect.value);
    check(with_effect.effects ==
                  decltype(with_effect.effects){
                      {"wash", {ShaderProfile::effect_v1, {{"depth", ProceduralValueKind::number}}}}} &&
              with_effect.fills == catalog.fills,
          "An effect declares apart from a fill of its name");
    auto replacement = *loaded.value;
    replacement.fill_declaration.parameters.clear();
    declare_shader(catalog, replacement);
    check(catalog.shaped_fills.at({"leaf", "wash"}).fill.parameters.empty() && catalog.fills == expected.fills,
          "Declaring a combination again replaces only its declarations");

    files["pair.spv"].pop_back();
    files["fill.json"] = R"({"format":"kumihimo-shader-parameters","version":1,"profile":"fill-v2","parameters":[]})";
    files.erase("shape.json");
    const auto broken = load_compiled_shader(pair, read);
    check(!broken && has(broken.diagnostics, "invalid_shader", "/artifact") &&
              has(broken.diagnostics, "missing_shader_file", "/shape_parameters") &&
              has(broken.diagnostics, "unknown_value", "/fill_parameters/profile"),
          "Every unusable file is reported at the entry's field");
}
} // namespace

int main() {
    try {
        sets_load();
        entries_load();
        std::cout << "Shader set checks passed\n";
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
