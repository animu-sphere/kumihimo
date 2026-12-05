#include <kumihimo/style/vector_path.hpp>
#include "../detail/checks.hpp"
#include "../detail/svg_syntax.hpp"
#include <cmath>
#include <limits>
#include <numbers>
#include <string>

namespace kumihimo {

namespace {

struct DPoint {
    double x = 0, y = 0;
};

class PathParser {
public:
    explicit PathParser(std::string_view data) : scan_(data) {}

    Result<VectorPath> parse() {
        scan_.skip_space();
        if (scan_.done()) return {VectorPath{}, {}};
        char command = 0;
        bool first = true;
        while (true) {
            scan_.skip_space();
            if (scan_.done()) break;
            const auto at = scan_.offset();
            const char c = scan_.peek();
            if (is_command(c)) {
                command = c;
                scan_.advance();
                if (first && command != 'M' && command != 'm')
                    return fail(at, "Path data must start with a moveto command (M or m).");
                if (command == 'Z' || command == 'z') {
                    if (!close()) return failure();
                    continue;
                }
            } else if (command == 0 || command == 'Z' || command == 'z') {
                return fail(at, "Expected a path command.");
            }
            // Arguments; a command letter without numbers is an error, later repetitions are implicit.
            if (!segment(command)) return failure();
            if (command == 'M') command = 'L';
            if (command == 'm') command = 'l';
            first = false;
        }
        return {std::move(path_), {}};
    }

private:
    static bool is_command(char c) {
        switch (c) {
            case 'M':
            case 'm':
            case 'L':
            case 'l':
            case 'H':
            case 'h':
            case 'V':
            case 'v':
            case 'C':
            case 'c':
            case 'S':
            case 's':
            case 'Q':
            case 'q':
            case 'T':
            case 't':
            case 'A':
            case 'a':
            case 'Z':
            case 'z':
                return true;
            default:
                return false;
        }
    }

    Result<VectorPath> fail(std::size_t at, std::string message) {
        error_ = Diagnostic{"invalid_path_data", Severity::error, "", std::move(message), at, {}};
        return failure();
    }
    Result<VectorPath> failure() { return {{}, {*error_}}; }
    bool error(std::size_t at, std::string message, std::string code = "invalid_path_data") {
        error_ = Diagnostic{std::move(code), Severity::error, "", std::move(message), at, {}};
        return false;
    }

    bool number(double& value) {
        scan_.skip_separator();
        const auto at = scan_.offset();
        if (!scan_.number(value)) return error(at, "Expected a number.");
        if (std::abs(value) > std::numeric_limits<float>::max())
            return error(at, "Path numbers must fit finite floats.");
        return true;
    }
    bool flag(bool& value) {
        scan_.skip_separator();
        const auto at = scan_.offset();
        if (scan_.done() || (scan_.peek() != '0' && scan_.peek() != '1'))
            return error(at, "Expected an arc flag, 0 or 1.");
        value = scan_.peek() == '1';
        scan_.advance();
        return true;
    }
    bool coordinate(DPoint& p, bool relative) {
        if (!number(p.x) || !number(p.y)) return false;
        if (relative) {
            p.x += current_.x;
            p.y += current_.y;
        }
        return true;
    }
    // True when another argument group follows before the next command.
    bool more() { return scan_.number_follows(); }

    bool emit(PathVerb verb, std::initializer_list<DPoint> points) {
        for (const auto& p : points)
            if (!(std::abs(p.x) <= std::numeric_limits<float>::max() &&
                  std::abs(p.y) <= std::numeric_limits<float>::max()))
                return error(scan_.offset(), "Path coordinates must fit finite floats.");
        if (verb != PathVerb::move && open_after_close_) {
            path_.move_to({float(start_.x), float(start_.y)});
            open_after_close_ = false;
        }
        path_.verbs.push_back(verb);
        for (const auto& p : points) path_.points.push_back({float(p.x), float(p.y)});
        if (path_.points.size() > max_vector_path_points)
            return error(scan_.offset(), "Use at most 65536 path points.", "path_limit");
        return true;
    }

    bool close() {
        if (path_.verbs.empty()) return error(scan_.offset(), "closepath needs a current subpath.");
        if (!open_after_close_) path_.close();
        current_ = start_;
        open_after_close_ = true;
        last_control_.reset();
        last_quadratic_.reset();
        return true;
    }

    bool segment(char command) {
        const bool relative = command >= 'a';
        const char upper = relative ? char(command - 32) : command;
        do {
            std::optional<DPoint> cubic_control, quadratic_control;
            switch (upper) {
                case 'M': {
                    DPoint p;
                    if (!coordinate(p, relative) || !emit(PathVerb::move, {p})) return false;
                    current_ = start_ = p;
                    open_after_close_ = false;
                    // Further pairs are lines.
                    if (more()) {
                        if (!lines(relative)) return false;
                    }
                    last_control_.reset();
                    last_quadratic_.reset();
                    return true;
                }
                case 'L': {
                    DPoint p;
                    if (!coordinate(p, relative) || !emit(PathVerb::line, {p})) return false;
                    current_ = p;
                    break;
                }
                case 'H': {
                    double x;
                    if (!number(x)) return false;
                    DPoint p{relative ? current_.x + x : x, current_.y};
                    if (!emit(PathVerb::line, {p})) return false;
                    current_ = p;
                    break;
                }
                case 'V': {
                    double y;
                    if (!number(y)) return false;
                    DPoint p{current_.x, relative ? current_.y + y : y};
                    if (!emit(PathVerb::line, {p})) return false;
                    current_ = p;
                    break;
                }
                case 'C':
                case 'S': {
                    DPoint c1, c2, p;
                    if (upper == 'C') {
                        if (!coordinate(c1, relative)) return false;
                    } else {
                        c1 = last_control_
                                 ? DPoint{2 * current_.x - last_control_->x, 2 * current_.y - last_control_->y}
                                 : current_;
                    }
                    if (!coordinate(c2, relative) || !coordinate(p, relative) || !emit(PathVerb::cubic, {c1, c2, p}))
                        return false;
                    current_ = p;
                    cubic_control = c2;
                    break;
                }
                case 'Q':
                case 'T': {
                    DPoint c, p;
                    if (upper == 'Q') {
                        if (!coordinate(c, relative)) return false;
                    } else {
                        c = last_quadratic_
                                ? DPoint{2 * current_.x - last_quadratic_->x, 2 * current_.y - last_quadratic_->y}
                                : current_;
                    }
                    if (!coordinate(p, relative) || !emit(PathVerb::quadratic, {c, p})) return false;
                    current_ = p;
                    quadratic_control = c;
                    break;
                }
                case 'A': {
                    double rx, ry, rotation;
                    bool large, sweep;
                    DPoint p;
                    if (!number(rx) || !number(ry) || !number(rotation) || !flag(large) || !flag(sweep) ||
                        !coordinate(p, relative) || !arc(std::abs(rx), std::abs(ry), rotation, large, sweep, p))
                        return false;
                    current_ = p;
                    break;
                }
                default:
                    return error(scan_.offset(), "Expected a path command.");
            }
            last_control_ = cubic_control;
            last_quadratic_ = quadratic_control;
        } while (more());
        return true;
    }

    bool lines(bool relative) {
        do {
            DPoint p;
            if (!coordinate(p, relative) || !emit(PathVerb::line, {p})) return false;
            current_ = p;
        } while (more());
        return true;
    }

    // SVG 1.1 implementation notes F.6.5 / F.6.6: endpoint to center parameterization, then cubic segments.
    bool arc(double rx, double ry, double rotation, bool large, bool sweep, DPoint end) {
        const DPoint start = current_;
        if (start.x == end.x && start.y == end.y) return true;
        if (rx == 0 || ry == 0) return emit(PathVerb::line, {end});
        const double phi = rotation * std::numbers::pi / 180, cos_phi = std::cos(phi), sin_phi = std::sin(phi);
        const double hx = (start.x - end.x) / 2, hy = (start.y - end.y) / 2;
        const double x1 = cos_phi * hx + sin_phi * hy, y1 = -sin_phi * hx + cos_phi * hy;
        const double lambda = (x1 * x1) / (rx * rx) + (y1 * y1) / (ry * ry);
        if (lambda > 1) {
            rx *= std::sqrt(lambda);
            ry *= std::sqrt(lambda);
        }
        const double rx2 = rx * rx, ry2 = ry * ry;
        const double denominator = rx2 * y1 * y1 + ry2 * x1 * x1;
        double coefficient = denominator == 0 ? 0 : std::sqrt(std::max(0.0, (rx2 * ry2 - denominator) / denominator));
        if (large == sweep) coefficient = -coefficient;
        const double cx1 = coefficient * rx * y1 / ry, cy1 = -coefficient * ry * x1 / rx;
        const double cx = cos_phi * cx1 - sin_phi * cy1 + (start.x + end.x) / 2;
        const double cy = sin_phi * cx1 + cos_phi * cy1 + (start.y + end.y) / 2;
        const auto angle = [](double ux, double uy, double vx, double vy) {
            return std::atan2(ux * vy - uy * vx, ux * vx + uy * vy);
        };
        const double theta = angle(1, 0, (x1 - cx1) / rx, (y1 - cy1) / ry);
        double delta = angle((x1 - cx1) / rx, (y1 - cy1) / ry, (-x1 - cx1) / rx, (-y1 - cy1) / ry);
        if (!sweep && delta > 0) delta -= 2 * std::numbers::pi;
        if (sweep && delta < 0) delta += 2 * std::numbers::pi;
        if (!std::isfinite(delta) || !std::isfinite(cx) || !std::isfinite(cy))
            return error(scan_.offset(), "Arc geometry must be finite.");
        const int segments = std::max(1, int(std::ceil(std::abs(delta) / (std::numbers::pi / 2) - 1e-9)));
        const double step = delta / segments, k = 4.0 / 3.0 * std::tan(step / 4);
        const auto map = [&](double ux, double uy) {
            return DPoint{cx + rx * cos_phi * ux - ry * sin_phi * uy, cy + rx * sin_phi * ux + ry * cos_phi * uy};
        };
        for (int i = 0; i < segments; ++i) {
            const double t0 = theta + step * i, t1 = theta + step * (i + 1);
            const double c0 = std::cos(t0), s0 = std::sin(t0), c1 = std::cos(t1), s1 = std::sin(t1);
            const auto p1 = map(c0 - k * s0, s0 + k * c0), p2 = map(c1 + k * s1, s1 - k * c1);
            const auto p3 = i + 1 == segments ? end : map(c1, s1);
            if (!emit(PathVerb::cubic, {p1, p2, p3})) return false;
        }
        return true;
    }

    detail::SvgScanner scan_;
    VectorPath path_;
    DPoint current_, start_;
    std::optional<DPoint> last_control_, last_quadratic_;
    bool open_after_close_ = false;
    std::optional<Diagnostic> error_;
};

} // namespace

Result<VectorPath> parse_svg_path(std::string_view data) { return PathParser(data).parse(); }

std::vector<Diagnostic> validate(const VectorPath& path, std::string_view at) {
    std::vector<Diagnostic> errors;
    detail::Checker check(errors);
    check.vector_path(path, detail::Path(at));
    return errors;
}

} // namespace kumihimo
