#include "view_syntax.hpp"

namespace kumihimo::authoring {
namespace {

using namespace view_syntax;

// Writes a parsed source in the canonical form: four spaces per level, one declaration, property or child element
// per line, one space between tokens except around `:`, `,` and parentheses, `}` and `else` on one line, no `;`,
// at most one blank line where the source had any, and LF line ends. An element, arm or loop body written on one
// line stays on one line with two spaces between its members. Comments keep their text and order: one that ends a
// line stays there, and one inside a property, a condition or before a block's `{` moves to its own line before it.
class Printer {
public:
    Printer(std::string_view source, const std::string& file, std::vector<SourceSpan> comments)
        : source_(source), file_(file), comments_(std::move(comments)) {}

    std::string document(const SourceTree& parsed) {
        for (std::size_t i = 0; i < parsed.declarations.size(); ++i) {
            const auto& declaration = parsed.declarations[i];
            const auto next =
                i + 1 < parsed.declarations.size() ? parsed.declarations[i + 1].span.begin : source_.size();
            // Imports and tokens take one line each.
            const bool imported =
                declaration.kind == Declaration::Kind::import || declaration.kind == Declaration::Kind::token;
            // A blank line separates declarations, but not one import or token from the next of its kind.
            force_blank_ = i > 0 && !(imported && parsed.declarations[i - 1].kind == declaration.kind);
            if (imported) {
                flush(declaration.span.end, 0);
                begin_line(0, declaration.span.begin);
                out_ += tokens(declaration.span);
                end_line(declaration.span.end, next);
                continue;
            }
            std::vector<Member> items;
            const char* keyword = "view ";
            std::string name = declaration.name;
            if (declaration.kind == Declaration::Kind::record) {
                keyword = "record ";
                const auto record =
                    std::find_if(parsed.records.begin(), parsed.records.end(),
                                 [&](const RecordDeclaration& record) { return record.name == declaration.name; });
                for (const auto& field : record->fields) items.push_back({field.span, nullptr});
            } else if (declaration.kind == Declaration::Kind::theme) {
                keyword = "theme ";
                const auto theme =
                    std::find_if(parsed.themes.begin(), parsed.themes.end(),
                                 [&](const ThemeDeclaration& theme) { return theme.name == declaration.name; });
                if (!theme->base.empty()) name += " from " + theme->base;
                items = members(theme->values);
            } else if (declaration.kind == Declaration::Kind::style) {
                keyword = declaration.exported ? "export style " : "style ";
                const auto style = std::find_if(parsed.styles.begin(), parsed.styles.end(),
                                                [&](const Style& style) { return style.name == declaration.name; });
                items = members(style->body);
            } else {
                const Node* root = &parsed.root;
                const std::vector<Node>* more = nullptr;
                if (declaration.kind == Declaration::Kind::view)
                    for (const auto& requirement : parsed.interface) items.push_back({requirement.span, nullptr});
                if (declaration.kind == Declaration::Kind::component) {
                    keyword = declaration.exported ? "export component " : "component ";
                    const auto& component = parsed.components.find(declaration.name)->second;
                    for (const auto& prop : component.props) items.push_back({prop.span, nullptr});
                    for (const auto& state : component.states) items.push_back({state.span, nullptr});
                    for (const auto& slot : component.slots) items.push_back({slot.span, nullptr});
                    root = &component.root;
                    more = &component.more;
                }
                items.push_back({root->span, root});
                if (more)
                    for (const auto& entry : *more) items.push_back({entry.span, &entry});
            }
            const auto close = declaration.span.end - 1;
            if (items.empty() && !comment_in(declaration.span)) {
                // An empty style, theme or record.
                flush(declaration.span.begin, 0);
                begin_line(0, declaration.span.begin);
                out_ += keyword + name + " { }";
                end_line(declaration.span.end, next);
                continue;
            }
            flush(declaration.open, 0);
            begin_line(0, declaration.span.begin);
            out_ += keyword + name + " {";
            open_body(declaration.open + 1, items.empty() ? close : items.front().span.begin);
            body(items, 1, close);
            close_line(0);
            end_line(declaration.span.end, next);
        }
        flush(source_.size(), 0);
        return std::move(out_);
    }

private:
    // A property or prop, written on one line, or a child element, `if` or `for`.
    struct Member {
        SourceSpan span;
        const Node* node = nullptr;
        const Property* property = nullptr; // A property, whose value may be a shader instance with members.
    };

    bool newline_in(std::size_t begin, std::size_t end) const {
        return source_.substr(begin, end - begin).find('\n') != std::string_view::npos;
    }
    // Whether the source leaves a blank line before this offset.
    bool blank_before(std::size_t at) const {
        std::size_t newlines = 0;
        while (at > 0) {
            const char c = source_[at - 1];
            if (c == '\n')
                ++newlines;
            else if (c != ' ' && c != '\t' && c != '\r')
                break;
            --at;
        }
        return newlines >= 2;
    }
    std::string comment(SourceSpan span) const {
        auto text = source_.substr(span.begin, span.end - span.begin);
        while (!text.empty() && (text.back() == ' ' || text.back() == '\t' || text.back() == '\r'))
            text.remove_suffix(1);
        return std::string(text);
    }

    // Starts a line at this depth for what stands at `at` in the source, after a blank line where the source has
    // one, unless the line opens a body.
    void begin_line(std::size_t depth, std::size_t at) {
        if (!body_start_ && (force_blank_ || blank_before(at))) out_ += '\n';
        body_start_ = force_blank_ = false;
        out_.append(depth * 4, ' ');
    }
    // Ends a line that wrote the source up to `after`, keeping a comment that follows it on its source line before
    // `limit`, where the next member starts.
    void end_line(std::size_t after, std::size_t limit) {
        if (next_ < comments_.size()) {
            const auto span = comments_[next_];
            if (span.begin >= after && span.begin < limit && !newline_in(after, span.begin)) {
                out_ += ' ' + comment(span);
                ++next_;
            }
        }
        out_ += '\n';
    }
    void open_body(std::size_t after, std::size_t limit) {
        end_line(after, limit);
        body_start_ = true;
    }
    void close_line(std::size_t depth) {
        out_.append(depth * 4, ' ');
        out_ += '}';
        body_start_ = false;
    }
    // Writes, each on its own line, the comments that start before this offset.
    void flush(std::size_t before, std::size_t depth) {
        while (next_ < comments_.size() && comments_[next_].begin < before) {
            begin_line(depth, comments_[next_].begin);
            out_ += comment(comments_[next_++]);
            out_ += '\n';
        }
    }

    // The tokens of this span, one space apart except after `(` and `!`, before `)`, `,`, `:` and `;`, and between a
    // name and the `(` of its call.
    std::string tokens(SourceSpan span) const {
        const auto lexemes = Parser(source_.substr(0, span.end), file_, nullptr, span.begin).lexemes();
        std::string text;
        for (std::size_t i = 0; i < lexemes.size(); ++i) {
            const auto& lexeme = lexemes[i];
            if (i > 0) {
                const auto previous = lexemes[i - 1].token;
                const bool tight = previous == Token::left || previous == Token::bang || previous == Token::less ||
                                   lexeme.token == Token::less || lexeme.token == Token::greater ||
                                   lexeme.token == Token::right || lexeme.token == Token::comma ||
                                   lexeme.token == Token::colon || lexeme.token == Token::semicolon ||
                                   (previous == Token::name && lexeme.token == Token::left);
                if (!tight) text += ' ';
            }
            text += source_.substr(lexeme.span.begin, lexeme.span.end - lexeme.span.begin);
        }
        return text;
    }

    // An element's properties and children in source order.
    static std::vector<Member> members(const Node& node) {
        std::vector<Member> made;
        for (const auto& property : node.properties) made.push_back({property.span, nullptr, &property});
        for (const auto& child : node.children) made.push_back({child.span, &child});
        std::sort(made.begin(), made.end(),
                  [](const Member& a, const Member& b) { return a.span.begin < b.span.begin; });
        return made;
    }
    static std::vector<Member> members(const std::vector<Property>& properties) {
        std::vector<Member> made;
        for (const auto& property : properties) made.push_back({property.span, nullptr, &property});
        return made;
    }
    // A shader instance, an animation or a timing block: a value with a block of members.
    static const Written* shader(const Member& member) {
        if (!member.property) return nullptr;
        const auto form = member.property->value.form;
        return form == Written::Form::shader || form == Written::Form::animation || form == Written::Form::timings
                   ? &member.property->value
                   : nullptr;
    }
    static std::vector<Member> members(const std::vector<Node>& nodes) {
        std::vector<Member> made;
        for (const auto& node : nodes) made.push_back({node.span, &node});
        return made;
    }
    bool comment_in(SourceSpan span) const { return next_ < comments_.size() && comments_[next_].begin < span.end; }

    // What precedes the block of a `for` or a `slot`.
    static std::string header(const Node& node) {
        if (node.shape == Node::Shape::fill) {
            std::string taken;
            for (const auto& [name, span] : node.taken) taken += (taken.empty() ? "(" : ", ") + name;
            return "slot " + node.variable + taken + (taken.empty() ? " " : ") ");
        }
        return "for " + node.variable + " in " + node.collection + ' ';
    }
    // A body on one line: `{ }`, or its members two spaces apart.
    std::string inline_body(const std::vector<Member>& members) const {
        if (members.empty()) return "{ }";
        std::string text = "{ ";
        for (std::size_t i = 0; i < members.size(); ++i) {
            if (i > 0) text += "  ";
            if (const auto* value = shader(members[i]))
                text +=
                    tokens({members[i].span.begin, value->open}) + ' ' + inline_body(Printer::members(*value->members));
            else
                text += members[i].node ? inline_node(*members[i].node) : tokens(members[i].span);
        }
        return text + " }";
    }
    std::string inline_node(const Node& node) const {
        if (node.shape == Node::Shape::element) return node.kind + ' ' + inline_body(members(node));
        if (node.shape == Node::Shape::loop || node.shape == Node::Shape::fill)
            return header(node) + inline_body(members(node.children));
        std::string text;
        for (std::size_t i = 0; i < node.arms.size(); ++i) {
            text += i == 0 ? "if " : node.conditions[i] ? " else if " : " else ";
            if (node.conditions[i]) text += tokens(node.conditions[i]->span) + ' ';
            text += inline_body(members(node.arms[i]));
        }
        return text;
    }

    // The members of a body opened on the line before, then the comments before its `}` at `close`.
    void body(const std::vector<Member>& members, std::size_t depth, std::size_t close) {
        for (std::size_t i = 0; i < members.size(); ++i) {
            const auto& member = members[i];
            const auto limit = i + 1 < members.size() ? members[i + 1].span.begin : close;
            if (member.node) {
                statement(*member.node, depth, limit);
                continue;
            }
            if (const auto* value = shader(member)) {
                // `<property>: <Alias>` or `animate <parameter>` and its block, as an arm's block is written.
                flush(value->open, depth);
                begin_line(depth, member.span.begin);
                out_ += tokens({member.span.begin, value->open}) + ' ';
                block(Printer::members(*value->members), {value->open, value->span.end}, depth);
                end_line(member.span.end, limit);
                continue;
            }
            flush(member.span.end, depth);
            begin_line(depth, member.span.begin);
            out_ += tokens(member.span);
            end_line(member.span.end, limit);
        }
        flush(close, depth);
    }
    // A block of an `if` arm or a `for`, from `{` to `}`, after its header: on one line if the source writes it on
    // one, or if it is empty with no comment; otherwise a body. Leaves the line open after `}`.
    void block(const std::vector<Member>& members, SourceSpan span, std::size_t depth) {
        const bool pending = next_ < comments_.size() && comments_[next_].begin < span.begin;
        if (!pending && (!newline_in(span.begin, span.end) || (members.empty() && !comment_in(span)))) {
            out_ += inline_body(members);
            return;
        }
        out_ += '{';
        open_body(span.begin + 1, members.empty() ? span.end - 1 : members.front().span.begin);
        body(members, depth + 1, span.end - 1);
        close_line(depth);
    }
    void statement(const Node& node, std::size_t depth, std::size_t limit) {
        if (node.shape == Node::Shape::element) {
            const auto children = members(node);
            if (!newline_in(node.span.begin, node.span.end) || (children.empty() && !comment_in(node.span))) {
                flush(node.span.end, depth);
                begin_line(depth, node.span.begin);
                out_ += inline_node(node);
            } else {
                flush(node.open, depth);
                begin_line(depth, node.span.begin);
                out_ += node.kind + " {";
                open_body(node.open + 1, children.empty() ? node.span.end - 1 : children.front().span.begin);
                body(children, depth + 1, node.span.end - 1);
                close_line(depth);
            }
            end_line(node.span.end, limit);
            return;
        }
        flush(node.blocks.front().begin, depth);
        begin_line(depth, node.span.begin);
        if (node.shape == Node::Shape::loop || node.shape == Node::Shape::fill) {
            out_ += header(node);
            block(members(node.children), node.blocks.front(), depth);
        } else {
            for (std::size_t i = 0; i < node.arms.size(); ++i) {
                out_ += i == 0 ? "if " : node.conditions[i] ? " else if " : " else ";
                if (node.conditions[i]) out_ += tokens(node.conditions[i]->span) + ' ';
                block(members(node.arms[i]), node.blocks[i], depth);
            }
        }
        end_line(node.span.end, limit);
    }

    std::string_view source_;
    const std::string& file_;
    std::vector<SourceSpan> comments_;
    std::size_t next_ = 0; // The first comment not yet written.
    std::string out_;
    bool body_start_ = true; // The next line opens a body, or the output: no blank line before it.
    bool force_blank_ = false;
};

} // namespace

Result<std::string> format_view(std::string_view source, std::string file) {
    if (source.size() > max_view_bytes)
        return {std::nullopt, {view_error("view_size", file, {0, 0}, "Keep a view source within 1 MiB.")}};
    std::vector<SourceSpan> comments;
    try {
        const auto parsed = Parser(source, file, &comments).document(true);
        return {Printer(source, file, std::move(comments)).document(parsed), {}};
    } catch (const Failure& failure) {
        return {std::nullopt, {failure.diagnostic}};
    }
}

} // namespace kumihimo::authoring
