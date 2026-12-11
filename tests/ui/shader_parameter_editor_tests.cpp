#include <kumihimo/ui/runtime.hpp>
#include <kumihimo/ui/shader_parameter_editor.hpp>
#include "../check.hpp"
#include <iostream>

using namespace kumihimo;
using namespace kumihimo::authoring;
using kumihimo::test::check;
using kumihimo::test::has;

namespace {
template<class T> T take(Result<T> result) {
    if (!result) {
        std::string message;
        for (const auto& error : result.diagnostics) message += error.code + " at " + error.path + "\n";
        throw std::runtime_error(message);
    }
    return std::move(*result.value);
}
using Kind = ProceduralValueKind;
using Editor = ShaderParameterEditorMetadata;
const Color teal{0, .5f, .5f, 1};

// A fill with every parameter kind: a ranged number, a free number, a point, a color and a texture.
ShaderParameters declared() {
    return {ShaderProfile::fill_texture_v1,
            {{"glow", Kind::number,
              Editor{.label = "Glow",
                     .description = "Brightness of the band.",
                     .group = "Look",
                     .default_value = ProceduralValue{.5f},
                     .range = ShaderParameterRange{0, 2, .25f}}},
             {"phase", Kind::number},
             {"band", Kind::point, Editor{.default_value = ProceduralValue{Point{.3f, .2f}}}},
             {"tint", Kind::color, Editor{.label = "Tint", .group = "Look"}},
             {"overlay", Kind::texture, Editor{.label = "Overlay"}}}};
}

void schema() {
    const auto editor = take(shader_parameter_schema(declared(), {"aurora", "shader"}));
    const auto properties = editor.schema.properties();
    check(properties.size() == 4 && editor.unsupported == std::vector<std::string>{"overlay"},
          "Every parameter but the texture must get an editor");
    const auto& glow = properties[0];
    check(glow.id == "aurora-glow" && glow.caption == "Glow" && glow.command == "shader.glow" &&
              glow.editor == PropertyEditor::number && glow.number == NumberRange{0, 2, .25} &&
              glow.reset == PropertyDefault{.5} && glow.hint == "Brightness of the band." && glow.section == "Look",
          "A ranged number must edit within its range from its metadata");
    check(properties[1].caption == "phase" && properties[1].number.maximum > 1e38 && !properties[1].reset &&
              properties[1].section == "General",
          "An unannotated number must edit within float bounds in the General section");
    check(properties[2].editor == PropertyEditor::vector && properties[2].components.size() == 2 &&
              properties[2].reset == PropertyDefault{std::vector<double>{.3f, .2f}},
          "A point must edit as x and y");
    check(properties[3].components.size() == 4 && properties[3].number == NumberRange{0, 1, .01} &&
              properties[3].section == "Look",
          "A color must edit as straight r, g, b and a in [0, 1]");
    check(editor.schema.sections().size() == 2 && editor.schema.sections()[0].key == "Look" &&
              editor.schema.sections()[1].key == "General",
          "Groups must form sections in declaration order");
    const auto ungrouped =
        take(shader_parameter_schema({ShaderProfile::fill_v1, {{"phase", Kind::number}}}, {"a", "b"}));
    check(ungrouped.schema.sections().empty() && ungrouped.schema.properties()[0].section.empty(),
          "Parameters without groups must form no sections");
    check(!shader_parameter_schema({ShaderProfile::fill_v1, {{"overlay", Kind::texture}}}, {"a", "b"}),
          "An invalid declaration must be rejected");
}

void observations_and_commits() {
    const auto editor = take(shader_parameter_schema(declared(), {"aurora", "shader"}));
    const NamedShaderParameters values{
        {"glow", .5f}, {"phase", 1.f}, {"band", Point{.3f, .2f}}, {"tint", teal}, {"overlay", ImageHandle{7}}};
    const auto observed =
        take(shader_parameter_observations(editor, values, {{"shader.tint.g", take(make_text_edit_state(90, "0.7"))}}));
    const auto& tint = std::get<std::vector<NumberObservation>>(observed.at("aurora-tint"));
    check(std::get<NumberObservation>(observed.at("aurora-glow")).draft.text == "0.5" && tint[1].draft.text == "0.7" &&
              tint[1].value == .5f && pending(observed.at("aurora-tint")) && !observed.contains("aurora-overlay"),
          "Values must show their canonical text unless a draft is pending");
    check(
        has(shader_parameter_observations(editor, {{"glow", teal}}).diagnostics, "shader_parameter_value",
            "/values/glow") &&
            has(shader_parameter_observations(editor, {}).diagnostics, "shader_parameter_value", "/values/tint") &&
            has(shader_parameter_observations(editor, values, {{"shader.overlay", take(make_text_edit_state(91, "1"))}})
                    .diagnostics,
                "shader_parameter_draft", "/drafts/shader.overlay"),
        "Missing or mistyped values and stray drafts must be rejected");
    const auto committed = take(commit_shader_parameter(editor, values, "shader.tint.g", "0.75"));
    check(committed.at("tint") == ProceduralValue{Color{0, .75f, .5f, 1}} &&
              take(commit_shader_parameter(editor, values, "shader.glow", "1.5")).at("glow") == ProceduralValue{1.5f},
          "A committed draft must replace its number or component");
    check(!commit_shader_parameter(editor, values, "shader.glow", "3") &&
              !commit_shader_parameter(editor, values, "shader.tint.g", "abc") &&
              has(commit_shader_parameter(editor, values, "shader.overlay", "1").diagnostics, "shader_parameter_action",
                  "/action") &&
              !commit_shader_parameter(editor, values, "shader.tint.q", "0"),
          "Drafts outside the range, unparsable text and other actions must be rejected");
}

// A shader tool: the generated editor beside a preview whose fill takes the edited values. Typing edits a draft
// through the component's command, the host commits it, and a value the runtime's declarations refuse keeps the last
// accepted values and paint.
void tool() {
    PlaceholderTextShaper text;
    auto declaration = declared();
    declaration.profile = ShaderProfile::fill_v1;
    declaration.parameters.pop_back();
    ShaderCatalog catalog;
    catalog.fills.emplace("aurora", declaration);
    Runtime app({.viewport = {480, 360}, .text = &text, .shaders = &catalog});
    const auto editor = take(shader_parameter_schema(declaration, {"aurora", "shader"}));
    const auto values = app.state(
        "values",
        *Shader("aurora").params({{"phase", 0.f}, {"tint", teal}}).defaults(declaration).request().named_parameters);
    const auto drafts = app.state("drafts", ShaderParameterDrafts{});
    for (const auto& action : editor.schema.actions())
        (void)take(app.command(Command(action, action).run([&, action](Change& change) {
            if (!change.edited()) return;
            auto next = drafts.read();
            next[action] = *change.edited();
            change.set(drafts, std::move(next));
        })));
    take(app.mount([&] {
        return Column({take(ShaderParameterEditor(
                           editor, take(shader_parameter_observations(editor, values.read(), drafts.read())))),
                       Stack({}).id("preview").width(80.f).height(40.f).fill(
                           Shader("aurora").params(values.read()).fallback(teal))})
            .id("root");
    }));
    const auto painted = [&] {
        for (const auto& command : app.frame().commands)
            if (const auto* rect = std::get_if<DrawRect>(&command); rect && rect->procedural)
                return *rect->procedural->named_parameters;
        throw std::runtime_error("The preview's fill is missing from paint");
    };
    check(painted() == values.read() && take(app.semantic("aurora-glow")).value == "0.5",
          "The editor and preview must show the request's values");
    // The host commits a component's draft into the values, as on Enter.
    const auto commit = [&](const std::string& action) {
        return app.update([&](Change& change) {
            auto committed = commit_shader_parameter(editor, values.read(), action, drafts.read().at(action).text);
            if (!committed)
                return change.fail(committed.diagnostics.front().code, committed.diagnostics.front().message);
            auto rest = drafts.read();
            rest.erase(action);
            change.set(values, std::move(*committed.value));
            change.set(drafts, std::move(rest));
        });
    };
    (void)take(app.update([](Change& change) { change.focus("aurora-tint-g"); }));
    (void)take(
        app.dispatch({std::chrono::microseconds{1}, KeyDown{Key::a, {.control = true}}}, CommandSource::keyboard));
    (void)take(app.dispatch({std::chrono::microseconds{2}, kumihimo::TextInput{"0.8"}}, CommandSource::keyboard));
    check(drafts.read().at("shader.tint.g").text == "0.8" && take(app.semantic("aurora-tint-g")).value == "0.8" &&
              painted().at("tint") == ProceduralValue{teal},
          "Typing must edit the component's draft and leave the paint");
    take(commit("shader.tint.g"));
    check(painted().at("tint") == ProceduralValue{Color{0, .8f, .5f, 1}} && drafts.read().empty(),
          "A committed draft must repaint the preview");
    // A draft outside the editor range never reaches the request.
    (void)take(app.update([&](Change& change) {
        change.set(drafts, ShaderParameterDrafts{{"shader.glow", take(make_text_edit_state(92, "9"))}});
    }));
    const auto accepted = values.read();
    check(!commit("shader.glow") && values.read() == accepted, "A draft outside the range must keep the values");
    // Declarations that the edited values no longer satisfy reject the change and keep the last good paint.
    auto renamed = catalog;
    renamed.fills["aurora"].parameters[1].name = "offset";
    const auto frame = app.frame();
    check(!app.update([&](Change& change) { change.shaders(renamed); }) && app.frame() == frame &&
              values.read() == accepted,
          "Incompatible declarations must keep the accepted values and paint");
}
} // namespace

int main() {
    try {
        schema();
        observations_and_commits();
        tool();
        std::cout << "Shader parameter editor checks passed\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
