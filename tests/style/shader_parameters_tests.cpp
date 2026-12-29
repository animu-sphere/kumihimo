#include <kumihimo/style/shader_parameters.hpp>
#include <kumihimo/style/resolved_style.hpp>
#include "../check.hpp"
#include <array>
#include <iostream>
#include <limits>

using namespace kumihimo;
using kumihimo::test::check;
using kumihimo::test::has;

namespace {
using Kind = ProceduralValueKind;
// The canonical form the build-time manifest step writes beside each artifact.
constexpr std::string_view aurora =
    R"({"format":"kumihimo-shader-parameters","parameters":[{"kind":"color","name":"top"},)"
    R"({"kind":"number","name":"cycles"},{"kind":"point","name":"band"}],"profile":"fill-v1","version":1})"
    "\n";

std::string manifest(std::string_view profile, std::string_view parameters, std::string_view extra = "") {
    return std::string(R"({"format":"kumihimo-shader-parameters","version":1,"profile":")") + std::string(profile) +
           R"(","parameters":[)" + std::string(parameters) + "]" + std::string(extra) + "}";
}

void canonical_round_trip() {
    const auto loaded = load_shader_parameters(aurora);
    check(bool(loaded), "A canonical manifest loads");
    const ShaderParameters expected{ShaderProfile::fill_v1,
                                    {{"top", Kind::color}, {"cycles", Kind::number}, {"band", Kind::point}}};
    check(*loaded.value == expected, "Names, kinds, slot order and profile are read");
    const auto saved = save_shader_parameters(*loaded.value);
    check(saved && *saved.value == aurora, "Saving writes the canonical bytes");
    constexpr std::string_view format = "kumihimo-shader-parameters";
    std::string legacy(aurora);
    legacy.replace(legacy.find(format), format.size(), "tessera-shader-parameters");
    const auto previous = load_shader_parameters(legacy);
    check(previous && *previous.value == expected, "A Tessera manifest loads with the same parameters");
    check(find_parameter(expected, "band") == 2u && !find_parameter(expected, "Band"),
          "Lookup is exact and returns the slot index");

    const auto empty = load_shader_parameters(manifest("sdf-v1", ""));
    check(empty && empty.value->profile == ShaderProfile::sdf_v1 && empty.value->parameters.empty(),
          "A shape may declare no parameters");
    std::string sixteen;
    for (int i = 0; i < 16; ++i)
        sixteen += std::string(i ? "," : "") + R"({"name":"p)" + std::to_string(i) + R"(","kind":"number"})";
    check(bool(load_shader_parameters(manifest("fill-v1", sixteen))), "Sixteen parameters are accepted");
    check(has(load_shader_parameters(manifest("fill-v1", sixteen + R"(,{"name":"q","kind":"number"})")).diagnostics,
              "parameter_limit", "/parameters"),
          "A seventeenth parameter is rejected");

    constexpr std::string_view textured =
        R"({"format":"kumihimo-shader-parameters","parameters":[{"kind":"texture","name":"image"},)"
        R"({"kind":"color","name":"tint"},{"kind":"texture","name":"overlay"}],"profile":"fill-texture-v1",)"
        R"("version":1})"
        "\n";
    const auto loaded_textures = load_shader_parameters(textured);
    check(loaded_textures &&
              *loaded_textures.value ==
                  ShaderParameters{ShaderProfile::fill_texture_v1,
                                   {{"image", Kind::texture}, {"tint", Kind::color}, {"overlay", Kind::texture}}},
          "Texture parameters load in fill-texture-v1");
    const auto saved_textures = save_shader_parameters(*loaded_textures.value);
    check(saved_textures && *saved_textures.value == textured, "Texture declarations save canonically");
    const auto texture = R"({"name":"t0","kind":"texture"})";
    check(bool(load_shader_parameters(
              manifest("fill-texture-v1",
                       std::string(texture) + R"(,{"name":"t1","kind":"texture"},{"name":"t2","kind":"texture"})"))),
          "Three textures are accepted");
}

void located_rejection() {
    const auto rejects = [](const std::string& json, std::string_view code, std::string_view path) {
        const auto result = load_shader_parameters(json);
        return !result && has(result.diagnostics, code, path) && result.diagnostics.front().byte_offset;
    };
    const auto one = R"({"name":"glow","kind":"color"})";
    check(rejects(R"({"format":"other","version":1,"profile":"fill-v1","parameters":[]})", "unknown_format", "/format"),
          "Another format is rejected");
    check(rejects(R"({"format":"kumihimo-shader-parameters","version":4,"profile":"fill-v1","parameters":[]})",
                  "unsupported_version", "/version"),
          "Another version is rejected");
    check(rejects(manifest("fill-v2", one), "unknown_value", "/profile"), "Unknown profiles are rejected");
    check(rejects(manifest("fill-v1", R"({"name":"glow","kind":"vector"})"), "unknown_value", "/parameters/0/kind"),
          "Unknown kinds are rejected");
    check(rejects(manifest("fill-v1", R"({"name":"glow"})"), "missing_field", "/parameters/0/kind"),
          "Kinds are required");
    check(rejects(manifest("fill-v1", R"({"name":"glow","kind":"color","default":1})"), "unknown_field",
                  "/parameters/0/default"),
          "Unknown parameter fields are rejected");
    check(rejects(manifest("fill-v1", one, R"(,"entry":"main")"), "unknown_field", "/entry"),
          "Unknown root fields are rejected");
    check(rejects(manifest("fill-v1", R"({"name":3,"kind":"color"})"), "schema_type", "/parameters/0/name"),
          "Names are strings");
    check(rejects(manifest("fill-v1", std::string(one) + "," + one), "duplicate_parameter", "/parameters/1/name"),
          "Names are unique");
    for (const auto* name : {"", "2d", "glow color", "gl\xc3\xb6w"})
        check(rejects(manifest("fill-v1", std::string(R"({"name":")") + name + R"(","kind":"color"})"),
                      "invalid_identifier", "/parameters/0/name"),
              "Names are ASCII identifiers");
    check(bool(load_shader_parameters(manifest("fill-v1", R"({"name":"_glow2","kind":"color"})"))),
          "Underscores and digits after the first byte are identifiers");
    const std::string long_name(max_shader_parameter_name_bytes + 1, 'a');
    check(rejects(manifest("fill-v1", R"({"name":")" + long_name + R"(","kind":"color"})"), "invalid_identifier",
                  "/parameters/0/name"),
          "Names have at most 64 bytes");
    check(!load_shader_parameters("{"), "Malformed JSON is rejected");
    const auto texture = R"({"name":"image","kind":"texture"})";
    for (const auto* profile : {"fill-v1", "sdf-v1"})
        check(rejects(manifest(profile, texture), "texture_profile", "/parameters/0/kind"),
              "Texture parameters belong to fill-texture-v1 only");
    check(rejects(manifest("fill-texture-v1", one), "texture_limit", "/parameters"),
          "fill-texture-v1 declares at least one texture");
    std::string four;
    for (int i = 0; i < 4; ++i)
        four += std::string(i ? "," : "") + R"({"name":"t)" + std::to_string(i) + R"(","kind":"texture"})";
    check(rejects(manifest("fill-texture-v1", four), "texture_limit", "/parameters"),
          "fill-texture-v1 declares at most three textures");

    ShaderParameters invalid{static_cast<ShaderProfile>(4), {{"a", static_cast<Kind>(4)}}};
    const auto errors = validate(invalid);
    check(has(errors, "unknown_value", "/profile") && has(errors, "unknown_value", "/parameters/0/kind"),
          "Validation rejects out-of-range enums");
    check(!save_shader_parameters(invalid), "Saving validates first");
}

void editor_metadata() {
    const auto reflected = load_shader_parameters(
        manifest("fill-texture-v1", R"({"name":"alpha","kind":"number"},{"name":"offset","kind":"point"},)"
                                    R"({"name":"tint","kind":"color"},{"name":"image","kind":"texture"})"));
    check(bool(reflected), "Unannotated declaration loads");
    constexpr std::string_view sidecar = R"({
        "image": {"label": "Tile image"},
        "tint": {"default": {"r": 0.25, "g": 0.5, "b": 1, "a": 1}},
        "alpha": {"label": "Tint opacity", "group": "外観", "description": "First line\nSecond line",
                  "default": 0.5, "range": {"max": 1, "min": 0, "step": 0.125}},
        "offset": {"default": {"x": -2, "y": 0.25}}
    })";
    const auto annotated = apply_shader_parameter_editor_metadata(*reflected.value, sidecar);
    check(bool(annotated), "Editor metadata joins by name in reflection slot order");
    const ShaderParameters expected{
        ShaderProfile::fill_texture_v1,
        {{"alpha", Kind::number,
          ShaderParameterEditorMetadata{.label = "Tint opacity",
                                        .description = "First line\nSecond line",
                                        .group = "外観",
                                        .default_value = .5f,
                                        .range = ShaderParameterRange{0, 1, .125f}}},
         {"offset", Kind::point, ShaderParameterEditorMetadata{.default_value = Point{-2, .25f}}},
         {"tint", Kind::color, ShaderParameterEditorMetadata{.default_value = Color{.25f, .5f, 1, 1}}},
         {"image", Kind::texture, ShaderParameterEditorMetadata{.label = "Tile image"}}}};
    check(*annotated.value == expected && !reflected.value->parameters[0].editor,
          "Metadata has typed defaults, UTF-8 text and numeric hints");

    constexpr std::string_view canonical =
        R"({"format":"kumihimo-shader-parameters","parameters":[{"editor":{"default":0.5,)"
        R"("description":"First line\u000aSecond line","group":"外観","label":"Tint opacity",)"
        R"("range":{"max":1,"min":0,"step":0.125}},"kind":"number","name":"alpha"},)"
        R"({"editor":{"default":{"x":-2,"y":0.25}},"kind":"point","name":"offset"},)"
        R"({"editor":{"default":{"a":1,"b":1,"g":0.5,"r":0.25}},"kind":"color","name":"tint"},)"
        R"({"editor":{"label":"Tile image"},"kind":"texture","name":"image"}],"profile":"fill-texture-v1","version":2})"
        "\n";
    const auto saved = save_shader_parameters(expected);
    check(saved && *saved.value == canonical, "Saving annotated declarations emits canonical v2");
    const auto loaded = load_shader_parameters(canonical);
    check(loaded && *loaded.value == expected, "Annotated declarations round trip");
    const auto replaced = apply_shader_parameter_editor_metadata(expected, R"({"alpha":{"label":"Opacity"}})");
    check(replaced && replaced.value->parameters[0].editor == ShaderParameterEditorMetadata{.label = "Opacity"} &&
              replaced.value->parameters[1] == expected.parameters[1],
          "Applying metadata replaces the edited field's hints");

    ShaderParameters full{ShaderProfile::fill_v1};
    for (std::size_t i = 0; i < max_procedural_parameters; ++i)
        full.parameters.push_back({"p" + std::to_string(i), Kind::number,
                                   ShaderParameterEditorMetadata{
                                       .label = std::string(max_shader_parameter_editor_text_bytes, '"'),
                                       .description = std::string(max_shader_parameter_editor_description_bytes, '\n'),
                                       .group = std::string(max_shader_parameter_editor_text_bytes, '\\'),
                                       .default_value = std::numeric_limits<float>::max()}});
    const auto full_saved = save_shader_parameters(full);
    check(full_saved && full_saved.value->size() <= max_serialized_shader_parameters_bytes,
          "Escaped metadata at its limits fits in the serialized bound");
    const auto full_loaded = load_shader_parameters(*full_saved.value);
    check(full_loaded && *full_loaded.value == full, "Maximum metadata and finite floats round trip");

    const auto rejects = [&](std::string_view source, std::string_view code, std::string_view path) {
        const auto result = apply_shader_parameter_editor_metadata(*reflected.value, source);
        return !result && has(result.diagnostics, code, path) && result.diagnostics.front().byte_offset;
    };
    check(rejects(R"({"typo/~":{"label":"Oops"}})", "unknown_parameter", "/typo~1~0"),
          "A sidecar may only annotate declared field names");
    check(rejects(R"({"alpha":{"hint":"..."}})", "unknown_field", "/alpha/hint"), "Editor keys are checked");
    check(rejects(R"({"alpha":{"label":""}})", "invalid_editor_text", "/alpha/label"), "Empty labels are rejected");
    check(rejects(R"({"image":{"default":3}})", "unsupported_default", "/image/default"),
          "Texture handles cannot be embedded as defaults");
    check(rejects(R"({"offset":{"default":{"x":1}}})", "missing_field", "/offset/default/y"),
          "Point defaults require both coordinates");
    check(rejects(R"({"tint":{"default":{"r":2,"g":0,"b":0,"a":1}}})", "out_of_range", "/tint/default/r"),
          "Color defaults have bounded channels");
    check(rejects(R"({"alpha":{"default":1e40}})", "out_of_range", "/alpha/default"), "Float overflow is rejected");
    check(rejects(R"({"offset":{"range":{"min":0,"max":1}}})", "unsupported_range", "/offset/range"),
          "Ranges are limited to numbers");
    check(rejects(R"({"alpha":{"range":{"min":1,"max":0}}})", "invalid_range", "/alpha/range/max"),
          "Ranges must be in ascending order");
    check(rejects(R"({"alpha":{"range":{"min":0,"max":1,"step":0}}})", "out_of_range", "/alpha/range/step"),
          "Range steps must be positive");
    check(rejects(R"({"alpha":{"default":2,"range":{"min":0,"max":1}}})", "out_of_range", "/alpha/default"),
          "Number defaults must fit the editor range");
    const auto v1 = load_shader_parameters(manifest("fill-v1", R"({"name":"alpha","kind":"number","editor":{}})"));
    check(!v1 && has(v1.diagnostics, "unknown_field", "/parameters/0/editor"), "Editor metadata requires manifest v2");

    auto invalid = expected;
    invalid.parameters[0].editor->default_value = ImageHandle{2};
    invalid.parameters[1].editor->default_value = Point{std::numeric_limits<float>::infinity(), 0};
    invalid.parameters[2].editor->label = "\xff";
    const auto rejected = save_shader_parameters(invalid);
    check(!rejected && has(rejected.diagnostics, "default_kind", "/parameters/0/editor/default") &&
              has(rejected.diagnostics, "invalid_number", "/parameters/1/editor/default/x") &&
              has(rejected.diagnostics, "invalid_utf8", "/parameters/2/editor/label"),
          "C++ declarations are validated before serialization");
}
void artifact_digest() {
    // SPIR-V words hash in their little-endian file encoding.
    constexpr std::array<std::uint32_t, 2> words{0x07230203, 0x00010300};
    const std::string digest = "f55cd88a875c85964ac784865b97d838136a85e371eb841dbc5ac0f5b9f1a893";
    check(shader_artifact_sha256(words) == digest &&
              shader_artifact_sha256({}) == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855",
          "Artifact digests are the SHA-256 of the file bytes");

    const std::string canonical = R"({"artifact":{"sha256":")" + digest +
                                  R"("},"format":"kumihimo-shader-parameters","parameters":[{"kind":"color",)"
                                  R"("name":"top"}],"profile":"fill-v1","version":3})"
                                  "\n";
    const auto loaded = load_shader_parameters(canonical);
    check(loaded && loaded.value->artifact_sha256 == digest &&
              loaded.value->parameters == std::vector<ShaderParameter>{{"top", Kind::color}},
          "Manifest v3 records the artifact digest");
    const auto saved = save_shader_parameters(*loaded.value);
    check(saved && *saved.value == canonical, "A declaration with a digest saves as canonical v3");
    auto annotated = *loaded.value;
    annotated.parameters[0].editor = ShaderParameterEditorMetadata{.label = "Top"};
    const auto both = load_shader_parameters(*save_shader_parameters(annotated).value);
    check(both && *both.value == annotated, "Manifest v3 also carries editor metadata");

    check(verify_shader_artifact(*loaded.value, words).empty(), "A manifest belongs to the artifact it records");
    check(verify_shader_artifact(ShaderParameters{}, words).empty(), "A declaration without a digest is not checked");
    const std::array<std::uint32_t, 2> other{0x07230203, 0x00010000};
    const auto mismatch = verify_shader_artifact(*loaded.value, other);
    check(mismatch.size() == 1 && has(mismatch, "shader_artifact_mismatch", "/artifact/sha256"),
          "A manifest written for another artifact is reported");

    const auto rejects = [](const std::string& json, std::string_view code, std::string_view path) {
        const auto result = load_shader_parameters(json);
        return !result && has(result.diagnostics, code, path);
    };
    const auto artifact = R"(,"artifact":{"sha256":")" + digest + R"("})";
    check(rejects(manifest("fill-v1", "", artifact), "unknown_field", "/artifact"),
          "Artifact digests require manifest v3");
    std::string v3 = manifest("fill-v1", "", R"(,"artifact":{"sha256":"ABC"})");
    v3.replace(v3.find("\"version\":1"), 11, "\"version\":3");
    check(rejects(v3, "invalid_digest", "/artifact/sha256"), "Digests are 64 lowercase hexadecimal digits");
    v3 = manifest("fill-v1", "", R"(,"artifact":{"sha256":")" + digest + R"(","size":4})");
    v3.replace(v3.find("\"version\":1"), 11, "\"version\":3");
    check(rejects(v3, "unknown_field", "/artifact/size"), "Artifact records hold only the digest");
    ShaderParameters upper{ShaderProfile::fill_v1, {}, std::string(64, 'A')};
    check(has(validate(upper), "invalid_digest", "/artifact/sha256") && !save_shader_parameters(upper),
          "C++ declarations validate their digest");
}

// Requests are checked against declarations as a backend binds them, and catalogs select them as backends do.
void request_checks() {
    const ShaderParameters fill{ShaderProfile::fill_v1, {{"top", Kind::color}, {"cycles", Kind::number}}};
    const ShaderParameters shape{ShaderProfile::sdf_v1, {{"rim", Kind::number}}};
    const Color red{1, 0, 0, 1};
    ProceduralFill named{.shader = "aurora", .named_parameters = NamedShaderParameters{{"top", red}, {"cycles", 2.f}}};
    check(check_shader_values(named, fill, "/p").empty(), "Every declared name with its kind must pass");
    named.named_parameters = NamedShaderParameters{{"top", 1.f}, {"glow", 2.f}};
    const auto wrong = check_shader_values(named, fill, "/p");
    check(wrong.size() == 3 && has(wrong, "procedural_parameter_mismatch", "/p/glow") &&
              has(wrong, "procedural_parameter_mismatch", "/p/top") &&
              has(wrong, "procedural_parameter_mismatch", "/p/cycles") &&
              wrong[1].message == "Parameter top takes a color." &&
              wrong[2].message == "Supply the declared parameter cycles.",
          "Unknown, mistyped and missing names must each be reported");
    const ProceduralFill positional{.shader = "aurora", .parameters = {red}};
    check(has(check_shader_values(positional, fill, "/p"), "procedural_parameter_mismatch", "/p"),
          "A positional count must match the declaration");
    const CustomShape blob{.shader = "blob", .parameters = {red}};
    check(has(check_shader_values(blob, shape, "/s"), "shape_parameter_mismatch", "/s/0"),
          "A shape reports its own mismatch code");

    const auto ripple = load_shader_parameters(manifest("effect-v1", R"({"name":"depth","kind":"number"})"));
    check(ripple && ripple.value->profile == ShaderProfile::effect_v1 &&
              has(load_shader_parameters(manifest("effect-v1", R"({"name":"t","kind":"texture"})")).diagnostics,
                  "texture_profile", "/parameters/0/kind"),
          "An effect's manifest declares no texture");
    LayerEffect effect{.shader = "ripple", .parameters = {red}};
    check(has(check_shader_values(effect, *ripple.value, "/e"), "effect_parameter_mismatch", "/e/0"),
          "An effect reports its own mismatch code");
    {
        ShaderCatalog declared;
        declared.effects.emplace("ripple", *ripple.value);
        std::vector<ResolvedStyle> asked(2);
        asked[0].effect = effect;
        asked[1].effect = LayerEffect{.shader = "other", .parameters = {red}};
        const auto errors = check_shaders(declared, asked);
        check(errors.size() == 1 && has(errors, "effect_parameter_mismatch", "/nodes/0/effect/parameters/0"),
              "Declared effects must be checked by node");
        declared.effects["ripple"].profile = ShaderProfile::fill_v1;
        check(has(check_shaders(declared, asked), "effect_parameter_mismatch", "/nodes/0/effect/shader"),
              "A fill's declaration cannot stand in for an effect's");
    }

    ShaderCatalog catalog;
    catalog.fills.emplace("aurora", fill);
    catalog.shapes.emplace("blob", shape);
    std::vector<ResolvedStyle> styles(4);
    styles[0].background_procedural = ProceduralFill{.shader = "aurora", .parameters = {red, 2.f}};
    styles[1].background_procedural = ProceduralFill{.shader = "aurora", .parameters = {2.f}};
    styles[2].background_procedural = ProceduralFill{.shader = "other", .parameters = {2.f}};
    styles[3].background_custom_shape = CustomShape{.shader = "blob", .parameters = {2.f}};
    styles[3].background_procedural = styles[1].background_procedural;
    const auto checked = check_shaders(catalog, styles);
    check(checked.size() == 2 &&
              has(checked, "procedural_parameter_mismatch", "/nodes/1/background_procedural/parameters") &&
              has(checked, "procedural_parameter_mismatch", "/nodes/3/background_procedural/parameters"),
          "Declared requests must be checked by node and undeclared ones left to their fallback");
    // A declared pair takes precedence over the separate declarations, as a backend selects its artifact.
    catalog.shaped_fills[{"blob", "aurora"}] = {shape, {ShaderProfile::fill_v1, {{"cycles", Kind::number}}}};
    check(check_shaders(catalog, std::span(styles).subspan(3)).empty(),
          "A shaped fill must check both requests against the pair's declarations");
    catalog.fills["aurora"].profile = ShaderProfile::sdf_v1;
    check(has(check_shaders(catalog, std::span(styles).first(1)), "procedural_parameter_mismatch",
              "/nodes/0/background_procedural/shader"),
          "A declaration of another profile must be reported at the request's shader");
}
} // namespace

int main() {
    try {
        canonical_round_trip();
        located_rejection();
        editor_metadata();
        artifact_digest();
        request_checks();
        std::cout << "Shader parameter checks passed\n";
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
