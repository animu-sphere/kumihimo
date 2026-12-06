#include <kumihimo/ui/view_source.hpp>
#include <algorithm>
#include <charconv>
#include <cmath>
#include <set>

namespace kumihimo::authoring {
namespace {

constexpr std::size_t max_view_bytes = 1u << 20;

enum class Token { name, string, number, color, open, close, colon, left, right, comma, semicolon, end };

struct Lexeme {
    Token token = Token::end;
    std::string text; // A name or a string's decoded bytes.
    float number = 0;
    Color color;
    SourceSpan span;
};

// A property's value as written.
struct Written {
    enum class Form { string, numbers, color, name, bind } form = Form::string;
    std::string text;                 // The first string, the name or the bound state's name.
    std::vector<std::string> strings; // Every string of a string value, such as `classes: "a" "b"`.
    std::vector<float> numbers;
    Color color;
    SourceSpan span;
};
struct Property {
    std::string name;
    bool event = false; // `on <name>: ...`
    Written value;
    SourceSpan span;
};
struct Node {
    std::string kind;
    SourceSpan span;
    std::vector<Property> properties;
    std::vector<Node> children;
};

struct Failure {
    Diagnostic diagnostic;
};

Diagnostic view_error(const char* code, const std::string& file, SourceSpan span, std::string message) {
    return {code,       Severity::error,
            {},         std::move(message),
            span.begin, DiagnosticSource{{file, span}, DiagnosticOrigin::value}};
}

class Parser {
public:
    Parser(std::string_view source, const std::string& file) : source_(source), file_(file) { advance(); }

    // view <Name> { <element> }: the view's name and its element.
    std::pair<std::string, Node> view() {
        const auto keyword = take(Token::name, "Start the source with `view <Name> {`.");
        if (keyword.text != "view") fail(keyword.span, "Start the source with `view <Name> {`.");
        auto name = take(Token::name, "Name the view after `view`.").text;
        take(Token::open, "Open the view with `{`.");
        auto root = element(take(Token::name, "Write an element kind, such as `Column {`."), 1);
        take(Token::close, "Close the view with `}` after its one element.");
        if (current_.token != Token::end) fail(current_.span, "Write nothing after the view's closing `}`.");
        return {std::move(name), std::move(root)};
    }

private:
    [[noreturn]] void fail(SourceSpan span, std::string message, const char* code = "view_syntax") const {
        throw Failure{view_error(code, file_, span, std::move(message))};
    }
    Lexeme take(Token token, const char* message) {
        if (current_.token != token) fail(current_.span, message);
        auto taken = std::move(current_);
        advance();
        return taken;
    }

    // An element whose kind has been read: `{`, then properties, events and child elements, then `}`.
    Node element(const Lexeme& kind, std::size_t depth) {
        if (depth > max_document_depth)
            fail(kind.span, "Nest elements at most " + std::to_string(max_document_depth) + " deep.", "view_depth");
        Node node{kind.text, kind.span, {}, {}};
        take(Token::open, "Open the element with `{` after its kind.");
        while (current_.token != Token::close) {
            if (current_.token != Token::name) fail(current_.span, "Write a property, an event or an element.");
            auto name = take(Token::name, "");
            if (current_.token == Token::open) {
                node.children.push_back(element(name, depth + 1));
                continue;
            }
            Property property{name.text, false, {}, name.span};
            if (name.text == "on" && current_.token == Token::name) {
                property.name = take(Token::name, "").text;
                property.event = true;
            }
            take(Token::colon, "Write `:` after a property name, or `{` after an element kind.");
            property.value = value();
            property.span.end = property.value.span.end;
            if (current_.token == Token::semicolon) advance();
            node.properties.push_back(std::move(property));
        }
        node.span.end = current_.span.end;
        advance();
        return node;
    }
    Written value() {
        Written written;
        written.span = current_.span;
        switch (current_.token) {
            case Token::string:
                written.text = current_.text;
                while (current_.token == Token::string) {
                    written.strings.push_back(std::move(current_.text));
                    written.span.end = current_.span.end;
                    advance();
                }
                return written;
            case Token::color:
                written.form = Written::Form::color;
                written.color = current_.color;
                advance();
                return written;
            case Token::number:
                written.form = Written::Form::numbers;
                while (current_.token == Token::number) {
                    written.numbers.push_back(current_.number);
                    written.span.end = current_.span.end;
                    advance();
                }
                return written;
            case Token::name:
                break;
            default:
                fail(current_.span, "Write a value: a string, numbers, a color or a name.");
        }
        auto name = take(Token::name, "");
        if (current_.token != Token::left) {
            written.form = Written::Form::name;
            written.text = std::move(name.text);
            return written;
        }
        advance();
        if (name.text == "bind") {
            written.form = Written::Form::bind;
            written.text = take(Token::name, "Name the bound state: `bind(<state>)`.").text;
        } else if (name.text == "rgb" || name.text == "rgba") {
            written.form = Written::Form::color;
            const std::size_t count = name.text == "rgb" ? 3 : 4;
            float channels[4] = {0, 0, 0, 1};
            for (std::size_t i = 0; i < count; ++i) {
                if (i) take(Token::comma, "Separate color channels with `,`.");
                const auto channel = take(Token::number, "Write each color channel as a number from 0 to 1.");
                if (channel.number < 0 || channel.number > 1)
                    fail(channel.span, "Write each color channel as a number from 0 to 1.", "view_value");
                channels[i] = channel.number;
            }
            written.color = {channels[0], channels[1], channels[2], channels[3]};
        } else {
            fail(name.span, "Use bind(<state>), rgb(r, g, b) or rgba(r, g, b, a).");
        }
        written.span.end = current_.span.end;
        take(Token::right, "Close the call with `)`.");
        return written;
    }

    void advance() {
        skip();
        current_ = {};
        const auto begin = at_;
        current_.span = {begin, begin};
        if (at_ >= source_.size()) {
            current_.token = Token::end;
            return;
        }
        const char c = source_[at_];
        const auto single = [&](Token token) {
            current_.token = token;
            current_.span.end = ++at_;
        };
        switch (c) {
            case '{':
                return single(Token::open);
            case '}':
                return single(Token::close);
            case ':':
                return single(Token::colon);
            case '(':
                return single(Token::left);
            case ')':
                return single(Token::right);
            case ',':
                return single(Token::comma);
            case ';':
                return single(Token::semicolon);
            case '"':
                return string();
            case '#':
                return color();
            default:
                break;
        }
        if (letter(c)) return name();
        if (c == '-' || digit(c)) return number();
        fail({begin, begin + 1}, "Unexpected character.");
    }
    static bool letter(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; }
    static bool digit(char c) { return c >= '0' && c <= '9'; }
    void skip() {
        while (at_ < source_.size()) {
            const char c = source_[at_];
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n')
                ++at_;
            else if (c == '/' && at_ + 1 < source_.size() && source_[at_ + 1] == '/')
                while (at_ < source_.size() && source_[at_] != '\n') ++at_;
            else
                return;
        }
    }
    // A name, with `.` between segments as in a command ID.
    void name() {
        const auto begin = at_;
        while (at_ < source_.size() && (letter(source_[at_]) || digit(source_[at_]))) {
            ++at_;
            if (at_ + 1 < source_.size() && source_[at_] == '.' && letter(source_[at_ + 1])) ++at_;
        }
        current_.token = Token::name;
        current_.text = std::string(source_.substr(begin, at_ - begin));
        current_.span.end = at_;
    }
    void number() {
        const auto begin = at_;
        if (source_[at_] == '-') ++at_;
        while (at_ < source_.size() && (digit(source_[at_]) || source_[at_] == '.')) ++at_;
        const auto text = source_.substr(begin, at_ - begin);
        float value = 0;
        const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value);
        if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size() || !std::isfinite(value))
            fail({begin, at_}, "Write a finite decimal number.");
        current_.token = Token::number;
        current_.number = value;
        current_.span.end = at_;
    }
    void string() {
        const auto begin = at_++;
        std::string text;
        while (true) {
            if (at_ >= source_.size() || source_[at_] == '\n') fail({begin, at_}, "Close the string with `\"`.");
            const char c = source_[at_++];
            if (c == '"') break;
            if (c != '\\') {
                text += c;
                continue;
            }
            const char escaped = at_ < source_.size() ? source_[at_++] : '\0';
            if (escaped == '"' || escaped == '\\')
                text += escaped;
            else if (escaped == 'n')
                text += '\n';
            else
                fail({at_ - 2, at_}, "Escape only `\\\"`, `\\\\` and `\\n` in a string.");
        }
        current_.token = Token::string;
        current_.text = std::move(text);
        current_.span.end = at_;
    }
    void color() {
        const auto begin = at_++;
        const auto hex = [](char c) {
            if (c >= '0' && c <= '9') return c - '0';
            if (c >= 'a' && c <= 'f') return c - 'a' + 10;
            if (c >= 'A' && c <= 'F') return c - 'A' + 10;
            return -1;
        };
        while (at_ < source_.size() && (letter(source_[at_]) || digit(source_[at_]))) ++at_;
        const auto digits = source_.substr(begin + 1, at_ - begin - 1);
        if ((digits.size() != 6 && digits.size() != 8) ||
            std::any_of(digits.begin(), digits.end(), [&](char c) { return hex(c) < 0; }))
            fail({begin, at_}, "Write a color as #RRGGBB or #RRGGBBAA.");
        float channels[4] = {0, 0, 0, 1};
        for (std::size_t i = 0; i < digits.size() / 2; ++i)
            channels[i] = static_cast<float>(hex(digits[2 * i]) * 16 + hex(digits[2 * i + 1])) / 255.f;
        current_.token = Token::color;
        current_.color = {channels[0], channels[1], channels[2], channels[3]};
        current_.span.end = at_;
    }

    std::string_view source_;
    const std::string& file_;
    std::size_t at_ = 0;
    Lexeme current_;
};

} // namespace

// A parsed view: its name, file and element tree.
struct detail::ViewTree {
    std::string name, file;
    Node root;
};

// Composes parsed elements with the C++ form functions, reporting every problem it finds. A name resolves to what
// the view binds, else to the fallback's entry of that name.
struct detail::ViewLoader {
    const ViewScope& bound; // What the view binds itself.
    const ViewScope& fallback;
    const std::string& file;
    std::vector<Diagnostic> errors;
    std::vector<Element> lists;           // ComboBox lists, composed last under the root.
    std::optional<SourceSpan> list_owner; // The first ComboBox, which a root that holds no children names.

    void report(const char* code, SourceSpan span, std::string message) {
        errors.push_back(view_error(code, file, span, std::move(message)));
    }
    // The scope that answers for this name.
    const ViewScope& scope(std::string_view name) const { return bound.contains(name) ? bound : fallback; }
    static bool container(std::string_view kind) { return kind == "Column" || kind == "Row" || kind == "ScrollView"; }

    // The text a property names: a literal, a scope value or a string state.
    std::optional<Value<std::string>> text(const Property& property) {
        const auto& written = property.value;
        if (written.form == Written::Form::string && written.strings.size() == 1)
            return Value<std::string>(written.text);
        if (written.form == Written::Form::name) {
            const auto& names = scope(written.text);
            if (const auto found = names.values_.find(written.text); found != names.values_.end()) return found->second;
            if (const auto found = names.states_.find(written.text); found != names.states_.end())
                if (const auto* state = std::get_if<Signal<std::string>>(&found->second))
                    return Value<std::string>(*state);
            report("view_name", written.span,
                   names.contains(written.text)
                       ? "'" + written.text + "' is not a text; `" + property.name + "` reads a string value or state."
                       : "Nothing the view reaches is named '" + written.text + "'.");
            return std::nullopt;
        }
        report("view_value", written.span, "Give `" + property.name + "` a string or a name.");
        return std::nullopt;
    }
    // A fixed string, such as the label of a widget that does not read one from state.
    std::optional<std::string> literal(const Property& property) {
        if (property.value.form == Written::Form::string && property.value.strings.size() == 1)
            return property.value.text;
        report("view_value", property.value.span, "Give `" + property.name + "` one string.");
        return std::nullopt;
    }
    // An option's or tab's key: a name or a string.
    std::optional<std::string> key(const Property& property) {
        const auto& written = property.value;
        if (written.form == Written::Form::name ||
            (written.form == Written::Form::string && written.strings.size() == 1))
            return written.text;
        report("view_value", written.span, "Give `key` a name or a string.");
        return std::nullopt;
    }
    // The state `bind(<state>)` names, of the type the property binds.
    template<class T> std::optional<Signal<T>> state(const Property& property, const char* type) {
        const auto* found = state(property, type);
        if (!found) return std::nullopt;
        if (const auto* typed = std::get_if<Signal<T>>(found)) return *typed;
        report("view_name", property.value.span,
               "'" + property.value.text + "' is not " + type + " state; `" + property.name + "` binds one.");
        return std::nullopt;
    }
    const ViewScope::State* state(const Property& property, const char* type) {
        const auto& written = property.value;
        if (written.form != Written::Form::bind) {
            report("view_value", written.span, "Bind `" + property.name + "` to a state: `bind(<state>)`.");
            return nullptr;
        }
        const auto& names = scope(written.text);
        if (const auto found = names.states_.find(written.text); found != names.states_.end()) return &found->second;
        report("view_name", written.span,
               names.contains(written.text)
                   ? "'" + written.text + "' is not " + type + " state; `" + property.name + "` binds one."
                   : "No state the view reaches is named '" + written.text + "'.");
        return nullptr;
    }
    std::optional<float> number(const Property& property) {
        if (property.value.form == Written::Form::numbers && property.value.numbers.size() == 1)
            return property.value.numbers.front();
        report("view_value", property.value.span, "Give `" + property.name + "` one number.");
        return std::nullopt;
    }
    std::optional<int> whole(const Property& property) {
        const auto value = number(property);
        if (!value) return std::nullopt;
        if (std::floor(*value) == *value && std::abs(*value) <= 1e9f) return static_cast<int>(*value);
        report("view_value", property.value.span, "Give `" + property.name + "` a whole number.");
        return std::nullopt;
    }
    std::optional<Color> color(const Property& property) {
        if (property.value.form == Written::Form::color) return property.value.color;
        report("view_value", property.value.span, "Give `" + property.name + "` a color.");
        return std::nullopt;
    }
    // Applies a property every element takes; false when it is not one.
    bool common(const Property& property, Props& props) {
        auto& style = props.style;
        const auto& name = property.name;
        if (name == "id") {
            const auto& written = property.value;
            if (written.form == Written::Form::name ||
                (written.form == Written::Form::string && written.strings.size() == 1))
                props.id = written.text;
            else
                report("view_value", written.span, "Give `id` a name or a string.");
        } else if (name == "classes") {
            if (property.value.form == Written::Form::string)
                props.classes = property.value.strings;
            else
                report("view_value", property.value.span, "Give `classes` one or more strings.");
        } else if (name == "padding") {
            const auto& n = property.value.numbers;
            if (property.value.form != Written::Form::numbers || (n.size() != 1 && n.size() != 2 && n.size() != 4))
                report("view_value", property.value.span,
                       "Give `padding` one number, vertical and horizontal, or top, right, bottom and left.");
            else
                style.padding = n.size() == 1   ? Edges{n[0], n[0], n[0], n[0]}
                                : n.size() == 2 ? Edges{n[0], n[1], n[0], n[1]}
                                                : Edges{n[0], n[1], n[2], n[3]};
        } else if (name == "gap") {
            if (const auto value = number(property)) style.gap = *value;
        } else if (name == "width") {
            if (const auto value = number(property)) style.width = Dimension::points(*value);
        } else if (name == "height") {
            if (const auto value = number(property)) style.height = Dimension::points(*value);
        } else if (name == "grow") {
            if (const auto value = number(property)) style.grow = *value;
        } else if (name == "font_size") {
            if (const auto value = number(property)) style.text.size = *value;
        } else if (name == "background") {
            if (const auto value = color(property)) style.background = *value;
        } else if (name == "color") {
            if (const auto value = color(property)) style.color = *value;
        } else {
            return false;
        }
        return true;
    }

    // An Option of a Dropdown or ComboBox, or a Tab of Tabs, whose children are its panel.
    struct Entry {
        std::string key, label;
        std::vector<Element> panel;
    };
    std::optional<Entry> entry(const Node& node) {
        std::optional<std::string> key, label;
        bool valid = true;
        std::set<std::string, std::less<>> seen;
        for (const auto& property : node.properties) {
            const auto name = (property.event ? "on " : "") + property.name;
            if (!seen.insert(name).second) {
                report("view_property", property.span, "Set `" + name + "` once.");
                valid = false;
            } else if (name == "key") {
                key = this->key(property);
            } else if (name == "label") {
                label = literal(property);
            } else {
                report("view_property", property.span, node.kind + " has no `" + name + "`.");
                valid = false;
            }
        }
        for (const auto* required : {"key", "label"})
            if (!seen.contains(required)) {
                report("view_property", node.span, node.kind + " needs `" + required + "`.");
                valid = false;
            }
        Entry made;
        if (node.kind == "Option") {
            if (!node.children.empty()) {
                report("view_property", node.children.front().span, "Option holds no child elements.");
                valid = false;
            }
        } else {
            for (const auto& child : node.children)
                if (auto composed = element(child)) made.panel.push_back(std::move(*composed));
        }
        if (!valid || !key || !label) return std::nullopt;
        made.key = std::move(*key);
        made.label = std::move(*label);
        return made;
    }
    // The entries of a Dropdown, ComboBox or Tabs, which holds only elements of this kind.
    std::optional<std::vector<Entry>> entries(const Node& node, const char* kind) {
        std::vector<Entry> made;
        bool valid = true;
        for (const auto& child : node.children) {
            if (child.kind != kind) {
                report("view_kind", child.span,
                       node.kind + " holds only " + kind + " elements, not '" + child.kind + "'.");
                valid = false;
            } else if (auto composed = entry(child)) {
                made.push_back(std::move(*composed));
            } else {
                valid = false;
            }
        }
        if (!valid) return std::nullopt;
        return made;
    }

    std::optional<Element> element(const Node& node, bool root = false) {
        static const std::vector<std::string_view> kinds{
            "Column",           "Row",    "ScrollView", "Text",     "Button",   "Checkbox",
            "TextInput",        "Slider", "Tabs",       "Dropdown", "ComboBox", "HorizontalSplitPane",
            "VerticalSplitPane"};
        if (std::find(kinds.begin(), kinds.end(), node.kind) == kinds.end()) {
            std::string message;
            if (node.kind == "Option")
                message = "Write an Option inside a Dropdown or ComboBox.";
            else if (node.kind == "Tab")
                message = "Write a Tab inside Tabs.";
            else {
                message = "Use";
                for (std::size_t i = 0; i < kinds.size(); ++i)
                    message += std::string(i == 0                  ? " "
                                           : i + 1 == kinds.size() ? " or "
                                                                   : ", ") +
                               std::string(kinds[i]);
                message += ", not '" + node.kind + "'.";
            }
            report("view_kind", node.span, std::move(message));
            return std::nullopt;
        }
        Props props;
        props.source = SourceLocation{file, node.span};
        std::map<std::string, const Property*, std::less<>> own; // Kind-specific properties and events.
        std::set<std::string, std::less<>> seen;
        for (const auto& property : node.properties) {
            const auto key = (property.event ? "on " : "") + property.name;
            if (!seen.insert(key).second) {
                report("view_property", property.span, "Set `" + key + "` once.");
                continue;
            }
            if (!property.event && common(property, props)) continue;
            own[key] = &property;
        }
        const auto optional = [&](const char* key) -> const Property* {
            const auto found = own.find(key);
            if (found == own.end()) return nullptr;
            const auto* property = found->second;
            own.erase(found);
            return property;
        };
        const auto require = [&](const char* key) -> const Property* {
            const auto* property = optional(key);
            if (!property) report("view_property", node.span, node.kind + " needs `" + key + "`.");
            return property;
        };
        const auto& kind = node.kind;
        std::optional<Element> made;
        if (container(kind)) {
            std::vector<Element> children;
            for (const auto& child : node.children)
                if (auto composed = element(child)) children.push_back(std::move(*composed));
            if (root) {
                for (auto& list : lists) children.push_back(std::move(list));
                lists.clear();
            }
            made = kind == "Column" ? Column(std::move(children), std::move(props))
                   : kind == "Row"  ? Row(std::move(children), std::move(props))
                                    : ScrollView(std::move(children), std::move(props));
        } else if (kind == "HorizontalSplitPane" || kind == "VerticalSplitPane") {
            const auto* size = require("size");
            SplitPaneProps split;
            if (const auto* label = optional("label"))
                if (auto value = literal(*label)) split.label = std::move(*value);
            if (const auto* minimum = optional("min_first"))
                if (const auto value = number(*minimum)) split.limits.minimum_first = *value;
            if (const auto* minimum = optional("min_second"))
                if (const auto value = number(*minimum)) split.limits.minimum_second = *value;
            if (const auto* handle = optional("handle_size"))
                if (const auto value = number(*handle)) split.limits.handle_size = *value;
            const auto state = size ? this->state<float>(*size, "a float") : std::nullopt;
            std::vector<Element> panes;
            for (const auto& child : node.children)
                if (auto composed = element(child)) panes.push_back(std::move(*composed));
            if (node.children.size() != 2)
                report("view_property", node.span, kind + " holds exactly two child elements.");
            split.node = std::move(props);
            if (state && node.children.size() == 2 && panes.size() == 2)
                made =
                    kind == "HorizontalSplitPane"
                        ? HorizontalSplitPane(std::move(panes[0]), std::move(panes[1]), bind(*state), std::move(split))
                        : VerticalSplitPane(std::move(panes[0]), std::move(panes[1]), bind(*state), std::move(split));
        } else if (kind == "Tabs") {
            const auto* label = require("label");
            const auto* selected = require("selected");
            auto title = label ? literal(*label) : std::nullopt;
            const auto state = selected ? this->state<std::string>(*selected, "a string") : std::nullopt;
            auto tabs = entries(node, "Tab");
            if (title && state && tabs) {
                std::vector<TabPanel> panels;
                for (auto& tab : *tabs)
                    panels.push_back({std::move(tab.key), std::move(tab.label), std::move(tab.panel)});
                made = Tabs(std::move(*title), bind(*state), std::move(panels), {.node = std::move(props)});
            }
        } else if (kind == "Dropdown" || kind == "ComboBox") {
            const auto* label = require("label");
            const auto* selected = require("selected");
            const auto* open = require("open");
            auto title = label ? literal(*label) : std::nullopt;
            const auto key = selected ? this->state<std::string>(*selected, "a string") : std::nullopt;
            const auto flag = open ? this->state<bool>(*open, "a bool") : std::nullopt;
            auto options = entries(node, "Option");
            if (title && key && flag && options) {
                if (kind == "Dropdown") {
                    std::vector<DropdownOption> choices;
                    for (auto& option : *options) choices.push_back({std::move(option.key), std::move(option.label)});
                    made = Dropdown(std::move(*title), bind(*key), std::move(choices), bind(*flag),
                                    {.node = std::move(props)});
                } else {
                    std::vector<ComboBoxOption> choices;
                    for (auto& option : *options) choices.push_back({std::move(option.key), std::move(option.label)});
                    auto parts = ComboBox(std::move(*title), bind(*key), std::move(choices), bind(*flag),
                                          {.node = std::move(props)});
                    made = std::move(parts.field);
                    lists.push_back(std::move(parts.list));
                    if (!list_owner) list_owner = node.span;
                }
            }
        } else {
            if (!node.children.empty())
                report("view_property", node.children.front().span, kind + " holds no child elements.");
            if (kind == "Text") {
                const auto* property = require("text");
                if (auto value = property ? text(*property) : std::nullopt)
                    made = Text(std::move(*value), std::move(props));
            } else if (kind == "Button") {
                const auto* label = require("label");
                const auto* activate = require("on activate");
                auto value = label ? text(*label) : std::nullopt;
                const CommandHandle* command = nullptr;
                if (activate && activate->value.form != Written::Form::name)
                    report("view_value", activate->value.span, "Name a command after `on activate:`.");
                else if (activate) {
                    const auto& names = scope(activate->value.text);
                    const auto found = names.commands_.find(activate->value.text);
                    if (found == names.commands_.end())
                        report("view_name", activate->value.span,
                               "No command the view reaches is named '" + activate->value.text + "'.");
                    else
                        command = &found->second;
                }
                if (value && command) made = Button(std::move(*value), *command, {.node = std::move(props)});
            } else if (kind == "Checkbox") {
                const auto* label = require("label");
                const auto* checked = require("checked");
                auto value = label ? text(*label) : std::nullopt;
                const auto state = checked ? this->state<bool>(*checked, "a bool") : std::nullopt;
                if (value && state) made = Checkbox(std::move(*value), bind(*state), {.node = std::move(props)});
            } else if (kind == "TextInput") {
                const auto* label = require("label");
                const auto* edited = require("value");
                auto value = label ? text(*label) : std::nullopt;
                const auto state = edited ? this->state<TextEditState>(*edited, "a text edit") : std::nullopt;
                if (value && state) made = TextInput(std::move(*value), bind(*state), {.node = std::move(props)});
            } else {
                const auto* label = require("label");
                const auto* value = require("value");
                const auto* minimum = optional("min");
                const auto* maximum = optional("max");
                const auto* step = optional("step");
                auto title = label ? literal(*label) : std::nullopt;
                const auto* found = value ? state(*value, "an int or float") : nullptr;
                if (const auto* stops = found ? std::get_if<Signal<int>>(found) : nullptr) {
                    SliderRange range;
                    bool valid = true;
                    for (auto [property, field] : {std::pair{minimum, &range.minimum},
                                                   std::pair{maximum, &range.maximum}, std::pair{step, &range.step}})
                        if (property) {
                            if (const auto number = whole(*property))
                                *field = *number;
                            else
                                valid = false;
                        }
                    if (title && valid)
                        made = Slider(std::move(*title), bind(*stops), range, {.node = std::move(props)});
                } else if (const auto* decimal = found ? std::get_if<Signal<float>>(found) : nullptr) {
                    NumberRange range;
                    bool valid = true;
                    for (auto [property, field] : {std::pair{minimum, &range.minimum},
                                                   std::pair{maximum, &range.maximum}, std::pair{step, &range.step}})
                        if (property) {
                            if (const auto number = this->number(*property))
                                *field = *number;
                            else
                                valid = false;
                        }
                    if (title && valid)
                        made = Slider(std::move(*title), bind(*decimal), range, {.node = std::move(props)});
                } else {
                    for (const auto* property : {minimum, maximum, step})
                        if (property) (void)number(*property);
                    if (found)
                        report("view_name", value->value.span,
                               "'" + value->value.text + "' is not an int or float state; `value` binds one.");
                }
            }
        }
        for (const auto& [key, property] : own)
            report("view_property", property->span, kind + " has no `" + key + "`.");
        return made;
    }
};

Result<LoadedView> LoadedView::parse(std::string_view source, std::string file) {
    if (source.size() > max_view_bytes)
        return {std::nullopt, {view_error("view_size", file, {0, 0}, "Keep a view source within 1 MiB.")}};
    try {
        auto [name, root] = Parser(source, file).view();
        return {LoadedView(std::make_shared<const detail::ViewTree>(
                    detail::ViewTree{std::move(name), std::move(file), std::move(root)})),
                {}};
    } catch (const Failure& failure) {
        return {std::nullopt, {failure.diagnostic}};
    }
}

const std::string& LoadedView::name() const noexcept { return tree_->name; }
const std::string& LoadedView::file() const noexcept { return tree_->file; }

Result<Element> LoadedView::compose(const ViewScope& fallback) const {
    detail::ViewLoader loader{scope_, fallback, tree_->file, {}};
    auto element = loader.element(tree_->root, true);
    if (!loader.lists.empty())
        loader.report(
            "view_property", *loader.list_owner,
            "A ComboBox's list is composed under the view's root: make the root a Column, Row or ScrollView.");
    if (!loader.errors.empty()) return {std::nullopt, std::move(loader.errors)};
    return {std::move(*element), {}};
}

Result<Element> load_view(std::string_view source, std::string file, const ViewScope& scope) {
    auto view = LoadedView::parse(source, std::move(file));
    if (!view) return {std::nullopt, std::move(view.diagnostics)};
    return view.value->compose(scope);
}

} // namespace kumihimo::authoring
