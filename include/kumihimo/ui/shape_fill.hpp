#pragma once

#include <kumihimo/style/custom_shape.hpp>
#include <kumihimo/style/gradient.hpp>
#include <kumihimo/style/procedural_fill.hpp>
#include <kumihimo/style/shader_parameters.hpp>
#include <kumihimo/style/style_sheet.hpp>
#include <string>
#include <variant>

namespace kumihimo::authoring {

class Fill;
class Shape;

// A backend-registered procedural fill (Slang profile fill-v1 or fill-texture-v1), requested by its logical
// identity with values named after the fields of its Parameters struct. Each builder returns a changed copy; a later
// value for one name replaces the earlier one. A backend that lacks the shader, such as the CPU reference, paints
// the fallback instead, which is transparent unless given. The request is validated where the element is lowered.
class Shader final {
public:
    explicit Shader(std::string identity);
    Shader param(std::string name, ProceduralValue value) const;
    Shader param(std::string name, double value) const; // A number, so integer and double literals convert.
    Shader params(const NamedShaderParameters&) const;  // Each value replaces the one of its name.
    // Gives every declared parameter that has no value yet the declaration's editor default, if it has one.
    Shader defaults(const ShaderParameters&) const;
    // Samples the track into the named value at the host's paint time.
    Shader animate(std::string name, ShaderParameterTrack track) const;
    Shader time(float phase) const;     // The shader time at host time 0.
    Shader time_rate(float rate) const; // Shader seconds per host second; 0 is a static fill.
    Shader opacity(float) const;
    Shader fallback(Color) const;
    Shader fallback(Gradient) const;
    const ProceduralFill& request() const noexcept { return request_; }

private:
    ProceduralFill request_;
    std::variant<Color, Gradient> fallback_ = Color{};
    friend class Fill;
};

// A background fill: one solid color, one gradient or one procedural shader with its fallback. Declaring a fill
// replaces all three, so switching an element from one kind to another leaves no earlier paint behind and leaves its
// structure, layout and input unchanged.
class Fill final {
public:
    Fill(Color);
    Fill(Gradient);
    Fill(LinearGradient);
    Fill(RadialGradient);
    Fill(ConicGradient);
    Fill(Shader);
    // background, background_gradient and background_procedural, for a style rule or a theme of the same paint.
    StyleDeclarations declarations() const;

private:
    StyleDeclarations declarations_;
};
Fill Solid(Color);

// A backend-registered signed-distance shape (Slang profile sdf-v1), requested by its logical identity with values
// named after the fields of its Parameters struct, as for Shader. A backend that lacks the shader draws the fallback
// built-in shape, a rectangle unless given. Input, layout, borders and clipping keep the rectangular box.
class Sdf final {
public:
    explicit Sdf(std::string identity);
    Sdf param(std::string name, ProceduralValue value) const;
    Sdf param(std::string name, double value) const;
    Sdf params(const NamedShaderParameters&) const;
    Sdf defaults(const ShaderParameters&) const;
    Sdf animate(std::string name, ShaderParameterTrack track) const;
    Sdf time(float phase) const;
    Sdf time_rate(float rate) const;
    Sdf stroke(float width, Color) const; // Centered on the contour, in logical units.
    Sdf glow(float radius, Color) const;  // Outside the contour, fading to transparent at the radius.
    // Takes the built-in geometry of the shape: a fallback given as another Sdf uses that one's fallback.
    Sdf fallback(const Shape&) const;
    const CustomShape& request() const noexcept { return request_; }

private:
    CustomShape request_;
    FillShape fallback_shape_ = FillShape::rectangle;
    float fallback_radius_ = 0;
    friend class Shape;
};

// The background's geometry: a built-in rectangle with rounded corners, an ellipse or a signed-distance shader with
// its built-in fallback. Declaring a shape replaces background_shape, corner_radius and background_custom_shape;
// the radius also rounds the element's borders, outlines and shadows, as corner_radius always does.
class Shape final {
public:
    Shape(Sdf);
    StyleDeclarations declarations() const;

private:
    Shape(FillShape shape, float radius) : shape_(shape), radius_(radius) {}
    FillShape shape_ = FillShape::rectangle;
    float radius_ = 0;
    std::optional<CustomShape> custom_;
    friend Shape RoundedRect(float);
    friend Shape Ellipse();
    friend class Sdf;
};
Shape RoundedRect(float radius = 0); // A radius of 0 is a plain rectangle.
Shape Ellipse();

} // namespace kumihimo::authoring
