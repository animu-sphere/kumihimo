#pragma once

#include <kumihimo/style/shader_handle.hpp>
#include <kumihimo/ui/shape_fill.hpp>
#include <string>
#include <type_traits>
#include <utility>

namespace kumihimo::authoring {

// What a typed `param` takes for a parameter: its type, or a double for a number, as Shader::param does.
template<ShaderParameterType T> using ShaderArgument = std::conditional_t<std::same_as<T, float>, double, T>;

// Shader for one shader the build generated a type for (see kumihimo_add_shader_set's CPP_NAMESPACE). It takes that
// shader's own parameter handles, so an unknown name, a value of another kind and another shader's parameter do not
// compile. Whether every parameter has a value is checked with the declaration, as for Shader. Converts to a Fill;
// `untyped` gives the Shader itself.
template<FillShaderType S> class ShaderOf final {
public:
    ShaderOf() : shader_(std::string(std::string_view(S::identity))) {}
    // The handle selects T, so braces and literals convert to the parameter's type.
    template<ShaderParameterType T>
    ShaderOf param(ShaderParameterHandle<S, T> handle, std::type_identity_t<ShaderArgument<T>> value) const {
        return ShaderOf(shader_.param(std::string(handle.name()), std::move(value)));
    }
    template<ShaderParameterType T>
        requires(!std::same_as<T, ImageHandle>)
    ShaderOf animate(ShaderParameterHandle<S, T> handle, const std::type_identity_t<TypedShaderTrack<T>>& track) const {
        return ShaderOf(shader_.animate(std::string(handle.name()), track.untyped()));
    }
    ShaderOf defaults(const ShaderParameters& declaration) const { return ShaderOf(shader_.defaults(declaration)); }
    ShaderOf time(float phase) const { return ShaderOf(shader_.time(phase)); }
    ShaderOf time_rate(float rate) const { return ShaderOf(shader_.time_rate(rate)); }
    ShaderOf opacity(float opacity) const { return ShaderOf(shader_.opacity(opacity)); }
    ShaderOf fallback(Color color) const { return ShaderOf(shader_.fallback(color)); }
    ShaderOf fallback(Gradient gradient) const { return ShaderOf(shader_.fallback(std::move(gradient))); }
    const Shader& untyped() const noexcept { return shader_; }
    const ProceduralFill& request() const noexcept { return shader_.request(); }
    operator Fill() const { return Fill(shader_); }

private:
    explicit ShaderOf(Shader shader) : shader_(std::move(shader)) {}
    Shader shader_;
};

// Sdf for one shape the build generated a type for, as ShaderOf is for a fill. Converts to a Shape.
template<ShapeShaderType S> class SdfOf final {
public:
    SdfOf() : sdf_(std::string(std::string_view(S::identity))) {}
    template<ShaderParameterType T>
    SdfOf param(ShaderParameterHandle<S, T> handle, std::type_identity_t<ShaderArgument<T>> value) const {
        return SdfOf(sdf_.param(std::string(handle.name()), std::move(value)));
    }
    template<ShaderParameterType T>
        requires(!std::same_as<T, ImageHandle>)
    SdfOf animate(ShaderParameterHandle<S, T> handle, const std::type_identity_t<TypedShaderTrack<T>>& track) const {
        return SdfOf(sdf_.animate(std::string(handle.name()), track.untyped()));
    }
    SdfOf defaults(const ShaderParameters& declaration) const { return SdfOf(sdf_.defaults(declaration)); }
    SdfOf time(float phase) const { return SdfOf(sdf_.time(phase)); }
    SdfOf time_rate(float rate) const { return SdfOf(sdf_.time_rate(rate)); }
    SdfOf stroke(float width, Color color) const { return SdfOf(sdf_.stroke(width, color)); }
    SdfOf glow(float radius, Color color) const { return SdfOf(sdf_.glow(radius, color)); }
    SdfOf fallback(const Shape& shape) const { return SdfOf(sdf_.fallback(shape)); }
    const Sdf& untyped() const noexcept { return sdf_; }
    const CustomShape& request() const noexcept { return sdf_.request(); }
    operator Shape() const { return Shape(sdf_); }

private:
    explicit SdfOf(Sdf sdf) : sdf_(std::move(sdf)) {}
    Sdf sdf_;
};

} // namespace kumihimo::authoring
