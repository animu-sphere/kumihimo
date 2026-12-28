#include <kumihimo/style/vector_image.hpp>
#include "../detail/path_geometry.hpp"
#include "../detail/svg_syntax.hpp"
#include "../detail/vector_image_cache.hpp"
#include <array>
#include <cmath>
#include <limits>
#include <list>
#include <map>
#include <mutex>
#include <numbers>
#include <span>
#include <string>
#include <unordered_map>

namespace kumihimo {

namespace {

using detail::SvgScanner;

struct Attribute {
    std::string_view name;
    std::string value;      // Entities decoded.
    std::size_t offset = 0; // Start of the value in the document.
};

struct Paint {
    bool none = false;
    bool current = false; // currentColor, resolved against `color` where the shape paints.
    Color color;
    // The ID of a gradient that paints in place of the members above, which then say what does when it cannot.
    std::string server = {};
    std::size_t offset = 0; // Of the reference.
};

// Inherited presentation state.
struct Inherited {
    Paint fill{false, false, Color{0, 0, 0, 1}};
    FillRule fill_rule = FillRule::nonzero;
    float fill_opacity = 1;
    Paint stroke{true, false, {}};
    float stroke_width = 1;
    float stroke_opacity = 1;
    StrokeCap cap = StrokeCap::butt;
    StrokeJoin join = StrokeJoin::miter;
    float miter_limit = 4;
    std::optional<Color> current; // SVG `color`; empty: the host's color.
    bool visible = true;
    bool linear_interpolation = false; // color-interpolation="linearRGB", which only a gradient would read.
};

// Properties that apply to one element only.
struct Local {
    float opacity = 1;
    Affine2D transform;
    bool display = true;
    Paint stop{false, false, Color{0, 0, 0, 1}}; // stop-color and stop-opacity.
    float stop_opacity = 1;
};

// A linearGradient as it is written.
struct Gradient {
    bool bounding_box = true; // Its coordinates are fractions of the painted shape's bounds.
    double x1 = 0, y1 = 0, x2 = 1, y2 = 0;
    Affine2D transform;
    std::vector<VectorStop> stops;
};
// A paint that names a gradient, which can follow the shape in the document.
struct Reference {
    std::size_t element = 0; // The shape's index.
    bool stroke = false;
    bool fallback = false; // The paint holds one.
    std::string id;
    std::size_t offset = 0;
};

struct Box {
    double left = INFINITY, top = INFINITY, right = -INFINITY, bottom = -INFINITY;
    void add(double x, double y) {
        left = std::min(left, x);
        top = std::min(top, y);
        right = std::max(right, x);
        bottom = std::max(bottom, y);
    }
};
// The bounds of what a path draws, by the extremes of its curves and not their control points.
Box path_bounds(const VectorPath& path) {
    Box box;
    Point from, start;
    std::size_t next = 0;
    for (const auto verb : path.verbs) {
        const auto* p = path.points.data() + next;
        next += verb_points(verb);
        if (verb == PathVerb::move) {
            from = start = p[0];
            continue;
        }
        box.add(from.x, from.y);
        if (verb == PathVerb::close) {
            from = start;
            continue;
        }
        const auto curve = [&](const auto& at, std::initializer_list<double> shares) {
            for (const double t : shares)
                if (t > 0 && t < 1) box.add(at(t, &Point::x), at(t, &Point::y));
        };
        if (verb == PathVerb::quadratic) {
            const auto at = [&](double t, float Point::* axis) {
                const double u = 1 - t;
                return u * u * from.*axis + 2 * u * t * p[0].*axis + t * t * p[1].*axis;
            };
            const auto extreme = [&](float Point::* axis) {
                const double a = double(from.*axis) - p[0].*axis;
                return a / (a - p[0].*axis + p[1].*axis);
            };
            curve(at, {extreme(&Point::x), extreme(&Point::y)});
        } else if (verb == PathVerb::cubic) {
            const auto at = [&](double t, float Point::* axis) {
                const double u = 1 - t;
                return u * u * u * from.*axis + 3 * u * u * t * p[0].*axis + 3 * u * t * t * p[1].*axis +
                       t * t * t * p[2].*axis;
            };
            for (const auto axis : {&Point::x, &Point::y}) {
                // The derivative over three: a t^2 + 2 b t + c.
                const double d0 = double(p[0].*axis) - from.*axis, d1 = double(p[1].*axis) - p[0].*axis,
                             d2 = double(p[2].*axis) - p[1].*axis;
                const double a = d0 - 2 * d1 + d2, b = d1 - d0, c = d0;
                const double root = std::sqrt(b * b - a * c); // NaN without an extreme.
                const double q = -(b + std::copysign(root, b));
                curve(at, {q / a, c / q});
            }
        }
        from = p[verb_points(verb) - 1];
        box.add(from.x, from.y);
    }
    return box;
}

Affine2D multiply(const Affine2D& m, const Affine2D& n) {
    const auto f = [](double v) { return float(v); };
    return {f(double(m.a) * n.a + double(m.c) * n.b),          f(double(m.b) * n.a + double(m.d) * n.b),
            f(double(m.a) * n.c + double(m.c) * n.d),          f(double(m.b) * n.c + double(m.d) * n.d),
            f(double(m.a) * n.tx + double(m.c) * n.ty + m.tx), f(double(m.b) * n.tx + double(m.d) * n.ty + m.ty)};
}

struct Named {
    std::string_view name;
    std::array<std::uint8_t, 3> rgb;
};
// CSS basic colors plus a few common extended keywords.
constexpr Named named_colors[] = {
    {"black", {0, 0, 0}},          {"silver", {192, 192, 192}},    {"gray", {128, 128, 128}},
    {"grey", {128, 128, 128}},     {"white", {255, 255, 255}},     {"maroon", {128, 0, 0}},
    {"red", {255, 0, 0}},          {"purple", {128, 0, 128}},      {"fuchsia", {255, 0, 255}},
    {"magenta", {255, 0, 255}},    {"green", {0, 128, 0}},         {"lime", {0, 255, 0}},
    {"olive", {128, 128, 0}},      {"yellow", {255, 255, 0}},      {"navy", {0, 0, 128}},
    {"blue", {0, 0, 255}},         {"teal", {0, 128, 128}},        {"aqua", {0, 255, 255}},
    {"cyan", {0, 255, 255}},       {"orange", {255, 165, 0}},      {"darkgray", {169, 169, 169}},
    {"darkgrey", {169, 169, 169}}, {"lightgray", {211, 211, 211}}, {"lightgrey", {211, 211, 211}},
};

std::string_view trim(std::string_view text) {
    while (!text.empty() && SvgScanner::space(text.front())) text.remove_prefix(1);
    while (!text.empty() && SvgScanner::space(text.back())) text.remove_suffix(1);
    return text;
}

bool equals_ignoring_case(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        const auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? char(c + 32) : c; };
        if (lower(a[i]) != lower(b[i])) return false;
    }
    return true;
}

class SvgParser {
public:
    explicit SvgParser(std::string_view text) : text_(text), scan_(text) {}

    Result<VectorImage> parse() {
        if (!prolog()) return failure();
        if (scan_.done() || scan_.peek() != '<') return fail("invalid_svg", "Expected the svg root element.");
        if (!root()) return failure();
        if (!misc()) return failure();
        if (!scan_.done()) return fail("invalid_svg", "Expected the end of the document after the svg element.");
        if (!paint_gradients()) return failure();
        return {std::move(image_), {}};
    }

private:
    // ---- Diagnostics

    Result<VectorImage> failure() { return {{}, {*error_}}; }
    Result<VectorImage> fail(std::string code, std::string message) {
        error(std::move(code), std::move(message), scan_.offset());
        return failure();
    }
    bool error(std::string code, std::string message, std::size_t at) {
        if (!error_) error_ = Diagnostic{std::move(code), Severity::error, "", std::move(message), at, {}};
        return false;
    }
    bool unsupported(std::string message, std::size_t at) { return error("unsupported_svg", std::move(message), at); }
    bool invalid(std::string message, std::size_t at) { return error("invalid_svg", std::move(message), at); }

    // ---- Markup

    static bool name_char(char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' ||
               c == ':' || c == '.' || static_cast<unsigned char>(c) >= 0x80;
    }
    std::string_view name() {
        const auto begin = scan_.position();
        while (!scan_.done() && name_char(scan_.peek())) scan_.advance();
        return text_.substr(begin, scan_.position() - begin);
    }
    // Skips `<?...?>`, `<!--...-->` and a DOCTYPE without an internal subset; whitespace between them.
    bool misc() {
        for (;;) {
            scan_.skip_space();
            if (scan_.consume("<?")) {
                if (!skip_past("?>")) return invalid("Unterminated processing instruction.", scan_.offset());
            } else if (scan_.consume("<!--")) {
                if (!skip_past("-->")) return invalid("Unterminated comment.", scan_.offset());
            } else {
                return true;
            }
        }
    }
    bool prolog() {
        scan_.consume("\xEF\xBB\xBF"); // UTF-8 byte order mark.
        if (!misc()) return false;
        if (scan_.rest().starts_with("<!DOCTYPE")) {
            const auto at = scan_.offset();
            while (!scan_.done() && scan_.peek() != '>') {
                if (scan_.peek() == '[') return unsupported("Internal DTD subsets are not supported.", at);
                scan_.advance();
            }
            if (scan_.done()) return invalid("Unterminated DOCTYPE.", at);
            scan_.advance();
            return misc();
        }
        return true;
    }
    bool skip_past(std::string_view end) {
        const auto found = scan_.rest().find(end);
        if (found == std::string_view::npos) return false;
        for (std::size_t i = 0; i < found + end.size(); ++i) scan_.advance();
        return true;
    }
    bool decode(std::string_view raw, std::size_t at, std::string& out) {
        out.clear();
        for (std::size_t i = 0; i < raw.size(); ++i) {
            if (raw[i] == '<') return invalid("Attribute values cannot contain '<'.", at + i);
            if (raw[i] != '&') {
                out += raw[i];
                continue;
            }
            const auto end = raw.find(';', i);
            if (end == std::string_view::npos) return invalid("Unterminated character reference.", at + i);
            const auto entity = raw.substr(i + 1, end - i - 1);
            if (entity == "amp")
                out += '&';
            else if (entity == "lt")
                out += '<';
            else if (entity == "gt")
                out += '>';
            else if (entity == "quot")
                out += '"';
            else if (entity == "apos")
                out += '\'';
            else if (entity.starts_with("#")) {
                unsigned long code = 0;
                const bool hex = entity.size() > 1 && (entity[1] == 'x' || entity[1] == 'X');
                const auto digits = entity.substr(hex ? 2 : 1);
                const auto result = std::from_chars(digits.data(), digits.data() + digits.size(), code, hex ? 16 : 10);
                if (digits.empty() || result.ec != std::errc{} || result.ptr != digits.data() + digits.size() ||
                    code == 0 || code > 0x10ffff || (code >= 0xd800 && code <= 0xdfff))
                    return invalid("Invalid character reference.", at + i);
                // UTF-8 encode.
                if (code < 0x80)
                    out += char(code);
                else if (code < 0x800) {
                    out += char(0xc0 | (code >> 6));
                    out += char(0x80 | (code & 0x3f));
                } else if (code < 0x10000) {
                    out += char(0xe0 | (code >> 12));
                    out += char(0x80 | ((code >> 6) & 0x3f));
                    out += char(0x80 | (code & 0x3f));
                } else {
                    out += char(0xf0 | (code >> 18));
                    out += char(0x80 | ((code >> 12) & 0x3f));
                    out += char(0x80 | ((code >> 6) & 0x3f));
                    out += char(0x80 | (code & 0x3f));
                }
            } else {
                return unsupported("Only the XML predefined entities and character references are supported.", at + i);
            }
            i = end;
        }
        return true;
    }

    struct Tag {
        std::string_view name;
        std::size_t offset = 0;
        std::vector<Attribute> attributes;
        bool empty = false; // Self-closing.
    };
    // Reads a start tag after '<'.
    bool start_tag(Tag& tag) {
        tag.offset = scan_.offset() - 1;
        tag.name = name();
        if (tag.name.empty()) return invalid("Expected an element name.", scan_.offset());
        for (;;) {
            const bool spaced = !scan_.done() && SvgScanner::space(scan_.peek());
            scan_.skip_space();
            if (scan_.consume("/>")) {
                tag.empty = true;
                return true;
            }
            if (scan_.consume(">")) return true;
            if (scan_.done()) return invalid("Unterminated start tag.", tag.offset);
            if (!spaced) return invalid("Separate attributes with whitespace.", scan_.offset());
            Attribute attribute;
            const auto name_at = scan_.offset();
            attribute.name = name();
            if (attribute.name.empty()) return invalid("Expected an attribute name.", name_at);
            scan_.skip_space();
            if (!scan_.consume("=")) return invalid("Expected '=' after the attribute name.", scan_.offset());
            scan_.skip_space();
            const char quote = scan_.peek();
            if (quote != '"' && quote != '\'') return invalid("Quote attribute values.", scan_.offset());
            scan_.advance();
            const auto value_begin = scan_.position();
            attribute.offset = scan_.offset();
            while (!scan_.done() && scan_.peek() != quote) scan_.advance();
            if (scan_.done()) return invalid("Unterminated attribute value.", attribute.offset);
            const auto raw = text_.substr(value_begin, scan_.position() - value_begin);
            scan_.advance();
            if (!decode(raw, attribute.offset, attribute.value)) return false;
            for (const auto& existing : tag.attributes)
                if (existing.name == attribute.name) return invalid("Duplicate attribute.", name_at);
            tag.attributes.push_back(std::move(attribute));
        }
    }
    // Skips content up to and including the end tag of `tag`; used for ignored elements.
    bool skip_element(const Tag& tag) {
        if (tag.empty) return true;
        for (;;) {
            if (!content_text()) return false;
            if (scan_.consume("</")) {
                const auto at = scan_.offset();
                const auto closing = name();
                scan_.skip_space();
                if (closing != tag.name || !scan_.consume(">"))
                    return invalid("Expected </" + std::string(tag.name) + ">.", at);
                return true;
            }
            scan_.advance(); // '<'
            Tag child;
            if (!start_tag(child) || !skip_element(child)) return false;
        }
    }
    // Skips character data, comments, CDATA and processing instructions up to the next tag.
    bool content_text() {
        for (;;) {
            while (!scan_.done() && scan_.peek() != '<') scan_.advance();
            if (scan_.done()) return invalid("Unexpected end of document inside an element.", scan_.offset());
            if (scan_.consume("<!--")) {
                if (!skip_past("-->")) return invalid("Unterminated comment.", scan_.offset());
            } else if (scan_.consume("<![CDATA[")) {
                if (!skip_past("]]>")) return invalid("Unterminated CDATA section.", scan_.offset());
            } else if (scan_.consume("<?")) {
                if (!skip_past("?>")) return invalid("Unterminated processing instruction.", scan_.offset());
            } else {
                return true;
            }
        }
    }

    // ---- Values

    bool length(const Attribute& a, double& value, bool allow_negative = true) {
        SvgScanner scan(a.value, a.offset);
        scan.skip_space();
        if (!scan.number(value)) return invalid("Expected a number.", scan.offset());
        if (!scan.consume("px") && !scan.done() && !SvgScanner::space(scan.peek()))
            return unsupported("Use unitless or px lengths.", scan.offset());
        scan.skip_space();
        if (!scan.done()) return invalid("Unexpected text after the length.", scan.offset());
        if (std::abs(value) > std::numeric_limits<float>::max())
            return invalid("Lengths must fit finite floats.", a.offset);
        if (!allow_negative && value < 0) return invalid("Use a nonnegative length.", a.offset);
        return true;
    }
    bool numbers(std::string_view text, std::size_t at, std::vector<double>& out) {
        out.clear();
        SvgScanner scan(text, at);
        scan.skip_space();
        while (!scan.done()) {
            double value;
            if (!scan.number(value)) return invalid("Expected a number.", scan.offset());
            if (std::abs(value) > std::numeric_limits<float>::max())
                return invalid("Numbers must fit finite floats.", scan.offset());
            out.push_back(value);
            scan.skip_separator();
        }
        return true;
    }
    bool opacity(const Attribute& a, float& value) {
        SvgScanner scan(a.value, a.offset);
        scan.skip_space();
        double number;
        if (!scan.number(number)) return invalid("Expected an opacity.", scan.offset());
        if (scan.consume("%")) number /= 100;
        scan.skip_space();
        if (!scan.done()) return invalid("Unexpected text after the opacity.", scan.offset());
        value = float(std::clamp(number, 0.0, 1.0));
        return true;
    }
    bool color(std::string_view text, std::size_t at, Color& out) {
        text = trim(text);
        const auto byte = [](double v) { return float(std::clamp(v, 0.0, 255.0) / 255.0); };
        if (text.starts_with("#")) {
            const auto hex = text.substr(1);
            unsigned value = 0;
            const auto result = std::from_chars(hex.data(), hex.data() + hex.size(), value, 16);
            if (result.ec != std::errc{} || result.ptr != hex.data() + hex.size() ||
                (hex.size() != 3 && hex.size() != 4 && hex.size() != 6 && hex.size() != 8))
                return invalid("Use #rgb, #rgba, #rrggbb or #rrggbbaa.", at);
            const auto nibble = [&](unsigned shift) { return ((value >> shift) & 0xf) * 17 / 255.0f; };
            const auto pair = [&](unsigned shift) { return ((value >> shift) & 0xff) / 255.0f; };
            switch (hex.size()) {
                case 3:
                    out = {nibble(8), nibble(4), nibble(0), 1};
                    break;
                case 4:
                    out = {nibble(12), nibble(8), nibble(4), nibble(0)};
                    break;
                case 6:
                    out = {pair(16), pair(8), pair(0), 1};
                    break;
                default:
                    out = {pair(24), pair(16), pair(8), pair(0)};
                    break;
            }
            return true;
        }
        for (const auto prefix : {std::string_view("rgba("), std::string_view("rgb(")}) {
            if (!text.starts_with(prefix)) continue;
            if (!text.ends_with(")")) return invalid("Close the rgb() color.", at);
            SvgScanner scan(text.substr(prefix.size(), text.size() - prefix.size() - 1), at + prefix.size());
            std::array<double, 4> channels{0, 0, 0, 255};
            std::size_t count = 0;
            scan.skip_space();
            while (!scan.done()) {
                if (count == 4) return invalid("rgb() takes three or four values.", scan.offset());
                double value;
                if (!scan.number(value)) return invalid("Expected a color channel.", scan.offset());
                const bool percent = scan.consume("%");
                channels[count] = count == 3 ? (percent ? value / 100 : value) * 255 : percent ? value * 2.55 : value;
                ++count;
                scan.skip_space();
                if (scan.peek() == ',' || scan.peek() == '/') {
                    scan.advance();
                    scan.skip_space();
                }
            }
            if (count < 3) return invalid("rgb() takes three or four values.", at);
            out = {byte(channels[0]), byte(channels[1]), byte(channels[2]), byte(channels[3])};
            return true;
        }
        for (const auto& entry : named_colors)
            if (equals_ignoring_case(text, entry.name)) {
                out = {entry.rgb[0] / 255.0f, entry.rgb[1] / 255.0f, entry.rgb[2] / 255.0f, 1};
                return true;
            }
        if (equals_ignoring_case(text, "transparent")) {
            out = {0, 0, 0, 0};
            return true;
        }
        return unsupported("Use none, currentColor, a hex or rgb() color or a basic color keyword.", at);
    }
    bool paint(const Attribute& a, Paint& out) {
        const auto value = trim(a.value);
        if (value == "none") {
            out = {true, false, {}};
            return true;
        }
        if (equals_ignoring_case(value, "currentColor")) {
            out = {false, true, {}};
            return true;
        }
        if (value.starts_with("url(")) {
            const auto end = value.find(')');
            if (end == std::string_view::npos) return invalid("Close the url() reference.", a.offset);
            auto id = trim(value.substr(4, end - 4));
            if (id.size() >= 2 && (id.front() == '"' || id.front() == '\'') && id.back() == id.front())
                id = id.substr(1, id.size() - 2);
            if (id.size() < 2 || id.front() != '#')
                return unsupported("Use url(#id) with the ID of a gradient in this SVG.", a.offset);
            Paint result{true, false, {}};
            if (const auto rest = trim(value.substr(end + 1)); !rest.empty()) {
                if (rest.starts_with("url("))
                    return unsupported("Follow url() with none, currentColor or a color.", a.offset);
                if (!paint({a.name, std::string(rest), a.offset}, result)) return false;
            }
            result.server = id.substr(1);
            result.offset = a.offset;
            out = std::move(result);
            return true;
        }
        Color c;
        if (!color(value, a.offset, c)) return false;
        out = {false, false, c};
        return true;
    }
    bool transform(const Attribute& a, Affine2D& out) {
        SvgScanner scan(a.value, a.offset);
        Affine2D result;
        scan.skip_space();
        while (!scan.done()) {
            const auto at = scan.offset();
            std::string_view function;
            for (const auto candidate : {"matrix", "translate", "scale", "rotate", "skewX", "skewY"})
                if (scan.consume(candidate)) {
                    function = candidate;
                    break;
                }
            if (function.empty()) return invalid("Expected a transform function.", at);
            scan.skip_space();
            if (!scan.consume("(")) return invalid("Expected '('.", scan.offset());
            std::vector<double> args;
            scan.skip_space();
            while (!scan.done() && scan.peek() != ')') {
                double value;
                if (!scan.number(value)) return invalid("Expected a number.", scan.offset());
                args.push_back(value);
                scan.skip_separator();
            }
            if (!scan.consume(")")) return invalid("Expected ')'.", scan.offset());
            const auto count = args.size();
            const auto arity = [&](std::initializer_list<std::size_t> allowed) {
                for (const auto n : allowed)
                    if (n == count) return true;
                return false;
            };
            const double radians = count ? args[0] * std::numbers::pi / 180 : 0;
            Affine2D next;
            if (function == "matrix" && arity({6}))
                next = {float(args[0]), float(args[1]), float(args[2]), float(args[3]), float(args[4]), float(args[5])};
            else if (function == "translate" && arity({1, 2}))
                next = {1, 0, 0, 1, float(args[0]), float(count == 2 ? args[1] : 0)};
            else if (function == "scale" && arity({1, 2}))
                next = {float(args[0]), 0, 0, float(count == 2 ? args[1] : args[0]), 0, 0};
            else if (function == "rotate" && arity({1, 3})) {
                const float c = float(std::cos(radians)), s = float(std::sin(radians));
                next = {c, s, -s, c, 0, 0};
                if (count == 3) {
                    const Affine2D to{1, 0, 0, 1, float(args[1]), float(args[2])};
                    const Affine2D back{1, 0, 0, 1, float(-args[1]), float(-args[2])};
                    next = multiply(multiply(to, next), back);
                }
            } else if (function == "skewX" && arity({1}))
                next = {1, 0, float(std::tan(radians)), 1, 0, 0};
            else if (function == "skewY" && arity({1}))
                next = {1, float(std::tan(radians)), 0, 1, 0, 0};
            else
                return invalid("Wrong number of transform arguments.", at);
            result = multiply(result, next);
            scan.skip_separator();
        }
        for (const float v : {result.a, result.b, result.c, result.d, result.tx, result.ty})
            if (!std::isfinite(v)) return invalid("Transforms must be finite.", a.offset);
        out = result;
        return true;
    }
    bool enumerated(const Attribute& a, std::initializer_list<std::string_view> names, std::size_t& index) {
        const auto value = trim(a.value);
        std::size_t i = 0;
        for (const auto name : names) {
            if (value == name) {
                index = i;
                return true;
            }
            ++i;
        }
        std::string expected;
        for (const auto name : names) expected += (expected.empty() ? "" : ", ") + std::string(name);
        return unsupported("Use one of: " + expected + ".", a.offset);
    }

    // Applies one presentation property; `handled` is false for names that are not presentation properties.
    bool property(const Attribute& a, Inherited& state, Local& local, bool& handled) {
        handled = true;
        const auto& n = a.name;
        if (trim(a.value) == "inherit") return true;
        std::size_t index = 0;
        if (n == "fill") return paint(a, state.fill);
        if (n == "stroke") return paint(a, state.stroke);
        if (n == "fill-opacity") return opacity(a, state.fill_opacity);
        if (n == "stroke-opacity") return opacity(a, state.stroke_opacity);
        if (n == "opacity") return opacity(a, local.opacity);
        if (n == "fill-rule") {
            if (!enumerated(a, {"nonzero", "evenodd"}, index)) return false;
            state.fill_rule = index ? FillRule::even_odd : FillRule::nonzero;
            return true;
        }
        if (n == "stroke-width") {
            double width;
            if (!length(a, width, false)) return false;
            state.stroke_width = float(width);
            return true;
        }
        if (n == "stroke-linecap") {
            if (!enumerated(a, {"butt", "round", "square"}, index)) return false;
            state.cap = static_cast<StrokeCap>(index);
            return true;
        }
        if (n == "stroke-linejoin") {
            if (!enumerated(a, {"miter", "round", "bevel"}, index)) return false;
            state.join = static_cast<StrokeJoin>(index);
            return true;
        }
        if (n == "stroke-miterlimit") {
            double limit;
            if (!length(a, limit)) return false;
            if (limit < 1) return invalid("Use a miter limit of at least 1.", a.offset);
            state.miter_limit = float(limit);
            return true;
        }
        if (n == "stroke-dasharray") {
            if (trim(a.value) != "none") return unsupported("Dashed path strokes are not supported.", a.offset);
            return true;
        }
        if (n == "color") {
            if (equals_ignoring_case(trim(a.value), "currentColor")) return true;
            Color c;
            if (!color(a.value, a.offset, c)) return false;
            state.current = c;
            return true;
        }
        if (n == "transform") return transform(a, local.transform);
        if (n == "display") {
            local.display = trim(a.value) != "none";
            return true;
        }
        if (n == "visibility") {
            if (!enumerated(a, {"visible", "hidden", "collapse"}, index)) return false;
            state.visible = index == 0;
            return true;
        }
        if (n == "color-interpolation") {
            state.linear_interpolation = equals_ignoring_case(trim(a.value), "linearRGB");
            return true;
        }
        if (n == "stop-color") {
            const auto value = trim(a.value);
            if (value == "none" || value.starts_with("url("))
                return invalid("Use currentColor or a color for a stop.", a.offset);
            return paint(a, local.stop);
        }
        if (n == "stop-opacity") return opacity(a, local.stop_opacity);
        if (n == "vector-effect") {
            if (trim(a.value) != "none") return unsupported("Only vector-effect none is supported.", a.offset);
            return true;
        }
        // Rendering hints and properties without effect on these shapes.
        for (const auto ignored :
             {"shape-rendering", "color-rendering", "image-rendering", "text-rendering", "clip-rule",
              "stroke-dashoffset", "enable-background", "overflow", "font-family", "font-size", "font-weight"})
            if (n == ignored) return true;
        handled = false;
        return true;
    }
    // Presentation attributes first, then `style` declarations, which take precedence.
    bool presentation(const Tag& tag, Inherited& state, Local& local, std::span<const std::string_view> geometry,
                      bool root = false) {
        const Attribute* style = nullptr;
        for (const auto& a : tag.attributes) {
            if (a.name == "style") {
                style = &a;
                continue;
            }
            bool handled = false;
            if (!property(a, state, local, handled)) return false;
            if (handled) continue;
            bool known = false;
            for (const auto g : geometry) known = known || a.name == g;
            for (const auto ignored : {"id", "class", "version", "baseProfile", "role", "focusable", "xmlns"})
                known = known || a.name == ignored;
            known = known || a.name.find(':') != std::string_view::npos || a.name.starts_with("aria-") ||
                    a.name.starts_with("data-");
            if (root)
                for (const auto attribute : {"viewBox", "width", "height", "preserveAspectRatio", "x", "y"})
                    known = known || a.name == attribute;
            if (!known)
                return unsupported(
                    "Unsupported attribute " + std::string(a.name) + " on " + std::string(tag.name) + ".", a.offset);
        }
        if (style) {
            std::string_view rest = style->value;
            std::size_t base = style->offset;
            while (!rest.empty()) {
                const auto end = rest.find(';');
                const auto declaration = rest.substr(0, end);
                const auto colon = declaration.find(':');
                if (colon != std::string_view::npos) {
                    auto value = std::string(trim(declaration.substr(colon + 1)));
                    if (const auto important = value.find("!important"); important != std::string::npos)
                        value = std::string(trim(std::string_view(value).substr(0, important)));
                    const auto leading = declaration.size() - declaration.substr(colon + 1).size();
                    const Attribute a{trim(declaration.substr(0, colon)), value, base + leading};
                    bool handled = false;
                    if (!property(a, state, local, handled)) return false;
                    if (!handled) return unsupported("Unsupported style property " + std::string(a.name) + ".", base);
                } else if (!trim(declaration).empty()) {
                    return invalid("Expected a property: value declaration.", base);
                }
                if (end == std::string_view::npos) break;
                rest.remove_prefix(end + 1);
                base += end + 1;
            }
        }
        return true;
    }

    const Attribute* find(const Tag& tag, std::string_view name) const {
        for (const auto& a : tag.attributes)
            if (a.name == name) return &a;
        return nullptr;
    }
    bool length_or(const Tag& tag, std::string_view name, double fallback, double& value, bool nonnegative = false) {
        value = fallback;
        if (const auto* a = find(tag, name)) return length(*a, value, !nonnegative);
        return true;
    }

    // ---- Shapes

    static void ellipse(VectorPath& path, double cx, double cy, double rx, double ry) {
        constexpr double k = 0.5522847498307936; // 4/3 * (sqrt(2) - 1)
        const auto p = [](double x, double y) { return Point{float(x), float(y)}; };
        path.move_to(p(cx + rx, cy));
        path.cubic_to(p(cx + rx, cy + k * ry), p(cx + k * rx, cy + ry), p(cx, cy + ry));
        path.cubic_to(p(cx - k * rx, cy + ry), p(cx - rx, cy + k * ry), p(cx - rx, cy));
        path.cubic_to(p(cx - rx, cy - k * ry), p(cx - k * rx, cy - ry), p(cx, cy - ry));
        path.cubic_to(p(cx + k * rx, cy - ry), p(cx + rx, cy - k * ry), p(cx + rx, cy));
        path.close();
    }

    // Builds the element's path; false with an error, or true with an empty path when it renders nothing.
    bool shape(const Tag& tag, VectorPath& path) {
        const auto& n = tag.name;
        if (n == "path") {
            const auto* d = find(tag, "d");
            if (!d) return true;
            auto parsed = parse_svg_path(d->value);
            if (!parsed) {
                auto diagnostic = parsed.diagnostics.front();
                return error(diagnostic.code == "path_limit" ? "svg_limit" : "invalid_svg", diagnostic.message,
                             d->offset + diagnostic.byte_offset.value_or(0));
            }
            path = std::move(*parsed.value);
            return true;
        }
        if (n == "rect") {
            double x, y, w, h;
            if (!length_or(tag, "x", 0, x) || !length_or(tag, "y", 0, y) || !length_or(tag, "width", 0, w, true) ||
                !length_or(tag, "height", 0, h, true))
                return false;
            if (w == 0 || h == 0) return true;
            double rx = -1, ry = -1;
            if (!length_or(tag, "rx", -1, rx) || !length_or(tag, "ry", -1, ry)) return false;
            if (find(tag, "rx") && rx < 0) return invalid("Use a nonnegative rx.", find(tag, "rx")->offset);
            if (find(tag, "ry") && ry < 0) return invalid("Use a nonnegative ry.", find(tag, "ry")->offset);
            if (rx < 0) rx = ry;
            if (ry < 0) ry = rx;
            rx = std::min(std::max(rx, 0.0), w / 2);
            ry = std::min(std::max(ry, 0.0), h / 2);
            const auto p = [](double px, double py) { return Point{float(px), float(py)}; };
            if (rx == 0 || ry == 0) {
                path.move_to(p(x, y));
                path.line_to(p(x + w, y));
                path.line_to(p(x + w, y + h));
                path.line_to(p(x, y + h));
                path.close();
                return true;
            }
            constexpr double k = 0.5522847498307936;
            path.move_to(p(x + rx, y));
            path.line_to(p(x + w - rx, y));
            path.cubic_to(p(x + w - rx + k * rx, y), p(x + w, y + ry - k * ry), p(x + w, y + ry));
            path.line_to(p(x + w, y + h - ry));
            path.cubic_to(p(x + w, y + h - ry + k * ry), p(x + w - rx + k * rx, y + h), p(x + w - rx, y + h));
            path.line_to(p(x + rx, y + h));
            path.cubic_to(p(x + rx - k * rx, y + h), p(x, y + h - ry + k * ry), p(x, y + h - ry));
            path.line_to(p(x, y + ry));
            path.cubic_to(p(x, y + ry - k * ry), p(x + rx - k * rx, y), p(x + rx, y));
            path.close();
            return true;
        }
        if (n == "circle") {
            double cx, cy, r;
            if (!length_or(tag, "cx", 0, cx) || !length_or(tag, "cy", 0, cy) || !length_or(tag, "r", 0, r, true))
                return false;
            if (r > 0) ellipse(path, cx, cy, r, r);
            return true;
        }
        if (n == "ellipse") {
            double cx, cy, rx, ry;
            if (!length_or(tag, "cx", 0, cx) || !length_or(tag, "cy", 0, cy) || !length_or(tag, "rx", 0, rx, true) ||
                !length_or(tag, "ry", 0, ry, true))
                return false;
            if (rx > 0 && ry > 0) ellipse(path, cx, cy, rx, ry);
            return true;
        }
        if (n == "line") {
            double x1, y1, x2, y2;
            if (!length_or(tag, "x1", 0, x1) || !length_or(tag, "y1", 0, y1) || !length_or(tag, "x2", 0, x2) ||
                !length_or(tag, "y2", 0, y2))
                return false;
            path.move_to({float(x1), float(y1)});
            path.line_to({float(x2), float(y2)});
            return true;
        }
        // polyline / polygon
        const auto* points = find(tag, "points");
        if (!points) return true;
        std::vector<double> values;
        if (!numbers(points->value, points->offset, values)) return false;
        if (values.size() % 2) return invalid("Give points as coordinate pairs.", points->offset);
        if (values.size() / 2 > max_vector_path_points)
            return error("svg_limit", "Use at most 65536 points in one shape.", points->offset);
        for (std::size_t i = 0; i + 1 < values.size(); i += 2) {
            const Point p{float(values[i]), float(values[i + 1])};
            if (i == 0)
                path.move_to(p);
            else
                path.line_to(p);
        }
        if (n == "polygon" && !path.verbs.empty()) path.close();
        return true;
    }

    // ---- Elements

    bool element_limit(std::size_t at) {
        if (image_.elements.size() >= max_vector_image_elements)
            return error("svg_limit", "Use at most 4096 shapes and groups.", at);
        return true;
    }

    bool root() {
        scan_.advance(); // '<'
        Tag tag;
        if (!start_tag(tag)) return false;
        if (tag.name != "svg") return invalid("The root element must be svg.", tag.offset);
        Inherited state;
        Local local;
        if (!presentation(tag, state, local, {}, true)) return false;
        if (const auto* view_box = find(tag, "viewBox")) {
            std::vector<double> values;
            if (!numbers(view_box->value, view_box->offset, values)) return false;
            if (values.size() != 4) return invalid("viewBox takes four numbers.", view_box->offset);
            if (values[2] < 0 || values[3] < 0)
                return invalid("Use a nonnegative viewBox width and height.", view_box->offset);
            image_.view_box = {{float(values[0]), float(values[1])}, {float(values[2]), float(values[3])}};
        } else {
            double width = 0, height = 0;
            const auto* w = find(tag, "width");
            const auto* h = find(tag, "height");
            if (!w || !h) return invalid("Give the svg a viewBox or numeric width and height.", tag.offset);
            if (!length(*w, width, false) || !length(*h, height, false)) return false;
            image_.view_box = {{0, 0}, {float(width), float(height)}};
        }
        if (const auto* aspect = find(tag, "preserveAspectRatio")) {
            std::vector<std::string_view> words;
            std::string_view rest = trim(aspect->value);
            while (!rest.empty()) {
                const auto end = rest.find_first_of(" \t\r\n");
                words.push_back(rest.substr(0, end));
                rest = end == std::string_view::npos ? std::string_view{} : trim(rest.substr(end));
            }
            const auto align = [](std::string_view word, VectorAspect::Align& out) {
                if (word == "Min")
                    out = VectorAspect::Align::min;
                else if (word == "Mid")
                    out = VectorAspect::Align::mid;
                else if (word == "Max")
                    out = VectorAspect::Align::max;
                else
                    return false;
                return true;
            };
            auto& result = image_.aspect;
            bool valid = !words.empty() && words.size() <= 2;
            if (valid && words[0] == "none") {
                result.none = true;
            } else if (valid && words[0].size() == 8 && words[0][0] == 'x' && words[0][4] == 'Y') {
                valid = align(words[0].substr(1, 3), result.x) && align(words[0].substr(5, 3), result.y);
            } else {
                valid = false;
            }
            if (valid && words.size() == 2) {
                if (words[1] == "slice")
                    result.slice = true;
                else
                    valid = words[1] == "meet";
            }
            if (!valid) return unsupported("Use none or xMinYMin..xMaxYMax with meet or slice.", aspect->offset);
        }
        if (!local.display) return skip_element(tag);
        return children(tag, state, local);
    }

    static bool descriptive(const Tag& tag) {
        return tag.name == "title" || tag.name == "desc" || tag.name == "metadata";
    }
    // Reads the element's content up to and including its end tag; `child` consumes each child element.
    template<class Child> bool each_child(const Tag& tag, Child&& child) {
        if (tag.empty) return true;
        for (;;) {
            if (!content_text()) return false;
            if (scan_.consume("</")) {
                const auto at = scan_.offset();
                const auto closing = name();
                scan_.skip_space();
                if (closing != tag.name || !scan_.consume(">"))
                    return invalid("Expected </" + std::string(tag.name) + ">.", at);
                return true;
            }
            scan_.advance(); // '<'
            Tag next;
            if (!start_tag(next) || !child(next)) return false;
        }
    }

    // ---- Gradients

    // A number, or a percentage of `whole`.
    bool coordinate(const Tag& tag, std::string_view name, double whole, double& value) {
        const auto* a = find(tag, name);
        if (!a) return true;
        const auto text = trim(a->value);
        if (!text.ends_with('%')) return length(*a, value);
        if (!length({a->name, std::string(text.substr(0, text.size() - 1)), a->offset}, value)) return false;
        value *= whole / 100;
        return true;
    }
    bool gradient(const Tag& tag, const Inherited& parent) {
        static constexpr std::string_view geometry[]{
            "x1", "y1", "x2", "y2", "gradientUnits", "gradientTransform", "spreadMethod"};
        Inherited state = parent;
        Local local;
        if (!presentation(tag, state, local, geometry)) return false;
        for (const auto name : {"href", "xlink:href"})
            if (const auto* a = find(tag, name))
                return unsupported("A gradient cannot take another's stops with href.", a->offset);
        if (state.linear_interpolation)
            return unsupported("Gradients interpolate in sRGB, not in linearRGB.", tag.offset);
        Gradient made;
        std::size_t index = 0;
        if (const auto* a = find(tag, "gradientUnits")) {
            if (!enumerated(*a, {"objectBoundingBox", "userSpaceOnUse"}, index)) return false;
            made.bounding_box = index == 0;
        }
        if (const auto* a = find(tag, "spreadMethod"); a && !enumerated(*a, {"pad"}, index)) return false;
        if (const auto* a = find(tag, "gradientTransform"); a && !transform(*a, made.transform)) return false;
        const double width = made.bounding_box ? 1 : image_.view_box.size.width;
        const double height = made.bounding_box ? 1 : image_.view_box.size.height;
        made.x2 = width;
        if (!coordinate(tag, "x1", width, made.x1) || !coordinate(tag, "y1", height, made.y1) ||
            !coordinate(tag, "x2", width, made.x2) || !coordinate(tag, "y2", height, made.y2))
            return false;
        const bool read = each_child(tag, [&](const Tag& child) {
            if (descriptive(child) || child.name.find(':') != std::string_view::npos) return skip_element(child);
            if (child.name != "stop")
                return unsupported("Unsupported child " + std::string(child.name) + " of a gradient.", child.offset);
            return stop(child, state, made);
        });
        if (!read) return false;
        if (const auto* id = find(tag, "id")) gradients_.emplace(id->value, std::move(made)); // The first one counts.
        return true;
    }
    bool stop(const Tag& tag, const Inherited& parent, Gradient& made) {
        static constexpr std::string_view geometry[]{"offset"};
        Inherited state = parent;
        Local local;
        if (!presentation(tag, state, local, geometry)) return false;
        double offset = 0;
        if (!coordinate(tag, "offset", 1, offset)) return false;
        if (made.stops.size() >= max_vector_gradient_stops)
            return error("svg_limit", "Use at most 64 stops in a gradient.", tag.offset);
        // As in SVG, an offset lies in [0, 1] and not before the stop above.
        const float at =
            std::max(float(std::clamp(offset, 0.0, 1.0)), made.stops.empty() ? 0 : made.stops.back().offset);
        made.stops.push_back(
            {at, local.stop.current ? state.current : std::optional(local.stop.color), local.stop_opacity});
        return each_child(tag, [&](const Tag& child) {
            return descriptive(child)
                       ? skip_element(child)
                       : unsupported("Unsupported child " + std::string(child.name) + " of a stop.", child.offset);
        });
    }
    // The paint of a gradient on one path: a solid color where the gradient has one, or nothing where it has none.
    static std::optional<VectorPaint> gradient_paint(const Gradient& gradient, const VectorPath& path, float opacity,
                                                     bool& bounded) {
        if (gradient.stops.empty()) return std::nullopt;
        const auto solid = [&] {
            const auto& last = gradient.stops.back();
            return VectorPaint{last.color, last.opacity * opacity, {}};
        };
        const auto& t = gradient.transform;
        detail::PathTransform map{t.a, t.b, t.c, t.d, t.tx, t.ty};
        if (gradient.bounding_box) {
            const auto box = path_bounds(path);
            const double w = box.right - box.left, h = box.bottom - box.top;
            bounded = w > 0 && h > 0;
            if (!bounded) return std::nullopt;
            map = {map.a * w, map.b * h, map.c * w, map.d * h, map.tx * w + box.left, map.ty * h + box.top};
        }
        if (map.a * map.d - map.b * map.c == 0) return std::nullopt;
        if (gradient.stops.size() == 1 || (gradient.x1 == gradient.x2 && gradient.y1 == gradient.y2)) return solid();
        // The line whose crossings are the mapped gradient's lines of one color, which a transform can slant.
        const auto along = detail::project_gradient({gradient.x1, gradient.y1}, {gradient.x2, gradient.y2}, map);
        if (!along) return solid();
        const double squared = along->a * along->a + along->b * along->b;
        const double x = map.a * gradient.x1 + map.c * gradient.y1 + map.tx,
                     y = map.b * gradient.x1 + map.d * gradient.y1 + map.ty;
        const Point start{float(x), float(y)}, end{float(x + along->a / squared), float(y + along->b / squared)};
        for (const float v : {start.x, start.y, end.x, end.y})
            if (!std::isfinite(v)) return solid();
        if (start == end) return solid();
        return VectorPaint{{}, opacity, VectorGradient{start, end, gradient.stops}};
    }
    // Gives the paints that name a gradient theirs, once every gradient is read.
    bool paint_gradients() {
        for (const auto& reference : references_) {
            auto& shape = std::get<VectorShape>(image_.elements[reference.element]);
            auto& target = reference.stroke ? shape.stroke : shape.fill;
            const auto found = gradients_.find(reference.id);
            if (found == gradients_.end()) {
                if (reference.fallback) continue;
                return invalid("No gradient has the ID '" + reference.id + "'.", reference.offset);
            }
            bool bounded = true;
            auto painted = gradient_paint(found->second, shape.path, target->opacity, bounded);
            // A box without an area cannot hold the gradient, so the fallback paints.
            if (bounded || !reference.fallback) target = std::move(painted);
        }
        return true;
    }

    // Emits a group for opacity below one around the element's content.
    bool children(const Tag& tag, const Inherited& state, const Local& local) {
        if (local.opacity == 0) return skip_element(tag);
        const bool grouped = local.opacity < 1;
        const auto transform = local.transform;
        if (grouped) {
            if (++depth_ > max_vector_group_depth)
                return error("svg_limit", "Nest at most four groups with opacity.", tag.offset);
            if (!element_limit(tag.offset)) return false;
            image_.elements.push_back(VectorGroup{local.opacity});
        }
        const auto saved = transform_;
        transform_ = multiply(transform_, transform);
        if (!each_child(tag, [&](const Tag& child) { return element(child, state); })) return false;
        transform_ = saved;
        if (grouped) {
            --depth_;
            // A group that painted nothing is dropped.
            if (std::holds_alternative<VectorGroup>(image_.elements.back()))
                image_.elements.pop_back();
            else
                image_.elements.push_back(VectorGroupEnd{});
        }
        return true;
    }

    bool element(const Tag& tag, const Inherited& parent) {
        const auto& n = tag.name;
        if (n == "title" || n == "desc" || n == "metadata" || n.find(':') != std::string_view::npos)
            return skip_element(tag);
        Inherited state = parent;
        Local local;
        if (n == "g") {
            if (!presentation(tag, state, local, {})) return false;
            if (!local.display) return skip_element(tag);
            return children(tag, state, local);
        }
        if (n == "linearGradient") return gradient(tag, state);
        if (n == "defs") {
            if (!presentation(tag, state, local, {})) return false;
            return each_child(tag, [&](const Tag& child) {
                if (descriptive(child) || child.name.find(':') != std::string_view::npos) return skip_element(child);
                if (child.name == "linearGradient") return gradient(child, state);
                return unsupported("Unsupported SVG element " + std::string(child.name) + " in defs.", child.offset);
            });
        }
        static constexpr std::string_view path_geometry[]{"d"};
        static constexpr std::string_view rect_geometry[]{"x", "y", "width", "height", "rx", "ry"};
        static constexpr std::string_view circle_geometry[]{"cx", "cy", "r"};
        static constexpr std::string_view ellipse_geometry[]{"cx", "cy", "rx", "ry"};
        static constexpr std::string_view line_geometry[]{"x1", "y1", "x2", "y2"};
        static constexpr std::string_view points_geometry[]{"points"};
        std::span<const std::string_view> geometry;
        if (n == "path")
            geometry = path_geometry;
        else if (n == "rect")
            geometry = rect_geometry;
        else if (n == "circle")
            geometry = circle_geometry;
        else if (n == "ellipse")
            geometry = ellipse_geometry;
        else if (n == "line")
            geometry = line_geometry;
        else if (n == "polyline" || n == "polygon")
            geometry = points_geometry;
        else
            return unsupported("Unsupported SVG element " + std::string(n) + ".", tag.offset);
        if (!presentation(tag, state, local, geometry)) return false;
        VectorShape out;
        if (!shape(tag, out.path)) return false;
        // Shapes have no rendered children; descriptive children are ignored.
        if (!each_child(tag, [&](const Tag& child) {
                return descriptive(child)
                           ? skip_element(child)
                           : unsupported("Unsupported child " + std::string(child.name) + " of a shape.", child.offset);
            }))
            return false;
        if (!local.display || !state.visible || out.path.verbs.empty() || local.opacity == 0) return true;
        points_ += out.path.points.size();
        if (points_ > max_vector_path_points) return error("svg_limit", "Use at most 65536 points.", tag.offset);
        const auto resolve = [&](const Paint& p, float opacity) -> std::optional<VectorPaint> {
            if (p.none && p.server.empty()) return std::nullopt;
            return VectorPaint{p.current ? state.current : std::optional<Color>(p.color), opacity, {}};
        };
        out.fill = resolve(state.fill, state.fill_opacity);
        if (state.stroke_width > 0) out.stroke = resolve(state.stroke, state.stroke_opacity);
        if (!out.fill && !out.stroke) return true;
        out.transform = multiply(transform_, local.transform);
        out.fill_rule = state.fill_rule;
        out.stroke_width = state.stroke_width;
        out.stroke_cap = state.cap;
        out.stroke_join = state.join;
        out.miter_limit = state.miter_limit;
        // One paint can absorb the element's opacity; fill and stroke together compose as a group.
        const bool grouped = local.opacity < 1 && out.fill && out.stroke;
        if (!grouped && local.opacity < 1) (out.fill ? *out.fill : *out.stroke).opacity *= local.opacity;
        if (grouped) {
            if (depth_ + 1 > max_vector_group_depth)
                return error("svg_limit", "Nest at most four groups with opacity.", tag.offset);
            if (!element_limit(tag.offset)) return false;
            image_.elements.push_back(VectorGroup{local.opacity});
        }
        if (!element_limit(tag.offset)) return false;
        const auto refer = [&](const Paint& p, bool stroke) {
            if (!p.server.empty()) references_.push_back({image_.elements.size(), stroke, !p.none, p.server, p.offset});
        };
        if (out.fill) refer(state.fill, false);
        if (out.stroke) refer(state.stroke, true);
        image_.elements.push_back(std::move(out));
        if (grouped) {
            if (!element_limit(tag.offset)) return false;
            image_.elements.push_back(VectorGroupEnd{});
        }
        return true;
    }

    std::string_view text_;
    SvgScanner scan_;
    VectorImage image_;
    Affine2D transform_;
    std::size_t depth_ = 0;
    std::size_t points_ = 0;
    std::map<std::string, Gradient, std::less<>> gradients_;
    std::vector<Reference> references_;
    std::optional<Diagnostic> error_;
};

} // namespace

Result<VectorImage> parse_svg_image(std::string_view svg) { return SvgParser(svg).parse(); }

namespace detail {

std::shared_ptr<const Result<VectorImage>> cached_svg_image(std::string_view svg) {
    if (svg.size() > vector_image_cache_bytes) return std::make_shared<const Result<VectorImage>>(parse_svg_image(svg));
    // Most recently used first; `index` finds an entry by its markup, which the list node owns.
    struct Entry {
        std::string markup;
        std::shared_ptr<const Result<VectorImage>> image;
    };
    static std::mutex mutex;
    static std::list<Entry> entries;
    static std::unordered_map<std::string_view, std::list<Entry>::iterator> index;
    static std::size_t bytes = 0;
    {
        const std::lock_guard lock(mutex);
        if (const auto found = index.find(svg); found != index.end()) {
            entries.splice(entries.begin(), entries, found->second);
            return found->second->image;
        }
    }
    // Parse outside the lock; a concurrent parse of the same markup keeps the first stored result.
    auto parsed = std::make_shared<const Result<VectorImage>>(parse_svg_image(svg));
    const std::lock_guard lock(mutex);
    if (const auto found = index.find(svg); found != index.end()) {
        entries.splice(entries.begin(), entries, found->second);
        return found->second->image;
    }
    while (!entries.empty() &&
           (entries.size() >= vector_image_cache_entries || bytes + svg.size() > vector_image_cache_bytes)) {
        bytes -= entries.back().markup.size();
        index.erase(entries.back().markup);
        entries.pop_back();
    }
    entries.push_front({std::string(svg), parsed});
    index.emplace(entries.front().markup, entries.begin());
    bytes += svg.size();
    return parsed;
}

} // namespace detail

std::optional<Affine2D> vector_image_transform(const VectorImage& image, Rect viewport) {
    const auto& box = image.view_box;
    if (!(box.size.width > 0 && box.size.height > 0 && viewport.size.width > 0 && viewport.size.height > 0))
        return std::nullopt;
    double sx = double(viewport.size.width) / box.size.width, sy = double(viewport.size.height) / box.size.height;
    double ox = 0, oy = 0;
    if (!image.aspect.none) {
        const double s = image.aspect.slice ? std::max(sx, sy) : std::min(sx, sy);
        sx = sy = s;
        const auto offset = [](VectorAspect::Align align, double space) {
            return align == VectorAspect::Align::min ? 0 : align == VectorAspect::Align::mid ? space / 2 : space;
        };
        ox = offset(image.aspect.x, viewport.size.width - box.size.width * s);
        oy = offset(image.aspect.y, viewport.size.height - box.size.height * s);
    }
    const Affine2D result{float(sx),
                          0,
                          0,
                          float(sy),
                          float(viewport.origin.x + ox - box.origin.x * sx),
                          float(viewport.origin.y + oy - box.origin.y * sy)};
    for (const float v : {result.a, result.d, result.tx, result.ty})
        if (!std::isfinite(v)) return std::nullopt;
    if (result.a == 0 || result.d == 0) return std::nullopt;
    return result;
}

} // namespace kumihimo
