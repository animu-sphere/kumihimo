#include <kumihimo/ui/view_source.hpp>
#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <set>

namespace kumihimo::authoring {
namespace {

constexpr std::size_t max_view_bytes = 1u << 20;
// The bare keywords `align` and `align_self` take.
constexpr std::array<std::pair<std::string_view, Align>, 5> align_words{{{"start", Align::start},
                                                                         {"center", Align::center},
                                                                         {"end", Align::end},
                                                                         {"stretch", Align::stretch},
                                                                         {"baseline", Align::baseline}}};
constexpr std::array<std::pair<std::string_view, AlignSelf>, 6> align_self_words{{{"auto", AlignSelf::automatic},
                                                                                  {"start", AlignSelf::start},
                                                                                  {"center", AlignSelf::center},
                                                                                  {"end", AlignSelf::end},
                                                                                  {"stretch", AlignSelf::stretch},
                                                                                  {"baseline", AlignSelf::baseline}}};

enum class Token {
    name,
    string,
    number,
    color,
    open,
    close,
    colon,
    left,
    right,
    comma,
    semicolon,
    plus,
    equal,
    not_equal,
    bang,
    assign,
    end
};

struct Lexeme {
    Token token = Token::end;
    std::string text; // A name or a string's decoded bytes.
    float number = 0;
    bool percent = false; // A number written with `%`.
    Color color;
    SourceSpan span;
};

// A bounded expression: a literal, a name, `a + b` joining strings, `a == b` or `a != b` comparing values of one
// type, or `!a` negating a bool.
struct Expr {
    enum class Op { string, number, name, join, equal, not_equal, negate } op = Op::string;
    std::string text; // A string literal or a name.
    double number = 0;
    std::vector<Expr> operands;
    SourceSpan span;
};

// A property's value as written.
struct Written {
    enum class Form { string, numbers, color, name, bind, expression } form = Form::string;
    std::string text;                 // The first string, the name or the bound state's name.
    std::vector<std::string> strings; // Every string of a string value, such as `classes: "a" "b"`.
    std::vector<float> numbers;
    bool percent = false; // One number written with `%`, such as `width: 50%`.
    Color color;
    std::shared_ptr<const Expr> expression;
    SourceSpan span;
};
struct Property {
    std::string name;
    bool event = false; // `on <name>: ...`
    Written value;
    SourceSpan span;
};
// An element, an `if` with its arms or a `for` with its body.
struct Node {
    enum class Shape { element, branch, loop } shape = Shape::element;
    std::string kind; // An element's kind, `if` or `for`.
    SourceSpan span;
    std::vector<Property> properties;
    std::vector<Node> children;                  // An element's children or a loop's body.
    std::vector<std::optional<Expr>> conditions; // Each arm's condition; an `else` arm has none.
    std::vector<std::vector<Node>> arms;
    std::string variable, collection; // for <variable> in <collection>
    SourceSpan collection_span;
};
// `prop <name>: <string | bool | number> [= <value>]`
struct Prop {
    enum class Type { string, boolean, number } type = Type::string;
    std::string name;
    std::optional<Written> fallback;
    SourceSpan span;
};
struct Component {
    std::string name;
    std::vector<Prop> props;
    Node root;
};
struct Document {
    std::string name;
    Node root;
    std::map<std::string, Component, std::less<>> components;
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

    // Components and one view, in any order.
    Document document() {
        Document parsed;
        bool viewed = false;
        std::optional<SourceSpan> first;
        do {
            const auto keyword = take(Token::name, "Start with `view <Name> {` or `component <Name> {`.");
            if (!first) first = keyword.span;
            if (keyword.text == "view") {
                if (viewed) fail(keyword.span, "Write one view in a source.");
                viewed = true;
                parsed.name = take(Token::name, "Name the view after `view`.").text;
                take(Token::open, "Open the view with `{`.");
                parsed.root = element(take(Token::name, "Write an element kind, such as `Column {`."), 1);
                take(Token::close, "Close the view with `}` after its one element.");
            } else if (keyword.text == "component") {
                const auto name = take(Token::name, "Name the component after `component`.");
                if (parsed.components.contains(name.text))
                    fail(name.span, "Define component '" + name.text + "' once.");
                Component component{name.text, {}, {}};
                take(Token::open, "Open the component with `{`.");
                while (current_.token == Token::name && current_.text == "prop") {
                    auto declared = prop();
                    for (const auto& earlier : component.props)
                        if (earlier.name == declared.name)
                            fail(declared.span, "Declare prop `" + declared.name + "` once.");
                    component.props.push_back(std::move(declared));
                }
                component.root = element(take(Token::name, "Write the component's element after its props."), 1);
                take(Token::close, "Close the component with `}` after its one element.");
                parsed.components.emplace(name.text, std::move(component));
            } else {
                fail(keyword.span, "Start with `view <Name> {` or `component <Name> {`.");
            }
        } while (current_.token != Token::end);
        if (!viewed) fail(*first, "Write a view: `view <Name> { <element> }`.");
        return parsed;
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

    Prop prop() {
        const auto keyword = take(Token::name, "");
        Prop made;
        made.name = take(Token::name, "Name the prop after `prop`.").text;
        take(Token::colon, "Write `:` and the prop's type after its name.");
        const auto type = take(Token::name, "Give the prop a type: string, bool or number.");
        if (type.text == "string")
            made.type = Prop::Type::string;
        else if (type.text == "bool")
            made.type = Prop::Type::boolean;
        else if (type.text == "number")
            made.type = Prop::Type::number;
        else
            fail(type.span, "Give the prop a type: string, bool or number.");
        made.span = {keyword.span.begin, type.span.end};
        if (current_.token == Token::assign) {
            advance();
            made.fallback = value();
            made.span.end = made.fallback->span.end;
        }
        return made;
    }

    // An element whose kind has been read: `{`, then properties, events, child elements, `if` and `for`, then `}`.
    Node element(const Lexeme& kind, std::size_t depth) {
        if (depth > max_document_depth)
            fail(kind.span, "Nest elements at most " + std::to_string(max_document_depth) + " deep.", "view_depth");
        Node node;
        node.kind = kind.text;
        node.span = kind.span;
        take(Token::open, "Open the element with `{` after its kind.");
        while (current_.token != Token::close) {
            if (current_.token != Token::name)
                fail(current_.span, "Write a property, an event, an element, `if` or `for`.");
            auto name = take(Token::name, "");
            if (current_.token == Token::open) {
                node.children.push_back(element(name, depth + 1));
                continue;
            }
            if (auto control = statement(name, depth + 1)) {
                node.children.push_back(std::move(*control));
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
    // `if` or `for` after its keyword, unless the keyword names a property.
    std::optional<Node> statement(const Lexeme& keyword, std::size_t depth) {
        if (current_.token == Token::colon || (keyword.text != "if" && keyword.text != "for")) return std::nullopt;
        if (depth > max_document_depth)
            fail(keyword.span, "Nest elements at most " + std::to_string(max_document_depth) + " deep.", "view_depth");
        Node node;
        node.kind = keyword.text;
        node.span = keyword.span;
        if (keyword.text == "if") {
            node.shape = Node::Shape::branch;
            node.conditions.push_back(expression());
            node.arms.push_back(block(depth, node.span));
            while (current_.token == Token::name && current_.text == "else") {
                advance();
                if (current_.token == Token::name && current_.text == "if") {
                    advance();
                    node.conditions.push_back(expression());
                    node.arms.push_back(block(depth, node.span));
                } else {
                    node.conditions.push_back(std::nullopt);
                    node.arms.push_back(block(depth, node.span));
                    break;
                }
            }
            return node;
        }
        node.shape = Node::Shape::loop;
        node.variable = take(Token::name, "Name the item after `for`: `for <item> in <list> {`.").text;
        const auto in = take(Token::name, "Write `in` after the item: `for <item> in <list> {`.");
        if (in.text != "in") fail(in.span, "Write `in` after the item: `for <item> in <list> {`.");
        const auto collection = take(Token::name, "Name the list after `in`.");
        node.collection = collection.text;
        node.collection_span = collection.span;
        node.children = block(depth, node.span);
        return node;
    }
    // `{`, elements, `if` and `for`, then `}`, which ends the span.
    std::vector<Node> block(std::size_t depth, SourceSpan& span) {
        take(Token::open, "Open the block with `{`.");
        std::vector<Node> nodes;
        while (current_.token != Token::close) {
            if (current_.token != Token::name) fail(current_.span, "Write elements, `if` and `for` in a block.");
            auto name = take(Token::name, "");
            if (current_.token == Token::open)
                nodes.push_back(element(name, depth + 1));
            else if (auto control = statement(name, depth + 1))
                nodes.push_back(std::move(*control));
            else
                fail(name.span, "Write elements, `if` and `for` in a block, not properties.");
        }
        span.end = current_.span.end;
        advance();
        return nodes;
    }

    Expr expression() { return equality(unary()); }
    // A join, compared once with `==` or `!=`.
    Expr equality(Expr first) {
        auto left = join(std::move(first));
        if (current_.token == Token::equal || current_.token == Token::not_equal) {
            const auto op = current_.token == Token::equal ? Expr::Op::equal : Expr::Op::not_equal;
            advance();
            auto right = join(unary());
            Expr made{op, {}, 0, {}, {left.span.begin, right.span.end}};
            made.operands.push_back(std::move(left));
            made.operands.push_back(std::move(right));
            left = std::move(made);
        }
        if (current_.token == Token::equal || current_.token == Token::not_equal)
            fail(current_.span, "Compare once; group further comparisons with parentheses.");
        return left;
    }
    Expr join(Expr first) {
        while (current_.token == Token::plus) {
            advance();
            auto right = unary();
            Expr made{Expr::Op::join, {}, 0, {}, {first.span.begin, right.span.end}};
            made.operands.push_back(std::move(first));
            made.operands.push_back(std::move(right));
            first = std::move(made);
        }
        return first;
    }
    Expr unary() {
        if (current_.token != Token::bang) return primary();
        const auto begin = current_.span.begin;
        advance();
        auto operand = unary();
        Expr made{Expr::Op::negate, {}, 0, {}, {begin, operand.span.end}};
        made.operands.push_back(std::move(operand));
        return made;
    }
    Expr primary() {
        Expr made{Expr::Op::string, current_.text, current_.number, {}, current_.span};
        switch (current_.token) {
            case Token::string:
                break;
            case Token::number:
                made.op = Expr::Op::number;
                break;
            case Token::name:
                made.op = Expr::Op::name;
                break;
            case Token::left: {
                const auto begin = current_.span.begin;
                advance();
                auto inner = expression();
                inner.span = {begin, current_.span.end};
                take(Token::right, "Close the group with `)`.");
                return inner;
            }
            default:
                fail(current_.span, "Write a string, a number, a name or `(` in an expression.");
        }
        advance();
        return made;
    }

    Written value() {
        Written written;
        written.span = current_.span;
        const auto operation = [&] {
            return current_.token == Token::plus || current_.token == Token::equal ||
                   current_.token == Token::not_equal;
        };
        const auto expressed = [&](Expr first) {
            auto made = equality(std::move(first));
            written.form = Written::Form::expression;
            written.span = made.span;
            written.expression = std::make_shared<const Expr>(std::move(made));
            return written;
        };
        switch (current_.token) {
            case Token::bang:
            case Token::left:
                return expressed(unary());
            case Token::string: {
                Expr first{Expr::Op::string, current_.text, 0, {}, current_.span};
                written.text = current_.text;
                while (current_.token == Token::string) {
                    written.strings.push_back(std::move(current_.text));
                    written.span.end = current_.span.end;
                    advance();
                }
                if (!operation()) return written;
                if (written.strings.size() > 1) fail(current_.span, "Join one string at a time with `+`.");
                return expressed(std::move(first));
            }
            case Token::color:
                written.form = Written::Form::color;
                written.color = current_.color;
                advance();
                return written;
            case Token::number: {
                Expr first{Expr::Op::number, {}, current_.number, {}, current_.span};
                written.form = Written::Form::numbers;
                written.percent = current_.percent;
                while (current_.token == Token::number) {
                    if (current_.percent && !written.numbers.empty())
                        fail(current_.span, "Write a percentage as the property's only value.");
                    written.numbers.push_back(current_.number);
                    written.span.end = current_.span.end;
                    advance();
                }
                if (written.percent && written.numbers.size() > 1)
                    fail(written.span, "Write a percentage as the property's only value.");
                if (!operation()) return written;
                if (written.numbers.size() > 1) fail(current_.span, "Compare one number at a time.");
                if (written.percent) fail(written.span, "Compare plain numbers, not percentages.");
                return expressed(std::move(first));
            }
            case Token::name:
                break;
            default:
                fail(current_.span, "Write a value: a string, numbers, a color, a name or an expression.");
        }
        auto name = take(Token::name, "");
        if (current_.token != Token::left) {
            if (operation()) return expressed(Expr{Expr::Op::name, name.text, 0, {}, name.span});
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
        // `=` or `!`, or `==` or `!=` when `=` follows.
        const auto paired = [&](Token alone, Token doubled) {
            const bool both = at_ + 1 < source_.size() && source_[at_ + 1] == '=';
            current_.token = both ? doubled : alone;
            at_ += both ? 2 : 1;
            current_.span.end = at_;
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
            case '+':
                return single(Token::plus);
            case '=':
                return paired(Token::assign, Token::equal);
            case '!':
                return paired(Token::bang, Token::not_equal);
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
        current_.percent = at_ < source_.size() && source_[at_] == '%';
        if (current_.percent) ++at_;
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

// A value an expression reads: a string, a number or a bool.
using Scalar = std::variant<std::string, double, bool>;
std::string type_of(const Scalar& value) {
    static const char* const names[] = {"a string", "a number", "a bool"};
    return names[value.index()];
}

constexpr std::string_view builtin_kinds[] = {"Column",
                                              "Row",
                                              "ScrollView",
                                              "Text",
                                              "Button",
                                              "Checkbox",
                                              "TextInput",
                                              "Slider",
                                              "Tabs",
                                              "Dropdown",
                                              "ComboBox",
                                              "HorizontalSplitPane",
                                              "VerticalSplitPane",
                                              "VerticalScrollbar",
                                              "HorizontalScrollbar"};
bool builtin(std::string_view kind) {
    return std::find(std::begin(builtin_kinds), std::end(builtin_kinds), kind) != std::end(builtin_kinds);
}

} // namespace

// A parsed view: its name, file, element tree and the components it may use.
struct detail::ViewTree {
    std::string name, file;
    Node root;
    std::map<std::string, Component, std::less<>> components;
};

// Composes parsed elements with the C++ form functions, reporting every problem it finds. A name resolves to a
// prop of the component being composed or an item of an enclosing `for`, then to what the view binds, then to the
// fallback's entry of that name. Expressions, conditions and lists are read when the view is composed.
struct detail::ViewLoader {
    const ViewScope& bound; // What the view binds itself.
    const ViewScope& fallback;
    const ViewTree& tree;
    std::vector<Diagnostic> errors;
    std::vector<Element> lists;           // ComboBox lists, composed last under the root.
    std::optional<SourceSpan> list_owner; // The first ComboBox, which a root that holds no children names.
    // The props of the component being composed and the items of enclosing loops, innermost last.
    std::vector<std::pair<std::string, Scalar>> locals;
    // The content each component invocation passes to its Slot, innermost last, and whether a Slot placed it.
    struct Slotted {
        const std::vector<Element>* content;
        bool placed = false;
    };
    std::vector<Slotted> slots;
    std::vector<std::string> active; // Components being composed, to reject one that uses itself.
    std::size_t expanded = 0;        // Elements composed, bounded by max_document_nodes.

    void report(const char* code, SourceSpan span, std::string message) {
        errors.push_back(view_error(code, tree.file, span, std::move(message)));
    }
    // The scope that answers for this name.
    const ViewScope& scope(std::string_view name) const { return bound.contains(name) ? bound : fallback; }
    const Scalar* local(std::string_view name) const {
        for (auto it = locals.rbegin(); it != locals.rend(); ++it)
            if (it->first == name) return &it->second;
        return nullptr;
    }
    static bool container(std::string_view kind) { return kind == "Column" || kind == "Row" || kind == "ScrollView"; }

    // The value a name holds now.
    std::optional<Scalar> read(const std::string& name, SourceSpan span) {
        if (const auto* found = local(name)) return *found;
        const auto& names = scope(name);
        try {
            if (const auto found = names.values_.find(name); found != names.values_.end())
                return Scalar(found->second.read());
            if (const auto found = names.states_.find(name); found != names.states_.end()) {
                std::optional<Scalar> value;
                std::visit(
                    [&](const auto& state) {
                        using T = std::decay_t<decltype(state.read())>;
                        if constexpr (std::is_same_v<T, std::string> || std::is_same_v<T, bool>)
                            value = Scalar(state.read());
                        else if constexpr (std::is_same_v<T, int> || std::is_same_v<T, float>)
                            value = Scalar(static_cast<double>(state.read()));
                    },
                    found->second);
                if (value) return value;
                report("view_name", span, "'" + name + "' is a text edit state, which only a TextInput binds.");
                return std::nullopt;
            }
        } catch (const ReactiveError& error) {
            auto diagnostic = error.diagnostic();
            diagnostic.byte_offset = span.begin;
            diagnostic.source = DiagnosticSource{{tree.file, span}, DiagnosticOrigin::value};
            errors.push_back(std::move(diagnostic));
            return std::nullopt;
        }
        report("view_name", span,
               names.contains(name) ? "'" + name + "' is not a value an expression reads."
                                    : "Nothing the view reaches is named '" + name + "'.");
        return std::nullopt;
    }
    std::optional<Scalar> evaluate(const Expr& expr) {
        switch (expr.op) {
            case Expr::Op::string:
                return Scalar(expr.text);
            case Expr::Op::number:
                return Scalar(expr.number);
            case Expr::Op::name:
                return read(expr.text, expr.span);
            case Expr::Op::negate: {
                const auto value = evaluate(expr.operands[0]);
                if (!value) return std::nullopt;
                if (const auto* flag = std::get_if<bool>(&*value)) return Scalar(!*flag);
                report("view_value", expr.span, "Negate only a bool with `!`, not " + type_of(*value) + ".");
                return std::nullopt;
            }
            case Expr::Op::join: {
                const auto left = evaluate(expr.operands[0]);
                const auto right = evaluate(expr.operands[1]);
                if (!left || !right) return std::nullopt;
                const auto* a = std::get_if<std::string>(&*left);
                const auto* b = std::get_if<std::string>(&*right);
                if (a && b) return Scalar(*a + *b);
                report("view_value", expr.span, "Join only strings with `+`.");
                return std::nullopt;
            }
            default: {
                const auto left = evaluate(expr.operands[0]);
                const auto right = evaluate(expr.operands[1]);
                if (!left || !right) return std::nullopt;
                if (left->index() != right->index()) {
                    report("view_value", expr.span,
                           "Compare values of one type, not " + type_of(*left) + " and " + type_of(*right) + ".");
                    return std::nullopt;
                }
                const bool same = *left == *right;
                return Scalar(expr.op == Expr::Op::equal ? same : !same);
            }
        }
    }
    // A property's value read now: one string, one number, a name or an expression.
    std::optional<Scalar> scalar(const Property& property) {
        const auto& written = property.value;
        if (written.form == Written::Form::string && written.strings.size() == 1) return Scalar(written.text);
        if (written.form == Written::Form::numbers && written.numbers.size() == 1)
            return Scalar(static_cast<double>(written.numbers.front()));
        if (written.form == Written::Form::name) return read(written.text, written.span);
        if (written.form == Written::Form::expression) return evaluate(*written.expression);
        report("view_value", written.span, "Give `" + property.name + "` one string, number, name or expression.");
        return std::nullopt;
    }
    template<class T> std::optional<T> typed(const Property& property, const char* type) {
        const auto value = scalar(property);
        if (!value) return std::nullopt;
        if (const auto* typed = std::get_if<T>(&*value)) return *typed;
        const auto& written = property.value;
        const bool named = written.form == Written::Form::name && !local(written.text);
        report(named ? "view_name" : "view_value", written.span,
               (named ? "'" + written.text + "' is " + type_of(*value) + "; " : std::string()) + "Give `" +
                   property.name + "` " + type + ".");
        return std::nullopt;
    }

    // The text a property shows: a string, a scope value or string state the text follows, or a value read now.
    std::optional<Value<std::string>> text(const Property& property) {
        const auto& written = property.value;
        if (written.form == Written::Form::name && !local(written.text)) {
            const auto& names = scope(written.text);
            if (const auto found = names.values_.find(written.text); found != names.values_.end()) return found->second;
            if (const auto found = names.states_.find(written.text); found != names.states_.end())
                if (const auto* state = std::get_if<Signal<std::string>>(&found->second))
                    return Value<std::string>(*state);
        }
        if (auto value = typed<std::string>(property, "a string")) return Value<std::string>(std::move(*value));
        return std::nullopt;
    }
    // A fixed string, such as the label of a widget that does not read one from state.
    std::optional<std::string> literal(const Property& property) { return typed<std::string>(property, "a string"); }
    // An ID or an entry's key: a bare name is itself, unless it names a prop or an item.
    std::optional<std::string> identifier(const Property& property) {
        const auto& written = property.value;
        if (written.form == Written::Form::name && !local(written.text)) return written.text;
        return typed<std::string>(property, "a name or a string");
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
    // The command `on activate:` requests: a command name, or a prop, item or expression that makes one.
    const CommandHandle* command(const Property& property) {
        const auto& written = property.value;
        std::optional<std::string> name;
        if (written.form == Written::Form::name && !local(written.text))
            name = written.text;
        else if (written.form == Written::Form::name || written.form == Written::Form::expression)
            name = typed<std::string>(property, "a command name");
        else
            report("view_value", written.span, "Name a command after `on activate:`.");
        if (!name) return nullptr;
        const auto& names = scope(*name);
        if (const auto found = names.commands_.find(*name); found != names.commands_.end()) return &found->second;
        report("view_name", written.span, "No command the view reaches is named '" + *name + "'.");
        return nullptr;
    }
    std::optional<float> number(const Property& property) {
        const auto& written = property.value;
        if (written.percent) {
            report("view_value", written.span, "Only `width` and `height` take a percentage.");
            return std::nullopt;
        }
        if (written.form == Written::Form::numbers && written.numbers.size() == 1) return written.numbers.front();
        if (written.form == Written::Form::name || written.form == Written::Form::expression) {
            if (const auto value = typed<double>(property, "a number")) return static_cast<float>(*value);
            return std::nullopt;
        }
        report("view_value", written.span, "Give `" + property.name + "` one number.");
        return std::nullopt;
    }
    // Points, or a share of the parent's content box written `50%`.
    std::optional<Dimension> size(const Property& property) {
        const auto& written = property.value;
        if (written.form == Written::Form::numbers && written.numbers.size() == 1 && written.percent)
            return Dimension::percent(written.numbers.front());
        if (const auto value = number(property)) return Dimension::points(*value);
        return std::nullopt;
    }
    std::optional<int> whole(const Property& property) {
        const auto value = number(property);
        if (!value) return std::nullopt;
        if (std::floor(*value) == *value && std::abs(*value) <= 1e9f) return static_cast<int>(*value);
        report("view_value", property.value.span, "Give `" + property.name + "` a whole number.");
        return std::nullopt;
    }
    // One of the keywords `choices` names, written bare: `align: center`.
    template<class T, std::size_t N>
    std::optional<T> keyword(const Property& property, const std::array<std::pair<std::string_view, T>, N>& choices) {
        const auto& written = property.value;
        if (written.form == Written::Form::name)
            for (const auto& [word, value] : choices)
                if (written.text == word) return value;
        std::string words;
        for (std::size_t i = 0; i < N; ++i)
            words += (i == 0 ? "" : i + 1 == N ? " or " : ", ") + std::string(choices[i].first);
        report("view_value", written.span, "Give `" + property.name + "` one of " + words + ".");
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
            if (auto value = identifier(property)) props.id = std::move(*value);
        } else if (name == "classes") {
            if (property.value.form == Written::Form::string)
                props.classes = property.value.strings;
            else
                report("view_value", property.value.span, "Give `classes` one or more strings.");
        } else if (name == "padding") {
            const auto& n = property.value.numbers;
            if (property.value.form != Written::Form::numbers || property.value.percent ||
                (n.size() != 1 && n.size() != 2 && n.size() != 4))
                report("view_value", property.value.span,
                       "Give `padding` one number, vertical and horizontal, or top, right, bottom and left.");
            else
                style.padding = n.size() == 1   ? Edges{n[0], n[0], n[0], n[0]}
                                : n.size() == 2 ? Edges{n[0], n[1], n[0], n[1]}
                                                : Edges{n[0], n[1], n[2], n[3]};
        } else if (name == "gap") {
            if (const auto value = number(property)) style.gap = *value;
        } else if (name == "width") {
            if (const auto value = size(property)) style.width = *value;
        } else if (name == "height") {
            if (const auto value = size(property)) style.height = *value;
        } else if (name == "grow") {
            if (const auto value = number(property)) style.grow = *value;
        } else if (name == "align") {
            if (const auto value = keyword(property, align_words)) style.align = *value;
        } else if (name == "align_self") {
            if (const auto value = keyword(property, align_self_words)) style.align_self = *value;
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

    // Composes these nodes in order: elements, the chosen arm of each `if`, each item of each `for`, and the
    // invocation's content where a Slot stands.
    void children(const std::vector<Node>& nodes, std::vector<Element>& out) {
        for (const auto& node : nodes) {
            if (expanded > max_document_nodes) return;
            if (node.shape == Node::Shape::branch) {
                for (std::size_t i = 0; i < node.arms.size(); ++i) {
                    if (node.conditions[i]) {
                        const auto chosen = evaluate(*node.conditions[i]);
                        if (!chosen) break;
                        const auto* flag = std::get_if<bool>(&*chosen);
                        if (!flag) {
                            report("view_value", node.conditions[i]->span,
                                   "Give `if` a bool condition, not " + type_of(*chosen) + ".");
                            break;
                        }
                        if (!*flag) continue;
                    }
                    children(node.arms[i], out);
                    break;
                }
            } else if (node.shape == Node::Shape::loop) {
                const auto items = list(node);
                if (!items) continue;
                for (const auto& item : *items) {
                    locals.emplace_back(node.variable, Scalar(item));
                    children(node.children, out);
                    locals.pop_back();
                }
            } else if (node.kind == "Slot") {
                if (slots.empty()) {
                    report("view_kind", node.span, "Write a Slot inside a component.");
                    continue;
                }
                if (!node.properties.empty() || !node.children.empty())
                    report("view_property", node.span, "A Slot takes no properties or children.");
                slots.back().placed = true;
                for (const auto& element : *slots.back().content) out.push_back(element);
            } else if (auto composed = element(node)) {
                out.push_back(std::move(*composed));
            }
        }
    }
    // The distinct items a `for` repeats over.
    std::optional<std::vector<std::string>> list(const Node& node) {
        const auto& names = scope(node.collection);
        const auto found = local(node.collection) ? names.lists_.end() : names.lists_.find(node.collection);
        if (found == names.lists_.end()) {
            report("view_name", node.collection_span,
                   local(node.collection) || names.contains(node.collection)
                       ? "'" + node.collection + "' is not a list; `for` repeats over one."
                       : "No list the view reaches is named '" + node.collection + "'.");
            return std::nullopt;
        }
        std::vector<std::string> items;
        try {
            items = found->second.read();
        } catch (const ReactiveError& error) {
            errors.push_back(error.diagnostic());
            return std::nullopt;
        }
        std::set<std::string, std::less<>> seen;
        for (const auto& item : items)
            if (!seen.insert(item).second) {
                report("view_value", node.collection_span,
                       "Repeat over distinct items: '" + item + "' appears in '" + node.collection + "' twice.");
                return std::nullopt;
            }
        return items;
    }

    // A component invocation: its props evaluated where it stands, its children composed there for its Slot, and
    // its element composed with only its props as local names.
    std::optional<Element> invoke(const Node& node, const Component& component) {
        if (std::find(active.begin(), active.end(), component.name) != active.end()) {
            report("view_kind", node.span, "Component '" + component.name + "' uses itself.");
            return std::nullopt;
        }
        const auto matches = [](const Scalar& value, Prop::Type type) {
            return value.index() == (type == Prop::Type::string ? 0u : type == Prop::Type::number ? 1u : 2u);
        };
        const auto type_name = [](Prop::Type type) {
            return type == Prop::Type::string ? "a string" : type == Prop::Type::number ? "a number" : "a bool";
        };
        std::vector<std::pair<std::string, Scalar>> props;
        bool valid = true;
        std::set<std::string, std::less<>> seen;
        for (const auto& property : node.properties) {
            const auto key = (property.event ? "on " : "") + property.name;
            if (!seen.insert(key).second) {
                report("view_property", property.span, "Set `" + key + "` once.");
                valid = false;
                continue;
            }
            const auto declared = std::find_if(component.props.begin(), component.props.end(), [&](const Prop& prop) {
                return !property.event && prop.name == property.name;
            });
            if (declared == component.props.end()) {
                report("view_property", property.span, component.name + " has no prop `" + key + "`.");
                valid = false;
                continue;
            }
            auto value = scalar(property);
            if (value && !matches(*value, declared->type)) {
                report("view_value", property.value.span,
                       "Give `" + property.name + "` " + type_name(declared->type) + ", not " + type_of(*value) + ".");
                value.reset();
            }
            if (!value) {
                valid = false;
                continue;
            }
            props.emplace_back(property.name, std::move(*value));
        }
        for (const auto& prop : component.props) {
            if (seen.contains(prop.name)) continue;
            if (!prop.fallback) {
                report("view_property", node.span, component.name + " needs `" + prop.name + "`.");
                valid = false;
                continue;
            }
            // A default reads no prop or item.
            auto outer = std::exchange(locals, {});
            auto value = scalar(Property{prop.name, false, *prop.fallback, prop.span});
            locals = std::move(outer);
            if (value && !matches(*value, prop.type)) {
                report("view_value", prop.fallback->span,
                       "Give `" + prop.name + "` " + type_name(prop.type) + ", not " + type_of(*value) + ".");
                value.reset();
            }
            if (!value) {
                valid = false;
                continue;
            }
            props.emplace_back(prop.name, std::move(*value));
        }
        std::vector<Element> content;
        children(node.children, content);
        if (!valid) return std::nullopt;
        auto outer = std::exchange(locals, std::move(props));
        slots.push_back({&content});
        active.push_back(component.name);
        auto made = element(component.root);
        active.pop_back();
        const bool placed = slots.back().placed;
        slots.pop_back();
        locals = std::move(outer);
        if (!content.empty() && !placed)
            report("view_property", node.children.front().span,
                   component.name + " has no Slot for the elements written inside it.");
        return made;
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
                key = identifier(property);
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
            children(node.children, made.panel);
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
            if (child.shape != Node::Shape::element || child.kind != kind) {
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
        if (++expanded > max_document_nodes) {
            if (expanded == max_document_nodes + 1)
                report("view_size", node.span,
                       "Keep the composed view within " + std::to_string(max_document_nodes) + " elements.");
            return std::nullopt;
        }
        if (!builtin(node.kind)) {
            if (const auto found = tree.components.find(node.kind); found != tree.components.end())
                return invoke(node, found->second);
            std::string message;
            if (node.kind == "Option")
                message = "Write an Option inside a Dropdown or ComboBox.";
            else if (node.kind == "Tab")
                message = "Write a Tab inside Tabs.";
            else {
                message = "Use a component or";
                for (std::size_t i = 0; i < std::size(builtin_kinds); ++i)
                    message += std::string(i == 0                              ? " "
                                           : i + 1 == std::size(builtin_kinds) ? " or "
                                                                               : ", ") +
                               std::string(builtin_kinds[i]);
                message += ", not '" + node.kind + "'.";
            }
            report("view_kind", node.span, std::move(message));
            return std::nullopt;
        }
        Props props;
        props.source = SourceLocation{tree.file, node.span};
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
            std::vector<Element> composed;
            children(node.children, composed);
            if (root) {
                for (auto& list : lists) composed.push_back(std::move(list));
                lists.clear();
            }
            made = kind == "Column" ? Column(std::move(composed), std::move(props))
                   : kind == "Row"  ? Row(std::move(composed), std::move(props))
                                    : ScrollView(std::move(composed), std::move(props));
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
            const auto before = errors.size();
            std::vector<Element> panes;
            children(node.children, panes);
            if (panes.size() != 2 && errors.size() == before)
                report("view_property", node.span, kind + " holds exactly two panes.");
            split.node = std::move(props);
            if (state && panes.size() == 2)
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
                    panels.emplace_back(std::move(tab.key), std::move(tab.label), std::move(tab.panel));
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
                const auto* requested = activate ? command(*activate) : nullptr;
                if (value && requested) made = Button(std::move(*value), *requested, {.node = std::move(props)});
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
            } else if (kind == "VerticalScrollbar" || kind == "HorizontalScrollbar") {
                const auto* label = require("label");
                const auto* target = require("target");
                const auto* activate = require("on activate");
                const auto* hovered = optional("hovered");
                const auto* focused = optional("focused");
                auto title = label ? literal(*label) : std::nullopt;
                auto box_id = target ? identifier(*target) : std::nullopt;
                const auto* requested = activate ? command(*activate) : nullptr;
                const auto hover = hovered ? typed<bool>(*hovered, "a bool") : std::optional<bool>(false);
                const auto focus = focused ? typed<bool>(*focused, "a bool") : std::optional<bool>(false);
                if (title && box_id && requested && hover && focus) {
                    const auto& find = bound.scroll_boxes_ ? bound.scroll_boxes_ : fallback.scroll_boxes_;
                    const auto box = find ? find(*box_id).value_or(ScrollBox{}) : ScrollBox{};
                    ScrollbarProps bar{
                        .node = std::move(props), .target = *box_id, .hovered = *hover, .focused = *focus};
                    made = kind == "VerticalScrollbar" ? VerticalScrollbar(std::move(*title), box.viewport.height,
                                                                           box.geometry, *requested, std::move(bar))
                                                       : HorizontalScrollbar(std::move(*title), box.viewport.width,
                                                                             box.geometry, *requested, std::move(bar));
                }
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
        auto parsed = Parser(source, file).document();
        return {LoadedView(std::make_shared<const detail::ViewTree>(detail::ViewTree{
                    std::move(parsed.name), std::move(file), std::move(parsed.root), std::move(parsed.components)})),
                {}};
    } catch (const Failure& failure) {
        return {std::nullopt, {failure.diagnostic}};
    }
}

const std::string& LoadedView::name() const noexcept { return tree_->name; }
const std::string& LoadedView::file() const noexcept { return tree_->file; }

Result<Element> LoadedView::compose(const ViewScope& fallback) const {
    detail::ViewLoader loader{scope_, fallback, *tree_};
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
