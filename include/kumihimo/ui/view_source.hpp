#pragma once

#include <kumihimo/ui/authoring.hpp>
#include <kumihimo/ui/scope.hpp>
#include <kumihimo/ui/view_schema.hpp>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <typeindex>
#include <variant>

namespace kumihimo::authoring {

// The most files one view loads: its own and those it imports.
inline constexpr std::size_t max_view_files = 64;

class LoadedView;
class ViewScope;
namespace detail {
struct ViewLoader;
struct ViewTree;
// Composes the view as LoadedView::compose does, without what lowering drops: the content of a collapsed Accordion
// Section and of a Tab that is not selected, whose problems go unreported until it shows. An element whose names all
// hold what they held when `memo` kept it is returned again instead of composed. Use one memo per view and fallback.
struct ViewMemo;
std::shared_ptr<ViewMemo> view_memo();
Result<Element> compose_presented(const LoadedView& view, const ViewScope& fallback, ViewMemo& memo,
                                  const Scope& instances);
} // namespace detail

// A field of a record a view repeats over: a string, a number or a bool, read as a property or expression reads one.
using ViewField = std::variant<std::string, double, bool>;
// One item of a list of records that `for <item> in <list>` repeats over, whose fields the view reads by name as
// `<item>.<field>`. Name fields as the view names anything: a letter or `_`, then letters, digits and `_`.
using ViewRecord = std::map<std::string, ViewField, std::less<>>;

// A shader `import shader "<file>" as <Alias>` names, as the host's renderer registers it: the logical identity a
// fill, shape or effect requests and the parameters reflected from its compiled artifact, such as a manifest the build
// wrote beside it.
struct ViewShader {
    std::string identity;
    ShaderParameters parameters;
};
// The shader of a file a view imports, by its identity relative to the host's asset root, such as
// "shaders/aurora.slang", or no value when the host has none of that name. Core reads no shader: the host decides
// what a file names and which declaration it has now, so a view composed after a shader reload is checked against
// the reloaded declaration.
using ViewShaders = std::function<std::optional<ViewShader>(std::string_view file)>;
// The declaration of the shaped fill a shape shader and a fill shader make together, by the identities their files
// resolve to, as the host's renderer registers the pair: its own shape and fill manifests, such as
// ShaderCatalog::shaped_fills holds, or no value when the host registered no such pair. A backend draws an element
// whose `shape` and shader `background` are given together from the pair's own artifact, so the view checks both
// instances against the pair's manifests.
using ViewShapedFills =
    std::function<std::optional<ShapedFillDeclaration>(std::string_view shape, std::string_view fill)>;
// The image of a file `import image "<file>" as <Alias>` names, by its identity relative to the host's asset root,
// such as "images/tiles.png": the handle the host's renderer binds it as, or no value when the host has none of that
// name. Core reads no image: a texture parameter carries the handle, and the host keeps the image bound while frames
// that use it are in flight.
using ViewImages = std::function<std::optional<ImageHandle>(std::string_view file)>;
// The font of a file `import font "<file>" as <Alias>` names, by its identity relative to the host's asset root, such
// as "fonts/display.ttf": the FontId whose face the host gave its text service, such as with TextShaper::set_face from
// the file's bytes, or no value when the host has none of that name. Core reads no font file.
using ViewFonts = std::function<std::optional<FontId>(std::string_view file)>;

// The names a `.kumihimo` view refers to, which the host supplies: values a property reads, states a control binds,
// lists a view repeats over and commands a control requests. A view reaches nothing else, so every name it uses is
// checked, with its type, when it is composed. A later entry under a name replaces an earlier one of the same kind.
class ViewScope final {
public:
    // A text a property such as a Text's `text` or a control's `label` reads, such as a computed summary.
    ViewScope& value(std::string name, Value<std::string> value) {
        values_.insert_or_assign(std::move(name), std::move(value));
        ++changes_;
        return *this;
    }
    // A state a control binds with `bind(name)`. A string state can also be read where a text is expected.
    template<BindableState T> ViewScope& state(std::string name, Signal<T> state) {
        states_.insert_or_assign(std::move(name), State(std::move(state)));
        ++changes_;
        return *this;
    }
    // A list of distinct strings `for <item> in <name>` repeats over, such as section keys.
    ViewScope& list(std::string name, Value<std::vector<std::string>> items) {
        lists_.insert_or_assign(std::move(name), List(std::move(items)));
        ++changes_;
        return *this;
    }
    // A list of records `for <item> in <name>` repeats over, such as rows of host data. Each element it repeats
    // takes a `key` that tells the items apart.
    ViewScope& list(std::string name, Value<std::vector<ViewRecord>> items) {
        lists_.insert_or_assign(std::move(name), List(std::move(items)));
        ++changes_;
        return *this;
    }
    // Host data of the C++ type a widget property reads, such as the std::vector<PlotSeries> a LinePlot's `series`
    // names; view_widgets() lists each property's type. The property reads the value when the view is composed.
    template<class T> ViewScope& data(std::string name, Value<T> value) {
        data_.insert_or_assign(std::move(name),
                               Data{std::type_index(typeid(T)), std::make_shared<const Value<T>>(std::move(value)),
                                    [](const void* held) { return static_cast<const Value<T>*>(held)->revision(); }});
        ++changes_;
        return *this;
    }
    // A registered command, which `on activate: <command ID>` requests.
    ViewScope& command(const CommandHandle& command) { return this->command(command.id(), command); }
    // A registered command under a name of the view's own, which `on activate: <name>` requests.
    ViewScope& command(std::string name, const CommandHandle& command) {
        commands_.insert_or_assign(std::move(name), command);
        ++changes_;
        return *this;
    }
    // A font `font: <name>` selects for an element's text, as the host registered it with its text service, such as
    // "mono" for the FontId of its monospaced face. Fonts have names of their own, apart from the names above, and
    // a view never sees a FontId.
    ViewScope& font(std::string name, FontId font) {
        fonts_.insert_or_assign(std::move(name), font);
        ++changes_;
        return *this;
    }
    // What each `import shader` of the view names. A view that gives an element a shader fill needs one; without it,
    // composing reports view_import at the import.
    ViewScope& shaders(ViewShaders shaders) {
        shaders_ = std::move(shaders);
        ++changes_;
        return *this;
    }
    // The shaped fills the host registered, which check a `shape` and a shader `background` given together in one
    // element or one style block against the pair's declaration. Without them, or for a pair they do not hold, each
    // instance is checked against its own shader's declaration. Runtime supplies its ShaderCatalog's.
    ViewScope& shaped_fills(ViewShapedFills shaped_fills) {
        shaped_fills_ = std::move(shaped_fills);
        ++changes_;
        return *this;
    }
    // What each `import image` of the view names. A view whose texture parameter names an imported image needs one;
    // without it, composing reports view_import at the import.
    ViewScope& images(ViewImages images) {
        images_ = std::move(images);
        ++changes_;
        return *this;
    }
    // What each `import font` of the view names, which `font: <Alias>` selects ahead of a font registered under the
    // same name. A view that selects an imported font needs one; without it, composing reports view_import.
    ViewScope& fonts(ViewFonts fonts) {
        fonts_by_file_ = std::move(fonts);
        ++changes_;
        return *this;
    }
    // An element the host composes in C++, which `HostElement { element: <name> }` places in the view as it is. The
    // function is called whenever the view is composed, so it can read what the runtime reports, such as
    // Runtime::scroll() and Runtime::virtual_layout().
    ViewScope& element(std::string name, std::function<Element()> compose) {
        elements_.insert_or_assign(std::move(name), std::move(compose));
        ++changes_;
        return *this;
    }
    // Whether the scope holds anything under this name.
    bool contains(std::string_view name) const {
        return values_.contains(name) || states_.contains(name) || lists_.contains(name) || commands_.contains(name) ||
               data_.contains(name) || elements_.contains(name);
    }
    // Where a scrollbar finds the scroll box it targets, by author ID, when it is composed; without one, a scrollbar
    // is composed from an empty box. Runtime::mount supplies the runtime's scroll().
    ViewScope& scroll_boxes(std::function<std::optional<ScrollBox>(std::string_view)> find) {
        scroll_boxes_ = std::move(find);
        ++changes_;
        return *this;
    }
    // How a VirtualGrid was last laid out, by author ID, when it is composed; without one, it is composed as before
    // its first layout. Runtime::mount supplies the runtime's virtual_layout().
    ViewScope& virtual_layouts(std::function<VirtualLayout(std::string_view)> find) {
        virtual_layouts_ = std::move(find);
        ++changes_;
        return *this;
    }

private:
    using State = std::variant<Signal<bool>, Signal<TextEditState>, Signal<int>, Signal<float>, Signal<std::string>,
                               Signal<HsvColor>, Signal<double>, Signal<ColumnWidths>>;
    std::map<std::string, Value<std::string>, std::less<>> values_;
    std::map<std::string, State, std::less<>> states_;
    using List = std::variant<Value<std::vector<std::string>>, Value<std::vector<ViewRecord>>>;
    std::map<std::string, List, std::less<>> lists_;
    std::map<std::string, CommandHandle, std::less<>> commands_;
    struct Data {
        std::type_index type;
        std::shared_ptr<const void> value; // The Value<T> of that type.
        std::uint64_t (*revision)(const void* value);
    };
    std::map<std::string, Data, std::less<>> data_;
    std::map<std::string, FontId, std::less<>> fonts_;
    std::map<std::string, std::function<Element()>, std::less<>> elements_;
    ViewShaders shaders_;
    ViewShapedFills shaped_fills_;
    ViewImages images_;
    ViewFonts fonts_by_file_;
    std::function<std::optional<ScrollBox>(std::string_view)> scroll_boxes_;
    std::function<VirtualLayout(std::string_view)> virtual_layouts_;
    std::uint64_t changes_ = 0; // Entries added or replaced so far.
    // Appends the revision of each value the scope holds under this name. Throws ReactiveError as reading one does.
    void revisions(std::string_view name, std::vector<std::uint64_t>& out) const;
    friend struct detail::ViewLoader;
    friend struct detail::ViewMemo;
    friend class Runtime;
};

// The source of a file a view imports, by its identity relative to the host's asset root, such as
// "components/field.kumihimo", or no value when the host has none of that name. Core opens no file: the host
// decides where sources come from, and an identity that import_path returns never leaves the root. It also supplies
// the markup of the .svg files `import icon "<file>.svg" as <Alias>` names, such as "icons/play.svg".
using ViewSources = std::function<std::optional<std::string>(std::string_view file)>;

// The identity of the file `import "<path>"` names in the file `from`: `path` joined to the folder of `from`, with
// `.` and `..` segments resolved and `/` between folders. No value when `path` does not end in `.kumihimo`, is
// absolute, holds `\` or `:` or an empty segment, or leaves the root that `from` is relative to.
std::optional<std::string> import_path(std::string_view path, std::string_view from);

// Parses a `.kumihimo` source holding one `view <Name> { <element> }` and any `component <Name> { prop ...; <element> }`
// definitions, and composes its element as the C++ form functions would, each node located at its span in `file`,
// so a later rejection such as a Checkbox without an ID names the source's byte range. The source is at most 1 MiB of
// UTF-8, nested at most max_document_depth deep, and composes at most max_document_nodes elements. Elements are
// Column, Row and ScrollView, which hold child elements, Text, Button, Checkbox, Switch, TextInput, Slider, Tabs of Tab
// entries, Dropdown and ComboBox of Option entries, Horizontal and VerticalSplitPane of two panes, Vertical and
// HorizontalScrollbar, LinePlot, and components; view_widgets() describes each built-in kind's properties and
// children, and view_element_properties() those every element takes, such as `id`, `padding` and `background`. Children can be
// chosen with `if`/`else if`/`else` and repeated with `for <item> in <list>` over strings or records, whose fields
// `<item>.<field>` reads, each repeated element taking a distinct `key`, which records need; a component places the
// elements written inside its invocation at its Slot, what `slot <name> { }` fills at `Slot { name: <name> }`, and
// requests the commands its `prop <name>: command` props are given with `on <name>:`. A property reads one or more
// strings, numbers, a #RRGGBB[AA], rgb(r, g, b) or rgba(r, g, b, a) color, a name, `bind(<state>)` or an expression
// joining strings with `+`, comparing with `==` and `!=` and negating with `!`. Problems are reported with the
// source span: view_syntax, view_kind, view_property, view_value and view_name, and view_size or view_depth past the
// bounds.
// A view may open with its interface, `input <name>: <type>`, `binding <name>: <type>`, `command <id>` and
// `command <prefix>.*` lines: then each declaration must be supplied with its kind and type before anything is
// composed, reported as view_interface at the declaration, and every name the view reaches must be declared for
// that use, reported as view_name where it is used.
// `import "<file>"` lines, before any definition, make the components of another file usable by name; `sources`
// supplies each imported file, at most max_view_files in all, and import problems are reported as view_import.
// `style <Name> { <property>: <value> ... hover { ... } }` declares a style, whose rules LoadedView::sheet returns
// and which `style: <Name>` gives an element of a file that declares it or imports
// its file; the element load_view composes brings them, as LoadedView::compose says.
// `token <name>: <color | number | edges> = <value>` declares a theme token, which a style reads with `token(<name>)`
// as a theme binding whose fallback is the token's default.
// `theme <Name> [from light | dark] { <token>: <value | token(<name>)> ... }` declares a theme, which
// LoadedView::theme and LoadedStyles::theme give a host: the values one appearance gives tokens.
// `import shader "<file>.slang" as <Alias>` lines name a shader the host resolves through ViewScope::shaders, and
// `background: <Alias> { <parameter>: <value> ... }` gives an element that shader's procedural fill. Each value is
// checked against the declared parameter of its name and read when the view is composed: a number, a name or
// expression that reads one; a point as two numbers or Point host data; a color, a color state or Color host data. A
// parameter the view leaves out takes the declaration's default. view_import reports a shader the host does not
// resolve, view_property a parameter the shader does not declare and view_value a value of the wrong kind, a missing
// value without a default, a texture parameter and a shader of another profile.

Result<Element> load_view(std::string_view source, std::string file, const ViewScope& scope,
                          const ViewSources& sources = {});

// Writes a `.kumihimo` source in its canonical form, which parses to the same declarations, elements and values:
// four spaces per level and one declaration, property or child element per line, except a body the source writes
// on one line, which stays on one line with two spaces between its members; one space between tokens except around
// `:`, `,` and parentheses; `} else` on one line; no `;`; at most one blank line where the source has any; LF line
// ends and a final newline. Comments keep their text and order; one inside a property, a condition or a header
// moves to its own line before it. Formatting the result again returns it unchanged. Reports view_size and
// view_syntax as LoadedView::parse does; names are not resolved.
Result<std::string> format_view(std::string_view source, std::string file);

// A parsed `.kumihimo` view whose names are bound when it is composed, which Runtime::load_view returns. bind(),
// value() and command() bind the view's names; a name bound here hides anything the fallback scope holds under it,
// whatever its kind, so the host can bind a view to other states and commands than the runtime's own. Copies share
// the parsed source and keep their own bindings.
class LoadedView final {
public:
    // Parses the source as load_view does, reporting view_size, view_depth and view_syntax; names are not resolved.
    // Each `import "<file>"` resolves through import_path to a file `sources` supplies, which defines components
    // and may import others; each file is loaded once. A file's elements use its own components and those of the
    // files it imports, not those its imports import. view_import reports a path import_path rejects, a file
    // `sources` does not supply, an import cycle, an imported file that defines a view and two components of one
    // name that a file would use; view_size reports more than max_view_files files. Diagnostics and node locations
    // name the file, by identity, where they stand. A loaded view can come with warnings, in Result::diagnostics:
    // element_name where a bare `anchor` or `target` is an ID no element of the files has, but also the name of a
    // string the view's interface declares, which `(<name>)` reads.
    static Result<LoadedView> parse(std::string_view source, std::string file, const ViewSources& sources = {});

    const std::string& name() const noexcept; // The name after `view`.
    const std::string& file() const noexcept;
    // The view's file, then each file it imports, directly or through another, in the order they were loaded.
    const std::vector<std::string>& files() const noexcept;
    // Whether the view opens with `input`, `binding` or `command` lines, which mount and check_view check.
    bool declares_interface() const noexcept;
    template<BindableState T> LoadedView& bind(std::string name, Signal<T> state) {
        scope_.state(std::move(name), std::move(state));
        return *this;
    }
    LoadedView& value(std::string name, Value<std::string> value) {
        scope_.value(std::move(name), std::move(value));
        return *this;
    }
    LoadedView& list(std::string name, Value<std::vector<std::string>> items) {
        scope_.list(std::move(name), std::move(items));
        return *this;
    }
    LoadedView& list(std::string name, Value<std::vector<ViewRecord>> items) {
        scope_.list(std::move(name), std::move(items));
        return *this;
    }
    template<class T> LoadedView& data(std::string name, Value<T> value) {
        scope_.data(std::move(name), std::move(value));
        return *this;
    }
    // `on activate: <name>` requests this command. A name the view does not bind is a command ID the fallback holds.
    LoadedView& command(std::string name, const CommandHandle& command) {
        scope_.command(std::move(name), command);
        return *this;
    }
    // `font: <name>` selects this font; it hides a font of that name the fallback holds.
    LoadedView& font(std::string name, FontId font) {
        scope_.font(std::move(name), font);
        return *this;
    }
    // `HostElement { element: <name> }` places what this function composes, called for every composition of the view. A
    // mounted view with one composes again for every Runtime::update, unless RuntimeOptions::composes_from_state
    // declares that the function reads only the runtime.
    LoadedView& element(std::string name, std::function<Element()> compose) {
        scope_.element(std::move(name), std::move(compose));
        return *this;
    }
    // What the view's `import shader` lines name; it replaces the fallback's.
    LoadedView& shaders(ViewShaders shaders) {
        scope_.shaders(std::move(shaders));
        return *this;
    }
    // The shaped fills the host registered; it replaces the fallback's.
    LoadedView& shaped_fills(ViewShapedFills shaped_fills) {
        scope_.shaped_fills(std::move(shaped_fills));
        return *this;
    }
    // The identity of each shader file the view's files import, in the order they were loaded, each once: the files
    // a host watches to reload the view's shaders.
    const std::vector<std::string>& shader_files() const noexcept;
    // What the view's `import image` lines name; it replaces the fallback's.
    LoadedView& images(ViewImages images) {
        scope_.images(std::move(images));
        return *this;
    }
    // The identity of each image file the view's files import, in the order they were loaded, each once.
    const std::vector<std::string>& image_files() const noexcept;
    // What the view's `import font` lines name; it replaces the fallback's.
    LoadedView& fonts(ViewFonts fonts) {
        scope_.fonts(std::move(fonts));
        return *this;
    }
    // The identity of each font file the view's files import, in the order they were loaded, each once: the files a
    // host reads and gives its text service.
    const std::vector<std::string>& font_files() const noexcept;
    // The identity of each .svg file the view's files import as an icon, in the order they were loaded, each once. Their
    // sources come from ViewSources, as an imported view file's does, and are parsed with the view.
    const std::vector<std::string>& icon_files() const noexcept;
    // Composes the view as load_view does: each name resolves first to what this view binds, then to the
    // fallback's entry of that name, checked with its type. Reports view_kind, view_property, view_value and
    // view_name. The element brings the view's styles, as sheet() gives them: the runtime resolves what it stands in
    // with them, whether HostElement or a C++ composition places it, and Presentation::sheets gives them to other hosts.
    Result<Element> compose(const ViewScope& fallback = {}) const;
    // Composes the view as part of a C++ composition, inside this instance of it: the scope's path qualifies the
    // view's author IDs, and the scope holds the states its components declare, which a composition without one
    // reports as view_state.
    Result<Element> compose(const ViewScope& fallback, const Scope& instance) const;
    // The scoped rules of the `style <Name> { ... }` declarations of the view's files: for each style, a rule for the
    // class its file and name make, which style_class gives, and one for each of its `hover`, `active`, `focus` and
    // `disabled` blocks, in the order the files were loaded, an imported file's before the file importing it, and each
    // file's source order. A font name resolves as compose() resolves it. Runtime::mount and Runtime::reload resolve
    // the view with these rules after the host's sheet. Reports view_property and view_value for what a style cannot
    // declare and view_name for an unregistered font, as compose() does.
    Result<StyleSheet> sheet(const ViewScope& fallback = {}) const;
    // The class that gives a C++ element a style the view's file declares or imports, as `style:` gives a view's
    // element, or one of its variants, which an element takes after the style's own. Reports view_name for a style
    // or a variant an element of the file could not name.
    Result<std::string> style_class(std::string_view style, std::string_view variant = {}) const;
    // The names of the `theme <Name> { ... }` declarations of the view's files, in the order the files were loaded.
    const std::vector<std::string>& themes() const noexcept;
    // The theme of this name, for a host to give RuntimeOptions or Change::theme: default_theme(), or dark_theme()
    // after `from dark`, with the values the declaration gives tokens. A token it leaves out keeps the palette's value
    // or its declared default. Fonts resolve as compose() resolves them. Reports view_name for a theme, token or font
    // that does not exist, view_property for a token set twice, view_value for a value of another type and theme_cycle
    // for tokens that take their value from each other, each where it stands.
    Result<Theme> theme(std::string_view name, const ViewScope& fallback = {}) const;

private:
    explicit LoadedView(std::shared_ptr<const detail::ViewTree> tree) : tree_(std::move(tree)) {}
    friend class Runtime;
    friend std::vector<Diagnostic> check_view(const LoadedView&, const ViewShaders&, const ViewShapedFills&);
    friend Result<Element> detail::compose_presented(const LoadedView&, const ViewScope&, detail::ViewMemo&,
                                                     const Scope&);
    Result<Element> compose(const ViewScope& fallback, detail::ViewMemo* memo, const Scope* instance) const;
    std::shared_ptr<const detail::ViewTree> tree_;
    ViewScope scope_;
};

// A parsed style module: a `.kumihimo` file of `style`, `token` and `theme` declarations and imports, loaded without a view,
// so a C++ UI and the views that import the file share its styles. Copies share the parsed source.
class LoadedStyles final {
public:
    // Parses the source and the files it imports as LoadedView::parse does, with the same diagnostics. A view, a
    // component or a record, in this file or one it imports, is reported as view_styles at its declaration.
    static Result<LoadedStyles> parse(std::string_view source, std::string file, const ViewSources& sources = {});

    const std::string& file() const noexcept;
    // The module's file, then each file it imports, directly or through another, in the order they were loaded.
    const std::vector<std::string>& files() const noexcept;
    // The identities of the shader, image, font and icon files the module's files import, as LoadedView gives them.
    const std::vector<std::string>& shader_files() const noexcept;
    const std::vector<std::string>& image_files() const noexcept;
    const std::vector<std::string>& font_files() const noexcept;
    const std::vector<std::string>& icon_files() const noexcept;
    // The class that gives an element a style of this module, or of one it imports, as LoadedView::style_class does.
    Result<std::string> style_class(std::string_view style, std::string_view variant = {}) const;
    // The rules LoadedView::sheet gives the same declarations, in the same order: an element takes a style through
    // its style_class, and a token no theme declares reads its default. `scope` supplies the fonts, shaders
    // and images the styles name. A host adds the rules to its runtime's sheet; they apply after its own,
    // wherever it puts them.
    Result<StyleSheet> sheet(const ViewScope& scope = {}) const;
    // The themes the module's files declare, as LoadedView gives them; `scope` supplies the fonts they name.
    const std::vector<std::string>& themes() const noexcept;
    Result<Theme> theme(std::string_view name, const ViewScope& scope = {}) const;

private:
    explicit LoadedStyles(std::shared_ptr<const detail::ViewTree> tree) : tree_(std::move(tree)) {}
    friend std::vector<Diagnostic> check_styles(const LoadedStyles&, const ViewShaders&, const ViewShapedFills&);
    std::shared_ptr<const detail::ViewTree> tree_;
};

// Checks a style module without a host, as check_view checks the styles of a view: every style, token and theme of
// its files, with a font the module does not import left unchecked and shaders checked as check_view checks them.
std::vector<Diagnostic> check_styles(const LoadedStyles& styles, const ViewShaders& shaders = {},
                                     const ViewShapedFills& shaped_fills = {});

// Checks a view without a host, as `kumihimo_view check` does. A view that declares its interface is composed
// against values of each declaration's type, made up for the check: every `if` arm and every `for` body once, its
// components and imports included, so a misspelled, undeclared or mistyped name, an unknown kind or property, a
// wrong value and a misplaced element are reported wherever they stand. What those values cannot know is left
// unchecked: a record's fields, a command family's members, host data's C++ type and what lowering checks, such as
// missing or repeated IDs. A view that declares no interface reports nothing here: parsing already checked its
// syntax and imports. Without `shaders` a shader instance checks only its alias; with them, each instance is checked
// against the declaration they resolve, as composing does, and an import they do not resolve is reported; with
// `shaped_fills` too, a `shape` and a shader `background` given together are checked against their pair's
// declaration. A fill that gives no `fallback` is reported as a shader_fallback warning, since where no backend
// draws its shader, such as the CPU reference, it paints nothing. The warnings of LoadedView::parse are reported
// again. Returns every diagnostic, located as composition
// locates them.
std::vector<Diagnostic> check_view(const LoadedView& view, const ViewShaders& shaders = {},
                                   const ViewShapedFills& shaped_fills = {});

} // namespace kumihimo::authoring
