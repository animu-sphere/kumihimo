#pragma once

#include <kumihimo/style/procedural_fill.hpp>
#include <kumihimo/style/shader_parameters.hpp>
#include <concepts>
#include <string_view>
#include <variant>
#include <vector>

namespace kumihimo {

// The C++ type of each ProceduralValueKind.
template<class T>
concept ShaderParameterType =
    std::same_as<T, float> || std::same_as<T, Point> || std::same_as<T, Color> || std::same_as<T, ImageHandle>;

// Names one declared parameter of one shader with its type. `Shader` is a type that stands for the shader, such as
// the build generates from a shader set, so a handle fits only requests for its own shader. A handle holds what the
// header was generated from; a renderer and a ShaderCatalog still check requests against the loaded declaration.
template<class Shader, ShaderParameterType T> class ShaderParameterHandle final {
public:
    using Value = T;
    constexpr explicit ShaderParameterHandle(const char* name) noexcept : name_(name) {} // Borrows the name.
    constexpr std::string_view name() const noexcept { return name_; }
    // The parameter's value in a request of this shader, or null when the values lack it or hold another kind.
    const T* find(const NamedShaderParameters& values) const {
        const auto found = values.find(name_);
        return found == values.end() ? nullptr : std::get_if<T>(&found->second);
    }

private:
    std::string_view name_;
};

// A type that stands for a shader: its logical identity and the profile it was reflected with.
template<class S>
concept ShaderType = requires {
    { S::identity } -> std::convertible_to<std::string_view>;
    { S::profile } -> std::convertible_to<ShaderProfile>;
};
template<class S>
concept FillShaderType =
    ShaderType<S> && (S::profile == ShaderProfile::fill_v1 || S::profile == ShaderProfile::fill_texture_v1);
template<class S>
concept ShapeShaderType = ShaderType<S> && S::profile == ShaderProfile::sdf_v1;
template<class S>
concept EffectShaderType = ShaderType<S> && S::profile == ShaderProfile::effect_v1;

// ShaderParameterTrack whose keys have the parameter's type. Textures do not animate.
template<ShaderParameterType T> struct TypedShaderKeyframe {
    float time = 0;
    T value{};
};
template<ShaderParameterType T>
    requires(!std::same_as<T, ImageHandle>)
struct TypedShaderTrack {
    std::vector<TypedShaderKeyframe<T>> keyframes;
    Easing easing = Easing::linear;
    bool repeat = false;
    ShaderParameterTrack untyped() const {
        ShaderParameterTrack track{{}, easing, repeat};
        track.keyframes.reserve(keyframes.size());
        for (const auto& key : keyframes) track.keyframes.push_back({key.time, key.value});
        return track;
    }
};

} // namespace kumihimo
