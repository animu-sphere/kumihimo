#include <kumihimo/ui/shape_fill.hpp>

namespace kumihimo::authoring {
namespace {
// Adds a named value to a request, starting its map on the first name.
template<class Request> void name_value(Request& request, std::string name, ProceduralValue value) {
    if (!request.named_parameters) request.named_parameters.emplace();
    (*request.named_parameters)[std::move(name)] = std::move(value);
}
template<class Request> void default_values(Request& request, const ShaderParameters& declaration) {
    for (const auto& parameter : declaration.parameters)
        if (parameter.editor && parameter.editor->default_value &&
            !(request.named_parameters && request.named_parameters->contains(parameter.name)))
            name_value(request, parameter.name, *parameter.editor->default_value);
}
template<class Builder, class Change> Builder changed(const Builder& builder, Change change) {
    auto copy = builder;
    change(copy);
    return copy;
}
StyleDeclarations painted(Color color, std::optional<Gradient> gradient, std::optional<ProceduralFill> shader) {
    StyleDeclarations style;
    style.background = color;
    style.background_gradient = std::move(gradient);
    style.background_procedural = std::move(shader);
    return style;
}
} // namespace

Shader::Shader(std::string identity) { request_.shader = std::move(identity); }
Shader Shader::param(std::string name, ProceduralValue value) const {
    return changed(*this, [&](Shader& s) { name_value(s.request_, std::move(name), std::move(value)); });
}
Shader Shader::param(std::string name, double value) const {
    return param(std::move(name), ProceduralValue{float(value)});
}
Shader Shader::params(const NamedShaderParameters& values) const {
    return changed(*this, [&](Shader& s) {
        for (const auto& [name, value] : values) name_value(s.request_, name, value);
    });
}
Shader Shader::defaults(const ShaderParameters& declaration) const {
    return changed(*this, [&](Shader& s) { default_values(s.request_, declaration); });
}
Shader Shader::animate(std::string name, ShaderParameterTrack track) const {
    return changed(*this, [&](Shader& s) { s.request_.parameter_animation[std::move(name)] = std::move(track); });
}
Shader Shader::time(float phase) const {
    return changed(*this, [&](Shader& s) { s.request_.time = phase; });
}
Shader Shader::time_rate(float rate) const {
    return changed(*this, [&](Shader& s) { s.request_.time_rate = rate; });
}
Shader Shader::opacity(float opacity) const {
    return changed(*this, [&](Shader& s) { s.request_.opacity = opacity; });
}
Shader Shader::fallback(Color color) const {
    return changed(*this, [&](Shader& s) { s.fallback_ = color; });
}
Shader Shader::fallback(Gradient gradient) const {
    return changed(*this, [&](Shader& s) { s.fallback_ = std::move(gradient); });
}

Fill::Fill(Color color) : declarations_(painted(color, std::nullopt, std::nullopt)) {}
Fill::Fill(Gradient gradient) : declarations_(painted(Color{}, std::move(gradient), std::nullopt)) {}
Fill::Fill(LinearGradient gradient) : Fill(Gradient{std::move(gradient)}) {}
Fill::Fill(RadialGradient gradient) : Fill(Gradient{std::move(gradient)}) {}
Fill::Fill(ConicGradient gradient) : Fill(Gradient{std::move(gradient)}) {}
Fill::Fill(Shader shader) {
    if (auto* gradient = std::get_if<Gradient>(&shader.fallback_))
        declarations_ = painted(Color{}, std::move(*gradient), std::move(shader.request_));
    else
        declarations_ = painted(std::get<Color>(shader.fallback_), std::nullopt, std::move(shader.request_));
}
StyleDeclarations Fill::declarations() const { return declarations_; }
Fill Solid(Color color) { return Fill(color); }

Sdf::Sdf(std::string identity) { request_.shader = std::move(identity); }
Sdf Sdf::param(std::string name, ProceduralValue value) const {
    return changed(*this, [&](Sdf& s) { name_value(s.request_, std::move(name), std::move(value)); });
}
Sdf Sdf::param(std::string name, double value) const { return param(std::move(name), ProceduralValue{float(value)}); }
Sdf Sdf::params(const NamedShaderParameters& values) const {
    return changed(*this, [&](Sdf& s) {
        for (const auto& [name, value] : values) name_value(s.request_, name, value);
    });
}
Sdf Sdf::defaults(const ShaderParameters& declaration) const {
    return changed(*this, [&](Sdf& s) { default_values(s.request_, declaration); });
}
Sdf Sdf::animate(std::string name, ShaderParameterTrack track) const {
    return changed(*this, [&](Sdf& s) { s.request_.parameter_animation[std::move(name)] = std::move(track); });
}
Sdf Sdf::time(float phase) const {
    return changed(*this, [&](Sdf& s) { s.request_.time = phase; });
}
Sdf Sdf::time_rate(float rate) const {
    return changed(*this, [&](Sdf& s) { s.request_.time_rate = rate; });
}
Sdf Sdf::stroke(float width, Color color) const {
    return changed(*this, [&](Sdf& s) { s.request_.stroke = SdfStroke{width, color}; });
}
Sdf Sdf::glow(float radius, Color color) const {
    return changed(*this, [&](Sdf& s) { s.request_.glow = SdfGlow{radius, color}; });
}
Sdf Sdf::fallback(const Shape& shape) const {
    return changed(*this, [&](Sdf& s) {
        s.fallback_shape_ = shape.shape_;
        s.fallback_radius_ = shape.radius_;
    });
}

Shape::Shape(Sdf sdf) : shape_(sdf.fallback_shape_), radius_(sdf.fallback_radius_), custom_(std::move(sdf.request_)) {}
StyleDeclarations Shape::declarations() const {
    StyleDeclarations style;
    style.background_shape = shape_;
    style.corner_radius = radius_;
    style.background_custom_shape = custom_;
    return style;
}
Shape RoundedRect(float radius) { return Shape(FillShape::rectangle, radius); }
Shape Ellipse() { return Shape(FillShape::ellipse, 0); }

} // namespace kumihimo::authoring
