// The header shader_handles.cmake wrote from fixtures/shader_handles, a shader set whose fill, shape and effect share a name
// and whose shape has parameters that C++ cannot name as they are.
#include "handles.hpp"
#include <kumihimo/style/shader_set.hpp>
#include <kumihimo/ui/authoring.hpp>
#include "../check.hpp"
#include <fstream>
#include <iostream>
#include <iterator>
#include <optional>
#include <string>

using namespace kumihimo;
using namespace kumihimo::authoring;
using kumihimo::test::check;
namespace fills = test_app::shaders::fills;
namespace shapes = test_app::shaders::shapes;
namespace effects = test_app::shaders::effects;

namespace {
constexpr Color navy{.1f, .2f, .4f, 1};

// What compiles: a parameter takes its own kind, by its own shader's handle.
template<class Request, class Handle, class Value>
concept Takes = requires(Request request, Handle handle, Value value) { request.param(handle, value); };
template<class Request, class Handle, class T>
concept Animates =
    requires(Request request, Handle handle, TypedShaderTrack<T> track) { request.animate(handle, track); };
template<class S>
concept DeclaresTop = requires { S::top; };
using Wash = ShaderOf<fills::wash>;
using WashShape = SdfOf<shapes::wash>;
static_assert(Takes<Wash, decltype(fills::wash::top), Color> && Takes<Wash, decltype(fills::wash::cycles), float> &&
              Takes<Wash, decltype(fills::wash::cycles), int> && Takes<Wash, decltype(fills::wash::band), Point> &&
              Takes<Wash, decltype(fills::wash::tiles), ImageHandle>);
static_assert(!Takes<Wash, decltype(fills::wash::top), float> && !Takes<Wash, decltype(fills::wash::cycles), Color> &&
              !Takes<Wash, decltype(fills::wash::band), Color> && !Takes<Wash, decltype(fills::wash::tiles), Point>);
static_assert(!Takes<Wash, decltype(shapes::wash::cycles), float> &&
              !Takes<WashShape, decltype(fills::wash::cycles), float> && !Takes<Wash, const char*, float>);
static_assert(Animates<Wash, decltype(fills::wash::top), Color> && !Animates<Wash, decltype(fills::wash::top), float> &&
              !Animates<WashShape, decltype(fills::wash::cycles), float> &&
              !Animates<Wash, decltype(fills::wash::tiles), Color>);
static_assert(DeclaresTop<fills::wash> && !DeclaresTop<fills::signed_> && !DeclaresTop<shapes::wash>);
static_assert(FillShaderType<fills::wash> && FillShaderType<fills::signed_> && !FillShaderType<shapes::wash> &&
              ShapeShaderType<shapes::wash> && !ShapeShaderType<fills::wash>);
static_assert(fills::wash::identity == "app.wash" && fills::signed_::identity == "app.signed" &&
              fills::wash::profile == ShaderProfile::fill_texture_v1 &&
              fills::signed_::profile == ShaderProfile::fill_v1 && shapes::wash::profile == ShaderProfile::sdf_v1);
static_assert(EffectShaderType<effects::wash> && !EffectShaderType<fills::wash> && !FillShaderType<effects::wash> &&
              !ShapeShaderType<effects::wash> && effects::wash::identity == "app.wash" &&
              effects::wash::amount.name() == "amount" && effects::wash::wash_.name() == "wash");
// Names that C++ or the generated type takes, and the parameter that such a name would become.
static_assert(shapes::wash::wash__.name() == "wash" && shapes::wash::wash_.name() == "wash_" &&
              shapes::wash::identity_.name() == "identity" && shapes::wash::union_.name() == "union");

std::optional<std::string> read(std::string_view file) {
    std::ifstream input(std::string(KUMIHIMO_FIXTURE_DIR "/") + std::string(file), std::ios::binary);
    if (!input) return std::nullopt;
    return std::string{std::istreambuf_iterator<char>(input), {}};
}
ShaderParameters declaration(std::string_view file) {
    auto loaded = load_shader_parameters(read(file).value());
    check(bool(loaded), "A fixture manifest does not load");
    return std::move(*loaded.value);
}

void requests_match_their_declarations() {
    check(bool(load_shader_set(read("handles.json").value())), "The fixture set does not load");
    const auto fill = Wash()
                          .param(fills::wash::top, navy)
                          .param(fills::wash::cycles, 2)
                          .param(fills::wash::band, {.5f, .25f})
                          .param(fills::wash::tiles, ImageHandle{7});
    check(check_shader_values(fill.request(), declaration("procedural.wash.parameters.json"), "").empty(),
          "A fill given every handle does not satisfy its declaration");
    const auto shape = WashShape()
                           .param(shapes::wash::wash__, .5)
                           .param(shapes::wash::wash_, {1, 2})
                           .param(shapes::wash::identity_, navy)
                           .param(shapes::wash::union_, 1)
                           .param(shapes::wash::cycles, 3);
    check(check_shader_values(shape.request(), declaration("shape.wash.parameters.json"), "").empty(),
          "A shape given every handle does not satisfy its declaration");
    check(!check_shader_values(Wash().request(), declaration("procedural.wash.parameters.json"), "").empty(),
          "Missing values are left to the declaration check");
}

void typed_requests_equal_named_ones() {
    const auto typed = Wash()
                           .param(fills::wash::cycles, 2)
                           .animate(fills::wash::top, {{{0, navy}, {1.5f, {1, 1, 1, 1}}}, Easing::ease_in_out, true})
                           .time(.5f)
                           .time_rate(2)
                           .opacity(.75f)
                           .fallback(navy);
    const auto named = Shader("app.wash")
                           .param("cycles", 2)
                           .animate("top", {{{0, navy}, {1.5f, Color{1, 1, 1, 1}}}, Easing::ease_in_out, true})
                           .time(.5f)
                           .time_rate(2)
                           .opacity(.75f)
                           .fallback(navy);
    check(typed.request() == named.request() && Fill(typed).declarations() == Fill(named).declarations(),
          "A typed fill differs from the one its names make");
    const auto typed_shape = WashShape()
                                 .animate(shapes::wash::cycles, {{{0, 1}, {1, 3}}})
                                 .time(1)
                                 .time_rate(3)
                                 .stroke(2, navy)
                                 .glow(4, navy)
                                 .fallback(Ellipse());
    const auto named_shape = Sdf("app.wash")
                                 .animate("cycles", {{{0, 1.f}, {1, 3.f}}})
                                 .time(1)
                                 .time_rate(3)
                                 .stroke(2, navy)
                                 .glow(4, navy)
                                 .fallback(Ellipse());
    check(typed_shape.request() == named_shape.request() &&
              Shape(typed_shape).declarations() == Shape(named_shape).declarations(),
          "A typed shape differs from the one its names make");
    auto declared = declaration("procedural.wash.parameters.json");
    declared.parameters[1].editor.emplace().default_value = 4.f;
    check(Wash().defaults(declared).request() == Shader("app.wash").defaults(declared).request(),
          "Typed requests take the declaration's defaults differently");
    // An element takes both without naming Fill or Shape.
    (void)Column({}).fill(typed).shape(typed_shape);
}

void handles_read_values() {
    const NamedShaderParameters values{{"cycles", 2.f}, {"top", Point{1, 2}}};
    const auto* cycles = fills::wash::cycles.find(values);
    check(cycles && *cycles == 2, "A handle does not read its value");
    check(!fills::wash::top.find(values) && !fills::wash::band.find(values),
          "A handle reads a value of another kind or a missing one");
}
} // namespace

int main() {
    try {
        requests_match_their_declarations();
        typed_requests_equal_named_ones();
        handles_read_values();
        std::cout << "Shader handle checks passed\n";
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
