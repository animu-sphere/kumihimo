#pragma once

// The `.kumihimo` lexer, parser and syntax tree, which view_source.cpp composes and view_format.cpp prints.
#include <kumihimo/ui/view_source.hpp>
#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <limits>
#include <set>
#include <tuple>

namespace kumihimo::authoring::view_syntax {
inline constexpr std::size_t max_view_bytes = 1u << 20;
// The bare keywords `align` and `align_self` take.
inline constexpr std::array<std::pair<std::string_view, Align>, 5> align_words{{{"start", Align::start},
                                                                                {"center", Align::center},
                                                                                {"end", Align::end},
                                                                                {"stretch", Align::stretch},
                                                                                {"baseline", Align::baseline}}};
inline constexpr std::array<std::pair<std::string_view, AlignSelf>, 6> align_self_words{
    {{"auto", AlignSelf::automatic},
     {"start", AlignSelf::start},
     {"center", AlignSelf::center},
     {"end", AlignSelf::end},
     {"stretch", AlignSelf::stretch},
     {"baseline", AlignSelf::baseline}}};
// The bare keywords `justify` takes.
inline constexpr std::array<std::pair<std::string_view, Justify>, 4> justify_words{
    {{"start", Justify::start},
     {"center", Justify::center},
     {"end", Justify::end},
     {"space_between", Justify::space_between}}};
// The bare keywords `display`, `direction`, `flex_wrap` and `align_content` take.
inline constexpr std::array<std::pair<std::string_view, Display>, 4> display_words{
    {{"flex", Display::flex}, {"stack", Display::stack}, {"grid", Display::grid}, {"none", Display::none}}};
inline constexpr std::array<std::pair<std::string_view, FlexDirection>, 2> direction_words{
    {{"column", FlexDirection::column}, {"row", FlexDirection::row}}};
inline constexpr std::array<std::pair<std::string_view, FlexWrap>, 3> flex_wrap_words{
    {{"no_wrap", FlexWrap::no_wrap}, {"wrap", FlexWrap::wrap}, {"wrap_reverse", FlexWrap::wrap_reverse}}};
inline constexpr std::array<std::pair<std::string_view, AlignContent>, 5> align_content_words{
    {{"stretch", AlignContent::stretch},
     {"start", AlignContent::start},
     {"center", AlignContent::center},
     {"end", AlignContent::end},
     {"space_between", AlignContent::space_between}}};
// The bare keywords `containing` takes.
inline constexpr std::array<std::pair<std::string_view, Containing>, 2> containing_words{
    {{"parent", Containing::parent}, {"positioned", Containing::positioned}}};
// The Grid properties a view wrote before they took their C++ names, each with its name now.
inline constexpr std::array<std::pair<std::string_view, std::string_view>, 6> renamed_grid_properties{
    {{"columns", "grid_columns"},
     {"rows", "grid_rows"},
     {"auto_rows", "grid_auto_rows"},
     {"auto_columns", "grid_auto_columns"},
     {"fill_columns", "grid_fill_columns"},
     {"auto_flow", "grid_auto_flow"}}};
// The bare keywords `composition` takes.
inline constexpr std::array<std::pair<std::string_view, Composition>, 2> composition_words{
    {{"direct", Composition::direct}, {"layer", Composition::layer}}};
// The bare keywords a Grid or Stack child's cell alignment takes.
inline constexpr std::array<std::pair<std::string_view, Align>, 4> cell_words{
    {{"start", Align::start}, {"center", Align::center}, {"end", Align::end}, {"stretch", Align::stretch}}};
// The bare keywords a Grid's `auto_flow` takes.
inline constexpr std::array<std::pair<std::string_view, GridAutoFlow>, 2> flow_words{
    {{"sparse", GridAutoFlow::sparse}, {"dense", GridAutoFlow::dense}}};
// The bare keywords `overflow`, `text_overflow`, `clip_shape` and `position` take.
inline constexpr std::array<std::pair<std::string_view, Overflow>, 3> overflow_words{
    {{"visible", Overflow::visible}, {"clip", Overflow::clip}, {"scroll", Overflow::scroll}}};
inline constexpr std::array<std::pair<std::string_view, TextOverflow>, 2> text_overflow_words{
    {{"wrap", TextOverflow::wrap}, {"ellipsis", TextOverflow::ellipsis}}};
inline constexpr std::array<std::pair<std::string_view, ClipShape>, 2> clip_shape_words{
    {{"box", ClipShape::box}, {"background", ClipShape::background}}};
inline constexpr std::array<std::pair<std::string_view, Position>, 3> position_words{
    {{"flow", Position::flow}, {"absolute", Position::absolute}, {"sticky", Position::sticky}}};
// The bare keywords `font_role` takes.
inline constexpr std::array<std::pair<std::string_view, FontRole>, 6> font_role_words{{{"ui", FontRole::ui},
                                                                                       {"heading", FontRole::heading},
                                                                                       {"caption", FontRole::caption},
                                                                                       {"mono", FontRole::mono},
                                                                                       {"numeric", FontRole::numeric},
                                                                                       {"icon", FontRole::icon}}};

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
    less,
    greater,
    end
};

struct Lexeme {
    Token token = Token::end;
    std::string text; // A name or a string's decoded bytes.
    float number = 0;
    double exact = 0;      // The number before it is rounded to a float.
    bool percent = false;  // A number written with `%`.
    bool fraction = false; // A number written with `fr`, a share of a Grid's free space.
    bool seconds = false;  // A number written with `s` or `ms`, a keyframe's time, held in seconds.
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

// One Grid track as written: `auto`, points or `<n>fr`, or one of them kept between limits as
// `clamp(<minimum>, <track>, <maximum>)`, whose maximum `none` leaves unbounded.
struct WrittenTrack {
    enum class Kind { automatic, points, fraction } kind = Kind::automatic;
    float value = 0;
    float minimum = 0;
    float maximum = std::numeric_limits<float>::infinity();
    SourceSpan span;
};
struct Property;
struct WrittenGradient;
// A property's value as written.
struct Written {
    // `tracks` is a list of `auto`, numbers and `<n>fr` that holds an `auto` or an `fr`; `numbers` holds only numbers.
    // `shader` is an instance of an imported shader, `<Alias> { <parameter>: <value> ... }`, whose alias is `text`.
    // `token` is `token(<name>)`, a theme token a style reads, whose name is `text`.
    // `animation` is `animate <parameter> { <time>: <value> ... }` in a shader instance, whose parameter is `text` and
    // whose members are its keyframes and settings in source order.
    // `gradient` is `linear(...)`, `radial(...)` or `conic(...)`, held in `gradient`.
    // `shadow` is `shadow(<x> <y>, <softness>, <color>)`, held in `shadow`.
    // `matrix` is one or more of `saturation(<amount>)` and `brightness(<amount>)`, made one in `matrix`.
    // `call` is a command requested with named arguments, `<command>(<parameter>: <value>, ...)`, whose command is
    // `text` and whose arguments are its members, each a property named by its parameter.
    // `timings` is the block of a `transition` or a `child_presence`, whose members are its fields.
    enum class Form {
        string,
        numbers,
        color,
        name,
        bind,
        expression,
        tracks,
        shader,
        token,
        animation,
        gradient,
        shadow,
        matrix,
        call,
        timings
    } form = Form::string;
    std::vector<WrittenTrack> tracks;
    std::string text;                 // The first string, the name or the bound state's name.
    std::vector<std::string> strings; // Every string of a string value, such as `classes: "a" "b"`.
    std::vector<float> numbers;
    double exact = 0;     // The last of the numbers, before it is rounded to a float.
    bool percent = false; // One number written with `%`, such as `width: 50%`.
    Color color;
    std::shared_ptr<const Expr> expression;
    std::shared_ptr<const WrittenGradient> gradient;
    BoxShadow shadow;
    ColorMatrix matrix;
    // A shader instance's, an animation's, a call's or a timing block's members.
    std::shared_ptr<const std::vector<Property>> members;
    std::size_t open = 0; // A shader instance's, an animation's or a timing block's `{`.
    SourceSpan span;
};
struct Property {
    std::string name;
    bool event = false; // `on <name>: ...`
    Written value;
    SourceSpan span;
    // An animation's keyframe, `<time>: <value>`, whose name is the time as written, or a timing block's field, whose
    // value's text is its easing, empty where none is written, with a cubic_bezier's four numbers in its numbers.
    std::optional<float> seconds;
    std::optional<float> delay = std::nullopt; // A timing block's field's `delay <time>`, in seconds.
};
// `linear(...)`, `radial(...)` or `conic(...)` as written: each number a number, a name or an expression, and each
// stop's color a color or a name.
struct WrittenGradient {
    enum class Kind { linear, radial, conic } kind = Kind::linear;
    std::vector<Property> numbers; // x and y, then x and y again, or a conic gradient's angle.
    struct Stop {
        Property color;
        std::optional<Property> offset;
    };
    std::vector<Stop> stops; // At least two, with an offset on each or on none.
};
// An element, an `if` with its arms, a `for` with its body or a `slot <name>` with what fills that named slot.
struct Node {
    enum class Shape { element, branch, loop, fill } shape = Shape::element;
    std::string kind; // An element's kind, `if`, `for` or `slot`.
    SourceSpan span;
    std::vector<Property> properties;
    std::vector<Node> children;                  // An element's children, a loop's body or a slot's content.
    std::vector<std::optional<Expr>> conditions; // Each arm's condition; an `else` arm has none.
    std::vector<std::vector<Node>> arms;
    std::string variable, collection; // for <variable> in <collection>, or slot <variable>
    SourceSpan collection_span;
    // `slot <variable>(<name>, ...)`: the slot props what fills the slot reads, each with where it is written.
    std::vector<std::pair<std::string, SourceSpan>> taken;
    std::size_t open = 0;           // An element's `{`.
    std::vector<SourceSpan> blocks; // From `{` to `}` of each arm, or of a loop's body.
};
// `prop <name>: <string | bool | number> [= <value>]`, or one that passes on what the caller reaches: `command`,
// `binding<<type>>`, `data`, `list<string>`, `list<record>`, `list<<Record>>` or `element`.
struct Prop {
    enum class Type { string, boolean, number, command, binding, data, strings, records, element } type = Type::string;
    std::string name;
    // For a binding prop: the state types it passes on and its type as written, such as `number`.
    ViewStateTypes states = ViewStateTypes::none;
    std::string state;
    std::string record; // The record a `list<<Record>>` prop's items are; empty for `list<record>`.
    SourceSpan record_span;
    std::optional<Written> fallback;
    SourceSpan span;
};
// `state <name>: <type> = <value>` in a component: transient UI state each instance has of its own.
struct LocalState {
    enum class Type { boolean, integer, decimal, string, text_edit, real } type = Type::boolean;
    std::string name;
    Written initial; // Evaluated with the component's props when an instance first shows.
    SourceSpan span;
};
// `slot <name>(<prop>: <type>, ...)` in a component: what its `Slot { name: <name> }` passes to the content that fills
// it, each a prop with no default.
struct SlotDeclaration {
    std::string name;
    std::vector<Prop> props;
    SourceSpan span;
};
// The kinds that stand in one kind of widget alone, such as a Tab in Tabs, and are entries rather than elements.
inline bool entry_kind(std::string_view kind) {
    return kind == "Option" || kind == "Tab" || kind == "Component" || kind == "Section" || kind == "TableColumn" ||
           kind == "MenuBarMenu" || kind == "MenuItem" || kind == "MenuSeparator";
}
struct Component {
    std::string name;
    std::vector<Prop> props;
    std::vector<LocalState> states;
    std::vector<SlotDeclaration> slots; // Those that pass props.
    Node root;
    std::vector<Node> more; // The entries after a root that is an entry, such as the other columns of a group.
    SourceSpan span;        // Its name.
    std::size_t module = 0; // The file that defines it, among those a view loads.
    bool exported = false;  // `export component`.
    const SlotDeclaration* slot(std::string_view slot) const {
        const auto found = std::find_if(slots.begin(), slots.end(),
                                        [&](const SlotDeclaration& declared) { return declared.name == slot; });
        return found == slots.end() ? nullptr : &*found;
    }
};
// The slot names `Slot { name: <name> }` places anywhere in a component's body.
inline void placed_slots(const Node& node, std::set<std::string, std::less<>>& names) {
    if (node.shape == Node::Shape::element && node.kind == "Slot")
        for (const auto& property : node.properties)
            if (!property.event && property.name == "name" && property.value.form == Written::Form::name)
                names.insert(property.value.text);
    for (const auto& child : node.children) placed_slots(child, names);
    for (const auto& arm : node.arms)
        for (const auto& child : arm) placed_slots(child, names);
}
inline void placed_slots(const Component& component, std::set<std::string, std::less<>>& names) {
    placed_slots(component.root, names);
    for (const auto& entry : component.more) placed_slots(entry, names);
}
// A line of a view's interface: `input <name>: <type>`, `binding <name>: <type>`, `command <id>` or
// `command <prefix>.*`, which names every command whose ID starts with `<prefix>.`.
// A written type: `string`, `bool`, `number`, a record's name, `list<T>` or `optional<T>`.
struct TypeName {
    // `image` and `font` name a resource a command takes as the identity its file imports, or a host font's name.
    enum class Kind { string, boolean, number, record, list, optional, image, font } kind = Kind::string;
    std::string record;         // The record's name.
    std::vector<TypeName> item; // A list's or an optional's one type.
    SourceSpan span;
    // As written, such as `list<Item>`.
    std::string text() const {
        constexpr const char* words[] = {"string", "bool", "number", "", "list", "optional", "image", "font"};
        if (kind == Kind::record) return record;
        if (item.empty()) return words[static_cast<int>(kind)];
        return std::string(words[static_cast<int>(kind)]) + "<" + item.front().text() + ">";
    }
};
// `record <Name> { <field>: <type> ... }`: the fields of the records a view names by it, each a string, a bool, a
// number or an optional one.
struct RecordDeclaration {
    struct Field {
        std::string name;
        TypeName type;
        SourceSpan span; // From the name to the type.
    };
    std::string name;
    std::vector<Field> fields; // In source order.
    SourceSpan span;           // From `record` to `}`.
    SourceSpan name_span;
    std::size_t module = 0; // The file that declares it, among those a view loads.
};
struct Requirement {
    enum class Kind { input, binding, command } kind = Kind::input;
    enum class Type {
        string,
        boolean,
        integer,
        decimal,
        number,
        text_edit,
        color,
        strings,
        records,
        data,
        image,   // `input <name>: image`: an ImageHandle the host supplies as data.
        font,    // `input <name>: font`: a font the host registered under the name.
        element, // `input <name>: element`: an element the host composes.
        real,    // A double.
        widths,  // The ColumnWidths of a table.
        command
    } type = Type::command;
    std::string name;    // The name, the command ID, or a family's prefix without `.*`.
    bool family = false; // `command <prefix>.*`
    SourceSpan span;     // From its keyword to its type or ID, or to the `)` of a command's parameters.
    // `command <id>(<parameter>: <type>, ...)`: the typed parameters the view requests it with, each of which the
    // host's command must take, a string, bool, number, record, `list<T>` or `optional<T>`.
    struct Parameter {
        std::string name;
        TypeName type;
        SourceSpan span;
    };
    std::optional<std::vector<Parameter>> parameters;
    std::string record; // `input <name>: list<Record>`: the record its items are; empty for `list<record>`.
    SourceSpan record_span;
};
// `style <Name> { <property>: <value> ... <state> { ... } part <name> { ... } }`: its properties, each state block as
// a child node whose kind is the state's name and which holds properties only, and each part block as a child node
// whose kind is `part <name>`, whose variable is the part's name and which holds properties and state blocks.
struct Style {
    std::string name;
    Node body;              // Its properties and state blocks; its span runs from the name to `}`.
    std::size_t module = 0; // The file that declares it, among those a view loads.
    bool exported = false;  // `export style`.
};
// `token <name>: <color | number | edges> = <value>`: a typed theme token, which a style reads with `token(<name>)`
// and a host Theme variable of its name replaces.
struct TokenDeclaration {
    enum class Type { color, number, edges, size, font, gradient, shadow } type = Type::color;
    std::string name;
    Written value;          // The default, used where the host's theme has no variable of the name.
    SourceSpan span;        // From `token` to the value.
    SourceSpan name_span;   // The name.
    std::size_t module = 0; // The file that declares it, among those a view loads.
};
// `theme <Name> [from light | dark] { <token>: <value | token(<name>)> ... }`: the values one appearance gives tokens,
// over the light or dark palette of the widget tokens.
struct ThemeDeclaration {
    std::string name;
    std::string base;             // `light` or `dark` as written after `from`, or empty: light.
    std::vector<Property> values; // Each named by its token, in source order.
    SourceSpan name_span;
    std::size_t module = 0; // The file that declares it, among those a view loads.
};
// A component an import list names, `<Name>` or `<Name> as <Alias>`.
struct ImportedName {
    std::string name;
    std::string alias; // The name the importing file uses: the alias, or the name itself.
    SourceSpan span;   // From the name to the alias.
};
// `import "<file>"`, `import { <Name> [as <Alias>], ... } from "<file>"`, or a resource:
// `import shader|image|font|icon "<file>" as <Alias>`.
struct Import {
    enum class Kind { view, shader, image, font, icon } kind = Kind::view;
    std::string path;
    SourceSpan span; // From `import` to the path, or to the alias.
    std::string alias;
    bool selective = false;          // An import list: only the components it names.
    std::vector<ImportedName> names; // An import list's components and styles, in source order.
};
// An import, a view, a component definition or a style, as it stands in the source.
struct Declaration {
    enum class Kind { import, view, component, style, token, record, theme } kind = Kind::view;
    std::string name;      // The view's, component's or style's name, or the imported path.
    SourceSpan span;       // From its keyword, or `export`, to its `}` or path.
    std::size_t open = 0;  // Its `{`.
    bool exported = false; // `export component` or `export style`.
};
struct SourceTree {
    std::string name;
    std::vector<Requirement> interface; // The view's, in source order.
    Node root;
    std::map<std::string, Component, std::less<>> components;
    std::vector<Style> styles;              // In source order.
    std::vector<TokenDeclaration> tokens;   // In source order.
    std::vector<RecordDeclaration> records; // In source order.
    std::vector<ThemeDeclaration> themes;   // In source order.
    std::vector<Import> imports;
    std::vector<Declaration> declarations; // In source order.
};

struct Failure {
    Diagnostic diagnostic;
};

inline Diagnostic view_error(const char* code, const std::string& file, SourceSpan span, std::string message) {
    return {code,       Severity::error,
            {},         std::move(message),
            span.begin, DiagnosticSource{{file, span}, DiagnosticOrigin::value}};
}

// Where a style block stands: a style's body, a `part <name>` block, a `variant <name>` block or a `part <name>` block
// inside another.
enum class StyleBlock { style, part, variant, nested_part };

class Parser {
public:
    // Reads `source` from `start`, adding the span of each `//` comment it passes to `comments`, if given.
    Parser(std::string_view source, const std::string& file, std::vector<SourceSpan>* comments = nullptr,
           std::size_t start = 0)
        : source_(source), file_(file), at_(start), comments_(comments) {
        advance();
    }

    // Every token up to the end of the source.
    std::vector<Lexeme> lexemes() {
        std::vector<Lexeme> made;
        while (current_.token != Token::end) {
            made.push_back(current_);
            advance();
        }
        return made;
    }

    // Imports, then components, styles and at most one view in any order; a view is required unless `module` is set,
    // as for an imported file.
    SourceTree document(bool module = false) {
        SourceTree parsed;
        bool viewed = false, defined = false;
        std::optional<SourceSpan> first;
        do {
            const auto keyword =
                take(Token::name, "Start with `view <Name> {`, `component <Name> {` or `style <Name> {`.");
            if (!first) first = keyword.span;
            if (keyword.text == "import") {
                if (defined) fail(keyword.span, "Write imports before components and the view.");
                // `shader`, `image`, `font` or `icon` before the path imports a resource under an alias.
                auto kind = Import::Kind::view;
                std::string noun;
                if (current_.token == Token::name && (current_.text == "shader" || current_.text == "image" ||
                                                      current_.text == "font" || current_.text == "icon")) {
                    kind = current_.text == "shader"  ? Import::Kind::shader
                           : current_.text == "image" ? Import::Kind::image
                           : current_.text == "font"  ? Import::Kind::font
                                                      : Import::Kind::icon;
                    noun = current_.text;
                    advance();
                }
                // `{ <Name> [as <Alias>], ... } from` before the path imports only the components it names.
                std::vector<ImportedName> names;
                const bool selective = kind == Import::Kind::view && current_.token == Token::open;
                if (selective) {
                    advance();
                    do {
                        const auto name =
                            take(Token::name, "Name a component or a style to import, such as `{ Field }`.");
                        ImportedName imported{name.text, name.text, name.span};
                        if (current_.token == Token::name && current_.text == "as") {
                            advance();
                            const auto alias = take(Token::name, "Name the component after `as`.");
                            imported.alias = alias.text;
                            imported.span.end = alias.span.end;
                        }
                        for (const auto& earlier : names)
                            if (earlier.alias == imported.alias)
                                fail(imported.span,
                                     "Import one component as '" + imported.alias + "' in an import list.",
                                     "view_import");
                        names.push_back(std::move(imported));
                    } while (current_.token == Token::comma && (advance(), true));
                    take(Token::close, "Separate the imported components with `,` and close the list with `}`.");
                    const auto from = take(Token::name, "Name the file after the list: `} from \"<file>\"`.");
                    if (from.text != "from") fail(from.span, "Name the file after the list: `} from \"<file>\"`.");
                }
                const auto path =
                    take(Token::string,
                         kind == Import::Kind::view     ? "Name the imported file in quotes: `import \"<file>\"`."
                         : kind == Import::Kind::shader ? "Name the shader in quotes: `import shader \"<file>\" as "
                                                          "<Alias>`."
                         : kind == Import::Kind::image  ? "Name the image in quotes: `import image \"<file>\" as "
                                                          "<Alias>`."
                         : kind == Import::Kind::font   ? "Name the font in quotes: `import font \"<file>\" as "
                                                          "<Alias>`."
                                                        : "Name the icon in quotes: `import icon \"<file>\" as "
                                                          "<Alias>`.");
                Import import{kind, path.text, {keyword.span.begin, path.span.end}, {}, selective, std::move(names)};
                if (kind != Import::Kind::view) {
                    const auto named = "Name the " + noun + " after its file: `as <Alias>`.";
                    const auto as = take(Token::name, named.c_str());
                    if (as.text != "as") fail(as.span, named);
                    const auto alias = take(Token::name, ("Name the " + noun + " after `as`.").c_str());
                    // Shaders, images, fonts and icons share one set of aliases in a file.
                    for (const auto& earlier : parsed.imports)
                        if (earlier.kind != Import::Kind::view && earlier.alias == alias.text)
                            fail(alias.span, "Import one shader, image, font or icon as '" + alias.text + "'.",
                                 "view_import");
                    import.alias = alias.text;
                    import.span.end = alias.span.end;
                }
                parsed.declarations.push_back({Declaration::Kind::import, path.text, import.span, 0});
                parsed.imports.push_back(std::move(import));
                continue;
            }
            defined = true;
            // `export component` or `export style` makes it usable by the files that import its file.
            const bool exported = keyword.text == "export";
            bool styled = keyword.text == "style";
            if (exported) {
                if (!exported_) exported_ = keyword.span;
                constexpr auto usage =
                    "Export a component or a style: `export component <Name> {` or `export style <Name> {`.";
                const auto next = take(Token::name, usage);
                if (next.text != "component" && next.text != "style") fail(next.span, usage);
                styled = next.text == "style";
            }
            if (!styled && (exported || keyword.text == "component")) {
                const auto name = take(Token::name, "Name the component after `component`.");
                if (parsed.components.contains(name.text))
                    fail(name.span, "Define component '" + name.text + "' once.");
                Component component{name.text, {}, {}, {}, {}, {}, name.span};
                component.exported = exported;
                const auto open = take(Token::open, "Open the component with `{`.").span.begin;
                while (current_.token == Token::name && current_.text == "prop") {
                    auto declared = prop();
                    for (const auto& earlier : component.props)
                        if (earlier.name == declared.name)
                            fail(declared.span, "Declare prop `" + declared.name + "` once.");
                    component.props.push_back(std::move(declared));
                }
                while (current_.token == Token::name && current_.text == "state") {
                    auto declared = local_state();
                    const auto same = [&](const auto& earlier) { return earlier.name == declared.name; };
                    if (std::any_of(component.props.begin(), component.props.end(), same) ||
                        std::any_of(component.states.begin(), component.states.end(), same))
                        fail(declared.span, "Declare `" + declared.name + "` once, as a prop or a state.");
                    component.states.push_back(std::move(declared));
                }
                if (current_.token == Token::name && current_.text == "prop")
                    fail(current_.span, "Declare the component's props before its states.");
                while (current_.token == Token::name && current_.text == "slot") {
                    auto declared = slot_declaration();
                    if (component.slot(declared.name))
                        fail(declared.span, "Declare slot `" + declared.name + "` once.");
                    component.slots.push_back(std::move(declared));
                }
                if (current_.token == Token::name && (current_.text == "prop" || current_.text == "state"))
                    fail(current_.span, "Declare the component's props and states before its slots.");
                component.root =
                    element(take(Token::name, "Write the component's element after its props, states and slots."), 1);
                // An element is one, as an ID and a `key` name it; entries have keys of their own and stand together.
                if (entry_kind(component.root.kind))
                    while (current_.token == Token::name) component.more.push_back(element(take(Token::name, ""), 1));
                std::set<std::string, std::less<>> placed;
                placed_slots(component, placed);
                for (const auto& declared : component.slots)
                    if (!placed.contains(declared.name))
                        fail(declared.span, "Place slot `" + declared.name +
                                                "` in the component with `Slot { name: " + declared.name + " }`.");
                const auto close = take(Token::close, "Close the component with `}` after its one element; only "
                                                      "entries, such as TableColumns, stand side by side in one.")
                                       .span.end;
                parsed.declarations.push_back(
                    {Declaration::Kind::component, name.text, {keyword.span.begin, close}, open, exported});
                parsed.components.emplace(name.text, std::move(component));
            } else if (keyword.text == "view") {
                if (viewed) fail(keyword.span, "Write one view in a source.");
                viewed = true;
                parsed.name = take(Token::name, "Name the view after `view`.").text;
                const auto open = take(Token::open, "Open the view with `{`.").span.begin;
                auto kind = take(Token::name, "Write an element kind, such as `Column {`.");
                while (current_.token != Token::open && requirement_keyword(kind.text)) {
                    auto declared = requirement(kind);
                    for (const auto& earlier : parsed.interface)
                        if (earlier.name == declared.name && earlier.family == declared.family)
                            fail(declared.span, "Declare `" + declared.name + (declared.family ? ".*" : "") +
                                                    "` once in the view's interface.");
                    parsed.interface.push_back(std::move(declared));
                    kind = take(Token::name, "Write the view's element after its interface, such as `Column {`.");
                }
                parsed.root = element(kind, 1);
                const auto close = take(Token::close, "Close the view with `}` after its one element.").span.end;
                parsed.declarations.push_back(
                    {Declaration::Kind::view, parsed.name, {keyword.span.begin, close}, open});
            } else if (keyword.text == "token") {
                const auto name = take(Token::name, "Name the token after `token`.");
                for (const auto& earlier : parsed.tokens)
                    if (earlier.name == name.text) fail(name.span, "Declare token '" + name.text + "' once.");
                take(Token::colon, "Write `:` and the token's type after its name: `token <name>: color = <value>`.");
                const auto type =
                    take(Token::name, "Give the token a type: color, number, edges, size, font, gradient or shadow.");
                TokenDeclaration declared{.name = name.text, .name_span = name.span};
                if (type.text == "color")
                    declared.type = TokenDeclaration::Type::color;
                else if (type.text == "number")
                    declared.type = TokenDeclaration::Type::number;
                else if (type.text == "edges")
                    declared.type = TokenDeclaration::Type::edges;
                else if (type.text == "size")
                    declared.type = TokenDeclaration::Type::size;
                else if (type.text == "font")
                    declared.type = TokenDeclaration::Type::font;
                else if (type.text == "gradient")
                    declared.type = TokenDeclaration::Type::gradient;
                else if (type.text == "shadow")
                    declared.type = TokenDeclaration::Type::shadow;
                else
                    fail(type.span, "Give the token a type: color, number, edges, size, font, gradient or shadow.");
                take(Token::assign, "Give the token its default after `=`: `token <name>: color = #4466FF`.");
                declared.value = value();
                declared.span = {keyword.span.begin, declared.value.span.end};
                if (current_.token == Token::semicolon) advance();
                parsed.declarations.push_back({Declaration::Kind::token, name.text, declared.span, 0});
                parsed.tokens.push_back(std::move(declared));
            } else if (keyword.text == "record") {
                const auto name = take(Token::name, "Name the record after `record`.");
                for (const auto& earlier : parsed.records)
                    if (earlier.name == name.text) fail(name.span, "Declare record '" + name.text + "' once.");
                RecordDeclaration declared{.name = name.text, .name_span = name.span};
                const auto open = take(Token::open, "Open the record's fields with `{`.").span.begin;
                while (current_.token != Token::close) {
                    const auto field = take(Token::name, "Declare a field: `<name>: <type>`.");
                    take(Token::colon, "Write `:` and the field's type after its name.");
                    auto type = type_name(Typing::field);
                    for (const auto& earlier : declared.fields)
                        if (earlier.name == field.text) fail(field.span, "Declare field `" + field.text + "` once.");
                    const auto end = type.span.end;
                    declared.fields.push_back({field.text, std::move(type), {field.span.begin, end}});
                    if (current_.token == Token::semicolon || current_.token == Token::comma) advance();
                }
                declared.span = {keyword.span.begin, take(Token::close, "").span.end};
                parsed.declarations.push_back({Declaration::Kind::record, name.text, declared.span, open});
                parsed.records.push_back(std::move(declared));
            } else if (keyword.text == "theme") {
                const auto name = take(Token::name, "Name the theme after `theme`.");
                for (const auto& earlier : parsed.themes)
                    if (earlier.name == name.text) fail(name.span, "Declare theme '" + name.text + "' once.");
                ThemeDeclaration declared{.name = name.text, .name_span = name.span};
                if (current_.token == Token::name && current_.text == "from") {
                    advance();
                    constexpr auto palettes = "Start a theme from `light` or `dark`: `theme <Name> from dark {`.";
                    const auto base = take(Token::name, palettes);
                    if (base.text != "light" && base.text != "dark") fail(base.span, palettes);
                    declared.base = base.text;
                }
                const auto open = take(Token::open, "Open the theme's values with `{`.").span.begin;
                while (current_.token != Token::close)
                    declared.values.push_back(
                        property(take(Token::name, "Give a token its value: `<token>: <value>`."), false));
                const SourceSpan span{keyword.span.begin, take(Token::close, "").span.end};
                parsed.declarations.push_back({Declaration::Kind::theme, name.text, span, open});
                parsed.themes.push_back(std::move(declared));
            } else if (styled) {
                const auto name = take(Token::name, "Name the style after `style`.");
                for (const auto& earlier : parsed.styles)
                    if (earlier.name == name.text) fail(name.span, "Declare style '" + name.text + "' once.");
                auto body = style(name);
                parsed.declarations.push_back(
                    {Declaration::Kind::style, name.text, {keyword.span.begin, body.span.end}, body.open, exported});
                parsed.styles.push_back({name.text, std::move(body), 0, exported});
            } else {
                fail(keyword.span,
                     "Start with `view <Name> {`, `component <Name> {`, `style <Name> {`, `record <Name> {`, "
                     "`theme <Name> {` or `token <name>`.");
            }
        } while (current_.token != Token::end);
        // A view's own file is never imported, so it exports nothing.
        if (viewed && exported_)
            fail(*exported_, "A view's file is not imported: export components and styles from a file without a view.",
                 "view_import");
        if (!viewed && !module) {
            if (parsed.components.empty() && parsed.records.empty() &&
                !(parsed.styles.empty() && parsed.tokens.empty() && parsed.themes.empty()))
                fail(*first, "This file declares no view, only styles, tokens and themes: import it from a view, or "
                             "load it by itself with LoadedStyles.");
            if (!parsed.components.empty() || !parsed.records.empty())
                fail(*first,
                     "This file declares no view, only components, styles, tokens, themes or records, so a view "
                     "imports it. "
                     "Load or check the views that import it, such as those listed in "
                     "kumihimo_add_documents FILES: their imports are checked with them.");
            fail(*first, "Write a view: `view <Name> { <element> }`.");
        }
        return parsed;
    }

private:
    [[noreturn]] void fail(SourceSpan span, std::string message, const char* code = "view_syntax") const {
        throw Failure{view_error(code, file_, span, std::move(message))};
    }
    Lexeme take(Token token, const char* message) {
        if (current_.token != token) fail(current_.span, message);
        auto taken = current_;
        advance();
        return taken;
    }

    // A record's name starts with an upper-case letter, as a kind's does.
    static bool record_name(std::string_view word) {
        return !word.empty() && word.front() >= 'A' && word.front() <= 'Z';
    }
    // Where a type is written: a record's field takes a string, bool or number, or an optional one; a command
    // parameter also a record, or a list of one of those.
    enum class Typing { field, parameter };
    // `inside` is the list or optional whose type this is: a list's items are no list or optional, and an optional's
    // value no optional.
    TypeName type_name(Typing typing, std::string_view inside = {}) {
        using K = TypeName::Kind;
        const char* const which =
            typing == Typing::field ? "Give the field a type: string, bool, number or optional<...> of one."
                                    : "Give the parameter a type: string, bool, number, image, font, a record's name, "
                                      "list<...> or optional<...>.";
        const auto word = take(Token::name, which);
        TypeName made;
        made.span = word.span;
        if (word.text == "string")
            made.kind = K::string;
        else if (word.text == "bool")
            made.kind = K::boolean;
        else if (word.text == "number")
            made.kind = K::number;
        else if (typing == Typing::parameter && (word.text == "image" || word.text == "font")) {
            if (inside == "list") fail(word.span, "Give a list's items a string, bool, number or record type.");
            made.kind = word.text == "image" ? K::image : K::font;
        } else if (typing == Typing::parameter && record_name(word.text)) {
            made.kind = K::record;
            made.record = word.text;
        } else if (word.text == "optional" || (typing == Typing::parameter && word.text == "list")) {
            made.kind = word.text == "list" ? K::list : K::optional;
            if (inside == "list" || (!inside.empty() && word.text == "optional"))
                fail(word.span, inside == "list" ? "Give a list's items a string, bool, number or record type."
                                                 : "Write `optional<...>` once, outermost.");
            const bool list = word.text == "list";
            take(Token::less, list ? "Write the list's item type in `< >`." : "Write the optional's type in `< >`.");
            made.item.push_back(type_name(typing, word.text));
            made.span.end = take(Token::greater,
                                 list ? "Close the list's item type with `>`." : "Close the optional's type with `>`.")
                                .span.end;
        } else
            fail(word.span, which);
        return made;
    }
    // `<string>`, `<record>` or `<<Record>>` after `list`, for a declaration that keeps the record and ends there.
    // Returns whether the items are strings.
    bool list_items(auto& made) {
        take(Token::less, "Write the list's item type in `< >`: `list<string>`, `list<record>` or `list<Item>`.");
        constexpr const char* which = "Give the list's items a type: `string`, `record` or a record's name.";
        const auto item = take(Token::name, which);
        if (item.text != "string" && item.text != "record" && !record_name(item.text)) fail(item.span, which);
        if (record_name(item.text)) {
            made.record = item.text;
            made.record_span = item.span;
        }
        made.span.end = take(Token::greater, "Close the list's item type with `>`.").span.end;
        return item.text == "string";
    }
    static bool requirement_keyword(std::string_view word) {
        return word == "input" || word == "binding" || word == "command";
    }
    // A line of the view's interface whose keyword has been read.
    Requirement requirement(const Lexeme& keyword) {
        Requirement made;
        made.kind = keyword.text == "input"     ? Requirement::Kind::input
                    : keyword.text == "binding" ? Requirement::Kind::binding
                                                : Requirement::Kind::command;
        if (made.kind == Requirement::Kind::command) {
            if (current_.token != Token::name) fail(current_.span, "Name the command after `command`.");
            made.name = current_.text;
            made.family = family_;
            if (made.family) made.name.resize(made.name.size() - 2);
            made.span = {keyword.span.begin, current_.span.end};
            family_ = false;
            advance();
            if (current_.token == Token::left) {
                if (made.family) fail(current_.span, "Declare parameters for one command, not for a family.");
                advance();
                made.parameters.emplace();
                while (current_.token != Token::right) {
                    if (!made.parameters->empty()) take(Token::comma, "Separate parameters with `,`.");
                    const auto named = take(Token::name, "Name the parameter: `<name>: <type>`.");
                    take(Token::colon, "Write `:` and the parameter's type after its name.");
                    auto type = type_name(Typing::parameter);
                    const auto end = type.span.end;
                    Requirement::Parameter parameter{named.text, std::move(type), {named.span.begin, end}};
                    for (const auto& other : *made.parameters)
                        if (other.name == parameter.name)
                            fail(named.span, "Declare parameter `" + parameter.name + "` once.");
                    made.parameters->push_back(std::move(parameter));
                }
                made.span.end = current_.span.end;
                advance();
            }
            return made;
        }
        const auto name = take(Token::name, "Name what the view reaches after `input` or `binding`.");
        made.name = name.text;
        take(Token::colon, "Write `:` and the type after the name.");
        const auto type = take(Token::name, "Give the name a type.");
        made.span = {keyword.span.begin, type.span.end};
        using T = Requirement::Type;
        const std::pair<std::string_view, T> words[] = {
            {"string", T::string},       {"bool", T::boolean},        {"int", T::integer},     {"float", T::decimal},
            {"number", T::number},       {"text_edit", T::text_edit}, {"color", T::color},     {"data", T::data},
            {"image", T::image},         {"font", T::font},           {"element", T::element}, {"double", T::real},
            {"column_widths", T::widths}};
        bool known = false;
        for (const auto& [word, value] : words)
            if (type.text == word) {
                made.type = value;
                known = true;
            }
        if (type.text == "list") {
            made.type = list_items(made) ? T::strings : T::records;
            known = true;
        }
        const bool input = made.kind == Requirement::Kind::input;
        if (!known || (input && (made.type == T::text_edit || made.type == T::color || made.type == T::widths)) ||
            (!input && (made.type == T::strings || made.type == T::records || made.type == T::data ||
                        made.type == T::image || made.type == T::font || made.type == T::element)))
            fail(type.span,
                 input ? "Give an input a type: string, bool, int, float, double, number, list<string>, "
                         "list<record>, data, image, font or element."
                       : "Give a binding a type: bool, int, float, double, number, string, text_edit, color or "
                         "column_widths.");
        return made;
    }

    LocalState local_state() {
        const auto keyword = take(Token::name, "");
        LocalState made;
        const auto named = take(Token::name, "Name the state after `state`.");
        made.name = named.text;
        // The name is part of the command that changes the state.
        if (made.name.size() > 100 || made.name.front() < 'a' || made.name.front() > 'z' ||
            !std::all_of(made.name.begin(), made.name.end(),
                         [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_'; }))
            fail(named.span, "Name a state with a lower-case letter followed by lower-case letters, digits or "
                             "underscores, at most 100 bytes.");
        take(Token::colon, "Write `:` and the state's type after its name.");
        constexpr const char* which = "Give the state a type: bool, int, float, double, string or text_edit.";
        const auto type = take(Token::name, which);
        using T = LocalState::Type;
        if (type.text == "bool")
            made.type = T::boolean;
        else if (type.text == "int")
            made.type = T::integer;
        else if (type.text == "float")
            made.type = T::decimal;
        else if (type.text == "double")
            made.type = T::real;
        else if (type.text == "string")
            made.type = T::string;
        else if (type.text == "text_edit")
            made.type = T::text_edit;
        else
            fail(type.span, which);
        take(Token::assign, "Give the state its first value: `= <value>`.");
        made.initial = value();
        made.span = {keyword.span.begin, made.initial.span.end};
        return made;
    }
    // `slot <name>(<prop>: <type>, ...)` before a component's element.
    SlotDeclaration slot_declaration() {
        const auto keyword = take(Token::name, "");
        SlotDeclaration made;
        made.name = take(Token::name, "Name the slot after `slot`.").text;
        take(Token::left, "Declare what the slot passes: `slot <name>(<prop>: <type>)`. A slot that passes nothing "
                          "needs no declaration.");
        do {
            if (!made.props.empty()) take(Token::comma, "Separate a slot's props with `,`.");
            const auto begin = current_.span.begin;
            auto declared = prop(begin);
            if (declared.name == "name")
                fail(declared.span, "`name` names the slot itself; give the slot prop another name.");
            if (declared.fallback)
                fail(declared.fallback->span, "Give a slot prop no default; the Slot that places it passes it.");
            for (const auto& earlier : made.props)
                if (earlier.name == declared.name)
                    fail(declared.span, "Declare slot prop `" + declared.name + "` once.");
            made.props.push_back(std::move(declared));
        } while (current_.token != Token::right);
        made.span = {keyword.span.begin, current_.span.end};
        advance();
        return made;
    }
    Prop prop() { return prop(take(Token::name, "").span.begin); }
    // A prop from its name on, whose declaration begins at `begin`.
    Prop prop(std::size_t begin) {
        Prop made;
        const auto named = take(Token::name, "Name the prop: `<name>: <type>`.");
        made.name = named.text;
        if (made.name == "id" || made.name == "key")
            fail(named.span, "`" + made.name + "` is the invocation's own; give the prop another name.");
        take(Token::colon, "Write `:` and the prop's type after its name.");
        constexpr const char* types = "Give the prop a type: string, bool, number, command, binding<type>, data, "
                                      "list<string>, list<record>, a list of a record's name or element.";
        const auto type = take(Token::name, types);
        made.span = {begin, type.span.end};
        if (type.text == "string")
            made.type = Prop::Type::string;
        else if (type.text == "bool")
            made.type = Prop::Type::boolean;
        else if (type.text == "number")
            made.type = Prop::Type::number;
        else if (type.text == "command")
            made.type = Prop::Type::command;
        else if (type.text == "data")
            made.type = Prop::Type::data;
        else if (type.text == "element")
            made.type = Prop::Type::element;
        else if (type.text == "list")
            made.type = list_items(made) ? Prop::Type::strings : Prop::Type::records;
        else if (type.text == "binding") {
            made.type = Prop::Type::binding;
            constexpr const char* which = "Give the binding a state type: `binding<bool>`, `binding<int>`, "
                                          "`binding<float>`, `binding<double>`, `binding<number>`, "
                                          "`binding<string>`, `binding<text_edit>`, `binding<color>` or "
                                          "`binding<column_widths>`.";
            take(Token::less, which);
            const auto state = take(Token::name, which);
            using S = ViewStateTypes;
            const std::pair<std::string_view, S> words[] = {{"bool", S::boolean},
                                                            {"int", S::integer},
                                                            {"float", S::decimal},
                                                            {"number", S::integer | S::decimal | S::real},
                                                            {"string", S::string},
                                                            {"text_edit", S::text_edit},
                                                            {"color", S::color},
                                                            {"double", S::real},
                                                            {"column_widths", S::column_widths}};
            for (const auto& [word, types] : words)
                if (state.text == word) made.states = types;
            if (made.states == S::none) fail(state.span, which);
            made.state = state.text;
            made.span.end = take(Token::greater, "Close the binding's state type with `>`.").span.end;
        } else
            fail(type.span, types);
        if (current_.token == Token::assign) {
            if (made.type == Prop::Type::command)
                fail(current_.span, "Give a command prop no default; an invocation names its command with `on " +
                                        made.name + ": <command>`.");
            if (made.type == Prop::Type::binding)
                fail(current_.span, "Give a binding prop no default; an invocation passes its state with `" +
                                        made.name + ": bind(<state>)`.");
            if (made.type == Prop::Type::data || made.type == Prop::Type::strings || made.type == Prop::Type::records ||
                made.type == Prop::Type::element)
                fail(current_.span, "Give a " + type.text +
                                        " prop no default; an invocation names what it passes with `" + made.name +
                                        ": <name>`.");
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
        node.open = take(Token::open, "Open the element with `{` after its kind.").span.begin;
        while (current_.token != Token::close) {
            if (current_.token != Token::name)
                fail(current_.span, "Write a property, an event, an element, `if`, `for` or `slot`.");
            auto name = take(Token::name, "");
            if (current_.token == Token::open) {
                if (timed(name.text))
                    node.properties.push_back(timings(name));
                else
                    node.children.push_back(element(name, depth + 1));
                continue;
            }
            if (auto control = statement(name, depth + 1)) {
                node.children.push_back(std::move(*control));
                continue;
            }
            node.properties.push_back(property(name, true));
        }
        node.span.end = current_.span.end;
        advance();
        return node;
    }
    // A property or, where `events` allows, an event whose name has been read: `:`, its value and an optional `;`.
    Property property(const Lexeme& name, bool events) {
        Property made{name.text, false, {}, name.span};
        if (events && name.text == "on" && current_.token == Token::name) {
            made.name = take(Token::name, "").text;
            made.event = true;
        }
        take(Token::colon, events ? "Write `:` after a property name, or `{` after an element kind."
                                  : "Write `:` after a property name, or `{` after a state.");
        made.value = value();
        made.span.end = made.value.span.end;
        if (current_.token == Token::semicolon) advance();
        return made;
    }
    // A style, or a part or variant block of one, whose name has been read: `{`, its properties, state blocks and,
    // except in a nested part, `part <name>` blocks, and in a style `variant <name>` blocks, then `}`. A state block
    // holds properties only.
    Node style(const Lexeme& name, StyleBlock within = StyleBlock::style) {
        Node node;
        node.span = name.span;
        node.open = take(Token::open, within == StyleBlock::part || within == StyleBlock::nested_part
                                          ? "Open the part block with `{`."
                                      : within == StyleBlock::variant ? "Open the variant block with `{`."
                                                                      : "Open the style with `{`.")
                        .span.begin;
        while (current_.token != Token::close) {
            const auto member = take(Token::name, "Write a property or a state block, such as `hover {`.");
            const bool part = member.text == "part" && current_.token == Token::name;
            const bool variant = member.text == "variant" && current_.token == Token::name;
            if (variant && within != StyleBlock::style)
                fail(member.span, "Write a `variant` block in a style, not in a part or another variant.");
            if (part && within == StyleBlock::nested_part)
                fail(member.span, "Write a `part` block at most one part deep.");
            if (part || variant) {
                const auto named = take(Token::name, "");
                auto block = style(named, variant                      ? StyleBlock::variant
                                          : within == StyleBlock::part ? StyleBlock::nested_part
                                                                       : StyleBlock::part);
                block.kind = member.text + " " + named.text;
                block.variable = named.text;
                block.span.begin = member.span.begin;
                node.children.push_back(std::move(block));
                continue;
            }
            if (current_.token != Token::open) {
                node.properties.push_back(property(member, false));
                continue;
            }
            if (timed(member.text)) {
                node.properties.push_back(timings(member));
                continue;
            }
            Node state;
            state.kind = member.text;
            state.span = member.span;
            state.open = take(Token::open, "").span.begin;
            while (current_.token != Token::close) {
                const auto inner = take(Token::name, "Write a property in a state block.");
                if (current_.token == Token::open && timed(inner.text)) {
                    state.properties.push_back(timings(inner));
                    continue;
                }
                if (current_.token == Token::open)
                    fail(current_.span, "Write properties in a state block, not another block.");
                state.properties.push_back(property(inner, false));
            }
            state.span.end = current_.span.end;
            advance();
            node.children.push_back(std::move(state));
        }
        node.span.end = current_.span.end;
        advance();
        return node;
    }
    // `if`, `for` or `slot` after its keyword, unless the keyword names a property.
    std::optional<Node> statement(const Lexeme& keyword, std::size_t depth) {
        if (current_.token == Token::colon || (keyword.text != "if" && keyword.text != "for" && keyword.text != "slot"))
            return std::nullopt;
        if (depth > max_document_depth)
            fail(keyword.span, "Nest elements at most " + std::to_string(max_document_depth) + " deep.", "view_depth");
        Node node;
        node.kind = keyword.text;
        node.span = keyword.span;
        if (keyword.text == "if") {
            node.shape = Node::Shape::branch;
            node.conditions.push_back(expression());
            node.arms.push_back(block(depth, node));
            while (current_.token == Token::name && current_.text == "else") {
                advance();
                if (current_.token == Token::name && current_.text == "if") {
                    advance();
                    node.conditions.push_back(expression());
                    node.arms.push_back(block(depth, node));
                } else {
                    node.conditions.push_back(std::nullopt);
                    node.arms.push_back(block(depth, node));
                    break;
                }
            }
            return node;
        }
        if (keyword.text == "slot") {
            node.shape = Node::Shape::fill;
            node.variable = take(Token::name, "Name the slot after `slot`: `slot <name> {`.").text;
            if (current_.token == Token::left) {
                advance();
                do {
                    if (!node.taken.empty()) take(Token::comma, "Separate the slot props with `,`.");
                    const auto named =
                        take(Token::name, "Name the slot props the content reads: `slot <name>(<prop>)`.");
                    for (const auto& [earlier, span] : node.taken)
                        if (earlier == named.text) fail(named.span, "Name slot prop `" + named.text + "` once.");
                    node.taken.emplace_back(named.text, named.span);
                } while (current_.token != Token::right);
                advance();
            }
            node.children = block(depth, node);
            return node;
        }
        node.shape = Node::Shape::loop;
        node.variable = take(Token::name, "Name the item after `for`: `for <item> in <list> {`.").text;
        const auto in = take(Token::name, "Write `in` after the item: `for <item> in <list> {`.");
        if (in.text != "in") fail(in.span, "Write `in` after the item: `for <item> in <list> {`.");
        const auto collection = take(Token::name, "Name the list after `in`.");
        node.collection = collection.text;
        node.collection_span = collection.span;
        node.children = block(depth, node);
        return node;
    }
    // `{`, elements, `if`, `for` and `slot`, then `}`, which ends the span.
    std::vector<Node> block(std::size_t depth, Node& owner) {
        const auto open = take(Token::open, "Open the block with `{`.").span.begin;
        std::vector<Node> nodes;
        while (current_.token != Token::close) {
            if (current_.token != Token::name)
                fail(current_.span, "Write elements, `if`, `for` and `slot` in a block.");
            auto name = take(Token::name, "");
            if (current_.token == Token::open)
                nodes.push_back(element(name, depth + 1));
            else if (auto control = statement(name, depth + 1))
                nodes.push_back(std::move(*control));
            else
                fail(name.span, "Write elements, `if`, `for` and `slot` in a block, not properties.");
        }
        owner.span.end = current_.span.end;
        owner.blocks.push_back({open, current_.span.end});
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
                if (current_.seconds) fail(current_.span, "Write a time with `s` or `ms` only for a keyframe.");
                Expr first{Expr::Op::number, {}, current_.number, {}, current_.span};
                if (current_.fraction || track_follows()) return tracks(std::move(written));
                written.form = Written::Form::numbers;
                written.percent = current_.percent;
                // A time ends the list: it is the next keyframe's.
                while (current_.token == Token::number && !current_.seconds) {
                    if (current_.fraction) fail(current_.span, "Write `fr` only in a list of Grid tracks.");
                    if (current_.percent && !written.numbers.empty())
                        fail(current_.span, "Write a percentage as the property's only value.");
                    written.numbers.push_back(current_.number);
                    written.exact = current_.exact;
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
        // `auto` followed by another track, or `clamp(`, starts a list of Grid tracks.
        if (current_.text == "auto") {
            auto peek = lookahead();
            peek.advance();
            if (peek.current_.token == Token::number || peek.track_word()) return tracks(std::move(written));
        } else if (track_word()) {
            return tracks(std::move(written));
        }
        auto name = take(Token::name, "");
        if (current_.token == Token::open) return shader(std::move(written), std::move(name));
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
        } else if (name.text == "token") {
            written.form = Written::Form::token;
            written.text = take(Token::name, "Name the theme token: `token(<name>)`.").text;
        } else if (name.text == "rgb" || name.text == "rgba") {
            written.form = Written::Form::color;
            written.color = channels(name.text == "rgb" ? 3 : 4);
        } else if (name.text == "linear" || name.text == "radial" || name.text == "conic") {
            written.form = Written::Form::gradient;
            written.gradient = std::make_shared<const WrittenGradient>(gradient(name.text));
        } else if (name.text == "shadow" && current_.token == Token::number) {
            written.form = Written::Form::shadow;
            written.shadow = shadow();
        } else if ((name.text == "saturation" || name.text == "brightness") && current_.token == Token::number) {
            written.form = Written::Form::matrix;
            written.span.end = matrix(name.text, written.matrix);
            return written;
        } else {
            // A command requested with named arguments: `<command>(<parameter>: <value>, ...)`.
            written.form = Written::Form::call;
            written.text = name.text;
            std::vector<Property> arguments;
            while (current_.token != Token::right) {
                if (!arguments.empty()) take(Token::comma, "Separate a command's arguments with `,`.");
                const auto parameter =
                    take(Token::name, "Name each argument by its parameter: `<parameter>: <value>`.");
                take(Token::colon, "Write `:` and the argument after the parameter's name.");
                Property argument{parameter.text, false, value(), {parameter.span.begin, 0}};
                argument.span.end = argument.value.span.end;
                arguments.push_back(std::move(argument));
            }
            written.members = std::make_shared<const std::vector<Property>>(std::move(arguments));
        }
        written.span.end = current_.span.end;
        take(Token::right, "Close the call with `)`.");
        return written;
    }

    // The channels of `rgb(` or `rgba(`, whose `(` has been read: numbers from 0 to 1, up to the `)`.
    Color channels(std::size_t count) {
        float made[4] = {0, 0, 0, 1};
        for (std::size_t i = 0; i < count; ++i) {
            if (i) take(Token::comma, "Separate color channels with `,`.");
            const auto channel = take(Token::number, "Write each color channel as a number from 0 to 1.");
            if (channel.number < 0 || channel.number > 1)
                fail(channel.span, "Write each color channel as a number from 0 to 1.", "view_value");
            made[i] = channel.number;
        }
        return {made[0], made[1], made[2], made[3]};
    }
    // A color inside a gradient or a shadow, `#RRGGBB[AA]`, `rgb(...)` or `rgba(...)`, and where it ends.
    std::pair<Color, std::size_t> paint_color(const char* message) {
        const auto color = current_;
        if (color.token == Token::color) {
            advance();
            return {color.color, color.span.end};
        }
        if (color.token != Token::name || (color.text != "rgb" && color.text != "rgba")) fail(color.span, message);
        advance();
        take(Token::left, "Open the color with `(`.");
        const auto made = channels(color.text == "rgb" ? 3 : 4);
        return {made, take(Token::right, "Close the call with `)`.").span.end};
    }
    // A shadow whose `shadow(` has been read, up to the `)`: its offset, its softness and its color.
    BoxShadow shadow() {
        const char* const offset = "Write a shadow's offset as two numbers, x and y.";
        BoxShadow made;
        made.offset.x = plain(offset).number;
        made.offset.y = plain(offset).number;
        take(Token::comma, "Separate a shadow's arguments with `,`: `shadow(<x> <y>, <softness>, <color>)`.");
        const auto softness = plain("Write a shadow's softness as a number of points.");
        if (softness.number < 0) fail(softness.span, "Give a shadow a softness of at least 0.", "view_value");
        made.softness = softness.number;
        take(Token::comma, "Separate a shadow's arguments with `,`: `shadow(<x> <y>, <softness>, <color>)`.");
        made.color = paint_color("Write a shadow's color last, such as `#00000040`.").first;
        return made;
    }
    // The color matrices whose first name and `(` have been read, one after the other, and where the last ends.
    std::size_t matrix(std::string kind, ColorMatrix& made) {
        for (;;) {
            const char* const form = "Give `saturation` or `brightness` one number, such as `saturation(0.4)`.";
            const auto amount = plain(form);
            if (amount.number < 0 || amount.number > max_color_matrix_value)
                fail(amount.span, "Give `" + kind + "` an amount from 0 to 16.", "view_value");
            made = made.then(kind == "saturation" ? ColorMatrix::saturation(amount.number)
                                                  : ColorMatrix::brightness(amount.number));
            const auto end = take(Token::right, form).span.end;
            if (current_.token != Token::name || (current_.text != "saturation" && current_.text != "brightness"))
                return end;
            auto peek = lookahead();
            peek.advance();
            if (peek.current_.token != Token::left) return end;
            kind = current_.text;
            advance();
            advance();
        }
    }
    // A plain number in a gradient or a shadow: not a percentage, a Grid share or a time.
    Lexeme plain(const char* message) {
        auto made = take(Token::number, message);
        if (made.percent || made.fraction || made.seconds) fail(made.span, message);
        return made;
    }
    // One value a gradient or its stop reads, named for its diagnostics: a number, a name or an expression in
    // parentheses.
    Property operand(std::string name, const char* message) {
        Property made{std::move(name), false, {}, current_.span};
        if (current_.token == Token::number) {
            made.value.form = Written::Form::numbers;
            made.value.numbers = {plain(message).number};
        } else if (current_.token == Token::name || current_.token == Token::left) {
            auto read = primary();
            if (current_.token == Token::left) fail(read.span, message);
            made.span = read.span;
            made.value.form = read.op == Expr::Op::name ? Written::Form::name : Written::Form::expression;
            if (read.op == Expr::Op::name)
                made.value.text = std::move(read.text);
            else
                made.value.expression = std::make_shared<const Expr>(std::move(read));
        } else {
            fail(current_.span, message);
        }
        made.value.span = made.span;
        return made;
    }
    // A gradient whose name and `(` have been read, up to the `)`: its geometry, then two or more color stops, each
    // `<color>` or `<color> <offset>`.
    //   linear(<start x> <start y>, <end x> <end y>, <stops>)  endpoints as fractions of the border box
    //   radial(<center x> <center y>, <radius x> <radius y>, <stops>)
    //   conic(<center x> <center y>, <start angle>, <stops>)   degrees clockwise from up
    // Stops without offsets are spread evenly; given offsets, every stop has one, from 0 to 1 and nondecreasing. Any
    // number can be a name or an expression and any color a name, which the loader reads as it checks the values.
    WrittenGradient gradient(std::string_view kind) {
        WrittenGradient made;
        made.kind = kind == "linear"   ? WrittenGradient::Kind::linear
                    : kind == "radial" ? WrittenGradient::Kind::radial
                                       : WrittenGradient::Kind::conic;
        const auto number = [&](const char* name, const char* message) {
            made.numbers.push_back(operand(name, message));
        };
        const char* const point = "Write a gradient's point as two numbers, x and y.";
        number("x", point);
        number("y", point);
        take(Token::comma, "Separate a gradient's arguments with `,`.");
        if (made.kind == WrittenGradient::Kind::conic) {
            number("angle", "Write a conic gradient's start angle in degrees.");
        } else {
            const char* const second = made.kind == WrittenGradient::Kind::linear
                                           ? point
                                           : "Write a radial gradient's radii as two numbers, x and y.";
            number("x", second);
            number("y", second);
        }
        const char* const stop_form =
            "Write a gradient stop as a color, such as `#203040`, or the name of a color, and an optional offset.";
        std::size_t offsets = 0;
        SourceSpan span = current_.span;
        while (current_.token == Token::comma) {
            advance();
            WrittenGradient::Stop stop;
            span = current_.span;
            if (current_.token == Token::name && current_.text != "rgb" && current_.text != "rgba") {
                stop.color = operand("color", stop_form);
                span = stop.color.span;
            } else {
                stop.color.name = "color";
                stop.color.value.form = Written::Form::color;
                std::tie(stop.color.value.color, span.end) = paint_color(stop_form);
                stop.color.span = stop.color.value.span = span;
            }
            if (current_.token != Token::comma && current_.token != Token::right) {
                stop.offset = operand("offset", "Write a stop's offset as a number from 0 to 1.");
                span.end = stop.offset->span.end;
                ++offsets;
            }
            made.stops.push_back(std::move(stop));
            if (offsets && offsets != made.stops.size())
                fail(span, "Give every stop an offset, or none.", "view_value");
        }
        if (made.stops.size() < 2) fail(span, "Give a gradient at least two color stops.", "view_value");
        return made;
    }

    // An instance of an imported shader whose alias has been read: `{`, a value for each named parameter, `}`.
    Written shader(Written written, Lexeme alias) {
        written.form = Written::Form::shader;
        written.text = std::move(alias.text);
        written.open = take(Token::open, "").span.begin;
        std::vector<Property> members;
        while (current_.token != Token::close) {
            const auto member = take(Token::name, "Give a shader parameter its value, such as `speed: 0.4`.");
            if (member.text == "animate" && current_.token == Token::name) {
                members.push_back(animation(member));
                continue;
            }
            if (current_.token == Token::open) fail(current_.span, "Give a shader parameter a value, not a block.");
            members.push_back(property(member, false));
        }
        written.members = std::make_shared<const std::vector<Property>>(std::move(members));
        written.span.end = current_.span.end;
        advance();
        return written;
    }

    // A shader parameter's animation, whose `animate` has been read: the parameter, `{`, its keyframes
    // `<time>: <value>`, with times such as `0s` or `1500ms`, and its settings, then `}`.
    Property animation(const Lexeme& keyword) {
        const auto target = take(Token::name, "");
        Property made{keyword.text, false, {}, keyword.span};
        made.value.form = Written::Form::animation;
        made.value.text = target.text;
        made.value.span = target.span;
        made.value.open =
            take(Token::open, "Open the animation with `{`: `animate <parameter> { 0s: <value> ... }`.").span.begin;
        std::vector<Property> members;
        while (current_.token != Token::close) {
            if (current_.token != Token::number) {
                const auto setting = take(Token::name, "Give the animation a keyframe, such as `0s: 0.4`, or a "
                                                       "setting, `repeat` or `easing`.");
                if (current_.token == Token::open) fail(current_.span, "Give an animation's setting a value.");
                members.push_back(property(setting, false));
                continue;
            }
            if (!current_.seconds)
                fail(current_.span, "Write a keyframe's time with `s` or `ms`, such as `0s` or `1500ms`.");
            Property key{std::string(source_.substr(current_.span.begin, current_.span.end - current_.span.begin)),
                         false,
                         {},
                         current_.span,
                         current_.number};
            advance();
            take(Token::colon, "Write `:` after a keyframe's time.");
            key.value = value();
            key.span.end = key.value.span.end;
            if (current_.token == Token::semicolon) advance();
            members.push_back(std::move(key));
        }
        made.value.members = std::make_shared<const std::vector<Property>>(std::move(members));
        made.value.span.end = made.span.end = current_.span.end;
        advance();
        return made;
    }

    // Whether a property's value is a block of timings: a style's or an element's `transition` or `child_presence`.
    static bool timed(std::string_view name) { return name == "transition" || name == "child_presence"; }
    // Such a property, whose name has been read: `{`, each field with its time, an optional easing and an optional
    // delay, `<field>: <time> [<easing>] [delay <time>]` such as `background: 150ms ease_out delay 50ms`, then `}`. An
    // easing is a name or `cubic_bezier(<x1>, <y1>, <x2>, <y2>)`. A name after a time belongs to it unless `:` follows
    // it, which makes it the next field.
    Property timings(const Lexeme& keyword) {
        Property made{keyword.text, false, {}, keyword.span};
        made.value.form = Written::Form::timings;
        made.value.text = keyword.text;
        made.value.span = keyword.span;
        made.value.open = take(Token::open, "").span.begin;
        std::vector<Property> members;
        while (current_.token != Token::close) {
            const auto field = take(
                Token::name, keyword.text == "transition"
                                 ? "Give the transition a field and its time, such as `background: 150ms ease_out`."
                                 : "Give `child_presence` an `enter` and an `exit` time, such as `enter: 150ms`.");
            take(Token::colon, keyword.text == "transition"
                                   ? "Write `:` after a transition's field, such as `background: 150ms`."
                                   : "Write `:` after `enter` or `exit`, such as `enter: 150ms`.");
            if (current_.token != Token::number || !current_.seconds)
                fail(current_.span, "Give `" + field.text + "` a time with `s` or `ms`, such as `150ms`.");
            Property entry{field.text, false, {}, {field.span.begin, current_.span.end}, current_.number};
            entry.value.span = current_.span;
            advance();
            const auto continues = [&] {
                if (current_.token != Token::name) return false;
                auto peek = lookahead();
                peek.advance();
                return peek.current_.token != Token::colon;
            };
            if (continues() && current_.text != "delay") {
                entry.value.text = current_.text;
                entry.value.span = current_.span;
                advance();
                if (entry.value.text == "cubic_bezier") {
                    const char* const form = "Give the curve four numbers: `cubic_bezier(<x1>, <y1>, <x2>, <y2>)`.";
                    take(Token::left, form);
                    for (int i = 0; i < 4; ++i) {
                        if (i > 0) take(Token::comma, form);
                        entry.value.numbers.push_back(plain(form).number);
                    }
                    entry.value.span.end = take(Token::right, form).span.end;
                }
                entry.span.end = entry.value.span.end;
            }
            if (continues() && current_.text == "delay") {
                advance();
                if (current_.token != Token::number || !current_.seconds)
                    fail(current_.span, "Give the delay a time with `s` or `ms`, such as `delay 50ms`.");
                entry.delay = current_.number;
                entry.span.end = current_.span.end;
                advance();
            }
            if (current_.token == Token::semicolon) advance();
            members.push_back(std::move(entry));
        }
        made.value.members = std::make_shared<const std::vector<Property>>(std::move(members));
        made.value.span.end = made.span.end = current_.span.end;
        advance();
        return made;
    }

    // A copy that reads on from here without recording the comments it passes, which this parser records itself.
    Parser lookahead() const {
        auto peek = *this;
        peek.comments_ = nullptr;
        return peek;
    }
    // Whether the current lexeme starts a Grid track other than a plain number: `auto`, or `clamp(` and a number,
    // which limits one; a command named `clamp` takes named arguments instead.
    bool track_word() {
        if (current_.token != Token::name) return false;
        if (current_.text == "auto") return true;
        if (current_.text != "clamp") return false;
        auto peek = lookahead();
        peek.advance();
        if (peek.current_.token != Token::left) return false;
        peek.advance();
        return peek.current_.token == Token::number;
    }
    // Whether a number list goes on into a list of Grid tracks: an `auto`, an `fr` or a `clamp(` follows the first
    // number.
    bool track_follows() {
        auto peek = lookahead();
        while (peek.current_.token == Token::number) {
            if (peek.current_.fraction) return true;
            peek.advance();
        }
        return peek.track_word();
    }
    // One unlimited Grid track: `auto`, points or `<n>fr`.
    void track_size(WrittenTrack& track) {
        if (track_word() && current_.text == "auto") {
            advance();
            return;
        }
        if (current_.token != Token::number || current_.percent || current_.seconds)
            fail(current_.span, "Write a Grid track as `auto`, points or `<n>fr`.");
        track.kind = current_.fraction ? WrittenTrack::Kind::fraction : WrittenTrack::Kind::points;
        track.value = current_.number;
        advance();
    }
    // A Grid track's limit: points, or for its maximum `none`, which leaves it unbounded.
    float track_limit(bool maximum) {
        if (maximum && current_.token == Token::name && current_.text == "none") {
            advance();
            return std::numeric_limits<float>::infinity();
        }
        if (current_.token != Token::number || current_.percent || current_.fraction || current_.seconds)
            fail(current_.span, maximum ? "Write a Grid track's maximum as points, or `none` for no maximum."
                                        : "Write a Grid track's minimum as points.");
        const auto value = current_.number;
        advance();
        return value;
    }
    // A list of Grid tracks: `auto`, points and `<n>fr`, each also kept between limits as
    // `clamp(<minimum>, <track>, <maximum>)`, such as `auto clamp(160, 1fr, 320) 120`.
    Written tracks(Written written) {
        written.form = Written::Form::tracks;
        while ((current_.token == Token::number && !current_.seconds) || track_word()) {
            WrittenTrack track{.span = current_.span};
            if (current_.token == Token::name && current_.text == "clamp") {
                advance();
                take(Token::left, "");
                track.minimum = track_limit(false);
                take(Token::comma, "Write `clamp(<minimum>, <track>, <maximum>)`, separated by `,`.");
                track_size(track);
                take(Token::comma, "Write `clamp(<minimum>, <track>, <maximum>)`, separated by `,`.");
                track.maximum = track_limit(true);
                track.span.end = current_.span.end;
                take(Token::right, "Close `clamp(` with `)` after its maximum.");
            } else {
                track_size(track);
            }
            written.tracks.push_back(track);
            written.span.end = track.span.end;
        }
        if (current_.token == Token::plus || current_.token == Token::equal || current_.token == Token::not_equal)
            fail(current_.span, "Compare plain numbers, not Grid tracks.");
        return written;
    }

    void advance() {
        skip();
        previous_ = current_.token == Token::name ? current_.text : std::string();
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
            case '<':
                return single(Token::less);
            case '>':
                return single(Token::greater);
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
            else if (c == '/' && at_ + 1 < source_.size() && source_[at_ + 1] == '/') {
                const auto begin = at_;
                while (at_ < source_.size() && source_[at_] != '\n') ++at_;
                if (comments_) comments_->push_back({begin, at_});
            } else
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
        // `<prefix>.*`, a command family, which only `command` in a view's interface names.
        family_ = at_ + 1 < source_.size() && source_[at_] == '.' && source_[at_ + 1] == '*';
        if (family_) {
            if (!after_command()) fail({begin, at_ + 2}, "Name a command family `<prefix>.*` only after `command`.");
            at_ += 2;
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
        current_.fraction = !current_.percent && source_.substr(at_, 2) == "fr" &&
                            (at_ + 2 >= source_.size() || !(letter(source_[at_ + 2]) || digit(source_[at_ + 2])));
        if (current_.fraction) at_ += 2;
        // `s` or `ms` after the digits, and no further letter or digit, writes a time.
        const auto unit = !current_.percent && !current_.fraction && source_.substr(at_, 2) == "ms"  ? 2
                          : !current_.percent && !current_.fraction && source_.substr(at_, 1) == "s" ? 1
                                                                                                     : 0;
        current_.seconds =
            unit && (at_ + unit >= source_.size() || !(letter(source_[at_ + unit]) || digit(source_[at_ + unit])));
        if (current_.seconds) {
            at_ += unit;
            if (unit == 2) value /= 1000;
        }
        current_.token = Token::number;
        current_.number = value;
        current_.exact = value;
        if (!current_.seconds) (void)std::from_chars(text.data(), text.data() + text.size(), current_.exact);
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
    std::vector<SourceSpan>* comments_ = nullptr;
    Lexeme current_;
    std::string previous_;               // The name before the current token, if it was one.
    bool family_ = false;                // The current token is a command family, `<prefix>.*`.
    std::optional<SourceSpan> exported_; // The first `export`.
    bool after_command() const { return previous_ == "command"; }
};

} // namespace kumihimo::authoring::view_syntax
